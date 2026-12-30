#!/usr/bin/env python3
"""Fill-pack release content into the fewest zips that each stay under GitHub's 2 GiB asset cap.

Entries are placed first-fit-decreasing so a few huge paks and many small files still make the fewest parts under
PART_CAP (1.95 GiB, a margin below the 2 GiB limit); the result is deterministic. The cost of an entry is its exact
deflate size, so the plan does not depend on content type.

  release_packer.py base --stage DIR --out DIR      pack stage/{engine,gamedata,art,movies} into mc2-base-ptN.zip
  release_packer.py guides --out DIR                render INSTALL.txt / RELEASE_README.md from the real parts into the last base part
  release_packer.py sums --out DIR                  write SHA256SUMS.txt for every zip in DIR
"""
from __future__ import annotations

import argparse
import concurrent.futures
import fnmatch
import hashlib
import json
import os
import shutil
import sys
import tempfile
import zlib
import zipfile
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path

from release_asset_guard import release_junk

GITHUB_ASSET_LIMIT = 2 * 1024**3
PART_CAP = int(1.95 * 1024**3)
LEVEL = 6   # not 1: zlib-ng (Python 3.14 on Windows) makes already packed files 5 % larger at level 1
FIRST_PART_RESERVE = 1 << 20   # the generated player guides are appended to part 1 after the cut
BASE_STEM = "mc2-base"
# Planning room kept free in the last base part for everything the engine build still changes (exes, DLLs, shaders,
# guides, notices, tools): their size may move between cuts without moving a single stable entry into another part.
# The pre-cooked base pack (precooked.mc2pc: the stock shapes, ~6 MB; the stripped model_overrides trees are not in it) rides with the engine.
PRECOOK_RESERVE = 64 * 1024**2
VOLATILE_RESERVE = 256 * 1024**2 + PRECOOK_RESERVE
STABLE_ROOTS = ("data/", "paks/")   # content frozen with the recooked inputs; everything else is engine or guide
VOLATILE_ENV = "MC2_RELEASE_VOLATILE"   # comma separated globs of late data files that still change
# Loose data files that land after the inputs froze: always volatile, staged by the incremental cut and checked by the
# verifier. The accepted beach look needs the sand normal map; without it the shore falls back to dirt.
SAND_LAYER = "data/terrain_layers/beach_sand_normal.ktx2"
SAND_SHA256 = "20e6d023f3b477b79c8599bb71c548f06b645e8636bc7f3a44c0785f4ea6be51"
GROUND_LOOKS = "tools/mc2texcook/ground_look_inputs.txt"   # names the scanned ground layers and the stone meshes: every pinned row ships


def ground_look_files() -> dict:
    """rel -> sha256 of the untracked ground files, from tools/cooked_outputs.json: one table, so no file can be left out of a cut."""
    table = json.loads((Path(__file__).resolve().parents[1] / "tools/cooked_outputs.json").read_text(encoding="utf-8"))
    return {r["out"]: r["sha256"] for rows in table.values() if isinstance(rows, list) for r in rows if r.get("cook") == GROUND_LOOKS}


LATE_DATA = {SAND_LAYER: SAND_SHA256, **ground_look_files()}
TREE_MAKER_GLOB = "data/tree_maker/*"
GROUND_LOOK_DIR = "E:/mc2-live/release-inputs/ground-looks-022"  # drive-path: ok release host default, overridden by MC2_RELEASE_GROUND_DIR; laid out as in the game
LATE_DATA_DIR = "E:/mc2-live/release-inputs/shoreline-sand"  # drive-path: ok release host default, overridden by MC2_RELEASE_LATE_DIR
REPO = Path(__file__).resolve().parents[1]
# Interface remaster (the project owner's 4x art): loose TGAs shipped in data/art, one input folder + one pin file per set. UI art stays RGBA8
# (the BC cook skips data/art, tools/assets/bc_cook.py) and the loader reads a loose exact-4x TGA as a 4x-sharp tile. Sets: "loading" (the
# loading-screen tiles) and "menu" (the main-menu splash frame; the mcl_mm_* sheets are not loadable loose in the base, see the menu SOURCE.txt).
UI_REMASTER_SETS = ("loading", "menu")
UI_REMASTER_ROOT = "E:/mc2-live/release-inputs/ui-remaster-4x"  # drive-path: ok release host default, overridden by MC2_RELEASE_UI_DIR
UI_REMASTER_PIN_DIR = Path(__file__).resolve().parent        # release-ui-remaster-<set>.sha256: the accepted files, pinned in the repo
NOTICE_FILES = ("LICENSE", "EULA.txt", "LICENSES.md", "microsoft-files.txt", "THIRD_PARTY_NOTICES.md")


