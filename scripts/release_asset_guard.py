#!/usr/bin/env python3
"""Reject BattleTech/MW5 asset signatures in a staged directory, zip or tar.gz (no extraction)."""
from __future__ import annotations

import argparse
import codecs
import hashlib
import io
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
# Owner decision 2026-12-11 13:05 ("whatever is easiest and just works"): the already-published 0.1.2 campaigns-pt2 zip carries
# exactly these stray files and fails the backup/metadata rule. Exact install-relative paths (loose) and exact (pak, entry)
# pairs only; any other .fitold, thumbs.db or *_old.* file still fails.
KNOWN_STRAY_PATHS = frozenset({
    "mods/uprise-d4358f96/data/art/mc2x_mm_wrc.fitold",
    "mods/uprise-d4358f96/data/art/thumbs.db",
    "mods/warlords-of-the-rim-colonies-1523070c/data/art/mc2x_mm_wrc.fitold",
    "mods/warlords-of-the-rim-colonies-1523070c/data/art/thumbs.db",
})
KNOWN_STRAY_PAK_ENTRIES = frozenset({
    ("paks/shared-16.mc2pak", "data/art/mc2x_mm_wrc_old.tga"),
})
# Frozen published-zip contents: mc2-campaigns-pt2.zip and mc2-base-pt2.zip of 0.1.2 rc4 (sha256 in
# E:/mc2-live/releases/vulkan-0.1.2-rc4/SHA256SUMS.txt) carry these strays and are reused byte for byte. Exact paths, no globs.
PUBLISHED_012_STRAYS_CAMPAIGNS_PT2 = frozenset({
    "mods/carver-v-marik-intervention-4d783818/data/missions/acb_carver_12.fit.old",
    "mods/carver-v-marik-intervention-4d783818/data/missions/acb_carver_12.pak.old",
    "mods/carver-v-mc2x-edition-352ace55/data/art/mc2x_mm_wrc.fitold",
    "mods/carver-v-mc2x-edition-352ace55/data/art/mcl_mc_jammer.tga.old",
    "mods/carver-v-mc2x-edition-352ace55/data/art/mcl_mc_jammer_shield.tga.old",
    "mods/carver-v-mc2x-edition-352ace55/data/art/mcl_mc_pulsar_shield.tga.old",
    "mods/carver-v-mc2x-edition-352ace55/data/art/thumbs.db",
    "mods/compat-core/data/tgl/doubleartilleryenc_old.tgl",
    "mods/compat-core/data/tgl/twincannonenc_old.tgl",
    "mods/driftwood-560360be/data/art/mc2x_mm_wrc.fitold",
    "mods/mother-s-clan-f4fe2232/data/art/mc2x_mm_wrc.fitold",
    "mods/mother-s-clan-f4fe2232/data/art/thumbs.db",
    "mods/reap-compat/data/art/mcl_mc_jammer.tga.old",
    "mods/reap-compat/data/art/mcl_mc_jammer_shield.tga.old",
    "mods/reap-compat/data/art/mcl_mc_pulsar_shield.tga.old",
    "mods/reap-compat/data/textures/thumbs.db",
    "mods/reap-pmc-projects-212d8159/data/art/mc2x_mm_wrc.fitold",
    "mods/reap-pmc-projects-212d8159/data/art/thumbs.db",
    "mods/reap2-d77739be/data/art/mc2x_mm_wrc.fitold",
    "mods/reap2-d77739be/data/art/thumbs.db",
    "mods/reap3-edca8b4d/data/art/mc2x_mm_wrc.fitold",
    "mods/reap3-edca8b4d/data/missions/mudhole.fit.old",
    "mods/reap3-edca8b4d/data/missions/mudhole.pak.old",
    "mods/tangomaster-6ecc13d3/data/art/thumbs.db",
    "mods/tangomaster-6ecc13d3/data/missions/clearwater_script.abl.bak",
})
PUBLISHED_012_STRAYS_BASE_PT2 = frozenset({
    "tools/mc2x_import/.gitattributes",
    "data/missions/mc2_01.beauty/control_map.png.bak-20260704-135254",
    "data/missions/mc2_03.beauty/control_map.png.bak-20260704-135254",
    "data/missions/mc2_24.beauty/control_map.png.bak-20260704-135254",
    "data/textures/64mask/thumbs.db",
    "data/tgl/128/thumbs.db",
    "data/tgl/atlas.ini.bak-preatlas",
    "data/tgl/madcat.ini.bak-premarauder",
    "data/tgl/uw_specialist_old.ini",
})
EXECUTABLE_SUFFIXES = {".exe", ".bat", ".cmd", ".com", ".scr"}
ENGINE_EXECUTABLES = {"mc2.exe", "mission editor.exe", "crashpad_handler.exe", "mc2_updater.exe", "run-editor.bat",
                      "modkit/tools/convert_mc1.bat", "modkit/tools/convert_mw4.bat",
                      "modkit/tools/convert_mw1.bat", "modkit/tools/convert_mw3.bat",
                      "modkit/tools/convert_mw4v.bat"}   # start files of tools/convert_game.py
