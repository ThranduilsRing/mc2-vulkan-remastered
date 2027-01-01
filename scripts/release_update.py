#!/usr/bin/env python3
"""Point-release update package: ONE zip that turns the published base release into the new version.

Owner 12-08: "we should be shipping the campaigns as we already have, no updates. same with most of the base game files, we should
really only be updating the exe and then having an extras.mc2pak". The previous release's base and campaign zips stay exactly as
published (players who have them keep them; every release includes them again); this cut produces

  mc2-update-<version>.zip   extracted over a previous-release install: the new exes, the files the engine reads only from loose
                             paths, paks/extras.mc2pak with the new data the engine reads through the VFS, the player guides

  release_update.py build --prior DIR [--installed-update ZIP]... --current DIR --engine DIR --out DIR --version X.Y.Z
                          --base-version TEXT --base-url URL [--repo DIR]
        --prior    the published base and campaign zips (mc2-base-pt*.zip, mc2-campaigns-pt*.zip; any other zip is refused)
        --installed-update  an older update zip players may have extracted over that base; give it once for EVERY published
                   update on that base. A file ships when it differs from the base alone or from the base plus any of these
        --base-version, --base-url  how the guides name the base zips' version, and the release page that hosts them
        --current  a full cut of this release (build_release.sh output; its base zips supply every new or changed data file)
        --engine   the release build's install: mc2.exe, crashpad_handler.exe, "Mission Editor.exe" and mc2_updater.exe are taken from here
                   (they must carry one clean build fingerprint); its shaders/ must equal the cut's
  release_update.py verify --prior DIR [--installed-update ZIP]... --current DIR --update ZIP [--repo DIR]
        base + update, and base + each installed update + update, == the full cut, member by member (CRC and size), except the
        files that are regenerated

Which loader reads a file decides where it goes (mclib/vfs_index.cpp mounts paks/extras.mc2pak, then paks/loose.mc2pak, in the loose
rung; a loose file on disk still wins over both):
  - NEW data the engine opens through File / the VFS (textures, meshes, .ase) -> paks/extras.mc2pak
  - a CHANGED data file stays loose: the older copy sits loose in the install and would win over a pak member
  - json beside a model pack (data/tree_maker/*.json: OpenDataStream reads the disk), text, tools, modkit, shaders, exes -> loose
"""
from __future__ import annotations

import argparse
import functools
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import zipfile
import zlib
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "scripts"))
sys.path.insert(0, str(REPO / "tools"))
import console_child  # noqa: E402
import release_asset_guard  # noqa: E402
import release_packer  # noqa: E402

UPDATE_STEM = "mc2-update"
EXTRAS_PAK = "paks/extras.mc2pak"
# mc2_updater.exe: the Windows helper that puts the next update in place (1560); the game starts it from its copy in .mc2-update/.
ENGINE_FILES = ("mc2.exe", "crashpad_handler.exe", "Mission Editor.exe", "mc2_updater.exe")
GUIDES = ("INSTALL.txt", "RELEASE_README.md")
# Beside mc2.exe: an update extracted without the base game fails in the Windows loader (SDL3.dll missing), before the game can say why.
UPDATE_NOTE = "READ ME FIRST.txt"
UPDATE_NOTE_SOURCE = "READ_ME_FIRST_UPDATE.txt"
# Read through File / the VFS, so a pak member is as good as a loose file. Everything else under data/ stays loose.
PACK_EXT = {".ktx2", ".glb", ".gltf", ".tga", ".ase"}
NOT_PACKED = ("data/missions/", "data/model_overrides/")
# Notice files every zip carries; never a difference between releases.
NOTICES = {"license", "eula.txt", "licenses.md", "microsoft-files.txt","third_party_notices.md", "third_party_notices.txt"}
# Files the 0.1.4 update put on a player's disk that this release no longer ships, and that nothing reads any more. A zip cannot delete,
# so each stays on disk: only these exact names (casefolded, no pattern) may, every other left-over file still fails verify.
# Proof of "no reader" (12-24): the engine loads shaders/vulkan/<name>.spv only (loadSpv / spv_dir() call sites in GameOS/gameos);
# no code under code/, mclib/ or GameOS/ opens a shader source, shaders/include or shaders/spv at run time (the #include lines of
# mclib/*.h and mclib/terrain_runtime.cpp read the files at build time); the full cut's shaders/ holds the build's shaders/vulkan
# .spv files and no source or json.
# shaders/vulkan sources and includes (.slang .frag .vert .comp .glsl) and shaders/include/*.hglsl: compiled into the .spv files, not read at run time
DROPPED_SHADER_SOURCES = (
    "shaders/include/fog_policy.hglsl",
    "shaders/include/light_pool_attenuation.hglsl",
    "shaders/vulkan/atmosphere_luts.comp",
    "shaders/vulkan/atmosphere_luts.frag",
    "shaders/vulkan/cloud_shadow.frag",
    "shaders/vulkan/color_prop_tier1.frag",
    "shaders/vulkan/color_prop_tier1.vert",
    "shaders/vulkan/fog_oob.frag",
    "shaders/vulkan/fullscreen_tri.vert",
    "shaders/vulkan/hud_tex.frag",
    "shaders/vulkan/hzb_reduce.comp",
    "shaders/vulkan/include/atmosphere.glsl",
    "shaders/vulkan/include/cloud_field.glsl",
    "shaders/vulkan/include/fog_froxel.glsl",
    "shaders/vulkan/include/rock_ellipsoid.glsl",
    "shaders/vulkan/include/rt_sun_shadow.glsl",
    "shaders/vulkan/include/rt_terrain_sun_cache.glsl",
    "shaders/vulkan/include/terrain_cliff_material.glsl",
    "shaders/vulkan/include/terrain_frame_ubo_vk.glsl",
    "shaders/vulkan/include/terrain_frame_ubo_vk.slang",
    "shaders/vulkan/include/terrain_hires_near_vs.glsl",
    "shaders/vulkan/include/terrain_visual_surface.glsl",
    "shaders/vulkan/include/vegetation_vk.glsl",
    "shaders/vulkan/mech_tier1.frag",
    "shaders/vulkan/output_transform.glsl",
    "shaders/vulkan/postprocess_visual.frag",
    "shaders/vulkan/rt_terrain_sun_bake.comp",
    "shaders/vulkan/screen_shadow_csm.frag",
    "shaders/vulkan/screen_shadow_soften.frag",
    "shaders/vulkan/terrain/axis.slang",
    "shaders/vulkan/terrain/concrete_detail.slang",
    "shaders/vulkan/terrain/debug_view.slang",
    "shaders/vulkan/terrain/edge_haze.slang",
    "shaders/vulkan/terrain/fog_policy.slang",
    "shaders/vulkan/terrain/glsl_compat.slang",
    "shaders/vulkan/terrain/ground_lighting.slang",
    "shaders/vulkan/terrain/ground_shadow.slang",
    "shaders/vulkan/terrain/light_pool_attenuation.slang",
    "shaders/vulkan/terrain/lighting.slang",
    "shaders/vulkan/terrain/mover_shadow.slang",
    "shaders/vulkan/terrain/noise.slang",
    "shaders/vulkan/terrain/terrain_cement_art.slang",
    "shaders/vulkan/terrain/terrain_cliff_material.slang",
    "shaders/vulkan/terrain/terrain_cliff_math.slang",
    "shaders/vulkan/terrain/terrain_cliff_surface.slang",
    "shaders/vulkan/terrain/terrain_detail_clamp.slang",
    "shaders/vulkan/terrain/terrain_detail_normal.slang",
    "shaders/vulkan/terrain/terrain_frame.slang",
    "shaders/vulkan/terrain/terrain_hex_tiling.slang",
    "shaders/vulkan/terrain/terrain_light_pool.slang",
    "shaders/vulkan/terrain/water_reactive.slang",
    "shaders/vulkan/terrain/world_patch_noise.slang",
    "shaders/vulkan/terrain_baked_detail.slang",
    "shaders/vulkan/terrain_decal_tier1.frag",
    "shaders/vulkan/terrain_overlay_tier1.frag",
    "shaders/vulkan/terrain_sun_vbo.slang",
    "shaders/vulkan/terrain_tier1.frag",
    "shaders/vulkan/terrain_tier1_baked.frag.slang",
    "shaders/vulkan/terrain_tier1_baked_rt.frag.slang",
    "shaders/vulkan/vfx_particle.frag",
    "shaders/vulkan/vfx_particle.vert",
    "shaders/vulkan/vfx_vegetation.frag",
    "shaders/vulkan/volumetric_fog.frag",
    "shaders/vulkan/water_geom.frag",
)