def notice_source(repo: Path, name: str) -> Path:
    """Where a notice lives in the repo. The zip name stays flat: LICENSE sits at the root, the rest under release/notices/."""
    return repo / name if name == "LICENSE" else repo / "release" / "notices" / name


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


def plan_split(costs: list[int], last_reserve: int, cap: int = PART_CAP, fixed_each: int = 0) -> list[list[int]]:
    """First-fit-decreasing for the stable entries over the fewest parts, where the LAST part keeps last_reserve bytes
    free for the volatile entries. The plan reads only the stable costs and the reserve, so it never moves when the
    volatile bytes change."""
    for count in range(1, len(costs) + 2):
        free = [cap - fixed_each] * (count - 1) + [cap - fixed_each - last_reserve]
        parts: list[list[int]] = [[] for _ in free]
        for index in sorted(range(len(costs)), key=lambda i: (-costs[i], i)):
            for number, room in enumerate(free):
                if costs[index] <= room:
                    free[number] -= costs[index]
                    parts[number].append(index)
                    break
            else:
                break
        else:
            return [sorted(part) for part in parts]
    raise ValueError(f"the stable entries cannot be planned under the {cap} byte cap")


def is_volatile(name: str, flagged: tuple[str, ...] = ()) -> bool:
    """Volatile = still expected to change before the cut: the engine build, the guides and notices, and any data
    file the owner flags late (glob patterns, case-insensitive). Stable = the frozen game data and paks."""
    lowered = name.casefold()
    return (not lowered.startswith(STABLE_ROOTS)
            or any(fnmatch.fnmatchcase(lowered, pattern.casefold()) for pattern in flagged))


def ui_remaster_pins(sets: tuple[str, ...] | None = None, pin_dir: Path = UI_REMASTER_PIN_DIR) -> dict[str, str]:
    """{install path: sha256} of the accepted remaster art of the named sets (default: all), read from the pin files ("<sha256>  <name>" lines).
    One owner per file: a name pinned by two sets is an error."""
    found: dict[str, str] = {}
    for name in sets or UI_REMASTER_SETS:
        for line in (Path(pin_dir) / f"release-ui-remaster-{name}.sha256").read_text(encoding="utf-8").splitlines():
            if line.strip():
                digest, file = line.split(None, 1)
                rel = f"data/art/{file.strip()}"
                if rel in found:
                    raise SystemExit(f"[ui-remaster] FAIL: {rel} is pinned by two sets")
                found[rel] = digest.lower()
    return found


def stage_ui_remaster_sets(stage: Path, root: Path | None = None) -> int:
    """Stage every remaster set from <root>/<set>/ (root default: MC2_RELEASE_UI_DIR or UI_REMASTER_ROOT). Returns the file count."""
    root = Path(root or os.environ.get("MC2_RELEASE_UI_DIR", UI_REMASTER_ROOT))
    return sum(stage_ui_remaster(stage, root / name, ui_remaster_pins((name,)), name) for name in UI_REMASTER_SETS)