# Original game files packed from the stock FSTs that carry an executable suffix. The engine never runs them; they are
# pinned by member path and content hash and accepted only inside paks/stock.mc2pak, so a mod or campaign copy still fails.
STOCK_PAK_EXECUTABLES = {
    "data/missions/warriors/ablt.exe": "23930b83f39b99ad954867eb8038923931a6ec73e4fc8b0e90b865a4ef6d7ef3",  # ABL tool from stock mission.fst
}
# Linux executables have no suffix: a tarball may carry an ELF image only under these names.
LINUX_ELF_ALLOWED = {"mc2", "crashpad_handler", "Mission Editor Shell"}
# ... and the LGPL FFmpeg libraries of scripts/linux/build_release_ffmpeg.sh.
LINUX_LIB_ALLOWED = re.compile(r"lib/lib(avcodec|avformat|avutil|swresample|swscale)\.so\.\d+")
# macOS: a tarball may carry Mach-O images only as the engine binaries and the dylibs bundled under lib/.
MACHO_MAGICS = (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe")
MACHO_ALLOWED = {"mc2", "crashpad_handler"}
TOKENS = tuple(b"chr" + name for name in (b"TxrMech_", b"PrfMech_", b"MatMech_"))
NODES = (b"j_" + b"COCKPIT", b"atlas_" + b"moveCore")
# PRECOOK-03 MC2PSKN1 rig blob (mclib/skin_rig.h kMagic): cooked from MW5/BT2018 GLBs, so it never ships.
RIG_BLOB_MAGIC = b"MC2PSKN1"
MW5_GENERATOR = b"tools/" + b"mw5_mechs"
MW5_NODES = (b"Torso_" + b"Twist", b"Foot0" + b"_", b"Weld" + b"Target_", b"_DM" + b"0")
PAK_MAGIC = struct.pack("<I", 0x5A6F12E1)
MC2_PACKET_MAGIC = struct.pack("<I", 0xFEEDFACE)
OWN_PAKS = {"data/terrain_stones/stones.pak": b"STN1"}   # our own container, GameOS/gameos/terrain_stones.h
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
    "cockpit_interior*",
)


# The mech importer the base zip carries in modkit/ (scripts/release_modkit_files.txt, docs/howto/import-your-own-mechs.md):
# our code and authored tables, named one by one. Any other file under modkit/ with a BattleTech or MW5 name or content fails.
MW5_KIT_RECIPES = ("annihilator archer assassin atlas awesome banshee battlemaster blackjack blackknight cataphract catapult "
                   "centurion champion cicada commando corsair crab crusader cyclops dervish direwolf dragon enforcer "
                   "executioner firemoth firestarter flea gargoyle grasshopper griffin hatamotochi hatchetman hellbringer "
                   "highlander hunchback jagermech javelin jenner kingcrab kintaro kitfox locust longbow madcat_alt maddog "
                   "marauder marauderii mauler mistlynx nightstar nova orion panther phoenixhawk puma quickdraw raven rifleman "
                   "roughneck shadowcat shadowhawk spider stalker stormcrow summoner thunderbolt trebuchet urbanmech victor "
                   "vindicator viper vulcan warhammer warhawk wolfhound wolverine zeus").split()