# shaders/spv: the GL-era SPIR-V pilot package (tools/shader_offline_build, scripts/check_shader_interface.py only; its gate is off and the GL backend is gone)
DROPPED_SPV_PACKAGE = (
    "shaders/spv/mech.frag.default.dbbae7d3.spv",
    "shaders/spv/mech.frag.default.json",
    "shaders/spv/mech.vert.default.json",
    "shaders/spv/spirv_index.json",
    "shaders/spv/spirv_package.json",
)

# data/tree_maker/SHA256SUMS: written by tools/blender_pipeline/tree_maker, read by no engine code (the engine reads models.json and mapping.json only; release_asset_guard checks manifest.json)
DROPPED_TREE_SUMS = (
    "data/tree_maker/SHA256SUMS",
)
# The shoreline post pass left the engine in ba1393571d: no loader names its stage any more.
DROPPED_SHORELINE = ("shaders/vulkan/shoreline.frag.spv", "shaders/vulkan/shoreline.frag.spv.d")
DROPPED_UNREAD = {name.casefold() for name in ("shaders/vulkan/terrain_tier1_skirt.frag.spv", *DROPPED_SHORELINE, *DROPPED_SHADER_SOURCES, *DROPPED_SPV_PACKAGE, *DROPPED_TREE_SUMS)}
PREVIOUS_NAME = re.compile(r"mc2-(?:base|campaigns)-pt\d+\.zip")
PUBLISHED_UPDATE = re.compile(rf"{UPDATE_STEM}-(\d+)\.(\d+)\.(\d+)\.zip")
# What mc2.exe carries (gameosmain.cpp kReleaseName), ended by a zero: the update helper looks for the same bytes (tools/mc2_updater/apply.h exeHasVersion).
EXE_VERSION = re.compile(rb"MechCommander 2 Vulkan (\d+\.\d+\.\d+)\0")


@dataclass(frozen=True)
class Member:
    name: str
    size: int
    crc: int
    archive: Path | None = None


_kept: dict | None = None   # during build and verify: path -> its one open ZipFile, and (path, "members") -> what update_members read


@contextmanager
def opened(path: Path):
    """The archive, parsed once per build or verify: a base zip has 12,000 directory entries and about 2,000 members are read from it."""
    if _kept is None:
        with zipfile.ZipFile(path) as package:
            yield package
        return
    if path not in _kept:
        _kept[path] = zipfile.ZipFile(path)
    yield _kept[path]


def keeps_archives(step):
    """Run a command with its archives kept open and its paks listed once. Input files must not change meanwhile."""
    @functools.wraps(step)
    def run(args):
        global _kept
        _kept = {}
        try:
            return step(args)
        finally:
            for kept in _kept.values():
                if isinstance(kept, zipfile.ZipFile):
                    kept.close()
            _kept = None
    return run


