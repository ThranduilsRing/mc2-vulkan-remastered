#!/usr/bin/env python3
"""precook_pack.py -- build the pre-cooked content packs (precooked.mc2pc) a mod or the base game ships.

WHY: shipped content must reach the player already in the runtime format; the game only reads it. A GLB/TGL shape used to be parsed and
cooked into engine vertices and triangles on first use (about a second each for the remastered-buildings mod, ~600 s on a cold cache).
This tool runs the engine's own cooker once at pack time and stores the exact blobs in ONE file per mod (mods/<id>/precooked.mc2pc) or
for the base game (precooked.mc2pc beside the exe). mclib/content_ir.cpp reads it before any source digest or cook.

  py -3 tools/precook_pack.py run  --install <dir> --mod-load <mc2_mod_load.exe> [--deps id[,id]] [--only base|mods|all] [--out-root <dir>]
        Runs the engine cooker headless over every object type with the mods active (MC2_MOD_DEPS), then packs the result.
        Base pack: run with no --deps and --only base. Mod packs: run with --deps <mod ids> and --only mods.
  py -3 tools/precook_pack.py pack --emit <emit dir> --out-root <dir>
        Packs an emit directory written by a pack-build run (mc2_mod_load <install> <emit dir>).
  py -3 tools/precook_pack.py info <pack>

Layout (little endian), kept in step with mclib/content_ir.cpp:
  "MC2PCK01" | u32 packVersion | u32 cookerVersion | u32 sizeof(TG_TypeVertex) | u32 sizeof(TG_TypeTriangle) | u32 count | u32 0
  count x {u64 key, u64 offset, u64 size, u64 sourceSize, u64 sourceDigest}, sorted by key | blobs
The versions are copied from the blobs themselves (their own header), so a pack can never claim a version its blobs lack.
"""
from __future__ import annotations

import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

MAGIC = b"MC2PCK01"
PACK_VERSION = 1
HEADER = struct.Struct("<8s6I")
ENTRY = struct.Struct("<5Q")
BLOB_VERSIONS_AT = 8  # blob = u64 hash | u32 cookerVersion | u32 vertexSize | u32 triangleSize | ...


def blob_versions(blob: bytes) -> tuple[int, int, int]:
    if len(blob) < BLOB_VERSIONS_AT + 12:
        raise ValueError("blob shorter than its header")
    return struct.unpack_from("<3I", blob, BLOB_VERSIONS_AT)


def build_pack(items: list[dict]) -> bytes:
    """items: key (int), blob (bytes), source_size (int), source_digest (int). Returns the pack file bytes."""
    if not items:
        raise ValueError("no entries")
    versions = {blob_versions(i["blob"]) for i in items}
    if len(versions) != 1:
        raise ValueError(f"blobs disagree on cooker/layout versions: {sorted(versions)}")
    cooker, vsize, tsize = versions.pop()
    by_key = {i["key"]: i for i in items}
    ordered = [by_key[k] for k in sorted(by_key)]
    offset = HEADER.size + ENTRY.size * len(ordered)
    out = bytearray(HEADER.pack(MAGIC, PACK_VERSION, cooker, vsize, tsize, len(ordered), 0))
    for item in ordered:
        out += ENTRY.pack(item["key"], offset, len(item["blob"]), item["source_size"], item["source_digest"])
        offset += len(item["blob"])
    for item in ordered:
        out += item["blob"]
    return bytes(out)


def read_pack(data: bytes) -> dict:
    """Parse and validate a pack; the inverse of build_pack (used by tests and `info`)."""
    if len(data) < HEADER.size:
        raise ValueError("truncated header")
    magic, version, cooker, vsize, tsize, count, _ = HEADER.unpack_from(data, 0)
    if magic != MAGIC:
        raise ValueError("bad magic")
    entries = []
    last = -1
    for i in range(count):
        key, offset, size, src_size, src_digest = ENTRY.unpack_from(data, HEADER.size + i * ENTRY.size)
        if key <= last:
            raise ValueError("index not strictly ascending")
        if offset < HEADER.size + count * ENTRY.size or offset + size > len(data):
            raise ValueError("entry outside the file")
        last = key
        entries.append({"key": key, "blob": data[offset:offset + size], "source_size": src_size, "source_digest": src_digest})
    return {"version": version, "cooker": cooker, "vertex_size": vsize, "triangle_size": tsize, "entries": entries}