MODKIT_IMPORTER = frozenset("modkit/" + name for name in (
    "tools/import_mechs.py", "scripts/bt2018_retarget_clips.py",
    *(f"tools/bt2018_import/{n}" for n in ("bake_clips.py", "check_mech_packages.py", "convert_all_bt2018.py",
                                          "cook_ao_from_package.py", "cook_ktx2_textures.py", "gen_mech_package.py",
                                          "requirements.txt")),
    *(f"tools/bt2018_mechs/{n}" for n in ("__init__.py", "btjson.py", "build_pack.py", "compile.py", "glb_guard.py",
                                         "render_icons.py", "roster.py", "sockets.py", "data/balance_profile_v1.json",
                                         "data/roster.json", "data/weapon_map_v1.json")),
    *(f"tools/mw5_kit/extract/{n}" for n in ("mw5extract.csproj", "native.cs", "program.cs", "packages.lock.json")),
    *(f"tools/mw5_mechs/{n}.py" for n in ("__init__", "add_cockpit", "bake_extras", "bake_material", "build_glb", "build_pack",
                                         "cockpit_interior", "cook_textures", "from_native", "make_mech", "parity",
                                         "prone_pose", "sockets", "ue_basis")),
    *(f"tools/mw5_mechs/recipes/{n}.json" for n in MW5_KIT_RECIPES)))


def _text_exception(name: str) -> bool:
    if name in MODKIT_IMPORTER:
        return True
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
                      "modkit/tools/mech_import/build_marauder.py",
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


TREE_MAKER_PREFIX = "data/tree_maker/"
TREE_MAKER_MAX = 150_000_000
TREE_MAKER_SPECIES_MAX = 10 * 1024**2
TREE_MAKER_TRIS = (20_000, 5_000, 1_000, 4)
TREE_MAKER_EDGES = (1024, 512, 256, 256)