def stage_ui_remaster(stage: Path, source: Path, pins: dict[str, str] | None = None, label: str = "loading") -> int:
    """Copy the pinned remaster art into the staged base data (gamedata/data/art), sha-verified against the repo pin.
    A missing or different file is fatal: the base install must carry exactly the accepted remaster. Returns the file count."""
    import hashlib
    import shutil
    pins = ui_remaster_pins((label,)) if pins is None else pins
    for rel, expected in sorted(pins.items()):
        file = Path(source) / Path(rel).name
        if not file.is_file():
            raise SystemExit(f"[ui-remaster] FAIL: {file} does not exist (remaster art is a base release input)")
        if hashlib.sha256(file.read_bytes()).hexdigest() != expected:
            raise SystemExit(f"[ui-remaster] FAIL: {file} is not the accepted {rel} (sha256 {expected})")
        if (Path(stage) / "art" / rel).exists():
            raise SystemExit(f"[ui-remaster] FAIL: {rel} is already staged by the art tree; one owner per file")
        target = Path(stage) / "gamedata" / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(file, target)
    print(f"[ui-remaster] {len(pins)} {label} files staged and verified", flush=True)
    return len(pins)


def engine_uses_sand_layer(repo: Path = REPO) -> bool:
    """True when this engine commit references the sand layer, so a release install must carry the file (MC2_RELEASE_SAND=1/0 forces it)."""
    forced = os.environ.get("MC2_RELEASE_SAND")
    if forced in ("0", "1"):
        return forced == "1"
    import subprocess
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import console_child
    found = console_child.run_console(subprocess.run, ["git", "-C", str(repo), "grep", "-q", "-I", "beach_sand_normal", "HEAD", "--",
                                                       ".", ":!scripts", ":!tests", ":!docs", ":!.claude"], capture_output=True)
    return found.returncode == 0


def flagged_from_env() -> tuple[str, ...]:
    return tuple(item.strip() for item in os.environ.get(VOLATILE_ENV, "").split(",") if item.strip())


def tree_entries(root: Path, skip: set[str] = frozenset()) -> list[Entry]:
    """Every file under root, posix-sorted so the part boundaries never depend on directory iteration order."""
    rows = sorted((p.relative_to(root).as_posix(), p) for p in root.rglob("*") if p.is_file())
    return [Entry(name, path) for name, path in rows if name.casefold() not in skip]


def notice_entries(repo: Path = REPO) -> list[Entry]:
    entries = [Entry(name, notice_source(repo, name)) for name in NOTICE_FILES]
    licenses = repo / "release" / "licenses"
    entries += [Entry("licenses/" + p.relative_to(licenses).as_posix(), p) for p in sorted(p for p in licenses.rglob("*") if p.is_file())]
    return entries


def add_file(archive: zipfile.ZipFile, entry: Entry) -> None:
    """Write a file with a fixed timestamp and mode, so the zip bytes depend on the content alone, never on the
    mtime or permissions of the staging tree."""
    info = fixed_info(entry.name)
    info.compress_level = LEVEL
    info.file_size = entry.path.stat().st_size
    with entry.path.open("rb") as source, archive.open(info, "w") as sink:
        shutil.copyfileobj(source, sink, 1 << 20)


