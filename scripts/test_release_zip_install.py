#!/usr/bin/env python3
"""test_release_zip_install.py — assemble release zips into a temp install and smoke-test it.

Proves that the public release artifacts are self-contained: a user who downloads
the zips and extracts them gets a working install.

Steps:
  1. Extract engine + gamedata zips into a temp directory (required).
  2. Overlay art, tgl, movies (optional; skipped if absent).
  3. Verify the assembled tree has all required files and directories.
  4. Run lite, stock menu and community campaign smokes against the assembled install.
     No access to the dev deploy dir — this is the oracle for the actual artifact.
  5. Emit release_install_manifest.csv (relpath, sha256, bytes, zip_source).

Usage:
  py -3 scripts/test_release_zip_install.py
  py -3 scripts/test_release_zip_install.py --zip-dir release_assets
  py -3 scripts/test_release_zip_install.py --no-smoke          # tree verify only
  py -3 scripts/test_release_zip_install.py --keep-install      # don't delete temp dir
  py -3 scripts/test_release_zip_install.py --duration 30
  py -3 scripts/test_release_zip_install.py --engine-build DIR  # also: the shipped mc2res_64.dll must equal this build's (the cut prints it)

Exit codes:
  0  all checks pass (smoke pass or --no-smoke)
  1  tree verification failure or missing required zip
  2  smoke failure
"""
from __future__ import annotations

import argparse
import csv
import datetime
import hashlib
import math
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path

# ---------------------------------------------------------------------------
# Paths
# ---------------------------------------------------------------------------

REPO_ROOT = Path(__file__).resolve().parent.parent
RUN_SMOKE = REPO_ROOT / "scripts" / "run_smoke.py"
DEFAULT_ZIP_DIR = REPO_ROOT / "release_assets"
sys.path.insert(0, str(REPO_ROOT / "scripts"))
import manifest_schema  # noqa: E402  (S12 unified identity block)
sys.path.insert(0, str(REPO_ROOT / "tools"))
import make_pipeline_seed  # noqa: E402  (the seed's build id is the exe_def of the exe + shaders it ships with)
import console_child  # noqa: E402  (stdio-inheriting children keep their output; scripts/console_child.py)
import release_asset_guard  # noqa: E402
import pe_icon  # noqa: E402
import release_packer  # noqa: E402
from deploy_payload import _pe_imports  # noqa: E402
import exe_fingerprint  # noqa: E402
from resolve_campaign_config import resolve_one  # noqa: E402
from smoke_lib.logparse import parse_log  # noqa: E402

# ---------------------------------------------------------------------------
# Assembly spec
# The base game ships as mc2-base-ptN.zip (engine, gamedata, art, movies and every pak, filled to the part cap by
# scripts/release_packer.py); community campaigns ship as mc2-campaigns-ptN.zip. Base parts are required, campaign
# parts are optional. Later parts overwrite earlier ones, base first.
# ---------------------------------------------------------------------------

BASE_STEM = "mc2-base"
CAMPAIGN_STEM = "mc2-campaigns"


def part_number(path: Path, stem: str) -> int | None:
    match = re.fullmatch(rf"{re.escape(stem)}-pt(\d+)\.zip", path.name)
    return int(match.group(1)) if match else None


def family_parts(zip_dir: Path, stem: str) -> list[Path]:
    return sorted((p for p in zip_dir.glob(f"{stem}-pt*.zip") if part_number(p, stem) is not None),
                  key=lambda p: part_number(p, stem))


def archive_order(zip_dir: Path) -> list[tuple[str, bool, str]]:
    """(name, required, label) in install order: base parts (required), then campaign parts (optional)."""
    return ([(p.name, True, p.stem) for p in family_parts(zip_dir, BASE_STEM)]
            + [(p.name, False, p.stem) for p in family_parts(zip_dir, CAMPAIGN_STEM)])


NOTICE_FILES = {"license.txt", "eula.txt", "licenses.md", "third_party_notices.md", "third_party_notices.txt"}


def cross_zip_duplicates(zip_dir: Path, archives=None) -> dict[str, list[str]]:
    """Members present in more than one release zip: every file ships once, except the licence notices each part carries."""
    owners: dict[str, list[str]] = {}
    for archive in sorted(zip_dir.glob("*.zip") if archives is None else archives):
        with zipfile.ZipFile(archive) as package:
            for member in package.infolist():
                key = member.filename.casefold()
                if member.is_dir() or key in NOTICE_FILES or key.startswith("licenses/"):
                    continue
                owners.setdefault(key, []).append(archive.name)
    return {name: zips for name, zips in owners.items() if len(zips) > 1}


def write_install_guide(zip_dir: Path, template: Path, output: Path) -> None:
    """Render the player guide from the release archives and their member manifests."""
    order = [(name, required, label) for name, required, label in archive_order(zip_dir) if (zip_dir / name).is_file()]
    archives = [zip_dir / name for name, _, _ in order]
    # The base game plays on its own; the community-campaign parts only add to it.
    optional_names = {name for name, required, _ in order if not required}
    if set(archives) != set(zip_dir.glob("*.zip")):
        raise ValueError("Release output contains ZIPs absent from the install order")
    download = {archive.name: archive.stat().st_size for archive in archives}
    installed = {}
    for archive in archives:
        with zipfile.ZipFile(archive) as package:
            installed.update((member.filename.casefold(), member.file_size)
                             for member in package.infolist() if not member.is_dir())
    download_gb = sum(download.values()) / 1e9
    installed_gb = sum(installed.values()) / 1e9
    # The base game alone (what a player without the optional campaigns needs): its zips and the files they extract.
    base_installed = {}
    for archive in archives:
        if archive.name not in optional_names:
            with zipfile.ZipFile(archive) as package:
                base_installed.update((member.filename.casefold(), member.file_size)
                                      for member in package.infolist() if not member.is_dir())
    base_download_gb = sum(size for name, size in download.items() if name not in optional_names) / 1e9
    base_installed_gb = sum(base_installed.values()) / 1e9
    tokens = {
        '@ZIP_COUNT@': str(len(archives)),
        '@ZIP_LIST@': '\n'.join(
            ['   Required (the base game):'] +
            [f'   - {name} ({size / 1e6:.1f} MB)' for name, size in download.items() if name not in optional_names] +
            ['', '   Optional (community campaigns; extract them into the same folder after the base game):'] +
            [f'   - {name} ({size / 1e6:.1f} MB)' for name, size in download.items() if name in optional_names]),
        '@BASE_COUNT@': str(len(download) - len(optional_names)),
        '@DOWNLOAD_GB@': f'{download_gb:.1f}',
        '@INSTALLED_GB@': f'{installed_gb:.1f}',
        '@FREE_GB@': str(math.ceil(download_gb + installed_gb)),
        '@BASE_FREE_GB@': str(math.ceil(base_download_gb + base_installed_gb)),
        '@BASE_DOWNLOAD_GB@': f'{base_download_gb:.1f}',
        '@BASE_INSTALLED_GB@': f'{base_installed_gb:.1f}',
    }
    guide = template.read_text(encoding='utf-8')
    for token, value in tokens.items():
        guide = guide.replace(token, value)
    if template.name == 'INSTALL.txt':
        bad = sorted({c for c in guide if ord(c) > 126 or (ord(c) < 32 and c not in '\r\n\t')})
        if bad:
            raise ValueError(f'INSTALL.txt must be plain ASCII (Notepad on older Windows shows other characters as garbage); found {bad!r}')
    output.write_text(guide, encoding='utf-8')