def packable(name: str) -> bool:
    low = name.lower()
    return low.startswith("data/") and not low.startswith(NOT_PACKED) and Path(low).suffix in PACK_EXT


def index_zips(directory: Path, pattern: str) -> dict[str, Member]:
    """casefolded name -> member of the zips matching pattern (a later part wins, as it does when extracted in order)."""
    out: dict[str, Member] = {}
    archives = sorted(directory.glob(pattern), key=lambda p: [int(n) if n.isdigit() else n for n in re.split(r"(\d+)", p.name)])
    check_parts(directory, archives)
    for archive in archives:
        with zipfile.ZipFile(archive) as package:
            for info in package.infolist():
                if not info.is_dir():
                    out[info.filename.casefold()] = Member(info.filename, info.file_size, info.CRC, archive)
    return out


def check_parts(directory: Path, archives: list[Path]) -> None:
    """A cut or a published release is whole: its parts of one kind (mc2-base-ptN.zip) are numbered 1..N without a gap, and every zip its
    SHA256SUMS.txt lists is there. A part that is missing hides the files it held: what the rest of the cut compares would still pass."""
    numbers: dict[str, set[int]] = {}
    for archive in archives:
        if match := re.fullmatch(r"(.+)-pt(\d+)\.zip", archive.name):
            numbers.setdefault(match.group(1), set()).add(int(match.group(2)))
    for kind, have in numbers.items():
        missing = sorted(set(range(1, max(have) + 1)) - have)
        if missing:
            raise SystemExit(f"[update] FAIL: {directory} lacks {kind}-pt{missing[0]}.zip (parts present: {sorted(have)}): a missing part hides its files")
    for name in sorted(listed_parts(directory)) if archives else ():
        if not (directory / name).is_file():
            raise SystemExit(f"[update] FAIL: {directory / 'SHA256SUMS.txt'} lists {name} and the folder lacks it: a missing part hides its files")


def listed_parts(directory: Path) -> set[str]:
    """The base and campaign zips the folder's SHA256SUMS.txt names (build_release.sh writes it with the zips), empty without the file."""
    sums = directory / "SHA256SUMS.txt"
    if not sums.is_file():
        return set()
    fields = (line.split(None, 1) for line in sums.read_text(encoding="utf-8", errors="replace").splitlines())
    return {name for f in fields if len(f) == 2 and PREVIOUS_NAME.fullmatch(name := f[1].strip().lstrip("*"))}


def check_inventory(directory: Path) -> None:
    """The cut's own list of its parts (SHA256SUMS.txt) says which zips belong to it: a cut without the list cannot show that its last part is
    there, and a zip beside the list that it does not name is not part of the cut."""
    listed = listed_parts(directory)
    if not listed:
        raise SystemExit(f"[update] FAIL: {directory / 'SHA256SUMS.txt'} lists no base or campaign zip: a cut without its list of parts cannot show that none is missing")
    present = {p.name for p in directory.glob("*.zip") if PREVIOUS_NAME.fullmatch(p.name)}
    if present != listed:
        raise SystemExit(f"[update] FAIL: the cut in {directory} and its SHA256SUMS.txt disagree: lacks {sorted(listed - present)}, not listed {sorted(present - listed)}")


def index_prior(directory: Path) -> dict[str, Member]:
    for path in sorted(directory.glob("*.zip")):
        if not PREVIOUS_NAME.fullmatch(path.name):
            raise SystemExit(f"[update] FAIL: {path.name} in --prior is not a base or campaign zip; move an older update out of "
                             "that folder and name it with --installed-update")
    return index_zips(directory, "*.zip")


def check_updates(args) -> None:
    """Every published update must be named: without one, a file it changed and this release changes back is left out."""
    if bool(args.installed_update) == bool(args.no_installed_update):
        raise SystemExit("[update] FAIL: name every published update players may have with --installed-update ZIP, or give "
                         "--no-installed-update when the base has never had one (exactly one of the two)")
    for update in args.installed_update:
        if not PUBLISHED_UPDATE.fullmatch(update.name) or not update.is_file():
            raise SystemExit(f"[update] FAIL: --installed-update {update} is not a published update zip (mc2-update-X.Y.Z.zip)")
    gaps = missing_updates(args.base_version, args.version, args.installed_update) if args.installed_update and hasattr(args, "version") else []
    if gaps:
        raise SystemExit(f"[update] FAIL: no --installed-update for {', '.join(gaps)}: name every published update since {args.base_version}")


def missing_updates(base: str, version: str, updates) -> list[str]:
    """The releases from the base up to the one before `version` that no named update stands for (within the base's X.Y line)."""
    low, high = (re.fullmatch(r"(\d+)\.(\d+)\.(\d+)", text) for text in (base, version))
    if not low or not high:
        return []
    major, minor, first = map(int, low.groups())
    named = {tuple(map(int, PUBLISHED_UPDATE.fullmatch(u.name).groups())) for u in updates}
    same_line = (int(high[1]), int(high[2])) == (major, minor)
    end = int(high[3]) if same_line else max((p for a, b, p in named if (a, b) == (major, minor)), default=first) + 1
    return [f"{major}.{minor}.{patch}" for patch in range(first, end) if (major, minor, patch) not in named]


def ways(updates) -> str:
    return ", ".join(["base", *(f"base+{update.name}" for update in updates)])


def installed_states(prior, updates):
    return [prior, *(overlay(prior, update) for update in updates)]


