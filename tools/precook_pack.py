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
  "MC2PCK01" | u32 packVersion(2) | u32 cookerVersion | u32 sizeof(TG_TypeVertex) | u32 sizeof(TG_TypeTriangle) | u32 count | u32 codec(1=zstd)
  count x {u64 key, u64 offset, u64 storedSize, u64 rawSize, u64 sourceSize, i64 sourceMtime, u64 sourceDigest}, sorted by key | blobs
  Optional names trailer after the blobs (source-free installs): zstd frame of the sorted, "\\n"-joined source keys (items' "rel"), then
  u64 frameOffset, u64 frameStored, "MC2PNAM1". The game answers fileExists for a listed .glb/.obj from it (mclib/content_ir.cpp).
  Each blob is its own zstd frame; the game decompresses an entry on demand and verifies the blob's own hash. A source is fresh when its size
  matches and its mtime equals sourceMtime or its content digest equals sourceDigest.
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
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

MAGIC = b"MC2PCK01"
PACK_VERSION = 2
CODEC_ZSTD = 1
HEADER = struct.Struct("<8s6I")   # magic, packVersion, cookerVersion, vertexSize, triangleSize, count, codec
ENTRY = struct.Struct("<5QqQ")    # key, offset, stored size, raw size, sourceSize, sourceMtime, sourceDigest
BLOB_VERSIONS_AT = 8  # blob = u64 hash | u32 cookerVersion | u32 vertexSize | u32 triangleSize | ...
NAMES_MAGIC = b"MC2PNAM1"
NAMES_FOOTER = struct.Struct("<QQ8s")   # frame offset, frame stored size, magic
ZSTD_LEVEL = 9  # 25-47% of raw on this content; the decoder speed does not depend on the level


def _zstd():
    try:
        from compression import zstd  # Python 3.14+
        return zstd.compress, zstd.decompress
    except ImportError:
        import zstandard
        return (lambda b, level: zstandard.ZstdCompressor(level=level).compress(b),
                lambda b: zstandard.ZstdDecompressor().decompress(b))


def blob_versions(blob: bytes) -> tuple[int, int, int]:
    if len(blob) < BLOB_VERSIONS_AT + 12:
        raise ValueError("blob shorter than its header")
    return struct.unpack_from("<3I", blob, BLOB_VERSIONS_AT)


def _raw(item: dict) -> bytes:
    return item["blob"] if "blob" in item else Path(item["path"]).read_bytes()


def build_pack(items: list[dict], workers: int = 4) -> bytes:
    """items: key (int), blob (bytes) or path (file), source_size, source_mtime (optional), source_digest (ints). Returns the pack file bytes
    with every blob compressed as its own zstd frame."""
    if not items:
        raise ValueError("no entries")
    compress, _ = _zstd()
    by_key = {i["key"]: i for i in items}
    ordered = [by_key[k] for k in sorted(by_key)]

    def pack_one(item: dict) -> tuple[tuple[int, int, int], int, bytes]:
        raw = _raw(item)
        return blob_versions(raw), len(raw), compress(raw, level=ZSTD_LEVEL)

    with ThreadPoolExecutor(max_workers=max(1, workers)) as pool:
        results = list(pool.map(pack_one, ordered))
    versions = {r[0] for r in results}
    if len(versions) != 1:
        raise ValueError(f"blobs disagree on cooker/layout versions: {sorted(versions)}")
    cooker, vsize, tsize = versions.pop()
    offset = HEADER.size + ENTRY.size * len(ordered)
    out = bytearray(HEADER.pack(MAGIC, PACK_VERSION, cooker, vsize, tsize, len(ordered), CODEC_ZSTD))
    for item, (_, raw_size, stored) in zip(ordered, results):
        out += ENTRY.pack(item["key"], offset, len(stored), raw_size, item["source_size"], item.get("source_mtime", 0), item["source_digest"])
        offset += len(stored)
    for _, _, stored in results:
        out += stored
    names = sorted({i["rel"] for i in ordered if i.get("rel")})
    if names:
        frame = compress("\n".join(names).encode("utf-8"), level=ZSTD_LEVEL)
        out += frame + NAMES_FOOTER.pack(len(out), len(frame), NAMES_MAGIC)
    return bytes(out)


def read_pack(data: bytes, verify: bool = True) -> dict:
    """Parse and validate a pack; the inverse of build_pack (used by tests and `info`). With verify, entry blobs are returned decompressed."""
    if len(data) < HEADER.size:
        raise ValueError("truncated header")
    magic, version, cooker, vsize, tsize, count, codec = HEADER.unpack_from(data, 0)
    if magic != MAGIC:
        raise ValueError("bad magic")
    if version != PACK_VERSION or codec != CODEC_ZSTD:
        raise ValueError(f"unsupported pack version {version} codec {codec}")
    _, decompress = _zstd()
    names: list[str] = []
    end = len(data)
    if len(data) >= HEADER.size + count * ENTRY.size + NAMES_FOOTER.size:
        at, stored_names, magic = NAMES_FOOTER.unpack_from(data, len(data) - NAMES_FOOTER.size)
        if magic == NAMES_MAGIC:
            if at < HEADER.size + count * ENTRY.size or at + stored_names != len(data) - NAMES_FOOTER.size:
                raise ValueError("names trailer outside the file")
            names = decompress(data[at:at + stored_names]).decode("utf-8").split("\n")
            end = at
    entries = []
    last = -1
    stored_total = 0
    for i in range(count):
        key, offset, size, raw_size, src_size, src_mtime, src_digest = ENTRY.unpack_from(data, HEADER.size + i * ENTRY.size)
        if key <= last:
            raise ValueError("index not strictly ascending")
        if offset < HEADER.size + count * ENTRY.size or offset + size > end:
            raise ValueError("entry outside the file")
        last = key
        blob = b""
        if verify:
            blob = decompress(data[offset:offset + size])
            if len(blob) != raw_size:
                raise ValueError("blob size does not match its index entry")
        stored_total += size
        entries.append({"key": key, "blob": blob, "raw_size": raw_size, "source_size": src_size, "source_mtime": src_mtime,
                        "source_digest": src_digest})
    return {"version": version, "cooker": cooker, "vertex_size": vsize, "triangle_size": tsize, "entries": entries, "stored_bytes": stored_total,
            "names": names}


def read_emit(emit_dir: Path) -> dict[str, list[dict]]:
    """index.tsv rows (pack, rel, keyhex, sourceSize, sourceDigest[, sourceMtime]) grouped by pack path; blobs stay on disk until packed."""
    groups: dict[str, list[dict]] = {}
    index = emit_dir / "index.tsv"
    if not index.is_file():
        raise SystemExit(f"{index}: no blobs were emitted (did the cooker run with the mods active?)")
    for line in index.read_text(encoding="utf-8").splitlines():
        if not line:
            continue
        cols = line.split("\t")
        pack, rel, keyhex, size, digest = cols[:5]
        mtime = int(cols[5]) if len(cols) > 5 else 0
        groups.setdefault(pack, []).append({"rel": rel, "key": int(keyhex, 16), "path": str(emit_dir / f"{keyhex}.bin"),
                                            "source_size": int(size), "source_digest": int(digest), "source_mtime": mtime})
    return groups


def write_packs(emit_dir: Path, out_root: Path, only: str = "all", exclude: tuple[str, ...] = (), mod_id: str = "") -> dict[str, dict]:
    """only: "base" = precooked.mc2pc beside the exe, "mods" = mods/<id>/precooked.mc2pc, "all" = both. exclude: source-relative
    prefixes (e.g. data/model_overrides/) whose entries are left out because the release does not ship those sources.
    mod_id: only mods/<id>/precooked.mc2pc."""
    stats = {}
    for pack, items in read_emit(emit_dir).items():
        if (only == "base") != (pack == "precooked.mc2pc") and only != "all":
            continue
        if mod_id and pack != f"mods/{mod_id}/precooked.mc2pc":
            continue
        items = [i for i in items if not i["rel"].startswith(exclude)] if exclude else items
        if not items:
            continue
        data = build_pack(items, int(os.environ.get("MC2_PRECOOK_JOBS") or 4))
        target = out_root / pack
        target.parent.mkdir(parents=True, exist_ok=True)
        tmp = target.with_name(target.name + ".tmp")
        tmp.write_bytes(data)
        os.replace(tmp, target)
        raw = sum(Path(i["path"]).stat().st_size for i in {i["key"]: i for i in items}.values())
        stats[pack] = {"entries": len({i["key"] for i in items}), "bytes": len(data), "raw_bytes": raw, "path": str(target)}
    return stats


def check_same_build(install: Path, mod_load: Path) -> None:
    """The cooker that wrote the pack must be the build that ships it: the install's mc2.exe and mc2_mod_load.exe carry the same
    git sha (a pack cooked by another sha's cooker would be rejected at load by its version header, or worse, differ in content)."""
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
    import exe_fingerprint  # noqa: E402
    exe = install / "mc2.exe"
    if not exe.is_file():
        return
    a, b = exe_fingerprint.extract(exe), exe_fingerprint.extract(mod_load)
    if a.get("sha") and b.get("sha") and a["sha"] != b["sha"]:
        raise SystemExit(f"{mod_load.name} is built from {b['sha']} but {exe} from {a['sha']}: build mc2_mod_load at the shipped sha")


def build_mod_pack(install: Path, mod_load: Path, mod_id: str, mod_dir: Path, deps: str = "") -> dict:
    """Cook mod <mod_id> (mounted from <install>/mods/<id>) and write <mod_dir>/precooked.mc2pc. Used by the mod packager and the release."""
    check_same_build(install, mod_load)
    emit = Path(tempfile.mkdtemp(prefix="precook-emit-", dir=os.environ.get("TMP")))
    try:
        run_cooker(install, mod_load, emit, deps or mod_id)
        stats = write_packs(emit, mod_dir, "mods", mod_id=mod_id)
        pack = f"mods/{mod_id}/precooked.mc2pc"
        if pack not in stats:
            raise SystemExit(f"{mod_id}: the cooker emitted no entries for this mod (is it installed in {install}/mods and does it declare models?)")
        os.replace(mod_dir / pack, mod_dir / "precooked.mc2pc")
        shutil.rmtree(mod_dir / "mods" / mod_id, ignore_errors=True)   # only what write_packs staged, never a sibling folder of the mod
        try:
            (mod_dir / "mods").rmdir()
        except OSError:
            pass   # not empty: it holds something that is not ours
        return stats[pack]
    finally:
        shutil.rmtree(emit, ignore_errors=True)


def run_cooker(install: Path, mod_load: Path, emit_dir: Path, deps: str) -> None:
    """The engine cooker, headless: every object type loads with the mods in MC2_MOD_DEPS mounted, each shape cooked and emitted."""
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
    import console_child  # noqa: E402
    env = dict(os.environ)
    if deps:
        env["MC2_MOD_DEPS"] = deps
    else:
        env.pop("MC2_MOD_DEPS", None)   # a base cook must not inherit the caller's mod mounts
    emit_dir.mkdir(parents=True, exist_ok=True)
    proc = subprocess.run([str(mod_load), str(install), str(emit_dir)], env=env, capture_output=True, text=True, **console_child.child_kwargs())
    print(proc.stdout.strip()[-2000:])
    if proc.returncode != 0:
        raise SystemExit(f"mc2_mod_load failed rc={proc.returncode}")


STATIC_SOURCE_SUFFIXES = (".glb", ".obj")


def prune_sources(pack: Path, root: Path) -> tuple[list[str], list[str]]:
    """Delete from <root> every raw static model source (.glb/.obj) the pack lists: the pack holds its cooked form and the game loads it
    source-free. Returns (removed, left): left = static sources under root the pack does not list (not cooked, so they must ship raw or the
    release is wrong). Only call after the pack was built from this same content by this cut's cooker."""
    names = {n for n in read_pack(pack.read_bytes(), verify=False)["names"] if n.endswith(STATIC_SOURCE_SUFFIXES)}
    removed = []
    for name in sorted(names):
        f = root / name
        if f.is_file():
            f.unlink()
            removed.append(name)
    left = sorted(p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file() and p.suffix.lower() in STATIC_SOURCE_SUFFIXES)
    return removed, left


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
    run.add_argument("--exclude-prefix", action="append", default=[])
    mod = sub.add_parser("mod", help="cook one installed mod and write <mod-dir>/precooked.mc2pc")
    mod.add_argument("--install", required=True, type=Path)
    mod.add_argument("--mod-load", required=True, type=Path)
    mod.add_argument("--mod-id", required=True)
    mod.add_argument("--mod-dir", required=True, type=Path)
    mod.add_argument("--deps", default="")
    pack = sub.add_parser("pack")
    pack.add_argument("--emit", required=True, type=Path)
    pack.add_argument("--out-root", required=True, type=Path)
    pack.add_argument("--only", choices=("base", "mods", "all"), default="all")
    pack.add_argument("--exclude-prefix", action="append", default=[])
    prune = sub.add_parser("prune", help="delete the raw .glb/.obj sources a pack lists from a staged tree; --strict fails when any static source is left")
    prune.add_argument("--pack", required=True, type=Path)
    prune.add_argument("--root", required=True, type=Path)
    prune.add_argument("--strict", action="store_true")
    info = sub.add_parser("info")
    info.add_argument("pack", type=Path)
    args = ap.parse_args(argv)
    if args.cmd == "info":
        parsed = read_pack(args.pack.read_bytes(), verify=False)
        print(f"version={parsed['version']} cooker={parsed['cooker']} vertex={parsed['vertex_size']} triangle={parsed['triangle_size']} "
              f"entries={len(parsed['entries'])} names={len(parsed['names'])} raw_bytes={sum(e['raw_size'] for e in parsed['entries'])} stored_bytes={parsed['stored_bytes']}")
        return 0
    if args.cmd == "prune":
        removed, left = prune_sources(args.pack, args.root)
        print(f"[precook] prune {args.root}: removed {len(removed)} raw static sources, {len(left)} left")
        for name in left[:50]:
            print(f"[precook]   left raw: {name}")
        return 1 if (args.strict and left) else 0
    if args.cmd == "pack":
        stats = write_packs(args.emit, args.out_root, args.only, tuple(args.exclude_prefix))
    elif args.cmd == "mod":
        stats = {f"{args.mod_id}/precooked.mc2pc": {**build_mod_pack(args.install, args.mod_load, args.mod_id, args.mod_dir, args.deps)}}
    else:
        check_same_build(args.install, args.mod_load)
        emit = Path(tempfile.mkdtemp(prefix="precook-emit-", dir=os.environ.get("TMP")))
        try:
            run_cooker(args.install, args.mod_load, emit, args.deps)
            stats = write_packs(emit, args.out_root or args.install, args.only, tuple(args.exclude_prefix))
        finally:
            if not args.keep_emit:
                shutil.rmtree(emit, ignore_errors=True)
    for pack_path, st in stats.items():
        print(f"[precook] {pack_path}: {st['entries']} entries, {st['raw_bytes']} raw -> {st['bytes']} bytes -> {st['path']}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