# ---------------------------------------------------------------------------
# Required-tree spec (must be present after engine + gamedata extract)
# Derived from build_release.sh sanity checks and mechcmd2.cpp:971 sniffer path.
# ---------------------------------------------------------------------------

REQUIRED_FILES = [
    "mc2.exe",
    "crashpad_handler.exe",
    "hiprefs.cfg",
    "mods/magic-brain-1.45/mod.json",
    "mods/magic-brain-1.45/data/missions/corebrain.abx",
    # New Campaign's default add-ons (code/game_rules.h newCampaignDefaults) and the in-game importer's files.
    "mods/magic-ballistic-weapons/mod.json",
    "mods/magic-ballistic-weapons/data/objects/compbas.csv",
    "mods/magic-gamesys-tweaks/mod.json",
    "mods/magic-gamesys-tweaks/data/missions/gamesys.fit",
    "tools/import_campaign.py",
    "tools/pilot_portrait_manifest.py",
    "tools/campaign_content_check.py",
    "license.txt",
    "EULA.txt",
    "LICENSES.md",
    "minprefs.cfg",   # sniffer self-heal CopyFile source
    "orgprefs.cfg",
    "prefs.cfg",      # engine preferences are read separately from options.cfg
    "system.cfg",
    "shaders/vulkan/pipeline_recipes.seed",   # first-launch pipeline warm-up seed (tools/make_pipeline_seed.py)
]
# Every downloadable zip carries the distribution terms and the full licence text of the shipped DLLs.
ARCHIVE_LICENSE_FILES = (
    "license.txt", "EULA.txt", "LICENSES.md", "THIRD_PARTY_NOTICES.md",
    "licenses/SDL3.txt", "licenses/FFmpeg-LGPL-3.0.txt", "licenses/GPL-3.0.txt",
)
REQUIRED_DIRS = [
    "shaders",  # shaders/ must be non-empty; engine loads them by relative path
    "data",
]
REQUIRED_DLLS = (REPO_ROOT / "scripts/release-dlls.txt").read_text().splitlines()

MANIFEST_NAME = "release_install_manifest.csv"
REPORT_NAME = "release_install_report.json"

# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

def log(msg: str) -> None:
    print(f"[release-test] {msg}", flush=True)


def fail(msg: str, code: int = 1) -> None:
    print(f"[release-test] FAIL: {msg}", file=sys.stderr, flush=True)
    sys.exit(code)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def extract_zip(zip_path: Path, dest: Path, label: str) -> list[str]:
    """Extract zip into dest, returning list of relative paths extracted."""
    extracted: list[str] = []
    with zipfile.ZipFile(zip_path, "r") as zf:
        names = {name.replace("\\", "/") for name in zf.namelist()}
        for required in ARCHIVE_LICENSE_FILES:
            if required not in names:
                raise ValueError(f"{zip_path.name}: missing {required}")
        for info in zf.infolist():
            if info.is_dir():
                continue
            # Normalise separator (7-zip on Windows may embed backslashes).
            rel = info.filename.replace("\\", "/")
            if Path(rel).is_absolute() or ":" in rel or ".." in Path(rel).parts:
                raise ValueError(f"unsafe archive path: {rel}")
            out = dest / Path(rel)
            out.parent.mkdir(parents=True, exist_ok=True)
            with zf.open(info) as src, open(out, "wb") as dst:
                shutil.copyfileobj(src, dst)
            extracted.append(rel)
    log(f"  [{label}] {len(extracted)} files extracted")
    return extracted


def verify_binary_head(exe: Path) -> str | None:
    fingerprint = exe_fingerprint.extract(exe)
    head = console_child.run_console(subprocess.check_output,
        ["git", "rev-parse", "HEAD"], cwd=REPO_ROOT, text=True).strip()
    sha = fingerprint.get("sha", "")
    if not fingerprint.get("present") or fingerprint.get("dirty") or len(sha) < 12:
        return f"Release executable must be built from clean HEAD {head}; found {sha}"
    if not head.startswith(sha):
        # Only verifier and Python test edits can follow the cut without invalidating it.
        try:
            console_child.run_console(subprocess.check_output,
                ["git", "merge-base", "--is-ancestor", sha, head], cwd=REPO_ROOT)
            changed = console_child.run_console(subprocess.check_output,
                ["git", "diff", "--no-renames", "--name-only", "-z", sha, head, "--"], cwd=REPO_ROOT)
        except subprocess.CalledProcessError:
            changed = b""
        if not changed or not all(
            name == b"scripts/test_release_zip_install.py"
            or re.fullmatch(rb"scripts/tests/test_[^/]+\.py", name)
            for name in changed.removesuffix(b"\0").split(b"\0")
        ):
            return f"Release executable must be built from clean HEAD {head}; found {sha}"
    return None


# DLLs every Windows 10+ machine provides. An import outside this list, the api-ms-/ext-ms- forwarders and the shipped
# files must ship in the zip: a DLL that merely sits in the packaging machine's System32 (Visual Studio installs VC
# runtime satellites there) is not on a clean PC.
OS_DLLS = frozenset(name + ".dll" for name in (
    "advapi32 bcrypt bcryptprimitives cfgmgr32 combase comctl32 comdlg32 crypt32 d2d1 d3d11 d3d12 dbghelp dwmapi dwrite dxgi "
    "gdi32 hid imm32 iphlpapi kernel32 kernelbase msvcrt ncrypt netapi32 ntdll ole32 oleaut32 powrprof psapi rpcrt4 secur32 "
    "setupapi shcore shell32 shlwapi ucrtbase user32 userenv usp10 uxtheme version wininet winhttp winmm wintrust ws2_32 "
    "wtsapi32 vulkan-1 gdiplus msimg32 odbc32 oleacc oledlg urlmon".split())   # vulkan-1 is the GPU driver's loader
) | {"winspool.drv"}   # the MFC runtime (Mission Editor) imports these System32 libraries; winspool is a .drv
# Redistributable runtime families that must ship even when the build machine's System32 has them.
SHIPPED_RUNTIME_PREFIXES = ("msvcp", "vcruntime", "mfc", "concrt", "vccorlib", "vcomp")