def overlay(prior, update):
    members = update_members(update)
    # Physical files always beat packed members, even from an older install.
    packed = {k: m for k, m in members.items() if m.archive is None}
    loose = {k: m for k, m in members.items() if m.archive is not None}
    # Replacing extras removes the previous extras members.
    previous = {k: m for k, m in prior.items() if m.archive is not None}
    if EXTRAS_PAK not in loose:
        packed = {**{k: m for k, m in prior.items() if m.archive is None}, **packed}
    return {**packed, **previous, **loose}


def index_current(directory: Path) -> dict[str, Member]:
    """The full cut, member by member. Every zip carries the licence notices, and the campaign zips are the previous release's bytes
    (the update ships no campaign content), so their copies of the notices are the old ones: the base zips decide. A folder without base
    zips is no cut: build and verify would compare next to nothing."""
    base = index_zips(directory, "mc2-base-pt*.zip")
    if not base:
        raise SystemExit(f"[update] no mc2-base-pt*.zip in {directory}")
    check_inventory(directory)
    return {**index_zips(directory, "mc2-campaigns-pt*.zip"), **base}


def file_member(name: str, path: Path) -> Member:
    data = path.read_bytes()
    return Member(name, len(data), zlib.crc32(data), path)


def read_member(member: Member) -> bytes:
    if member.archive.suffix == ".zip":
        with opened(member.archive) as package:
            return package.read(member.name)
    return member.archive.read_bytes()


def git_tree(repo: Path, prefix: str, listing: Path) -> dict[str, bytes]:
    """The tracked files of a path list at HEAD (what build_release.sh unpacks with `git archive`), dotted git metadata dropped."""
    paths = [l.strip() for l in listing.read_text(encoding="utf-8").splitlines() if l.strip() and not l.startswith("#")]
    cmd = ["git", "-C", str(repo), "archive", *([f"--prefix={prefix}"] if prefix else []), "HEAD", *paths]
    # background-launch: allow runs git archive only (no game, no window); console_child keeps it console-less
    raw = console_child.run_console(subprocess.check_output, cmd)
    files = {}
    with tarfile.open(fileobj=io.BytesIO(raw)) as tar:
        for entry in tar:
            if entry.isfile() and not any(part.startswith(".git") for part in entry.name.split("/")):
                files[entry.name] = tar.extractfile(entry).read()
    return files


def converter_files(repo: Path) -> dict[str, bytes]:
    """The campaign converters of the modkit: folder modkit/ of the tools commit that release_modkit_tools.txt names, exactly the files it lists."""
    rows = [l.strip() for l in (repo / "scripts/release_modkit_tools.txt").read_text(encoding="utf-8").splitlines() if l.strip() and not l.startswith("#")]
    commit = rows.pop(0).removeprefix("commit ")
    tools = os.environ.get("MC2_TOOLKIT_GIT") or "E:/mc2-live/git/mc2-tools.git"
    raw = console_child.run_console(subprocess.check_output, ["git", "--git-dir", tools, "-c", "core.autocrlf=false", "archive", commit, "modkit"])
    with tarfile.open(fileobj=io.BytesIO(raw)) as tar:
        files = {e.name: tar.extractfile(e).read() for e in tar if e.isfile()}
    if set(files) != {"modkit/" + name for name in rows}:
        raise SystemExit(f"[modkit] FAIL: tools commit {commit} does not hold exactly the files of scripts/release_modkit_tools.txt")
    files["modkit/CONVERTERS.txt"] = f"Campaign converters: tools commit {commit}\n".encode()
    return files


def python_files(repo: Path, current: dict[str, Member]) -> dict[str, bytes]:
    """The player's Python (modkit/python): the files build_release.sh staged into the cut's base zips, exactly the ones pinned in
    scripts/release_modkit_python.sha256 (path and sha256). A missing, extra or changed file stops the build and the verify."""
    pinned = {}
    for row in (repo / "scripts/release_modkit_python.sha256").read_text(encoding="utf-8").splitlines():
        if row and not row.startswith("#"):
            digest, _, path = row.partition(" *")
            pinned["modkit/python/" + path] = digest
    found = {k for k in current if k.startswith("modkit/python/")}
    if found != {name.casefold() for name in pinned}:
        raise SystemExit(f"[modkit] FAIL: the cut's modkit/python differs from release_modkit_python.sha256 "
                         f"(missing {len(set(map(str.casefold, pinned)) - found)}, extra {len(found - set(map(str.casefold, pinned)))})")
    files = {name: read_member(current[name.casefold()]) for name in pinned}
    changed = [name for name, data in files.items() if hashlib.sha256(data).hexdigest() != pinned[name]]
    if changed:
        raise SystemExit(f"[modkit] FAIL: {len(changed)} file(s) of modkit/python differ from the pinned hash, first {changed[0]}")
    return files


def head_files(repo: Path, current: dict[str, Member] | None = None) -> dict[str, bytes]:
    """Everything the release takes from the repository at HEAD rather than from the cut's data: importer tools, the modkit, credits."""
    files = git_tree(repo, "", repo / "scripts/release_importer_files.txt")
    files.update(git_tree(repo, "modkit/", repo / "scripts/release_modkit_files.txt"))
    files.update(converter_files(repo))
    files.update(python_files(repo, current) if current is not None else {})
    files["modkit/START-HERE.txt"] = (repo / "scripts/release_modkit_start_here.txt").read_bytes()
    for notice in ("CREDITS.txt", "THIRD_PARTY_NOTICES.txt", "THIRD_PARTY_NOTICES.md"):
        files[notice] = (repo / "release" / "notices" / notice).read_bytes()
    return files


def junk(name: str) -> bool:
    """Metadata the release guard refuses (.gitignore ...): the update never carries it, whatever the cut holds."""
    return release_asset_guard.release_junk(name)


def regenerated(name: str) -> bool:
    low = name.casefold()
    return low in {g.casefold() for g in GUIDES} or low == UPDATE_NOTE.casefold() or low in {e.casefold() for e in ENGINE_FILES} or low == "credits.txt" \
        or low.startswith("modkit/")


