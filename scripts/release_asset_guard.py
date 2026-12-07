#!/usr/bin/env python3
"""Reject BattleTech/MW5 asset signatures in a staged directory, zip or tar.gz (no extraction)."""
from __future__ import annotations

import argparse
import codecs
import hashlib
import json
from fnmatch import fnmatchcase
from pathlib import Path, PurePosixPath
import re
import struct
import shutil
import tarfile
import tempfile
import zipfile

CHUNK_SIZE = 1024 * 1024
BACKUP_PATTERNS = ("*.bak*", "*.old", "*.orig", "*~", "*.fitold", "*_old.*")
BACKUP_ALLOWLIST = json.loads(Path(__file__).with_name("release-backup-allowlist.json").read_text(encoding="utf-8"))
EXECUTABLE_SUFFIXES = {".exe", ".bat", ".cmd", ".com", ".scr"}
ENGINE_EXECUTABLES = {"mc2.exe", "mission editor.exe", "crashpad_handler.exe", "run-editor.bat"}
# Original game files packed from the stock FSTs that carry an executable suffix. The engine never runs them; they are
# pinned by member path and content hash and accepted only inside paks/stock.mc2pak, so a mod or campaign copy still fails.
STOCK_PAK_EXECUTABLES = {
    "data/missions/warriors/ablt.exe": "23930b83f39b99ad954867eb8038923931a6ec73e4fc8b0e90b865a4ef6d7ef3",  # ABL tool from stock mission.fst
}
# Linux executables have no suffix: a tarball may carry an ELF image only under these names.
LINUX_ELF_ALLOWED = {"mc2", "crashpad_handler", "Mission Editor Shell"}
# macOS: a tarball may carry Mach-O images only as the engine binaries and the dylibs bundled under lib/.
MACHO_MAGICS = (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe")
MACHO_ALLOWED = {"mc2", "crashpad_handler"}
TOKENS = tuple(b"chr" + name for name in (b"TxrMech_", b"PrfMech_", b"MatMech_"))
NODES = (b"j_" + b"COCKPIT", b"atlas_" + b"moveCore")
MW5_GENERATOR = b"tools/" + b"mw5_mechs"
MW5_NODES = (b"Torso_" + b"Twist", b"Foot0" + b"_", b"Weld" + b"Target_", b"_DM" + b"0")
PAK_MAGIC = struct.pack("<I", 0x5A6F12E1)
MC2_PACKET_MAGIC = struct.pack("<I", 0xFEEDFACE)
IOSTORE_MAGIC = b"-==-" * 4
UNREAL_MAGICS = (struct.pack("<I", 0x9E2A83C1), b"ACTR" + b"HEAD", b"ANIM" + b"HEAD")
MAGICS = (b"UnityFS", b"UnityWeb", b"UnityRaw", b"Kaydara FBX Binary")
ARCHIVE_MAGICS = (b"PK\x03\x04", b"PK\x05\x06", b"PK\x07\x08", b"7z\xbc\xaf\x27\x1c",
                  b"Rar!\x1a\x07\x00", b"Rar!\x1a\x07\x01\x00", b"\x1f\x8b")
TEXT_SUFFIXES = {".py", ".md", ".json", ".bat", ".txt", ".rst", ".csv", ".yaml", ".yml", ".toml"}
TOOL_DIRS = ("tools/bt2018_kit/", "tools/bt2018_mechs/", "tools/bt2018_import/",
             "tools/mw5_mechs/", "tools/mw5_kit/")
NAME_PATTERNS = (
    *(token.decode().lower() + "*" for token in TOKENS),
    "uixtxr_blip_*", "uixtxricon_*", "bt2018_*_hud_*.tga", "bt2018_*_bay.tga",
    "*_fbx2gltf.glb", "*.fbx", "*.assets", "*.ress", "versionmanifest.csv",
    "chassisdef_*.json", "mechdef_*.json", "hardpointdatadef_*.json",
    "movedef_*.json", "weapon_*.json", "assetstudio*", "fbx2gltf*", "*fbxsdk*.dll",
    "*.utoc", "*.ucas", "*.uasset", "*.uexp", "*.ubulk", "*.umap", "*.assetbundle", "*.uptnl", "*.usmap",
    "*.psk", "*.pskx", "*.psa", "*.uemodel", "*.ueanim",
    "umodel*", "fmodel*", "cue4parse*", "oo2core*", "oodle*", "weapon_mech_*",
    "*_skm.*", "*_msk.*", "*_mti.*", "timberwolf_*", "tbr_*",
)


def _text_exception(name: str) -> bool:
    if name in {"tools/bt2018_extract/recon.py", "tools/bt2018_extract/bake_clips.py",
                "tests/unit/test_torso_twist.cpp", "tools/content_pipeline/frontends/bt2018.py",
                "mclib/mech_contact_passes.h",  # chassis-name table, not an asset
                "tools/mw5_kit/extract/.gitignore", "tools/mw5_kit/extract/mw5extract.csproj",
                "tools/mw5_kit/extract/native.cs", "tools/mw5_kit/extract/program.cs"}:
        return True
    return (PurePosixPath(name).suffix in TEXT_SUFFIXES and
            (name.startswith(TOOL_DIRS + ("docs/", "scripts/tests/")) or
             name in {"scripts/bt2018_retarget_clips.py",
                      "tests/unit/fixtures/stock_names.txt", "tools/mech_import/build_marauder.py",
                      "tools/import_mechs.py"}))


def terrain_experiment(name: str) -> bool:
    return (name in {"data/art/missionmaps/gaea_peaks_01.png", "data/missions/gaea_peaks_01.fit",
                     "data/missions/gaea_peaks_01.pak"}
            or name.startswith("data/missions/gaea_peaks_01.beauty/"))


def tree_payload(name: str) -> bool:
    """Owner 12-05: a release carries no tree models (data/model_overrides GLBs and cooked .mci recipes), no cache/
    directory and no vegetation-population .vpb blob; the engine falls back to its stock trees."""
    parts = PurePosixPath(name).parts
    return ((name.startswith("data/model_overrides/") and name.endswith((".glb", ".mci")))
            or "cache" in parts[:-1] or name.endswith(".vpb"))


def release_junk(name: str) -> bool:
    """The backup allowlist maps exact install-relative paths to runtime references."""
    name = PurePosixPath(name.replace("\\", "/")).as_posix().casefold()
    parts = PurePosixPath(name).parts
    if any(part == "thumbs.db" or part.startswith(".git") for part in parts):
        return True
    return not BACKUP_ALLOWLIST.get(name) and any(
        fnmatchcase(part, pattern) for part in parts for pattern in BACKUP_PATTERNS
    )


def _path_reason(name: str) -> str | None:
    parts = PurePosixPath(name).parts
    if any(part in {"mc2conversions", "battletech_2018_dump", "_bin",
                    "umodelexport", "mw5_extract", "mw5-ref"} for part in parts):
        return "extractor output/tool directory"
    if any(part in {"work", "workdir", "work_dir", ".venv"} for part in parts) and name.startswith(TOOL_DIRS):
        return "kit work directory"
    if any(part.lower().startswith(("bt2018", "mw5")) for part in parts):
        return "BattleTech/MW5 asset/tool name"
    if any(fnmatchcase(part, pattern) for part in parts for pattern in NAME_PATTERNS):
        return "forbidden asset/tool name"
    # The reviewed external manifest declares legacy deploy-only chassis files.
    asset_path = parts[2:] if parts[0] == "mods" else parts
    if asset_path[:2] == ("data", "tgl") and parts[-1] in LEGACY_NAMES:
        return "legacy BattleTech chassis asset"
    return None


def unapproved_executable(name: str, allowed=ENGINE_EXECUTABLES) -> bool:
    name = name.casefold()
    return PurePosixPath(name).suffix in EXECUTABLE_SUFFIXES and name not in allowed


def _legacy_names() -> set[str]:
    manifest = Path(__file__).resolve().parents[1] / "docs/testing/mech_glb_external_pack.json"
    entries = json.loads(manifest.read_text(encoding="utf-8"))["entries"]
    names = set()
    for entry in entries:
        if entry.get("source_type") == "external":
            stem = PurePosixPath(entry["glb"]).stem.lower()
            names.update((stem + ".glb", stem + ".package.json"))
    return names


LEGACY_NAMES = _legacy_names()


def _inspect(name: str, stream, *, reject_archives: bool = False) -> list[str]:
    """Bounded reads; overlap catches signatures split across chunk boundaries."""
    name = PurePosixPath(name.replace("\\", "/")).as_posix().lower()
    if reject_archives and release_junk(name):
        return [f"{name}: release backup or metadata"]
    if reject_archives and terrain_experiment(name):
        return [f"{name}: local terrain experiment omitted from release"]
    candidate = _text_exception(name)
    decoder = codecs.getincrementaldecoder("utf-8")("strict")
    text = candidate
    reasons = set()
    content = False
    nodes = set()
    mw5_nodes = set()
    mw5_generator = False
    json_remaining = 0
    json_tail = b""
    footer = b""
    tail = b""
    first = True
    mc2_packet = False
    overlap = max(map(len, TOKENS + NODES + MAGICS + MW5_NODES +
                      (MW5_GENERATOR, IOSTORE_MAGIC))) - 1
    while chunk := stream.read(CHUNK_SIZE):
        json_chunk = chunk
        if first:
            mc2_packet = chunk.startswith(MC2_PACKET_MAGIC)
            if reject_archives and chunk.startswith(ARCHIVE_MAGICS):
                return [f"{name}: nested archive not allowed in release payload"]
            if chunk.startswith(MAGICS):
                reasons.add("Unity/FBX binary magic")
            if chunk.startswith(UNREAL_MAGICS):
                reasons.add("Unreal/ActorX binary magic")
            # A renamed GLB remains binary even with a JSON-only synthetic payload.
            if len(chunk) >= 20 and chunk[:4] == b"glTF":
                if struct.unpack_from("<I", chunk, 4)[0] == 2 and chunk[16:20] == b"JSON":
                    text = False
                    json_remaining = struct.unpack_from("<I", chunk, 12)[0]
                    json_chunk = chunk[20:]
            first = False
        if json_remaining:
            json_window = json_tail + json_chunk[:json_remaining]
            json_tail = json_window[-overlap * 6:]
            # Normalize ASCII JSON escapes, retaining raw overlap for split escapes.
            json_window = re.sub(rb'\\u00([0-9a-fA-F]{2})|\\([\\/"])',
                                 lambda m: bytes([int(m[1], 16)]) if m[1] else m[2], json_window)
            mw5_generator |= MW5_GENERATOR in json_window
            mw5_nodes.update(node for node in MW5_NODES if node in json_window)
            content |= any(token.lower() in json_window.lower() for token in TOKENS)
            nodes.update(node for node in NODES if node in json_window)
            json_remaining = max(0, json_remaining - len(json_chunk))
        if text:
            try:
                decoder.decode(chunk)
                text = b"\0" not in chunk
            except UnicodeDecodeError:
                text = False
        window = tail + chunk
        lower = window.lower()
        content |= any(token.lower() in lower for token in TOKENS)
        nodes.update(node for node in NODES if node in window)
        if IOSTORE_MAGIC in window:
            reasons.add("IoStore container signature")
        footer = (footer + chunk)[-256:]
        tail = window[-overlap:]
    if PAK_MAGIC in footer:
        reasons.add("Unreal pak footer signature")
    if PurePosixPath(name).suffix == ".pak" and not mc2_packet:
        reasons.add("foreign archive: missing MC2 PacketFile magic")
    if mw5_generator or (MW5_NODES[0] in mw5_nodes and mw5_nodes.intersection(MW5_NODES[1:])):
        reasons.add("MW5 GLB signature")
    if text:
        try:
            decoder.decode(b"", final=True)
        except UnicodeDecodeError:
            text = False
    reason = _path_reason(name)
    # Authored text recipes may have asset-like names; output/work directories
    # remain forbidden even when they contain text with an approved extension.
    if reason and (reason.endswith("directory") or not (candidate and text)):
        reasons.add(reason)
    if not (candidate and text):
        if content:
            reasons.add("BattleTech content signature")
        if len(nodes) == len(NODES):
            reasons.add("BattleTech skeleton signatures")
    return [f"{name}: {reason}" for reason in sorted(reasons)]


def pack_members(archive):
    """Yield physical and aliased member names with their ZIP entries."""
    entries = archive.infolist()
    if (not entries or entries[0].filename != "mc2pak.json"
            or entries[0].header_offset != 0 or entries[0].compress_type != zipfile.ZIP_STORED):
        raise ValueError("missing leading stored mc2pak.json")
    by_name = {}
    for entry in entries:
        key = entry.filename.replace("\\", "/").lower()
        if key in by_name:
            raise ValueError(f"duplicate pack member: {key}")
        by_name[key] = entry
        yield entry.filename, entry
    if "mc2pak.aliases" in by_name:
        targets = dict(by_name)
        for line in archive.read(by_name["mc2pak.aliases"]).decode().splitlines():
            alias, target, _source = line.split("\t")
            key = alias.replace("\\", "/").lower()
            entry = targets.get(target)
            if key in by_name or entry is None or entry.is_dir() or target in ("mc2pak.json", "mc2pak.aliases"):
                raise ValueError(f"invalid pack alias: {line}")
            by_name[key] = None
            yield alias, entry


def _unsafe(name):
    return ".." in PurePosixPath(name).parts or name.startswith("/") or ":" in name


def _stock_pak_executable(pak_name, logical, pack, entry) -> bool:
    expected = STOCK_PAK_EXECUTABLES.get(logical.casefold())
    pak = pak_name.replace("\\", "/").casefold()
    if expected is None or "mods/" in pak or not (pak == "stock.mc2pak" or pak.endswith("paks/stock.mc2pak")):
        return False
    digest = hashlib.sha256()
    with pack.open(entry) as payload:
        for chunk in iter(lambda: payload.read(CHUNK_SIZE), b""):
            digest.update(chunk)
    return digest.hexdigest() == expected


def _scan_file(name, stream):
    if not name.lower().endswith(".mc2pak"):
        return _inspect(name, stream, reject_archives=True)
    if release_junk(name):
        return [f"{name}: release backup or metadata"]
    if isinstance(stream, zipfile.ZipExtFile):
        # ZIP directories and aliases require random access. Backward seeks on
        # a compressed outer member replay its decompression from the start.
        with tempfile.TemporaryFile() as seekable:
            shutil.copyfileobj(stream, seekable, CHUNK_SIZE)
            return _scan_file(name, seekable)
    violations = []
    prefix = name.rpartition("/")[0] if name.lower().startswith("mods/") else ""
    if reason := _path_reason(name.lower()):
        violations.append(f"{name}: {reason}")
    with zipfile.ZipFile(stream) as pack:
        for member, entry in pack_members(pack):
            member = member.replace("\\", "/")
            if _unsafe(member) or entry is None:
                violations.append(f"{name}: invalid pack member: {member}")
                continue
            if entry.is_dir():
                continue
            logical = f"{prefix}/{member}" if prefix else member
            if unapproved_executable(logical, ()) and not _stock_pak_executable(name, logical, pack, entry):
                violations.append(f"{name}: {logical}: unapproved executable")
            with pack.open(entry) as payload:
                violations.extend(f"{name}: {issue}" for issue in
                                  _inspect(logical, payload, reject_archives=True))
    return violations


class _Head:
    """Read-through wrapper that remembers the first bytes, so one pass answers both the content and the ELF check."""
    def __init__(self, stream):
        self.stream, self.head = stream, None

    def read(self, size=-1):
        data = self.stream.read(size)
        if self.head is None:
            self.head = data[:4]
        return data


def _scan_tar(path: Path, violations: list[str], allowed) -> None:
    with tarfile.open(path, "r|*") as archive:
        for member in archive:
            name = member.name.replace("\\", "/").removeprefix("./")
            if not name:
                continue
            if _unsafe(name):
                violations.append(f"{name}: unsafe archive path")
            elif member.issym() or member.islnk():
                violations.append(f"{name}: link cannot be reviewed")
            elif member.isfile():
                if unapproved_executable(name, allowed):
                    violations.append(f"{name}: unapproved executable")
                if tree_payload(name.lower()):
                    violations.append(f"{name}: tree models, caches and vegetation population are not shipped")
                stream = archive.extractfile(member)
                if name.lower().endswith(".mc2pak"):
                    with tempfile.TemporaryFile() as seekable:
                        shutil.copyfileobj(stream, seekable, CHUNK_SIZE)
                        violations.extend(_scan_file(name, seekable))
                    continue
                peek = _Head(stream)
                violations.extend(_scan_file(name, peek))
                if peek.head == b"\x7fELF" and name not in LINUX_ELF_ALLOWED:
                    violations.append(f"{name}: unapproved ELF executable")
                if peek.head in MACHO_MAGICS and name not in MACHO_ALLOWED and not (name.startswith("lib/") and name.endswith(".dylib")):
                    violations.append(f"{name}: unapproved Mach-O executable")


def scan(path: str | Path, *, extra_executables=()) -> list[str]:
    """Return violations; unreadable inputs fail closed. Zip and tar members are streamed."""
    path = Path(path)
    violations = []
    allowed = ENGINE_EXECUTABLES.union(extra_executables)
    try:
        if path.name.endswith((".tar.gz", ".tgz", ".tar")):
            _scan_tar(path, violations, allowed)
        elif path.is_dir():
            for item in sorted(path.rglob("*")):
                name = item.relative_to(path).as_posix()
                if item.is_symlink():
                    violations.append(f"{name}: symlink cannot be reviewed")
                elif item.is_file():
                    if unapproved_executable(name, allowed):
                        violations.append(f"{name}: unapproved executable")
                    if tree_payload(name.lower()):
                        violations.append(f"{name}: tree models, caches and vegetation population are not shipped")
                    try:
                        with item.open("rb") as stream:
                            violations.extend(_scan_file(name, stream))
                    except OSError as exc:
                        violations.append(f"{name}: unreadable: {exc}")
        else:
            with zipfile.ZipFile(path) as archive:
                for member in archive.infolist():
                    name = member.filename.replace("\\", "/")
                    if _unsafe(name):
                        violations.append(f"{name}: unsafe archive path")
                    elif not member.is_dir():
                        if unapproved_executable(name, allowed):
                            violations.append(f"{name}: unapproved executable")
                        if tree_payload(name.lower()):
                            violations.append(f"{name}: tree models, caches and vegetation population are not shipped")
                        with archive.open(member) as stream:
                            violations.extend(_scan_file(name, stream))
    except (OSError, ValueError, RuntimeError, EOFError, zipfile.BadZipFile, tarfile.TarError) as exc:
        violations.append(f"{path}: scan failed: {exc}")
    return violations


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", type=Path, help="staged package directory, zip or tar.gz")
    args = parser.parse_args()
    violations = scan(args.path)
    for violation in violations:
        print(violation)
    return int(bool(violations))


if __name__ == "__main__":
    raise SystemExit(main())