def verify_exe_icons(install: Path) -> list[str]:
    """mc2.exe (and the asset viewer) must carry the MC2 application icon: a 16 and a 256 px image in RT_GROUP_ICON."""
    failures: list[str] = []
    for name in ("mc2.exe", "mc2_asset_viewer.exe"):
        exe = install / name
        if not exe.is_file():
            continue
        try:
            sizes = pe_icon.icon_sizes(exe)
        except (ValueError, struct.error) as exc:
            failures.append(f"{name}: unreadable PE resources ({exc})")
            continue
        missing = [s for s in (16, 256) if s not in sizes]
        if missing:
            failures.append(f"{name}: application icon missing size(s) {missing} (found {sizes}); "
                            "Explorer would show the generic program icon")
    return failures


def verify_exe_imports(install: Path) -> list[str]:
    """Walk imports from every shipped .exe through the DLLs that ship next to them."""
    shipped = {p.name.casefold(): p for p in install.iterdir() if p.is_file()}
    failures: list[str] = []
    seen: set[Path] = set()
    todo = [p for p in sorted(install.rglob("*"))
            if p.is_file() and p.suffix.casefold() == ".exe"]
    while todo:
        path = todo.pop()
        if path in seen:
            continue
        seen.add(path)
        try:
            imports = _pe_imports(str(path))
        except RuntimeError as exc:
            failures.append(str(exc))
            continue
        for dll in sorted(name.casefold() for name in imports):
            if dll in shipped:
                todo.append(shipped[dll])
            elif dll.startswith(SHIPPED_RUNTIME_PREFIXES):
                failures.append(f"{path.relative_to(install)}: runtime DLL not in the zip: {dll}")
            elif dll not in OS_DLLS and not dll.startswith(("api-ms-", "ext-ms-")):
                failures.append(f"{path.relative_to(install)}: missing import {dll}")
    return sorted(failures)


def clean_pc_path() -> str:
    """PATH of a PC with nothing installed: the game must find every non-OS DLL beside it."""
    if sys.platform == "win32":
        return str(Path(os.environ.get("SystemRoot", "C:/Windows")) / "System32")
    return os.pathsep.join(entry for entry in os.environ.get("PATH", "").split(os.pathsep) if entry and
                           not any((Path(entry.strip('"')) / name).is_file()
                                   for name in ("py.exe", "python.exe", "python3.exe", "python", "python3")))


SPV_MANIFEST = "shaders/vulkan/SPV-MANIFEST.txt"


def parse_spv_manifest(text: str) -> dict[str, str]:
    """{shader name: sha256} from the build's SPIR-V manifest (one "<sha256>  <name>" line per .spv)."""
    rows = {}
    for line in text.splitlines():
        # sha256sum writes "<sha>  <name>" in text mode and "<sha> *<name>" in binary mode (the default under Git Bash on Windows)
        match = re.fullmatch(r"([0-9a-fA-F]{64}) [ *](.+)", line.strip())
        if match:
            rows[match[2]] = match[1]
    return rows


def verify_shader_inventory(install: Path) -> list[str]:
    """Every .spv the build produced is installed, non-empty and byte-identical (a lone shader proves nothing)."""
    manifest = install / SPV_MANIFEST
    if not manifest.is_file():
        return [f"{SPV_MANIFEST} missing: the build's shader list is unknown"]
    expected = parse_spv_manifest(manifest.read_text(encoding="utf-8"))
    if not expected:
        return [f"{SPV_MANIFEST} lists no shaders"]
    failures = []
    for name, digest in sorted(expected.items()):
        path = install / "shaders" / "vulkan" / name
        if not path.is_file() or path.stat().st_size == 0:
            failures.append(f"shaders/vulkan/{name} missing or empty")
        elif sha256_file(path) != digest:
            failures.append(f"shaders/vulkan/{name} differs from the build's shader")
    return failures


PIPELINE_SEED = "shaders/vulkan/pipeline_recipes.seed"
SEED_MAGIC, SEED_VERSION = 0x57324D43, 2   # GameOS/gameos/vk_pipeline_warm.cpp kMagic / kVersion
SEED_HEADER = struct.Struct("<IIQQII")    # magic, version, build id, caps hash, shader count, entry count


def fnv1a64(data: bytes) -> int:
    """FNV-1a 64 as vk_render_infra.cpp hashBytes()."""
    h = 14695981039346656037
    for b in data:
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def installed_exe(install: Path) -> Path | None:
    """The game executable of an extracted install (Windows mc2.exe, else the Unix mc2), or None."""
    return next((exe for exe in (install / "mc2.exe", install / "mc2") if exe.is_file()), None)


def verify_pipeline_seed(install: Path) -> list[str]:
    """The pipeline seed is present, has a valid header, carries only shaders this install ships (entry bodies are not parsed) and was
    recorded by THIS build: its build id is an exe_def of the installed exe + shaders (tools/make_pipeline_seed.py exe_def_candidates).
    A seed from another build is ignored at runtime (every recipe counts as older_build), so a mismatch fails the release."""
    seed = install / PIPELINE_SEED
    if not seed.is_file():
        return [f"{PIPELINE_SEED} missing"]
    data = seed.read_bytes()
    if len(data) < 24:
        return [f"{PIPELINE_SEED} truncated: {len(data)} bytes, header needs 24"]
    magic, version = struct.unpack_from("<II", data, 0)
    if magic != SEED_MAGIC or version != SEED_VERSION:
        return [f"{PIPELINE_SEED} is not a version-{SEED_VERSION} recipe manifest (magic {magic:#x}, version {version})"]
    if len(data) < SEED_HEADER.size:
        return [f"{PIPELINE_SEED} truncated: {len(data)} bytes, header needs {SEED_HEADER.size}"]
    n_shaders = SEED_HEADER.unpack_from(data, 0)[4]
    shipped = {fnv1a64(p.read_bytes()) for p in (install / "shaders" / "vulkan").glob("*.spv")}
    pos = SEED_HEADER.size
    for i in range(n_shaders):
        if pos + 12 > len(data):
            return [f"{PIPELINE_SEED} truncated inside shader record {i}"]
        digest, words = struct.unpack_from("<QI", data, pos)
        pos += 12
        if pos + 4 * words > len(data):
            return [f"{PIPELINE_SEED} truncated inside shader record {i}"]
        if digest not in shipped:
            return [f"{PIPELINE_SEED} shader record {i} ({digest:016x}) matches no shipped .spv: the seed is from another build"]
        if fnv1a64(data[pos:pos + 4 * words]) != digest:
            return [f"{PIPELINE_SEED} shader record {i} bytes do not hash to {digest:016x}"]
        pos += 4 * words
    build_id = SEED_HEADER.unpack_from(data, 0)[2]
    exe = installed_exe(install)
    if exe is None:
        return [f"{PIPELINE_SEED}: no mc2 executable in the install to check the seed's build id against"]
    if build_id not in make_pipeline_seed.exe_def_candidates(exe, install / "shaders" / "vulkan"):
        return [f"{PIPELINE_SEED} build id {build_id:016x} is not an exe_def of {exe.name} + shaders/vulkan: the seed was recorded "
                "by another build (the runtime would treat every recipe as older_build)"]
    return []