# ---------------------------------------------------------------------------------------------------------------- guides

INSTALL_STEP = """1) This update (@ZIP@, @MB@ MB) brings MechCommander 2 Remastered to @VERSION@. It needs the @BASE_VERSION@ game under it.

   Already playing @BASE_VERSION@? Close the game, then extract @ZIP@ into your install folder (the one with
   mc2.exe) and allow replacement ("Replace the files in the destination") when asked. Your saves, options.cfg and
   mods are not touched. Do not start the game until the extraction has finished.

   Changed system.cfg or hiprefs.cfg yourself? Copy it out of the install folder first and put it back after the
   extraction: extracting by hand replaces it. The same holds for any file you edited under mods/magic-* (the mods that
   ship with the game). Only the in-game UPDATE button, from 0.2.2 on, keeps your copy and puts ours beside it as
   system.cfg.new, hiprefs.cfg.new or <file>.new.

   New to the game? Download the base zips (mc2-base-pt1.zip and mc2-base-pt2.zip, required) and, if you want
   the community campaigns, mc2-campaigns-pt1.zip and mc2-campaigns-pt2.zip, plus SHA256SUMS.txt, from the latest release page:

       @BASE_URL@

   Create a NEW, EMPTY folder (see step 2 for where) and extract the base zips into it, then the campaign zips,
   then @ZIP@ LAST, allowing replacement. Never extract over an older install (a test build or a mod
   folder); keep it and use a new folder.

   Check every download against its SHA256SUMS.txt before extracting. In PowerShell:

       Get-FileHash .\\mc2-*.zip -Algorithm SHA256

   Every hash must have the same letters and digits as its line (upper or lower case does not matter). A partly
   downloaded zip is the usual cause of "archive is damaged" errors. In PowerShell, extract each zip in that order with
   -Force (it lets a later zip overwrite the licence files that every zip carries):

       Expand-Archive .\\mc2-base-pt1.zip -DestinationPath C:\\Games\\MC2-Remastered -Force

   This guide (INSTALL.txt) and RELEASE_README.md are inside @ZIP@.

"""

README_STEP = """This release is an update package: @ZIP@ (@MB@ MB). It is extracted over the @BASE_VERSION@ game and brings it to @VERSION@.

- **Already playing @BASE_VERSION@:** close the game and extract @ZIP@ into your install folder, allowing replacement.
  Saves, `options.cfg` and mods are not touched. A `system.cfg`, `hiprefs.cfg` or a file of the shipped `mods/magic-*` mods you changed is replaced: copy it out first and
  put it back afterwards. Only the in-game UPDATE button, from 0.2.2 on, keeps yours and puts ours beside it as `.new`.
- **New to the game:** download the base archives (`mc2-base-pt1.zip`, `mc2-base-pt2.zip`, required) and, for the
  community campaigns, `mc2-campaigns-pt1.zip` and `mc2-campaigns-pt2.zip` from the latest release page
  (@BASE_URL@), extract them into one NEW, EMPTY folder, base game first, then extract @ZIP@ over the same folder last.

Verify every download against its release's `SHA256SUMS.txt` (`Get-FileHash .\\mc2-*.zip -Algorithm SHA256` in PowerShell).
Never extract over an older install (a test build or a mod folder).
"""

INSTALL_SPAN = re.compile(r"1\) Download all @BASE_COUNT@.*?(?=2\) Do NOT install)", re.S)
README_SPAN = re.compile(r"Download all @BASE_COUNT@ base archives.*?or a mod folder\)\.\n", re.S)


def render_guides(repo: Path, version: str, zip_name: str, zip_bytes: int, base_url: str, base_version: str) -> dict[str, bytes]:
    """INSTALL.txt and RELEASE_README.md from the repository templates with the download step swapped for the update's."""
    # Older cut commands pass the tag where the base zips first appeared.
    base_url = re.sub(r"/releases/tag/vulkan-[^/]+/?$", "/releases/latest", base_url)
    out = {}
    for name, span, step in (("INSTALL.txt", INSTALL_SPAN, INSTALL_STEP), ("RELEASE_README.md", README_SPAN, README_STEP)):
        text = (repo / "release" / name).read_text(encoding="utf-8").replace("\r\n", "\n")
        if not span.search(text):
            raise SystemExit(f"[update] FAIL: {name} no longer has the download step this script replaces")
        step = step.replace("@ZIP@", zip_name).replace("@MB@", f"{zip_bytes / 1e6:.1f}").replace("@VERSION@", version) \
                   .replace("@BASE_URL@", base_url).replace("@BASE_VERSION@", base_version)
        text = span.sub(lambda _: step, text, count=1)
        if re.search(r"@[A-Z_]+@", text):
            raise SystemExit(f"[update] FAIL: {name} still has an unrendered token after the update step: {re.findall(r'@[A-Z_]+@', text)}")
        if name == "INSTALL.txt" and not text.isascii():
            raise SystemExit("[update] FAIL: INSTALL.txt must be plain ASCII")
        out[name] = text.replace("\n", "\r\n").encode("utf-8")   # the full cut writes these through Windows text mode
    return out


# ---------------------------------------------------------------------------------------------------------------- plan

@dataclass
class Plan:
    loose: dict[str, Path | bytes]    # member name -> source file or bytes
    packed: dict[str, Path | bytes]   # pak key -> source
    removed: list[str]                # in the previous release, not in this one
    changed_paks: list[str]


