#!/usr/bin/env python3
"""Fill-pack release content into the fewest zips that each stay under GitHub's 2 GiB asset cap.

Entries are placed first-fit-decreasing so a few huge paks and many small files still make the fewest parts under
PART_CAP (1.95 GiB, a margin below the 2 GiB limit); the result is deterministic. The cost of an entry is its exact
deflate size, so the plan does not depend on content type.

  release_packer.py base --stage DIR --out DIR      pack stage/{engine,gamedata,art,movies} into mc2-base-ptN.zip
  release_packer.py guides --out DIR                render INSTALL.txt / RELEASE_README.md from the real parts into part 1
  release_packer.py sums --out DIR                  write SHA256SUMS.txt for every zip in DIR
"""
from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import os
import shutil
import sys
import tempfile
import zlib
import zipfile
from dataclasses import dataclass
from pathlib import Path

GITHUB_ASSET_LIMIT = 2 * 1024**3
PART_CAP = int(1.95 * 1024**3)
LEVEL = 1
FIRST_PART_RESERVE = 1 << 20   # the generated player guides are appended to part 1 after the cut
BASE_STEM = "mc2-base"
REPO = Path(__file__).resolve().parents[1]
NOTICE_FILES = ("license.txt", "EULA.txt", "LICENSES.md", "THIRD_PARTY_NOTICES.md")


@dataclass(frozen=True)
class Entry:
    name: str
    path: Path | None = None
    data: bytes | None = None


def fixed_info(name: str) -> zipfile.ZipInfo:
    """In-memory members get a fixed timestamp so the same input always cuts the same bytes."""
    info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
    info.compress_type = zipfile.ZIP_DEFLATED
    info.external_attr = 0o644 << 16
    return info


def part_name(stem: str, index: int) -> str:
    return f"{stem}-pt{index}.zip"


def deflated_size(entry: Entry) -> int:
    """Exact bytes zipfile will store for the entry (same compressor settings as the writer)."""
    comp = zlib.compressobj(LEVEL, zlib.DEFLATED, -15)
    if entry.data is not None:
        return len(comp.compress(entry.data)) + len(comp.flush())
    total = 0
    with open(entry.path, "rb") as source:
        for chunk in iter(lambda: source.read(1 << 20), b""):
            total += len(comp.compress(chunk))
    return total + len(comp.flush())


def entry_cost(name: str, compressed: int) -> int:
    """Stored bytes plus the local header, the central-directory record and zip64 slack."""
    n = len(name.encode("utf-8"))
    return compressed + 30 + 46 + 2 * n + 64


def plan_parts(costs: list[int], cap: int = PART_CAP, fixed_each: int = 0, fixed_first: int = 0) -> list[list[int]]:
    """First-fit-decreasing: the biggest entries are placed first, each into the first part with room, so the part
    count stays near the minimum even when the large paks arrive in an awkward order. Ties break on the entry's index,
    so the same input always yields the same parts; inside a part the entries keep their original order."""
    free: list[int] = []
    parts: list[list[int]] = []
    for index in sorted(range(len(costs)), key=lambda i: (-costs[i], i)):
        cost = costs[index]
        for number, room in enumerate(free):
            if cost <= room:
                free[number] -= cost
                parts[number].append(index)
                break
        else:
            reserve = fixed_each + (0 if parts else fixed_first)
            if reserve + cost > cap:
                raise ValueError(f"entry {index} costs {cost} bytes and cannot fit one part ({cap})")
            free.append(cap - reserve - cost)
            parts.append([index])
    return [sorted(part) for part in parts]


def tree_entries(root: Path, skip: set[str] = frozenset()) -> list[Entry]:
    """Every file under root, posix-sorted so the part boundaries never depend on directory iteration order."""
    rows = sorted((p.relative_to(root).as_posix(), p) for p in root.rglob("*") if p.is_file())
    return [Entry(name, path) for name, path in rows if name.casefold() not in skip]


def notice_entries(repo: Path = REPO) -> list[Entry]:
    files = [repo / name for name in NOTICE_FILES]
    files += sorted(p for p in (repo / "licenses").rglob("*") if p.is_file())
    return [Entry(p.relative_to(repo).as_posix(), p) for p in files]