SEED_START = re.compile(r"\[VK_BG_PIPE v1\] when=start enabled=(\d+) manifest_jobs=(\d+) user=(\d+) seed=(\d+) older_build=(\d+)")


def seed_runtime_problem(trace: str) -> str | None:
    """The runtime half of the seed check, from a first-launch log with MC2_DIAG_TAGS=VK_BG_PIPE: the warm-up started with recipes
    from the shipped seed and none of them (nor any user recipe: a first launch has none) came from an older build."""
    starts = SEED_START.findall(trace)
    if not starts:
        return "first launch printed no [VK_BG_PIPE v1] when=start line: the seed load was not observed (MC2_DIAG_TAGS=VK_BG_PIPE)"
    enabled, jobs, user, seed, older = map(int, starts[-1])
    if not enabled:
        return f"pipeline warm-up is disabled (enabled=0, seed={seed}): the seed load does not prove a release start"
    if seed == 0:
        return f"the shipped pipeline seed loaded 0 recipes (user={user} manifest_jobs={jobs})"
    if older:
        return f"{older} warm-up recipes are from an older build (seed={seed} user={user}): the seed does not match this exe"
    return None


def missing_parts(zip_dir: Path) -> list[str]:
    """Zips SHA256SUMS.txt lists that are absent, so a lost last part cannot look like a complete set."""
    sums = zip_dir / "SHA256SUMS.txt"
    if not sums.is_file():
        return ["SHA256SUMS.txt (the expected part list)"]
    names = [line.partition(" *")[2].strip() for line in sums.read_text(encoding="utf-8").splitlines() if line.strip()]
    return [name for name in names if name.endswith(".zip") and not (zip_dir / name).is_file()]


def verify_base_sums(zip_dir: Path, base_zips: list[tuple[str, bool, str]]) -> list[str]:
    sums = zip_dir / "SHA256SUMS.txt"
    if not sums.is_file():
        return ["SHA256SUMS.txt missing"]
    expected = {name: digest.lower() for name, digest in
                parse_spv_manifest(sums.read_text(encoding="utf-8")).items()
                if part_number(Path(name), BASE_STEM) is not None}
    present = {name for name, _, _ in base_zips}
    return ([f"missing base zip: {name}" for name in sorted(expected.keys() - present)]
            + [f"base zip missing from SHA256SUMS.txt: {name}" for name in sorted(present - expected.keys())]
            + [f"SHA256 mismatch: {name}" for name in sorted(present & expected.keys())
               if sha256_file(zip_dir / name) != expected[name]])