def plan_update(prior: dict[str, Member], current: dict[str, Member], head: dict[str, bytes], engine: Path, installed_updates=()) -> Plan:
    loose: dict[str, Path | bytes] = {}
    packed: dict[str, Path | bytes] = {}
    changed_paks = []
    states = installed_states(prior, installed_updates)

    def place(member: Member) -> None:
        key = member.name.casefold()
        if key.startswith("paks/"):
            changed_paks.append(member.name)   # a changed pak cannot ride in an extras overlay: refuse, do not guess
        elif all(key not in state or state[key].archive is None for state in states) and packable(member.name):
            packed[member.name] = (member.archive, member.name)
        else:
            loose[member.name] = (member.archive, member.name)

    def from_elsewhere(key: str, member: Member) -> bool:
        return key in NOTICES or regenerated(member.name) or member.name in head or junk(member.name)

    for key, member in sorted(current.items()):
        if from_elsewhere(key, member):
            continue
        if all(key in state and (state[key].size, state[key].crc) == (member.size, member.crc) for state in states):
            continue
        place(member)
    # The asset guard checks a tree maker set against its own manifest, so part of the set never ships alone: all or nothing.
    tree = release_asset_guard.TREE_MAKER_PREFIX
    if any(name.casefold().startswith(tree) for name in (*loose, *packed)):
        for key, member in sorted(current.items()):
            if key.startswith(tree) and not from_elsewhere(key, member) and member.name not in loose and member.name not in packed:
                place(member)
    for name, data in sorted(head.items()):
        if any(name.casefold() not in state or (state[name.casefold()].size, state[name.casefold()].crc) != (len(data), zlib.crc32(data)) for state in states):
            loose[name] = data
    for name in ENGINE_FILES:
        loose[name] = engine / name
    removed = sorted({m.name for state in states for k, m in state.items()
                      if k not in current and m.archive is not None and k != EXTRAS_PAK and not regenerated(m.name)})
    # Only a new extras pak replaces an older update's: without one, members this release dropped stay mounted over the stock paks.
    stale = sorted({m.name for state in states for k, m in state.items() if m.archive is None and k not in current})
    if stale and not packed:
        raise SystemExit(f"[update] FAIL: an older update's {EXTRAS_PAK} stays mounted (this update ships none) and still holds "
                         f"{len(stale)} file(s) this release dropped: {stale[:5]}")
    return Plan(loose, packed, removed, changed_paks)


def source_bytes(source) -> bytes:
    if isinstance(source, bytes):
        return source
    if isinstance(source, Path):
        return source.read_bytes()
    archive, name = source
    with opened(archive) as package:
        return package.read(name)


def exe_version(data: bytes) -> str:
    """The release version compiled into mc2.exe ("" without one)."""
    found = EXE_VERSION.search(data)
    return found[1].decode() if found else ""


def check_engine(engine: Path, version: str) -> str:
    """mc2.exe calls itself `version` (the in-game update refuses any other). The engine exes are all there; mc2.exe and the editor carry one clean build fingerprint, the other staged exes are the release tree's own build; returns the sha."""
    import check_release_editor
    import exe_fingerprint
    for name in ENGINE_FILES:
        if not (engine / name).is_file():
            raise SystemExit(f"[update] FAIL: {engine / name} is missing")
    bad = check_release_editor.problems(engine)
    game = exe_fingerprint.extract(engine / "mc2.exe")
    if game.get("dirty"):
        bad.append("mc2.exe was built from a dirty tree")
    inside = exe_version((engine / "mc2.exe").read_bytes())
    if inside != version:
        bad.append(f"mc2.exe calls itself {inside or 'nothing'}, this update is {version}: set project(mc2 VERSION ...) in CMakeLists.txt and build again")
    if bad:
        raise SystemExit("[update] FAIL: " + "; ".join(bad))
    return game.get("sha", "")


def check_shaders(engine: Path, current: dict[str, Member]) -> list[str]:
    """Shader files the engine build has that the cut's copy lacks or holds with other bytes (the cut must carry this build's shaders)."""
    root = engine / "shaders"
    files = sorted(p for p in root.rglob("*") if p.is_file())
    if not files:
        raise SystemExit(f"[update] FAIL: {root} holds no shader file")
    problems = []
    for path in files:
        name = path.relative_to(engine).as_posix()
        member = current.get(name.casefold())
        data = path.read_bytes()
        if member is None or (member.size, member.crc) != (len(data), zlib.crc32(data)):
            problems.append(name)
    return problems


# ---------------------------------------------------------------------------------------------------------------- build

def write_zip(path: Path, entries: dict[str, bytes | Path], mode: str = "w") -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, mode, compression=zipfile.ZIP_DEFLATED, compresslevel=release_packer.LEVEL) as archive:
        for name in sorted(entries):
            data = entries[name]
            info = release_packer.fixed_info(name)
            info.compress_level = release_packer.LEVEL
            if name == EXTRAS_PAK:   # Zstandard entries: deflate gains 0.2 % and costs half a minute here and on every later read
                info.compress_type = zipfile.ZIP_STORED
            archive.writestr(info, data if isinstance(data, bytes) else Path(data).read_bytes())


def append_guides(path: Path, render) -> None:
    """Add the guides, which quote the finished zip's size: the size is settled on the two small texts, so the big zip is written once."""
    bare, size = path.stat().st_size, 0
    for _ in range(6):
        guides = render(size)
        now = bare + sum(2 * len(name) + 30 + 46 + release_packer.deflated_size(release_packer.Entry(name, data=data)) for name, data in guides.items())
        if now == size:
            break
        size = now
    write_zip(path, guides, "a")
    if path.stat().st_size != size:
        raise SystemExit(f"[update] FAIL: the guides quote {size} bytes and the zip has {path.stat().st_size}")