def write_parts(entries: list[Entry], out_dir: Path, stem: str, notices: list[Entry],
                cap: int = PART_CAP, first_reserve: int = FIRST_PART_RESERVE, jobs: int | None = None
                ) -> tuple[list[Path], dict[str, int]]:
    """Pack entries (plus the licence notices in every part) into stem-ptN.zip; returns the paths and compressed sizes."""
    taken = {e.name.casefold() for e in notices}
    entries = [e for e in entries if e.name.casefold() not in taken]
    with concurrent.futures.ThreadPoolExecutor(jobs or os.cpu_count() or 4) as pool:
        sizes = list(pool.map(deflated_size, entries))
        notice_sizes = list(pool.map(deflated_size, notices))
    costs = [entry_cost(e.name, s) for e, s in zip(entries, sizes)]
    fixed = sum(entry_cost(e.name, s) for e, s in zip(notices, notice_sizes))
    plan = plan_parts(costs, cap, fixed_each=fixed, fixed_first=first_reserve)
    out_dir.mkdir(parents=True, exist_ok=True)
    paths, stored = [], {}
    for number, indexes in enumerate(plan, 1):
        path = out_dir / part_name(stem, number)
        with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=LEVEL) as archive:
            for entry in notices + [entries[i] for i in indexes]:
                if entry.data is None:
                    archive.write(entry.path, entry.name)
                else:
                    archive.writestr(fixed_info(entry.name), entry.data)
                stored[entry.name] = archive.getinfo(entry.name).compress_size
        paths.append(path)
    for path in out_dir.glob(f"{stem}-pt*.zip"):   # a re-cut with fewer parts must not leave stale ones
        number = path.stem.removeprefix(f"{stem}-pt")
        if number.isdigit() and int(number) > len(plan):
            path.unlink()
    return paths, stored


def prefixed(entries: list[Entry], prefix: str) -> list[Entry]:
    return [Entry(prefix + e.name, e.path) for e in entries]


def base_entries(stage: Path) -> list[Entry]:
    """Engine, gamedata (data/), art, movies, then every non-shared pak: the whole base game in a fixed order."""
    entries = tree_entries(stage / "engine")
    for root, sub in (("gamedata", "data"), ("art", "data"), ("movies", "data")):
        if (stage / root / sub).is_dir():
            entries += prefixed(tree_entries(stage / root / sub), sub + "/")
    paks = stage / "gamedata" / "paks"
    entries += [Entry(f"paks/{p.name}", p) for p in sorted(paks.glob("*.mc2pak")) if not p.name.startswith("shared-")]
    if (paks / "pack-manifest.json").is_file():
        entries.append(Entry("paks/pack-manifest.json", paks / "pack-manifest.json"))
    return entries


def pack_base(stage: Path, out_dir: Path) -> list[Path]:
    paths, _ = write_parts(base_entries(stage), out_dir, BASE_STEM, notice_entries())
    return paths


GUIDES = ("INSTALL.txt", "RELEASE_README.md")


def append_guides(out_dir: Path, repo: Path = REPO) -> None:
    """Add the player guides to part 1. They quote every part's size, part 1's included, so the text is rendered again
    against the part that holds it until it stops changing."""
    sys.path.insert(0, str(repo / "scripts"))
    from test_release_zip_install import write_install_guide
    part1 = out_dir / part_name(BASE_STEM, 1)
    pristine = out_dir / f"{BASE_STEM}-pt1.base"   # not *.zip: the guide renderer scans the directory's zips
    shutil.move(part1, pristine)

    def render() -> dict[str, bytes]:
        texts = {}
        with tempfile.TemporaryDirectory(prefix="mc2-guides-") as scratch:
            for name in GUIDES:
                write_install_guide(out_dir, repo / name, Path(scratch) / name)
                texts[name] = (Path(scratch) / name).read_bytes()
        return texts

    try:
        shutil.copyfile(pristine, part1)
        texts = render()
        for _ in range(6):
            shutil.copyfile(pristine, part1)
            with zipfile.ZipFile(part1, "a", compression=zipfile.ZIP_DEFLATED, compresslevel=LEVEL) as archive:
                for name, data in texts.items():
                    archive.writestr(fixed_info(name), data)
            final = render()
            if final == texts:
                return
            texts = final
        raise RuntimeError("the player guides did not settle on part sizes")
    finally:
        pristine.unlink()


def write_sums(out_dir: Path) -> Path:
    lines = []
    for path in sorted([*out_dir.glob("*.zip"), *out_dir.glob("*.tar.gz")]):
        digest = hashlib.sha256()
        with open(path, "rb") as source:
            for chunk in iter(lambda: source.read(1 << 20), b""):
                digest.update(chunk)
        lines.append(f"{digest.hexdigest()} *{path.name}\n")
    target = out_dir / "SHA256SUMS.txt"
    target.write_text("".join(lines), encoding="utf-8", newline="\n")
    return target


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="cmd", required=True)
    base = sub.add_parser("base")
    base.add_argument("--stage", type=Path, required=True)
    base.add_argument("--out", type=Path, required=True)
    guides = sub.add_parser("guides")
    guides.add_argument("--out", type=Path, required=True)
    sums = sub.add_parser("sums")
    sums.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.cmd == "base":
        for path in pack_base(args.stage, args.out):
            print(f"[base] {path.name} {path.stat().st_size}", flush=True)
    elif args.cmd == "guides":
        append_guides(args.out)
    else:
        print(write_sums(args.out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