class TreeMakerPack:
    """Collect measurements while the release scanner streams each member."""

    def __init__(self):
        self.files = {}
        self.manifest = None
        self.bytes = 0

    def take(self, name, stream):
        key = name.lower().removeprefix(TREE_MAKER_PREFIX)
        if key in self.files or "/" in key:
            raise ValueError(f"duplicate or nested tree maker asset: {name}")
        data = stream.read(TREE_MAKER_SPECIES_MAX + 1)
        self.bytes += len(data)
        if len(data) > TREE_MAKER_SPECIES_MAX or self.bytes >= TREE_MAKER_MAX:
            raise ValueError(f"tree maker payload byte budget exceeded: {name}")
        row = {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        if key == "manifest.json":
            self.manifest = json.loads(data)
        elif key.endswith(".glb"):
            magic, version, total, json_size, kind = struct.unpack_from("<4sIII4s", data)
            if (magic, version, total, kind) != (b"glTF", 2, len(data), b"JSON"):
                raise ValueError(f"invalid tree maker geometry: {name}")
            doc = json.loads(data[20:20 + json_size])
            for image in doc["images"]:
                if set(image) != {"uri"} or not re.fullmatch(r"(?:a_)?tm_[a-z0-9_]+\.ktx2", image["uri"]):
                    raise ValueError(f"embedded or external source image in tree maker geometry: {name}")
            row["triangles"] = sum(
                doc["accessors"][primitive["indices"]]["count"] // 3
                for node in doc["nodes"] if "mesh" in node
                for primitive in doc["meshes"][node["mesh"]]["primitives"]
                if primitive.get("mode", 4) == 4
            )
            row["images"] = {image["uri"] for image in doc["images"]}
        elif key.endswith(".ktx2"):
            fmt, typ, w, h, depth, layers, faces, mips, compression = struct.unpack_from("<9I", data, 12)
            if (data[:12] != b"\xabKTX 20\xbb\r\n\x1a\n" or fmt not in (141, 146)
                    or (typ, depth, layers, faces, compression) != (1, 0, 0, 1, 0)
                    or not (0 < w <= 1024 and w == h and w & (w - 1) == 0 and mips == w.bit_length())):
                raise ValueError(f"invalid tree maker texture: {name}")
            for level in range(mips):
                offset, size, raw = struct.unpack_from("<QQQ", data, 80 + 24 * level)
                blocks = ((w >> level) + 3) // 4
                if size != blocks**2 * 16 or size != raw or offset < 80 + 24 * mips or offset + size > len(data):
                    raise ValueError(f"invalid tree maker mip: {name}")
            row.update(edge=w, mips=mips, format="BC5_UNORM" if fmt == 141 else "BC7_SRGB")
        elif key not in {"mapping.json", "models.json", "sha256sums"}:
            raise ValueError(f"unsupported tree maker asset: {name}")
        self.files[key] = row
        return _scan_file(name, io.BytesIO(data))

    def verify(self):
        if not self.files:
            return
        manifest = self.manifest
        if not manifest or manifest["schema_version"] != 1 or not manifest["variants"]:
            raise ValueError("missing or unsupported tree maker manifest")
        if self.files["models.json"]["sha256"] != manifest["models_sha256"] or "mapping.json" not in self.files:
            raise ValueError("tree maker model manifest hash or mapping is missing")
        expected = {"manifest.json", "models.json", "mapping.json"}
        if "sha256sums" in self.files:
            expected.add("sha256sums")
        species_bytes = {}
        for key, variant in manifest["variants"].items():
            species, seed = variant["species"], variant["seed"]
            if key != f"{species}_{seed}" or not re.fullmatch(r"[a-z][a-z0-9_]*_[0-9]+", key):
                raise ValueError(f"invalid tree maker variant: {key}")
            pending = set(variant["files"])
            for lod, (triangles, edge) in enumerate(zip(TREE_MAKER_TRIS, TREE_MAKER_EDGES)):
                stem = f"tm_{key}_l{lod}"
                mesh = f"{stem}.glb"
                measured = self.files[mesh]
                if not (0 < measured["triangles"] <= triangles) or (lod == 3 and measured["triangles"] != 4):
                    raise ValueError(f"tree maker triangle budget exceeded: {mesh}")
                tier = {mesh, *measured["images"]}
                for texture in measured["images"]:
                    if (not re.fullmatch(rf"(?:a_)?{stem}_[0-9]+\.ktx2", texture)
                            or self.files[texture]["edge"] > edge):
                        raise ValueError(f"tree maker texture outside LOD budget: {texture}")
                for name in tier:
                    row = {k: v for k, v in self.files[name].items() if k != "images"}
                    if name in expected or row != variant["files"][name]:
                        raise ValueError(f"tree maker asset hash or measurement mismatch: {name}")
                    expected.add(name)
                    pending.remove(name)
                    species_bytes[species] = species_bytes.get(species, 0) + row["bytes"]
            if pending or species_bytes[species] > TREE_MAKER_SPECIES_MAX:
                raise ValueError(f"tree maker variant has extra files or exceeds species budget: {key}")
        if expected != self.files.keys() or sum(species_bytes.values()) != manifest["asset_bytes"]:
            raise ValueError("tree maker manifest does not match payload")


def release_junk(name: str) -> bool:
    """The backup allowlist maps exact install-relative paths to runtime references."""
    name = PurePosixPath(name.replace("\\", "/")).as_posix().casefold()
    parts = PurePosixPath(name).parts
    if any(part == "thumbs.db" or part.startswith(".git") for part in parts):
        return True
    return not BACKUP_ALLOWLIST.get(name) and any(
        fnmatchcase(part, pattern) for part in parts for pattern in BACKUP_PATTERNS
    )


def known_stray(name: str, pak: str | None = None) -> bool:
    """True only for the exact owner-allowlisted stray (2026-12-11); pak is the containing pack's archive path, if any."""
    name = PurePosixPath(name.replace("\\", "/")).as_posix().casefold()
    if pak is None:
        return (name in KNOWN_STRAY_PATHS or name in PUBLISHED_012_STRAYS_CAMPAIGNS_PT2
                or name in PUBLISHED_012_STRAYS_BASE_PT2)
    return (PurePosixPath(pak.replace("\\", "/")).as_posix().casefold(), name) in KNOWN_STRAY_PAK_ENTRIES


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


def _modkit_python() -> dict[str, str]:
    """The player's Python (modkit/python, path -> sha256): the list build_release.sh checks its build against."""
    scripts = Path(__file__).resolve().parent
    python = {}
    for row in (scripts / "release_modkit_python.sha256").read_text(encoding="utf-8").splitlines():
        if row and not row.startswith("#"):
            digest, _, path = row.partition(" *")
            python["modkit/python/" + path.casefold()] = digest
    return python


# KTX-Software 4.4.2 (Apache-2.0), the importer's texture packer; another build of it has to be reviewed first.
MODKIT_BIN = {
    "modkit/bin/ktx.exe": "9718ed380605db33e18a74621978434cedaf119fa4fe25e142a30cabe02c34ef",
    "modkit/bin/ktx.dll": "6a5bfec1731cbb41e36a54bba56c67b58a78e05acef809fed20190588178d873",
}


def _modkit_programs() -> dict[str, str]:
    """The other programs of modkit/bin (path -> sha256), named one by one: UE Viewer with its SDL2 DLL and the self-contained
    Mw5Extract folder. The name filters (umodel*, cue4parse*, oodle*, mw5*) still refuse every file that is not listed here with
    exactly this content; the game's own codec DLL (oo2core*) is never listed."""
    listed = {}
    for row in (Path(__file__).resolve().parent / "release_modkit_bin.sha256").read_text(encoding="utf-8").splitlines():
        if row and not row.startswith("#"):
            digest, _, path = row.partition(" *")
            listed["modkit/bin/" + path.casefold()] = digest
    return listed


MODKIT_BIN.update(_modkit_programs())
MODKIT_PINNED = {**_modkit_python(), **MODKIT_BIN}


def unapproved_executable(name: str, allowed=ENGINE_EXECUTABLES) -> bool:
    name = name.casefold()
    if name in MODKIT_PINNED:   # content hash is checked when the member is scanned (_scan_member)
        return False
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


def _inspect(name: str, stream, *, reject_archives: bool = False, pak: str | None = None) -> list[str]:
    """Bounded reads; overlap catches signatures split across chunk boundaries."""
    name = PurePosixPath(name.replace("\\", "/")).as_posix().lower()
    if reject_archives and release_junk(name) and not known_stray(name, pak):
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
            mc2_packet = chunk.startswith(OWN_PAKS.get(name, MC2_PACKET_MAGIC))
            if reject_archives and chunk.startswith(ARCHIVE_MAGICS):
                return [f"{name}: nested archive not allowed in release payload"]
            if chunk.startswith(RIG_BLOB_MAGIC):
                reasons.add("MW5/BT2018-derived rig blob (MC2PSKN1)")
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


def _scan_member(name, stream, trees):
    if name.lower().startswith(TREE_MAKER_PREFIX):
        return trees.take(name, stream)
    lowered = name.lower().replace("\\", "/")
    if lowered.startswith("modkit/python/") or lowered in MODKIT_BIN:
        # Not a blanket pass: exactly the pinned files with exactly the pinned content.
        pinned = MODKIT_PINNED.get(lowered)
        if pinned is None:
            return [f"{name}: not one of the files pinned in scripts/release_modkit_python.sha256"]
        digest = hashlib.sha256()
        for chunk in iter(lambda: stream.read(CHUNK_SIZE), b""):
            digest.update(chunk)
        return [] if digest.hexdigest() == pinned else [f"{name}: content differs from the pinned hash"]
    violations = _scan_file(name, stream, trees)
    if tree_payload(name.lower()):
        violations.append(f"{name}: tree models, caches and vegetation population are not shipped")
    return violations


#: The release update's overlay pack: its tree models sit in the pack while the manifest and json stay loose beside it (the engine
#: opens those from disk), so its tree files are judged together with the outer package's, not against a manifest of their own.
UPDATE_OVERLAY_PACK = "paks/extras.mc2pak"


def _scan_file(name, stream, shared=None):
    if not name.lower().endswith(".mc2pak"):
        return _inspect(name, stream, reject_archives=True)
    if release_junk(name):
        return [f"{name}: release backup or metadata"]
    if isinstance(stream, zipfile.ZipExtFile):
        # ZIP directories and aliases require random access. Backward seeks on
        # a compressed outer member replay its decompression from the start.
        with tempfile.TemporaryFile() as seekable:
            shutil.copyfileobj(stream, seekable, CHUNK_SIZE)
            return _scan_file(name, seekable, shared)
    violations = []
    overlay = shared is not None and name.lower() == UPDATE_OVERLAY_PACK
    trees = shared if overlay else TreeMakerPack()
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
            # A pinned modkit file is approved only as a loose file (content checked in _scan_member), never as a pack member.
            if (logical.casefold() in MODKIT_PINNED or unapproved_executable(logical, ())) and not _stock_pak_executable(name, logical, pack, entry):
                violations.append(f"{name}: {logical}: unapproved executable")
            with pack.open(entry) as payload:
                if logical.lower().startswith(TREE_MAKER_PREFIX):
                    issues = trees.take(logical, payload)
                else:
                    issues = _inspect(logical, payload, reject_archives=True, pak=name)
                    if tree_payload(logical.lower()):
                        issues.append(f"{logical}: tree models, caches and vegetation population are not shipped")
                violations.extend(f"{name}: {issue}" for issue in issues)
    if not overlay:
        trees.verify()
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
    trees = TreeMakerPack()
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
                stream = archive.extractfile(member)
                if name.lower().endswith(".mc2pak"):
                    with tempfile.TemporaryFile() as seekable:
                        shutil.copyfileobj(stream, seekable, CHUNK_SIZE)
                        violations.extend(_scan_file(name, seekable, trees))
                    continue
                peek = _Head(stream)
                violations.extend(_scan_member(name, peek, trees))
                if peek.head == b"\x7fELF" and name not in LINUX_ELF_ALLOWED and not (LINUX_LIB_ALLOWED.fullmatch(name) and "macos" not in path.name):
                    violations.append(f"{name}: unapproved ELF executable")
                if peek.head in MACHO_MAGICS and name not in MACHO_ALLOWED and not (name.startswith("lib/") and name.endswith(".dylib")):
                    violations.append(f"{name}: unapproved Mach-O executable")
    trees.verify()


def scan(path: str | Path, *, extra_executables=()) -> list[str]:
    """Return violations; unreadable inputs fail closed. Zip and tar members are streamed."""
    path = Path(path)
    violations = []
    allowed = ENGINE_EXECUTABLES.union(extra_executables)
    try:
        trees = TreeMakerPack()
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
                    try:
                        with item.open("rb") as stream:
                            violations.extend(_scan_member(name, stream, trees))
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
                        with archive.open(member) as stream:
                            violations.extend(_scan_member(name, stream, trees))
        trees.verify()
    except (OSError, ValueError, RuntimeError, EOFError, KeyError, IndexError, TypeError, struct.error,
            zipfile.BadZipFile, tarfile.TarError) as exc:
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