def write_parts(entries: list[Entry], out_dir: Path, stem: str, notices: list[Entry],
                cap: int = PART_CAP, first_reserve: int = FIRST_PART_RESERVE, jobs: int | None = None,
                volatile: Callable[[str], bool] | None = None, notice_parts: str = "all"
                ) -> tuple[list[Path], dict[str, int]]:
    """Pack entries into stem-ptN.zip; returns the paths and compressed sizes.

    Default: the licence notices ride in every part and part 1 keeps room for the guides. With `volatile` (a name
    predicate) the stable entries are planned first into the leading parts and every volatile entry, the notices and
    the guides land together in the LAST part with whatever stable remainder fits, so the earlier parts are final once
    the inputs are frozen. notice_parts is "all" (the release gate wants the licence files in every zip), "last" or "none"."""
    taken = {e.name.casefold() for e in notices}
    entries = [e for e in entries if e.name.casefold() not in taken and not release_junk(e.name)]
    with concurrent.futures.ThreadPoolExecutor(jobs or os.cpu_count() or 4) as pool:
        sizes = list(pool.map(deflated_size, entries))
        notice_sizes = list(pool.map(deflated_size, notices))
    costs = [entry_cost(e.name, s) for e, s in zip(entries, sizes)]
    fixed = sum(entry_cost(e.name, s) for e, s in zip(notices, notice_sizes))
    if volatile is None:
        plan = plan_parts(costs, cap, fixed_each=fixed if notice_parts == "all" else 0, fixed_first=first_reserve)
    else:
        flat = [i for i, e in enumerate(entries) if volatile(e.name)]
        flat_set = set(flat)
        stable = [i for i in range(len(entries)) if i not in flat_set]
        flagged_cost = sum(costs[i] for i in flat if entries[i].name.casefold().startswith(STABLE_ROOTS))
        plan = [[stable[j] for j in part] for part in
                plan_split([costs[i] for i in stable], VOLATILE_RESERVE + flagged_cost, cap,
                           fixed_each=fixed if notice_parts == "all" else 0)]
        plan[-1] = sorted(plan[-1] + flat)
        last_cost = sum(costs[i] for i in plan[-1]) + first_reserve + (fixed if notice_parts != "none" else 0)
        if last_cost > cap:
            raise ValueError(f"the last part needs {last_cost} bytes for the volatile entries, over the cap {cap}")

    def notice_in(number: int) -> bool:
        return notice_parts == "all" or (notice_parts == "last" and number == len(plan))

    out_dir.mkdir(parents=True, exist_ok=True)
    paths, stored = [], {}
    for number, indexes in enumerate(plan, 1):
        path = out_dir / part_name(stem, number)
        with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=LEVEL) as archive:
            for entry in (notices if notice_in(number) else []) + [entries[i] for i in indexes]:
                if entry.data is None:
                    add_file(archive, entry)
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


def pack_base(stage: Path, out_dir: Path, flagged: tuple[str, ...] | None = None) -> list[Path]:
    """The base game: frozen data and paks first, the still-changing engine files together in the last part."""
    # data/tree_maker is one pack the asset guard verifies per zip against its manifest, so it lives whole in the last part.
    flagged = (flagged_from_env() if flagged is None else flagged) + tuple(LATE_DATA) + (TREE_MAKER_GLOB,)
    entries = base_entries(stage)   # validated before write_parts touches the output: a bad stage must not replace a release
    if not (stage / "engine").is_dir() or not any(e.name == "mc2.exe" for e in entries):
        raise ValueError(f"stage {stage} has no engine/mc2.exe; refusing to overwrite {out_dir}")
    paths, _ = write_parts(entries, out_dir, BASE_STEM, notice_entries(),
                           volatile=lambda name: is_volatile(name, flagged))
    return paths


GUIDES = ("INSTALL.txt", "RELEASE_README.md")


def append_guides(out_dir: Path, repo: Path = REPO) -> None:
    """Add the player guides to the last base part. They quote every part's size, part 1's included, so the text is rendered again
    against the part that holds it until it stops changing."""
    sys.path.insert(0, str(repo / "scripts"))
    from test_release_zip_install import write_install_guide
    parts = sorted(out_dir.glob(f"{BASE_STEM}-pt*.zip"), key=lambda p: int(p.stem.rsplit("pt", 1)[1]))
    part1 = parts[-1]   # the last base part carries the guides with the other volatile files
    pristine = out_dir / f"{part1.stem}.base"   # not *.zip: the guide renderer scans the directory's zips
    shutil.move(part1, pristine)

    def render() -> dict[str, bytes]:
        texts = {}
        with tempfile.TemporaryDirectory(prefix="mc2-guides-") as scratch:
            for name in GUIDES:
                write_install_guide(out_dir, repo / "release" / name, Path(scratch) / name)
                texts[name] = (Path(scratch) / name).read_bytes()
        return texts

    done = False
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
                done = True
                return
            texts = final
        raise RuntimeError("the player guides did not settle on part sizes")
    finally:
        if done:
            pristine.unlink()
        else:   # the pristine copy is the only intact original: put it back, never delete it
            os.replace(pristine, part1)