def pack_extras(packed: dict[str, object], scratch: Path) -> Path | None:
    if not packed:
        return None
    from assets import pack_assets   # needs Python 3.14 (Zstandard zip entries) and Pillow/numpy
    members = [(name, source_bytes(source), None) for name, source in sorted(packed.items())]
    target = scratch / "extras.mc2pak"
    pack_assets.pack_zip(target, members, "extras")
    return target


@keeps_archives
def build(args) -> int:
    clock = [time.monotonic()]

    def phase(name: str) -> None:
        clock.append(time.monotonic())
        print(f"[update] time {name}: {clock[-1] - clock[-2]:.1f} s", flush=True)

    check_updates(args)
    # --out loses its older update zips and SHA256SUMS.txt: never an input's folder.
    out = args.out.resolve()
    inputs = {"--prior": args.prior, "--current": args.current, "--engine": args.engine,
              **{f"--installed-update {u}": u.parent for u in args.installed_update}}
    for flag, folder in inputs.items():
        if folder.resolve() == out:
            raise SystemExit(f"[update] FAIL: --out {args.out} is the folder of {flag}; write the update somewhere else")
    others = sorted(p.name for p in args.out.glob(f"{UPDATE_STEM}-*.zip") if p.name != f"{UPDATE_STEM}-{args.version}.zip")
    if others:
        raise SystemExit(f"[update] FAIL: --out {args.out} holds another update {others}; nothing is deleted, use an empty folder")
    prior = index_prior(args.prior)
    current = index_current(args.current)
    camp_prior = {k: (m.size, m.crc) for k, m in index_zips(args.prior, "mc2-campaigns-pt*.zip").items()}
    camp_now = {k: (m.size, m.crc) for k, m in index_zips(args.current, "mc2-campaigns-pt*.zip").items()}
    if camp_now and camp_now != camp_prior:
        raise SystemExit("[update] FAIL: the campaigns changed; the update ships no campaign content (use the previous campaign zips)")
    sha = check_engine(args.engine, args.version)
    mismatched = check_shaders(args.engine, current)
    if mismatched:
        raise SystemExit(f"[update] FAIL: {len(mismatched)} shader file(s) of the engine build differ from the cut: {mismatched[:5]}")
    head = head_files(args.repo, current)
    phase("read the inputs")
    plan = plan_update(prior, current, head, args.engine, args.installed_update)
    phase("plan")
    if plan.changed_paks:
        raise SystemExit(f"[update] FAIL: these paks changed since the previous release and cannot ride in an update: {plan.changed_paks}")
    zip_name = f"{UPDATE_STEM}-{args.version}.zip"
    with tempfile.TemporaryDirectory(prefix="mc2-update-", dir=args.scratch) as scratch:
        scratch = Path(scratch)
        extras = pack_extras(plan.packed, scratch)
        extras_bytes = extras.stat().st_size if extras else 0
        entries = {name: source_bytes(source) for name, source in plan.loose.items()}
        for notice in release_packer.notice_entries(args.repo):
            entries[notice.name] = notice.path.read_bytes()
        entries[UPDATE_NOTE] = (args.repo / "release" / UPDATE_NOTE_SOURCE).read_bytes().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
        if extras is not None:
            entries[EXTRAS_PAK] = extras
        phase("extras pak and loose files")
        write_zip(scratch / zip_name, {name: data for name, data in entries.items() if name not in GUIDES})
        append_guides(scratch / zip_name, lambda size: render_guides(args.repo, args.version, zip_name, size, args.base_url, args.base_version))
        phase("write the zip")
        # The guard copies each pak it reads to a temporary file: keep that copy beside the zip, off the system drive.
        saved, tempfile.tempdir = tempfile.tempdir, str(scratch)
        try:
            findings = release_asset_guard.scan(scratch / zip_name)
        finally:
            tempfile.tempdir = saved
        if findings:
            raise SystemExit("[update] FAIL: asset guard: " + "; ".join(findings))
        phase("asset guard")
        args.out.mkdir(parents=True, exist_ok=True)
        try:
            os.replace(scratch / zip_name, args.out / zip_name)
        except OSError:   # the scratch folder is on another drive
            shutil.copyfile(scratch / zip_name, args.out / zip_name)
    release_packer.write_sums(args.out)
    phase("sums")
    compared = len(data_files(current, head))
    problems = verify_update(prior, current, args.out / zip_name, head, args.installed_update)
    phase("verify")
    print(f"[update] {zip_name}: {(args.out / zip_name).stat().st_size} bytes, engine sha {sha[:12]}")
    print(f"[update] loose {len(plan.loose)} files, extras.mc2pak {len(plan.packed)} members "
          f"({extras_bytes} bytes), previous-release files not in this release: {len(plan.removed)}")
    for name in plan.removed:
        print(f"[update]   not in this release (stays on disk for an existing install): {name}")
    for problem in problems:
        print(f"[update] FAIL: {problem}", file=sys.stderr)
    print(f"[update] verify ({ways(args.installed_update)}): {'FAIL ' + str(len(problems)) if problems or not compared else 'PASS'} "
          f"({compared} files of the cut compared)")
    return 1 if problems or not compared else 0


# ---------------------------------------------------------------------------------------------------------------- verify

def update_members(update: Path) -> dict[str, Member]:
    """Everything an install holds after the update is extracted: loose members plus the extras pak's members (aliases resolved).
    During a build or verify each zip's pak is read once."""
    if _kept is not None and (update, "members") in _kept:
        return _kept[update, "members"]
    out: dict[str, Member] = {}
    with opened(update) as package:
        for info in package.infolist():
            if info.is_dir():
                continue
            out[info.filename.casefold()] = Member(info.filename, info.file_size, info.CRC, update)
            if info.filename == EXTRAS_PAK:
                out.update(pak_members(package.read(info.filename)))
    members = {**{k: m for k, m in out.items() if m.archive is None}, **index_single_zip(update)}
    if _kept is not None:
        _kept[update, "members"] = members
    return members