def sha256_file(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify_tree(install: Path, engine_build: Path | None = None) -> list[str]:
    """Return list of failure strings (empty = pass)."""
    failures: list[str] = release_asset_guard.scan(install)

    if (install / "mc2-launcher.exe").exists():
        failures.append("retired mc2-launcher.exe must not ship; launch mc2.exe")
    for launcher in ("run-mc2.bat", "run-with-log.bat"):
        if (install / launcher).exists():
            failures.append(f"developer launcher must not ship: {launcher}")
    for path in install.iterdir():
        name = path.name.lower()
        if path.is_file() and (".bak" in name or name.startswith(("harness_", "h2prefs"))):
            failures.append(f"developer artifact must not ship: {path.name}")
        if path.suffix.lower() == ".cfg" and name not in {"hiprefs.cfg", "minprefs.cfg", "orgprefs.cfg", "prefs.cfg", "system.cfg"}:
            failures.append(f"non-factory configuration must not ship: {path.name}")

    dlls = (REPO_ROOT / "scripts/release-dlls.txt").read_text().splitlines()
    for dll in dlls:
        if not (install / dll).is_file():
            failures.append(f"required DLL missing: {dll}")
    allowed = {dll.lower() for dll in dlls}
    for dll in install.glob("*.dll"):
        if dll.name.lower() not in allowed:
            failures.append(f"unreviewed DLL: {dll.name}")
    if engine_build is not None and str(engine_build) != "none":
        built, shipped = engine_build / "mc2res_64.dll", install / "mc2res_64.dll"
        if not built.is_file() or not shipped.is_file() or sha256_file(built) != sha256_file(shipped):
            failures.append("mc2res_64.dll missing or differs from the build")
    failures.extend(verify_exe_imports(install))
    failures.extend(verify_exe_icons(install))

    if release_packer.engine_uses_sand_layer():
        sand = install / release_packer.SAND_LAYER
        if not sand.is_file():
            failures.append(f"sand layer missing: {release_packer.SAND_LAYER} (the accepted beach falls back to dirt)")
        elif sha256_file(sand) != release_packer.SAND_SHA256:
            failures.append(f"sand layer differs from the accepted file: {release_packer.SAND_LAYER}")

    missing, differing = [], []
    for rel, expected in release_packer.ui_remaster_pins().items():
        art = install / rel
        if not art.is_file():
            missing.append(rel)
        elif sha256_file(art) != expected:
            differing.append(rel)
    if missing:
        failures.append(f"interface remaster art missing ({len(missing)} files, e.g. {missing[0]})")
    if differing:
        failures.append(f"interface remaster art differs from the accepted files ({len(differing)}, e.g. {differing[0]})")

    for fname in REQUIRED_FILES:
        if not (install / fname).is_file():
            failures.append(f"required file missing: {fname}")

    for dname in REQUIRED_DIRS:
        d = install / dname
        if not d.is_dir():
            failures.append(f"required directory missing: {dname}/")
        elif not any(d.iterdir()):
            failures.append(f"required directory is empty: {dname}/")

    failures.extend(f"Root FST duplicates stock pak: {path.name}" for path in install.glob("*.fst"))

    # Vulkan runtime consumes baked SPIR-V: every built .spv must be installed byte for byte. (The sources are Slang since the
    # slang(convert) batches, so a .vert/.frag source check no longer says anything about the install.)
    failures.extend(verify_shader_inventory(install))
    if (install / PIPELINE_SEED).is_file():   # a missing seed is already reported by REQUIRED_FILES
        failures.extend(verify_pipeline_seed(install))

    # data/ sanity: missions subdir must exist (needed to load any mission).
    if not (install / "data" / "missions").is_dir():
        failures.append("data/missions/ missing — no missions to smoke")

    return failures


def verify_campaigns(install: Path, parts: int) -> list[str]:
    try:
        catalogue = json.loads((install / "mods/.release-campaigns.json").read_text(encoding="utf-8"))
        if catalogue["parts"] != parts:
            return [f"Campaign catalogue requires {catalogue['parts']} ZIP parts, found {parts}"]
        rows = catalogue["campaigns"]
        inventory = Path(__file__).resolve().parents[1] / "docs/release-campaigns.md"
        expected = sorted(line.split("|")[3].strip()
                          for line in inventory.read_text(encoding="utf-8").splitlines()
                          if line.startswith("| `") and line.count("|") == 7)
        if not expected or sorted(row["title"] for row in rows) != expected:
            return ["Campaign ZIP catalogue does not match the release inventory"]
        failures = []
        actual = set()
        for folder in (install / "mods").iterdir():
            if not folder.is_dir():
                continue
            manifest = json.loads((folder / "mod.json").read_text(encoding="utf-8"))
            if manifest.get("type") != "campaign":
                continue
            for fit in (folder / "data/campaign").iterdir():
                if fit.suffix.lower() != ".fit":
                    continue
                match = re.search(r'(?im)^\s*st CampaignName\s*=\s*"([^"\r\n]+)"',
                                  fit.read_text(encoding="latin1"))
                if not match:
                    failures.append(f"Missing campaign title: {fit}")
                    continue
                actual.add((folder.name, fit.stem, match[1]))
        declared = {(row["mod"], row["fit"], row["title"]) for row in rows}
        if actual != declared:
            failures.append(f"Campaign FITs differ from catalogue: missing={declared - actual}, extra={actual - declared}")
        if not failures:
            log(f"  [campaigns] verified {len(actual)} campaign FITs")
        return failures
    except (OSError, ValueError, KeyError, TypeError) as exc:
        return [f"Invalid campaign ZIP catalogue: {exc}"]


def emit_manifest(install: Path, zip_sources: dict[str, str], out_path: Path) -> int:
    """Walk install tree, write relpath/sha256/bytes/zip_source CSV. Returns file count."""
    rows: list[tuple[str, str, int, str]] = []
    for p in sorted(install.rglob("*")):
        if p.is_dir():
            continue
        rel = p.relative_to(install).as_posix()
        size = p.stat().st_size
        digest = sha256_file(p)
        source = zip_sources.get(rel, "unknown")
        rows.append((rel, digest, size, source))
    with open(out_path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["relpath", "sha256", "bytes", "zip_source"])
        w.writerows(rows)
    return len(rows)


def emit_report(out_path: Path, *, verdict: str, install: Path,
                zip_labels: list[str], mission: str, file_count: int,
                tree_failures: list[str], smoke_rc: int | None,
                manifest_path: Path | None) -> None:
    """Write release_install_report.json carrying the S12 identity block.

    The report is the formal release gate's machine-readable verdict: a release
    is publishable iff verdict==PASS. It joins with smoke run manifests and the
    visual golden sets on the same identity fields (exe.sha256 / git.commit).
    """
    exe = install / "mc2.exe"
    ident = manifest_schema.identity_block(
        generator="release_zip_install",
        exe_path=str(exe) if exe.is_file() else None,
        repo_root=str(REPO_ROOT),
        deploy_target=str(install),
        zip_set=zip_labels,
    )
    rep = manifest_schema.report_summary(
        verdict=verdict,
        missions=[mission],
        artifact_dir=str(out_path.parent),
        extra={
            "tree_ok": not tree_failures,
            "tree_failures": tree_failures,
            "file_count": file_count,
            "smoke_rc": smoke_rc,
            "manifest_csv": (manifest_path.name if manifest_path else None),
            "generated_utc": datetime.datetime.now(
                datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        },
    )
    doc = manifest_schema.attach({"kind": "release-install"}, ident, rep)
    out_path.write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")
    log(f"report: {out_path} (verdict={verdict})")


MENU_READY = "[MENU_READY v1] animation_complete=1 buttons_drawn=1"


def first_launch_problem(user_dir: Path, trace: str) -> str | None:
    if "[BUILD_FINGERPRINT v1]" not in trace or "[RENDER_BACKEND] FATAL" in trace or MENU_READY not in trace:
        return "first launch did not reach a ready menu with a valid build fingerprint"
    factory = user_dir / "hiprefs.cfg"
    if not factory.exists():
        factory = user_dir / "minprefs.cfg"
    expected = re.sub(rb"(UseNonWeaponEffects[^\r\n=]*=)[^\r\n]*", rb"\1 TRUE", factory.read_bytes(), count=1)
    options = user_dir / "options.cfg"
    if not options.is_file() or options.read_bytes() != expected:
        return "first launch did not write normalized factory preferences"
    return None


def first_launch_menu(exe: Path, trace_path: Path, base_env: dict, timeout_s: float = 150.0) -> str | None:
    """Boot the installed game the way a player's first launch does (no smoke mode), parked off-screen on the host's gate GPU
    (host_lease.gate_device: the 2070 is gone from the PC since 12-16), wait for [MENU_READY v1], end it, and check the log, the
    written preferences and, when the install ships a pipeline seed, that the warm-up loaded it for this build. Returns a problem or None."""
    from smoke_lib import host_lease, nofocus
    if (exe.parent / "options.cfg").exists():
        return "release contains personal options.cfg instead of factory first-run defaults"
    try:
        device = host_lease.gate_device()[0]
    except RuntimeError as exc:
        return f"no GPU for the first launch: {exc}"
    env = {k: v for k, v in base_env.items()
           if k not in {"MC2_SMOKE_MODE", "MC2_BOOT_TO_BAY", "MC2_BOOT_TO_MISSION"}}
    tags = [t for t in env.get("MC2_DIAG_TAGS", "").split(",") if t]
    env.update(MC2_WINDOW_OFFSCREEN="1", MC2_LOG="1", MC2_VK_DEVICE=device, MC2_DIAG_TAGS=",".join(tags + ["VK_BG_PIPE"]))
    host_lease.ensure_held("release-first-launch")
    try:
        with trace_path.open("w", encoding="utf-8", errors="replace") as sink, nofocus.spawn(
            [str(exe)], cwd=str(exe.parent), env=env, offscreen=True,
            stdout=sink, stderr=subprocess.STDOUT,
        ) as proc:
            deadline = time.monotonic() + timeout_s
            try:
                while proc.poll() is None and time.monotonic() < deadline:
                    if MENU_READY in trace_path.read_text(encoding="utf-8", errors="replace"):
                        break
                    time.sleep(0.5)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(timeout=15)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait()
    finally:
        host_lease.release()
    trace = trace_path.read_text(encoding="utf-8", errors="replace")
    problem = first_launch_problem(exe.parent, trace)
    if problem is None and (exe.parent / PIPELINE_SEED).is_file():
        problem = seed_runtime_problem(trace)
    return problem


def verify_packs(install: Path) -> list[str]:
    failures = []
    try:
        manifest = json.loads((install / "paks/pack-manifest.json").read_text(encoding="utf-8"))
        units = manifest["units"]
        failures.extend(f"Missing loose asset {rel}" for rel in manifest.get("loose", [])
                        if not (install / rel).is_file())
        if not {"paks/loose.mc2pak", "paks/stock.mc2pak"} <= units.keys():
            failures.append("Missing loose or stock pack in release pack-manifest.json")
        catalogue = json.loads((install / "mods/.release-campaigns.json").read_text(encoding="utf-8"))
        units.update(catalogue["packs"])
        for rel, record in units.items():
            path = install / rel
            if not path.is_file():
                failures.extend(f"Missing packed asset {rel}:{name}" for name in record.get("members", []))
                continue
            with zipfile.ZipFile(path) as archive:
                names = {name.replace("\\", "/").lower()
                         for name, _ in release_asset_guard.pack_members(archive)}
                if rel == "paks/stock.mc2pak":
                    names |= {name[:-5] for name in names
                              if name.endswith((".tga.ktx2", ".png.ktx2", ".jpg.ktx2"))}
            failures.extend(f"Missing packed asset {rel}:{name}" for name in record.get("members", [])
                            if name.replace("\\", "/").lower() not in names)
            with path.open("rb") as stream:
                if hashlib.file_digest(stream, "sha256").hexdigest() != record["sha256"]:
                    failures.append(f"Pack hash differs from deploy manifest: {rel}")
            if "bytes" in record and path.stat().st_size != record["bytes"]:
                failures.append(f"Pack size differs from deploy manifest: {rel}")
    except (OSError, ValueError, KeyError, TypeError, zipfile.BadZipFile) as exc:
        failures.append(f"Invalid release pack manifest or pack: {exc}")
    return failures


# Owner 12-11: a New Campaign of the stock campaign opens fully vanilla (code/game_rules.h newCampaignDefaults: Stock AI); only mod
# campaigns default to Magic Enhanced. The shipped Magic profile itself is checked by the cut (build_release.sh [engine]).
STOCK_BRAIN_POLICY = "[BRAIN_POLICY] mission=mc2_01 policy=legacy reason=player-stock"


def stock_brain_problem(trace: str) -> str | None:
    if any(line.endswith(STOCK_BRAIN_POLICY) for line in trace.splitlines()):
        return None
    return "the first stock mission did not run the New Campaign default (Stock AI, reason=player-stock)"


def loading_screen_problem(trace: str) -> str | None:
    # The mission-load summary is the last LOAD_PRESENT before LOAD_PHASES. Other load
    # scopes in the same log include startup and can legitimately present once.
    summaries = re.findall(
        r"\[LOAD_PRESENT v1\] live=(\d+) presents=(\d+) max_gap_ms=(\d+) [^\n]*\n"
        # Diagnostic lines (e.g. [WARMUP_PROBE]) may sit in between, but not
        # another LOAD_PRESENT summary.
        r"(?:(?![^\n]*\[LOAD_PRESENT v1\])[^\n]*\n)*?"
        r"[^\n]*\[LOAD_PHASES v1\]", trace,
    )
    if not summaries:
        return "missing mission [LOAD_PRESENT v1] summary"
    live, presents, gap_ms = map(int, summaries[-1])
    if live != 1 or presents < 20 or gap_ms > 2000:
        return f"mission loading screen live={live} presents={presents} max_gap_ms={gap_ms}; expected live=1, >=20 presents and <=2000 ms"
    return None


def run_smoke(exe: Path, output: Path, mode: str, duration: int, campaign=None, first_run=False,
              bundled_campaigns=True) -> int:
    env = os.environ.copy()
    for name in ("MC2_ACTIVE_MOD", "MC2_MOD_DEPS", "MC2_BOOT_TO_BAY", "MC2_BOOT_TO_MISSION"):
        env.pop(name, None)
    if campaign:
        mod, fit = campaign["mod"], campaign["fit"]
        campaign_fit = exe.parent / "mods" / mod / "data/campaign" / f"{fit}.fit"
        first = re.search(r'\[Group0Mission0\]([^\[]*)', campaign_fit.read_text(encoding="latin1"), re.I)
        mission = re.search(r'\bFileName\s*=\s*"([^"/\\]+)"', first[1], re.I) if first else None
        if not mission:
            log(f"FAIL: no first mission in {campaign_fit}")
            return 1
        config = resolve_one(mod, exe.parent / "mods", exe.parent)
        env.update(MC2_ACTIVE_MOD=mod, MC2_MOD_DEPS=config["mc2_mod_deps_string"])
    env["PATH"] = clean_pc_path()
    artifacts = Path(tempfile.mkdtemp(prefix="release-smoke-", dir=output))
    env["MC2_SMOKE_ARTIFACT_ROOT"] = str(artifacts)
    env["MC2_SAVE_DIR"] = str(artifacts / "saves")
    cmd = [
        sys.executable,
        str(RUN_SMOKE),
        mode,
        *((mission[1],) if campaign else ()),
        "--gpu", "gate",   # the host's detected gate GPU (MC2_GATE_GPU, else the 2070 if present, else the one discrete card)
        "--keep-logs",
        "--exe", str(exe),
        "--ref-exe", str(exe),
    ]
    if mode == "--lite":
        cmd.extend(("--duration", str(duration)))
    if campaign:
        cmd.extend(("--allow-any-mission", "--duration", str(duration)))
    if first_run and mode == "--via-menu" and not campaign:
        # The via-menu run boots straight into the mech bay (MC2_BOOT_TO_BAY) and never lets the main menu settle, so its log
        # cannot hold [MENU_READY v1]. The factory first launch (options.cfg absent) is a plain boot that stays on the menu.
        if problem := first_launch_menu(exe, artifacts / "first_launch.log", env):
            log(f"FAIL: {problem}")
            return 1
    log(f"smoke: {' '.join(cmd)}")
    result = subprocess.run(cmd, env=env, **console_child.child_kwargs())
    logs = sorted(artifacts.glob("*/*.log"))
    if result.returncode == 0 and not logs:
        log(f"FAIL: no smoke logs in {artifacts}")
        return 1
    menu_trace = ""
    for trace in logs:
        if trace.name.endswith(".ring_trace.log"):
            continue
        content = trace.read_text(encoding="utf-8", errors="replace")
        if trace.name == "via_menu.log":
            menu_trace = content
        if (re.search(r"\[SPLATTING\] FAILED|\[TEXMGR_MISSING\]|\[CONTENT\] kind=|"
                      r"baked ground detail: off|shore foam missing|CONCRETE-DETAIL:.*(?:missing|unusable)|missing/partial import\) -- rendering nothing", content)
                or parse_log(content).content_errors):
            log(f"FAIL: asset or content error in {trace}")
            return 1
    if mode == "--via-menu" and not campaign and result.returncode == 0:
        if problem := loading_screen_problem(menu_trace):
            log(f"FAIL: {problem}")
            return 1
        if problem := stock_brain_problem(menu_trace):
            log(f"FAIL: {problem}")
            return 1
        rows = json.loads((exe.parent / "mods/.release-campaigns.json").read_text(encoding="utf-8"))["campaigns"]             if bundled_campaigns else []
        discovered = {line.partition("[release-campaign] ")[2].strip()
                      for line in menu_trace.splitlines() if "[release-campaign] " in line}
        for row in rows:
            if not any(line.endswith(" " + row["title"]) for line in discovered):
                log(f"FAIL: New Campaign did not list {row['title']}")
                return 1
        if bundled_campaigns:
            log(f"[campaigns] New Campaign listed all {len(rows)} bundled entries")
    return result.returncode


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

def run_stock_smokes(exe: Path, output: Path, args, *, bundled_campaigns: bool) -> int:
    menu_rc = run_smoke(exe, output, "--via-menu", args.duration, first_run=args.first_run,
                        bundled_campaigns=bundled_campaigns)
    log(f"--via-menu smoke exited {menu_rc}")
    lite_rc = run_smoke(exe, output, "--lite", args.duration)
    log(f"--lite smoke exited {lite_rc}")
    return menu_rc or lite_rc


def check_base_only(zip_dir: Path, base_zips: list[tuple[str, bool, str]], out_dir: Path, args) -> None:
    """The base game must install and play by itself: only the campaign parts are optional downloads (the stock data,
    sound, art and movies all live in the base parts).

    Extracts only the required zips into a fresh directory, verifies the tree and smokes the stock menu and missions."""
    root = Path(tempfile.mkdtemp(prefix="mc2_release_base_"))
    log(f"base-only install: {root}")
    try:
        for fname, _required, label in base_zips:
            log(f"extracting {fname} (base only) ...")
            extract_zip(zip_dir / fname, root, label)
        failures = verify_tree(root, args.engine_build)
        if args.first_run and (root / "mc2.exe").is_file():
            if problem := verify_binary_head(root / "mc2.exe"):
                failures.append(problem)
        for f in failures:
            print(f"[release-test]   FAIL: {f}", file=sys.stderr)
        if failures:
            fail(f"base-only install: {len(failures)} tree verification failure(s) — see above")
        if args.no_smoke:
            return
        rc = run_stock_smokes(root / "mc2.exe", out_dir, args, bundled_campaigns=False)
        if any(p.is_file() for p in (root / "crashes").rglob("*")):
            log("FAIL: base-only crash artifacts present")
            rc = 1
        if rc != 0:
            fail(f"base-only smoke exited {rc}", code=2)
        log("base-only install PASS (stock menu and missions)")
    finally:
        if not args.keep_install:
            shutil.rmtree(root, ignore_errors=True)


def main() -> None:
    ap = argparse.ArgumentParser(
        description="Assemble release zips into a temp install and smoke-test it."
    )
    ap.add_argument(
        "--first-run", action="store_true",
        help="Test normal startup with options.cfg absent before the mission smoke.",
    )
    ap.add_argument(
        "--zip-dir",
        type=Path,
        default=DEFAULT_ZIP_DIR,
        help=f"Directory containing release zips (default: {DEFAULT_ZIP_DIR})",
    )
    ap.add_argument(
        "--no-smoke",
        action="store_true",
        help="Skip the smoke run; verify tree only.",
    )
    ap.add_argument("--base-only", action="store_true",
                    help="Verify against SHA256SUMS.txt and install only the required base parts.")
    ap.add_argument(
        "--keep-install",
        action="store_true",
        help="Do not delete the temp install directory after the run.",
    )
    ap.add_argument(
        "--duration",
        type=int,
        default=15,
        help="Smoke duration in seconds (default: 15)",
    )
    ap.add_argument(
        "--out-dir",
        type=Path,
        default=None,
        help="Directory to write release_install_manifest.csv (default: --zip-dir)",
    )
    # Opt-in: a gate run from a copy without a build tree (the farm's release-proof harness) has no build DLL to compare with.
    ap.add_argument("--engine-build", type=Path, default=None,
                    help="the build the zips were cut from: the shipped mc2res_64.dll must equal its copy (build_release.sh prints this)")
    args = ap.parse_args()
    if not 0 <= args.duration <= 30:
        ap.error("--duration must be between 0 and 30 for lite smoke")
    stock_missions = "mc2_01,mc2_10"

    zip_dir: Path = args.zip_dir.resolve()
    out_dir: Path = (args.out_dir or Path(os.environ.get("MC2_FARM_RESULT_DIR", zip_dir))).resolve()

    if not zip_dir.is_dir():
        fail(f"--zip-dir not found: {zip_dir}")

    # ------------------------------------------------------------------
    # 1. Check required zips exist before doing any work.
    # ------------------------------------------------------------------
    log(f"zip-dir: {zip_dir}")
    missing_required: list[str] = []
    present_zips = archive_order(zip_dir)
    base_zips = [z for z in present_zips if z[1]]
    if args.base_only:
        present_zips = base_zips
    campaign_zips = [z for z in present_zips if not z[1]]
    for fname, _required, label in present_zips:
        log(f"  found [{label}]: {fname} ({(zip_dir / fname).stat().st_size // 1024 // 1024} MB)")
    unknown = [] if args.base_only else sorted(
        p.name for p in zip_dir.glob("*.zip") if p.name not in {z[0] for z in present_zips})
    if unknown:
        fail("zips outside the release layout (mc2-base-ptN / mc2-campaigns-ptN): " + ", ".join(unknown))
    for stem in ((BASE_STEM,) if args.base_only else (BASE_STEM, CAMPAIGN_STEM)):
        numbers = [part_number(p, stem) for p in family_parts(zip_dir, stem)]
        if numbers != list(range(1, len(numbers) + 1)):
            fail(f"Non-contiguous {stem} part numbers: {numbers}")
    if not base_zips:
        missing_required.append(f"{BASE_STEM}-pt1.zip")
    if missing_required:
        fail(f"required zips missing: {', '.join(missing_required)}")
    problems = verify_base_sums(zip_dir, base_zips) if args.base_only else missing_parts(zip_dir)
    if problems:
        fail("; ".join(problems))
    campaign_parts = [zip_dir / z[0] for z in campaign_zips]
    duplicates = cross_zip_duplicates(zip_dir, (zip_dir / z[0] for z in present_zips))
    if duplicates:
        fail("Members shipped in more than one zip: " + "; ".join(
            f"{name} in {', '.join(zips)}" for name, zips in sorted(duplicates.items())[:10]))
    for fname, _, _ in present_zips:
        if (zip_dir / fname).stat().st_size >= 2 * 1024**3:
            fail(f"Release zip exceeds 2 GiB: {fname}")

    # ------------------------------------------------------------------
    # 2. Extract into a temp directory.
    # ------------------------------------------------------------------
    out_dir.mkdir(parents=True, exist_ok=True)   # the base-only smoke writes its logs here before the full install does
    if campaign_parts:
        check_base_only(zip_dir, base_zips, out_dir, args)   # the optional parts are absent for a base-only player
    tmp_root = Path(tempfile.mkdtemp(prefix="mc2_release_test_"))
    log(f"temp install: {tmp_root}")
    if not args.keep_install:
        log("  (will be deleted after run; use --keep-install to retain)")

    try:
        # Track which zip each file came from (last writer wins for overlays).
        zip_sources: dict[str, str] = {}
        for fname, _required, label in present_zips:
            p = zip_dir / fname
            log(f"extracting {fname} ...")
            paths = extract_zip(p, tmp_root, label)
            for rel in paths:
                zip_sources[rel] = label

        # ------------------------------------------------------------------
        # 3. Verify required tree.
        # ------------------------------------------------------------------
        out_dir.mkdir(parents=True, exist_ok=True)
        report_path = out_dir / REPORT_NAME
        manifest_path = out_dir / MANIFEST_NAME
        zip_labels = [label for _f, _r, label in present_zips]

        log("verifying assembled tree ...")
        failures = verify_tree(tmp_root, args.engine_build)
        if args.first_run and (tmp_root / "mc2.exe").is_file():
            if problem := verify_binary_head(tmp_root / "mc2.exe"):
                failures.append(problem)
        if campaign_parts:
            failures.extend(verify_campaigns(tmp_root, len(campaign_parts)))
            failures.extend(verify_packs(tmp_root))
        file_count = sum(1 for _ in tmp_root.rglob('*') if _.is_file())
        if failures:
            for f in failures:
                print(f"[release-test]   FAIL: {f}", file=sys.stderr)
            emit_report(report_path, verdict="FAIL", install=tmp_root,
                        zip_labels=zip_labels, mission=stock_missions,
                        file_count=file_count, tree_failures=failures,
                        smoke_rc=None, manifest_path=None)
            fail(f"{len(failures)} tree verification failure(s) — see above", code=1)
        log(f"  tree OK — {file_count} files assembled")

        # ------------------------------------------------------------------
        # 4. Emit manifest.
        # ------------------------------------------------------------------
        count = emit_manifest(tmp_root, zip_sources, manifest_path)
        log(f"manifest: {manifest_path} ({count} entries)")

        # ------------------------------------------------------------------
        # 5. Smoke run.
        # ------------------------------------------------------------------
        if args.no_smoke:
            log("--no-smoke: skipping smoke run")
            emit_report(report_path, verdict="PASS", install=tmp_root,
                        zip_labels=zip_labels, mission=stock_missions,
                        file_count=file_count, tree_failures=[],
                        smoke_rc=None, manifest_path=manifest_path)
            log("PASS (tree verify only)")
            return

        exe = tmp_root / "mc2.exe"
        if not exe.is_file():
            fail("mc2.exe not found in assembled install (should have been caught by verify)")

        rc = run_stock_smokes(exe, out_dir, args, bundled_campaigns=bool(campaign_parts))
        catalogue = (json.loads((tmp_root / "mods/.release-campaigns.json").read_text(encoding="utf-8"))
                     if campaign_parts else {"campaigns": []})
        for title in (("Carver V (MC2X, R08)", "Carver V (Omnitech,", "Exodus (MC2,", "Magic Expansion (MC2,") if campaign_parts else ()):
            campaign = next((row for row in catalogue["campaigns"] if row["title"].startswith(title)), None)
            if campaign is None:
                log(f"FAIL: campaign smoke target missing: {title}")
                rc = max(rc, 1)
                continue
            log(f"smoking first mission of {campaign['title']}")
            rc = max(rc, run_smoke(exe, out_dir, "--mission", args.duration, campaign=campaign))
        if any(p.is_file() for p in (tmp_root / "crashes").rglob("*")):
            log("FAIL: crash artifacts present")
            rc = 1
        emit_report(report_path, verdict="PASS" if rc == 0 else "FAIL",
                    install=tmp_root, zip_labels=zip_labels,
                    mission=stock_missions, file_count=file_count,
                    tree_failures=[], smoke_rc=rc, manifest_path=manifest_path)
        if rc != 0:
            fail(f"smoke exited {rc}", code=2)

        log("PASS")

    finally:
        if not args.keep_install:
            shutil.rmtree(tmp_root, ignore_errors=True)
        else:
            log(f"install retained at: {tmp_root}")


if __name__ == "__main__":
    main()