def file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def write_sums(out_dir: Path) -> Path:
    lines = []
    for path in sorted([*out_dir.glob("*.zip"), *out_dir.glob("*.tar.gz")]):
        lines.append(f"{file_sha256(path)} *{path.name}\n")
    target = out_dir / "SHA256SUMS.txt"
    target.write_text("".join(lines), encoding="utf-8", newline="\n")
    return target


def archive_symbols(engine: Path, build: Path, out: Path, crashes: Path, sha: str) -> None:
    out = out.resolve()
    game = build / "mc2.exe"
    launcher = build / "out/tools/editor_launcher/Mission Editor Launcher.exe"
    files = [engine / "mc2.exe"]
    for exe, staged in ((game, files[0]), (launcher, engine / "Mission Editor.exe")):
        pdb = exe.with_suffix(".pdb")
        if not pdb.is_file() or not pdb.stat().st_size:
            raise ValueError(f"missing or empty PDB: {pdb}")
        # Linker outputs are written together. Compare the original pair, since staging changes mtimes.
        if abs(pdb.stat().st_mtime - exe.stat().st_mtime) > 10:
            raise ValueError(f"PDB timestamp does not match {exe}: {pdb}")
        if staged is not None and file_sha256(exe) != file_sha256(staged):
            raise ValueError(f"staged executable {staged} does not match symbol build {exe}")
        files.append(pdb)
    for folder in (crashes / f"release-{out.name}-{sha[:8]}", out.with_name(out.name + "-symbols")):
        folder.mkdir(parents=True, exist_ok=True)
        lines = []
        for source in files:
            # The crash archive keeps the FULL pdb; the folder shipped beside the zips carries the public-symbols-only one (link
            # /PDBSTRIPPED, same GUID+age) under the same name, when the build made it.
            stripped = source.with_name(source.stem.replace(" ", "") + ".stripped.pdb")
            if source.suffix == ".pdb" and folder.name.endswith("-symbols") and stripped.is_file():
                dst = folder / source.name
                shutil.copy2(stripped, dst)
                copied = dst
            else:
                copied = Path(shutil.copy2(source, folder))
            lines.append(f"{file_sha256(copied)} *{copied.name}\n")
        (folder / "SHA256SUMS.txt").write_text("".join(lines), encoding="utf-8", newline="\n")
        print(f"[symbols] archived {folder}")
    # Symbol store (tools/symstore.py): keyed by PDB GUID+age so any dump from this release symbolizes; pinned, never pruned.
    store = Path(__file__).resolve().parent.parent / "tools"
    sys.path.insert(0, str(store))
    try:
        import symstore
        for exe in (game,):
            symstore.archive(str(exe), str(exe.with_suffix(".pdb")), sha=sha, pin=True)
    except (SystemExit, Exception) as exc:  # the crash folder above already holds the full pdbs
        print(f"[symbols] WARNING: symbol store archive failed: {exc}", flush=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="cmd", required=True)
    base = sub.add_parser("base")
    base.add_argument("--stage", type=Path, required=True)
    base.add_argument("--out", type=Path, required=True)
    base.add_argument("--volatile", action="append", default=[], metavar="GLOB",
                      help=f"a data file or pak that still changes (repeatable; also ${VOLATILE_ENV}, comma separated)")
    guides = sub.add_parser("guides")
    guides.add_argument("--out", type=Path, required=True)
    sums = sub.add_parser("sums")
    sums.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.cmd == "base":
        for path in pack_base(args.stage, args.out, flagged_from_env() + tuple(args.volatile)):
            print(f"[base] {path.name} {path.stat().st_size}", flush=True)
    elif args.cmd == "guides":
        append_guides(args.out)
    else:
        print(write_sums(args.out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