def index_single_zip(path):
    with opened(path) as archive:
        return {i.filename.casefold(): Member(i.filename, i.file_size, i.CRC, path) for i in archive.infolist() if not i.is_dir()}


def pak_members(blob: bytes) -> dict[str, Member]:
    out: dict[str, Member] = {}
    with zipfile.ZipFile(io.BytesIO(blob)) as pak:
        infos = {i.filename: i for i in pak.infolist()}
        for name, info in infos.items():
            if name not in ("mc2pak.json", "mc2pak.aliases") and not info.is_dir():
                out[name.casefold()] = Member(name, info.file_size, info.CRC)
        if "mc2pak.aliases" in infos:
            for line in pak.read("mc2pak.aliases").decode().splitlines():
                alias, target, _source = line.split("\t")
                if target.casefold() in out:
                    out[alias.casefold()] = Member(alias, out[target.casefold()].size, out[target.casefold()].crc)
    return out


def data_files(current: dict[str, Member], head: dict[str, bytes]) -> dict[str, Member]:
    """The members of the cut that verify compares: not the notices, the files rendered or taken from the repository, or git metadata."""
    return {key: member for key, member in sorted(current.items())
            if not (key in NOTICES or regenerated(member.name) or member.name in head or junk(member.name))}


def leftover_allowed(key: str, member: Member, prior: dict[str, Member], head: dict[str, bytes]) -> bool:
    """A file of the install that the full cut lacks: fine if it is the base's own copy, a notice, or rewritten by every update."""
    base = prior.get(key)
    if base is not None and (base.size, base.crc) == (member.size, member.crc):
        return True
    # modkit/ is not exempt as a whole: the update ships only the modkit files still at HEAD (the head clause).
    return key in NOTICES or key.startswith("licenses/") or key == EXTRAS_PAK or key in DROPPED_UNREAD \
        or key in {name.casefold() for name in (*GUIDES, UPDATE_NOTE, *ENGINE_FILES, "CREDITS.txt", *head)}


def verify_update(prior: dict[str, Member], current: dict[str, Member], update: Path, head: dict[str, bytes], installed_updates=()) -> list[str]:
    """previous release + update == this release: every member of the cut is unchanged from the previous release or supplied by the update."""
    if installed_updates:
        problems = []
        for label, state in zip(["base", *map(str, installed_updates)], installed_states(prior, installed_updates)):
            problems += [f"{label}: {problem}" for problem in verify_update(state, current, update, head)]
            # A zip cannot delete: a file an older update put on disk (or in an extras pak this update does not replace) and this
            # release dropped stays there, and the game or a mod reads it. Only the base's own copy of a dropped file is allowed to
            # stay (every base install keeps it the same way), and the files the update rewrites or the repository supplies.
            problems += [f"{label}: {m.name}: left by that update, dropped from this release, still on disk"
                         for k, m in sorted(overlay(state, update).items())
                         if k not in current and not leftover_allowed(k, m, prior, head)]
        return problems
    after = overlay(prior, update)
    problems = []
    for key, member in data_files(current, head).items():
        have = after.get(key)
        if have is None or (have.size, have.crc) != (member.size, member.crc):
            problems.append(f"{member.name}: neither unchanged from the previous release nor in the update")
    for name, data in head.items():
        have = after.get(name.casefold())
        if have is None or (have.size, have.crc) != (len(data), zlib.crc32(data)):
            problems.append(f"{name}: neither the update nor the previous release carries the repository's copy")
    shipped = update_members(update)
    problems += [f"{name}: modkit/python file that is not pinned" for name in sorted(shipped)
                 if name.startswith("modkit/python/") and name not in {h.casefold() for h in head}]
    for name in (*ENGINE_FILES, *GUIDES):
        if name.casefold() not in shipped:
            problems.append(f"{name}: missing from the update")
    return problems


@keeps_archives
def cmd_verify(args) -> int:
    check_updates(args)
    prior = index_prior(args.prior)
    current = index_current(args.current)
    head = head_files(args.repo, current)
    compared = len(data_files(current, head))
    if not compared:
        raise SystemExit(f"[update] FAIL: the cut in {args.current} holds no file to compare")
    problems = verify_update(prior, current, args.update, head, args.installed_update)
    for problem in problems:
        print(f"[update] FAIL: {problem}", file=sys.stderr)
    print(f"[update] verify ({ways(args.installed_update)}): {'FAIL ' + str(len(problems)) if problems else 'PASS'} "
          f"({compared} files of the cut compared)")
    return 1 if problems else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="cmd", required=True)
    build_p = sub.add_parser("build")
    verify_p = sub.add_parser("verify")
    for p in (build_p, verify_p):
        p.add_argument("--installed-update", type=Path, action="append", default=[])
        p.add_argument("--no-installed-update", action="store_true", help="the base has never had an update (else name each one)")
        p.add_argument("--prior", type=Path, required=True)
        p.add_argument("--current", type=Path, required=True)
        p.add_argument("--repo", type=Path, default=REPO)
    build_p.add_argument("--engine", type=Path, required=True)
    build_p.add_argument("--out", type=Path, required=True)
    build_p.add_argument("--version", required=True)
    build_p.add_argument("--scratch", type=Path, default=None, help="where the zip is assembled (keep it off the system drive)")
    build_p.add_argument("--base-url", required=True)
    build_p.add_argument("--base-version", required=True)
    verify_p.add_argument("--update", type=Path, required=True)
    args = parser.parse_args()
    return build(args) if args.cmd == "build" else cmd_verify(args)


if __name__ == "__main__":
    sys.exit(main())