def read_emit(emit_dir: Path) -> dict[str, list[dict]]:
    """index.tsv rows (pack, rel, keyhex, sourceSize, sourceDigest) grouped by pack path, with each blob read from <keyhex>.bin."""
    groups: dict[str, list[dict]] = {}
    index = emit_dir / "index.tsv"
    if not index.is_file():
        raise SystemExit(f"{index}: no blobs were emitted (did the cooker run with the mods active?)")
    for line in index.read_text(encoding="utf-8").splitlines():
        if not line:
            continue
        pack, rel, keyhex, size, digest = line.split("\t")
        blob = (emit_dir / f"{keyhex}.bin").read_bytes()
        groups.setdefault(pack, []).append({"rel": rel, "key": int(keyhex, 16), "blob": blob,
                                            "source_size": int(size), "source_digest": int(digest)})
    return groups


def write_packs(emit_dir: Path, out_root: Path, only: str = "all") -> dict[str, dict]:
    """only: "base" = precooked.mc2pc beside the exe, "mods" = mods/<id>/precooked.mc2pc, "all" = both."""
    stats = {}
    for pack, items in read_emit(emit_dir).items():
        if (only == "base") != (pack == "precooked.mc2pc") and only != "all":
            continue
        data = build_pack(items)
        target = out_root / pack
        target.parent.mkdir(parents=True, exist_ok=True)
        tmp = target.with_name(target.name + ".tmp")
        tmp.write_bytes(data)
        os.replace(tmp, target)
        stats[pack] = {"entries": len({i["key"] for i in items}), "bytes": len(data), "path": str(target)}
    return stats


def run_cooker(install: Path, mod_load: Path, emit_dir: Path, deps: str) -> None:
    """The engine cooker, headless: every object type loads with the mods in MC2_MOD_DEPS mounted, each shape cooked and emitted."""
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
    import console_child  # noqa: E402
    env = dict(os.environ)
    if deps:
        env["MC2_MOD_DEPS"] = deps
    emit_dir.mkdir(parents=True, exist_ok=True)
    proc = subprocess.run([str(mod_load), str(install), str(emit_dir)], env=env, capture_output=True, text=True, **console_child.child_kwargs())
    print(proc.stdout.strip()[-2000:])
    if proc.returncode != 0:
        raise SystemExit(f"mc2_mod_load failed rc={proc.returncode}")


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    run = sub.add_parser("run")
    run.add_argument("--install", required=True, type=Path)
    run.add_argument("--mod-load", required=True, type=Path)
    run.add_argument("--deps", default="")
    run.add_argument("--out-root", type=Path)
    run.add_argument("--only", choices=("base", "mods", "all"), default="all")
    run.add_argument("--keep-emit", action="store_true")
    pack = sub.add_parser("pack")
    pack.add_argument("--emit", required=True, type=Path)
    pack.add_argument("--out-root", required=True, type=Path)
    pack.add_argument("--only", choices=("base", "mods", "all"), default="all")
    info = sub.add_parser("info")
    info.add_argument("pack", type=Path)
    args = ap.parse_args(argv)
    if args.cmd == "info":
        parsed = read_pack(args.pack.read_bytes())
        print(f"version={parsed['version']} cooker={parsed['cooker']} vertex={parsed['vertex_size']} triangle={parsed['triangle_size']} "
              f"entries={len(parsed['entries'])} blob_bytes={sum(len(e['blob']) for e in parsed['entries'])}")
        return 0
    if args.cmd == "pack":
        stats = write_packs(args.emit, args.out_root, args.only)
    else:
        emit = Path(tempfile.mkdtemp(prefix="precook-emit-", dir=os.environ.get("TMP")))
        try:
            run_cooker(args.install, args.mod_load, emit, args.deps)
            stats = write_packs(emit, args.out_root or args.install, args.only)
        finally:
            if not args.keep_emit:
                shutil.rmtree(emit, ignore_errors=True)
    for pack_path, st in stats.items():
        print(f"[precook] {pack_path}: {st['entries']} entries, {st['bytes']} bytes -> {st['path']}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
