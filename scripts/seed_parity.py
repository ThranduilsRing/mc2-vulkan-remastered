#!/usr/bin/env python3
"""Lane-install data parity with the nifty install (v0.4).

A lane install built from D:/mc2-installs/_lean-seed carries the deploy payload and the stock archives, but the seed
used to leave out the pre-baked data the game reads from v0.4: the terrain transition cache (data/textures/*.txm, *.ktx2,
*.lst, *.burnin.jpg), the loose terrain overlay/mask art and the stock option files. Without them a lane regenerates the
transition textures at load (127 s on mc2_01, and the concrete/shore areas then differ from v0.4), so every lane A/B and
smoke look differed from v0.4 for data reasons, not code reasons.

PARITY below names the shared data. `--refresh-seed` copies it and the manifest-listed deploy payload from v0.4 (read only)
into the seed using atomic file replacement, and records a parity snapshot (SNAPSHOT_NAME, {relpath: sha256}) beside it.
`make-isolated-deploy.py` checks the SEED against its own snapshot BEFORE the build (`require_seed`), never against live v0.4,
so v0.4 drifting after a refresh does not block lanes. The merge-gate v0.4 deploy refreshes the seed and snapshot afterwards
(`after_v04_deploy`) or prints the exact command. Payload follows the deployed manifest; runtime-written dirs remain per-install.

  py -3 scripts/seed_parity.py --check D:/mc2-installs/<install>
  py -3 scripts/seed_parity.py --refresh-seed D:/mc2-installs/_lean-seed
"""
from __future__ import annotations

import argparse
import csv
import hashlib
import json
import os
import random
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import asset_parity
import console_child

PREFIX = "[SEED_PARITY]"
def default_ref() -> Path:
    return Path(os.environ.get("MC2_SEED_PARITY_REF", "A:/Games/mc2-opengl/mc2-win64-v0.4"))


DEFAULT_REF = default_ref()
SNAPSHOT_NAME = ".parity-snapshot.json"


from smoke_lib.paths import LANE_SEED_ROOT, LEAN_SEED_ROOT, seed_complete

def default_seed() -> Path:
    return Path(os.environ.get("MC2_LEAN_SEED", LEAN_SEED_ROOT))


def lane_seeds() -> list[Path]:
    """The lanes' own seed on the other drive, once it is there (smoke_lib/paths.py)."""
    return [Path(LANE_SEED_ROOT)] if not os.environ.get("MC2_LEAN_SEED") and seed_complete(LANE_SEED_ROOT) else []


# DRIVE-A 12-22: after every merge the refresh read v0.4 and the seed whole (the 7.1 GB of paks on both sides, the declared assets three times): 142 s
# at 125 to 178 MB/s on the drive every game and build uses; each lane install read the seed's 5.4 GB of parity data again. A hash is now believed
# while the file's full stamp is the one taken with it. Both tables lie in the seed; make-isolated-deploy re-stamps SEED_TABLE after its own links.
SEED_TABLE = ".seed-parity-verification.json"      # {relpath: {"stamp", "sha256"}} of the seed's files, the form of .lane-seed-verification.json
REF_TABLE = ".seed-reference-verification.json"    # the same for v0.4's files; v0.4 itself is only read
SAMPLE = 64                # so many random files are read whole whatever their receipts say: bytes that rot on the disk move no stamp
SAMPLE_MAX = 4 << 20


def _stamp(path) -> list:
    """[volume, inode, size, mtime, NTFS ChangeTime], as make-isolated-deploy.content_stamp writes it."""
    from kit_payload import HashReceipts
    size, mtime, birth, inode, *change = HashReceipts.stamp(path)
    return [os.stat(path).st_dev, inode, size, mtime, change[0] if change else birth]


def _table(path: Path) -> dict:
    try:
        rows = json.loads(path.read_text(encoding="utf-8"))
        return rows if isinstance(rows, dict) else {}
    except (OSError, ValueError):
        return {}


def _deploy_rows(install: Path) -> dict:
    """The hashes the deploy into `install` has just taken (.deploy-receipts.json), in this module's form."""
    root, out = ":" + os.path.abspath(install) + os.sep, {}
    for key, row in _table(install / ".deploy-receipts.json").items():
        if key.startswith(root) and isinstance(row, list) and len(row) == 6:
            size, mtime, _birth, inode, change, sha = row
            out[key[len(root):].replace(os.sep, "/").casefold()] = {"stamp": [None, inode, size, mtime, change], "sha256": sha}
    return out


class Digests:
    """sha256 of the files of one install. A row of `table` (own) or of `more` (other tools' rows) answers while the file's full stamp is unchanged; the
    exe, the shaders, a random sample and every file without a current row are read. `every_byte`: all are read."""

    def __init__(self, root: Path, table: Path, *more: dict, every_byte: bool = False):
        self.root, self.table, self.every_byte = root, table, every_byte
        self.own, self.more, self.used, self.read_bytes = _table(table), more, {}, 0

    def sample(self, rels) -> None:
        small = [rel for rel in rels if (self.root / rel).is_file() and (self.root / rel).stat().st_size <= SAMPLE_MAX]
        self.always = set(random.SystemRandom().sample(small, min(SAMPLE, len(small))))

    always: set = frozenset()

    def __call__(self, rel: str) -> str:
        path, key = self.root / rel, rel.casefold()
        if key in self.used:   # hashed or matched in this run
            return self.used[key]["sha256"]
        before = _stamp(path)
        if not (self.every_byte or rel in self.always or key.endswith(".exe") or key.startswith(("shaders/", "shaders_vk/"))):
            for rows in (self.own, *self.more):
                row = rows.get(key)
                if isinstance(row, dict) and row.get("stamp") in (before, [None, *before[1:]]):
                    self.used[key] = {"stamp": before, "sha256": row["sha256"]}
                    return row["sha256"]
        sha = _sha(path)
        self.read_bytes += before[2]
        if _stamp(path) == before:   # a lane linked or unlinked it meanwhile: the hash is good, but it gets no row
            self.used[key] = {"stamp": before, "sha256": sha}
        return sha

    def forget(self, rel: str) -> None:
        for rows in (self.used, self.own, *self.more):
            rows.pop(rel.casefold(), None)

    def save(self) -> None:
        from kit_payload import write_table
        if self.used and {**self.own, **self.used} != self.own:
            write_table(self.table, {**self.own, **self.used})


def seed_digests(seed: Path, every_byte: bool = False) -> Digests:
    return Digests(seed, seed / SEED_TABLE, _table(seed / ".lane-seed-verification.json"), every_byte=every_byte)

# options.cfg and launcher_env.json are per-install player state: a deploy never carries them from another install
# (install-equivalence), so a fresh install starts from the shipped defaults.
ROOT_FILES = ("system.cfg", "prefs.cfg", "minprefs.cfg", "orgprefs.cfg")
# (prefix, excluded subdirectories under it). Backups and the random-map picker art are never read by a mission.
TREES = (
    ("data/tgl/_aoktxtmp/", ()),
    ("data/textures/", ("_txm_cache_bak/", "txm_backup/", "random_maps/")),
    ("data/art/mechicons/", ()),
    ("saved_bookmarks/", ()),
)
SKIP_SUFFIXES = (".bak", ".orig", ".orig_normal", ".tmp", ".log")


def is_parity(rel: str) -> bool:
    """True when `rel` (install-relative, any case/slashes) is data a lane install must carry exactly as v0.4 does."""
    low = rel.replace("\\", "/").lstrip("/").casefold()
    if low.startswith("data/tgl/_aoktxtmp/"):
        return True  # Stock fingerprints count every workspace file, including temporary suffixes.
    if low in ROOT_FILES:
        return True
    if low.endswith(SKIP_SUFFIXES) or asset_parity.LEGACY_TXM.fullmatch(low):
        return False
    for prefix, excluded in TREES:
        if low.startswith(prefix):
            return not any(low.startswith(prefix + e) for e in excluded)
    return False


def declared_assets() -> dict[str, str]:
    """Use the tip's tracked declarations, never a working-copy allowlist."""
    root = Path(__file__).resolve().parents[1]
    tip = console_child.run_console(subprocess.check_output,
        ["git", "-C", str(root), "rev-parse", "HEAD"], text=True).strip()
    return asset_parity.intentional_changes(tip, root)


def reference_files(ref: Path, digest=None) -> dict[str, int]:
    """{relpath: size} of every parity file in the reference install. `digest` (a Digests of `ref`) may know a declared asset's hash."""
    out: dict[str, int] = {}
    for name in ROOT_FILES:
        p = ref / name
        if p.is_file():
            out[name] = p.stat().st_size
    for prefix, _ in TREES:
        base = ref / prefix.rstrip("/")
        for dirpath, _dirs, files in os.walk(base):
            for fn in files:
                p = Path(dirpath) / fn
                rel = p.relative_to(ref).as_posix()
                if is_parity(rel):
                    out[rel] = p.stat().st_size
    packed = asset_parity.packed_superseded(ref)   # a packed reference holds these inside its packs, not loose
    for rel, expected in declared_assets().items():
        path = ref / rel
        if not path.is_file() and rel in packed:
            continue
        if not path.is_file():
            raise SystemExit(f"{PREFIX} FAIL: missing declared asset {ref / rel}")
        if (digest(rel) if digest else _sha(path)) != expected:
            raise SystemExit(f"{PREFIX} FAIL: declared asset hash mismatch {ref / rel}")
        out[rel] = path.stat().st_size
    return out


def _sha(path: Path) -> str:
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def differing(install: Path, ref: Path, workers: int = 6, known=None) -> list[tuple[str, str]]:
    """(kind, relpath) of parity files missing from `install` or different from the reference (size, then sha256).
    `known`: (Digests of install, Digests of ref); without it every byte is read."""
    problems: list[tuple[str, str]] = []
    need_hash = []
    have, want = known or (lambda rel: _sha(install / rel), lambda rel: _sha(ref / rel))
    for rel, size in reference_files(ref, want if known else None).items():
        try:
            got = (install / rel).stat().st_size
        except OSError:
            problems.append(("missing", rel))
            continue
        if got != size:
            problems.append(("size", rel))
        else:
            need_hash.append(rel)

    def same(rel: str) -> bool:
        return have(rel) == want(rel)

    with ThreadPoolExecutor(workers) as pool:
        problems += [("content", rel) for rel, ok in zip(need_hash, pool.map(same, need_hash)) if not ok]
    return sorted(problems, key=lambda kr: kr[1])


def _atomic_copy(src: Path, dst: Path) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=dst.parent, suffix=".tmp", delete=False) as stream:
        tmp = Path(stream.name)
    try:
        shutil.copy2(src, tmp)
        os.replace(tmp, dst)
    finally:
        tmp.unlink(missing_ok=True)


def refresh_seed(seed: Path, ref: Path, dry_run: bool = False, every_byte: bool = True) -> int:
    """Refresh parity data and manifested payload; replace inodes, publishing the manifest last. every_byte=False (the refresh after a deploy into
    v0.4): files whose stamp is unchanged since their last hash are not read again (Digests)."""
    from kit_payload import contained_path

    seed, ref = seed.resolve(), ref.resolve()
    if seed == ref or seed in ref.parents or ref in seed.parents:
        raise SystemExit(f"{PREFIX} FAIL: seed and reference must be different trees ({seed} / {ref})")
    have = seed_digests(seed, every_byte)
    want = Digests(ref, seed / REF_TABLE, _deploy_rows(ref), every_byte=every_byte)
    for known in (have, want):
        known.sample(read_snapshot(seed) or {})
    todo = {rel for _kind, rel in differing(seed, ref, known=(have, want))}
    manifest = ref / ".deployed_manifest.csv"
    if manifest.is_file():
        with manifest.open(encoding="utf-8-sig", newline="") as stream:
            if next(csv.reader(stream), [])[:2] != ["manifest_version", "v1"]:
                raise SystemExit(f"{PREFIX} FAIL: unsupported payload manifest {manifest}")
            rows = list(csv.DictReader(stream))
        if not any(row["relpath"].casefold() == "mc2.exe" for row in rows):
            raise SystemExit(f"{PREFIX} FAIL: payload manifest missing mc2.exe")
        for row in rows:
            rel = row["relpath"]
            src, dst = contained_path(ref, rel), contained_path(seed, rel)
            if src.stat().st_size != int(row["bytes"]) or want(rel) != row["sha256"]:
                raise SystemExit(f"{PREFIX} FAIL: payload manifest mismatch {src}")
            if not dst.is_file() or dst.stat().st_size != src.stat().st_size or have(rel) != row["sha256"]:
                todo.add(rel)
    if ((ref / '.pack-inputs.json').is_file() and
            (not (seed / '.pack-inputs.json').is_file() or _sha(ref / '.pack-inputs.json') != _sha(seed / '.pack-inputs.json'))):
        todo.add('.pack-inputs.json')
    for rel in sorted(todo):
        if not dry_run:
            _atomic_copy(contained_path(ref, rel), contained_path(seed, rel))
            have.forget(rel)
            if have(rel) != want(rel):   # new bytes are read back once, here
                raise SystemExit(f"{PREFIX} FAIL: the copy of {rel} in the seed is not v0.4's file")
    print(f"{PREFIX} {'would copy' if dry_run else 'copied'} {len(todo)} parity/payload file(s) {ref} -> {seed}")
    if not dry_run:
        print(f"{PREFIX} snapshot: {write_snapshot(seed, digest=have)} parity file hash(es) recorded in {seed / SNAPSHOT_NAME}")
        if manifest.is_file():
            _atomic_copy(manifest, seed / manifest.name)
        have.save()
        want.save()
    print(f"{PREFIX} read {want.read_bytes / 1e9:.2f} GB of {ref} and {have.read_bytes / 1e9:.2f} GB of {seed}; the other files have the stamp of their last hash")
    return len(todo)


def write_snapshot(seed: Path, workers: int = 6, digest=None) -> int:
    """Record {relpath: sha256} of the seed's parity files (what a lane install must carry), atomically."""
    digest = digest or seed_digests(seed, every_byte=True)
    files = sorted(reference_files(seed, digest))
    with ThreadPoolExecutor(workers) as pool:
        hashes = dict(zip(files, pool.map(digest, files)))
    tmp = seed / (SNAPSHOT_NAME + ".tmp")
    tmp.write_text(json.dumps({"files": hashes}, sort_keys=True), encoding="utf-8")
    os.replace(tmp, seed / SNAPSHOT_NAME)
    return len(hashes)


def read_snapshot(seed: Path) -> dict[str, str] | None:
    try:
        return json.loads((seed / SNAPSHOT_NAME).read_text(encoding="utf-8"))["files"]
    except (OSError, ValueError, KeyError):
        return None


def snapshot_differing(install: Path, snapshot: dict[str, str], workers: int = 6, digest=None) -> list[tuple[str, str]]:
    """(kind, relpath) of snapshot files missing from `install` or with another sha256. `digest` (a Digests of `install`) may know the hash."""
    present = [rel for rel in snapshot if (install / rel).is_file()]
    have = set(present)
    problems = [("missing", rel) for rel in snapshot if rel not in have]
    with ThreadPoolExecutor(workers) as pool:
        problems += [("content", rel) for rel, got in zip(present, pool.map(digest or (lambda r: _sha(install / r)), present)) if got != snapshot[rel]]
    return sorted(problems, key=lambda kr: kr[1])


def refresh_command(seed: Path) -> str:
    return f"py -3 scripts/seed_parity.py --refresh-seed {Path(seed).as_posix()}"


def require_seed(seed: Path) -> None:
    """Pre-build check (SystemExit 3): the seed matches the parity snapshot recorded when it was last refreshed. Live v0.4 is not
    consulted. A seed with no snapshot (refreshed before snapshots existed) is checked against live v0.4, with the command to fix it."""
    seed = Path(seed)
    snapshot = read_snapshot(seed)
    if snapshot is None:
        print(f"{PREFIX} NOTE: {seed} has no {SNAPSHOT_NAME}; checking against live {default_ref()} (record one with: {refresh_command(seed)})")
        require_parity(seed, None)
        return
    digest = seed_digests(seed)
    digest.sample(snapshot)
    problems = [f"{kind} {rel}" for kind, rel in snapshot_differing(seed, snapshot, digest=digest)]
    digest.save()
    if problems:
        shown = "\n  ".join(problems[:20])
        raise SystemExit(f"{PREFIX} FAIL: {len(problems)} parity file(s) of seed {seed} differ from its own snapshot:\n  {shown}"
                         + ("\n  ..." if len(problems) > 20 else "") + f"\n  fix: {refresh_command(seed)}")
    print(f"{PREFIX} OK: seed {seed} matches its parity snapshot ({len(snapshot)} files, {digest.read_bytes / 1e9:.2f} GB read)")


def after_v04_deploy(target, seed: Path | None = None, ref: Path | None = None) -> bool:
    """After a deploy into v0.4: refresh the seed and the lanes' own seed (and their snapshots) from it, or print the exact command. True when all are."""
    ref = Path(ref) if ref else default_ref()
    seeds = [Path(seed)] if seed else [default_seed(), *lane_seeds()]
    if os.path.normcase(os.path.abspath(target)) != os.path.normcase(os.path.abspath(ref)):
        return False
    good = True
    for one in seeds:
        try:
            if not one.is_dir():
                raise OSError(f"seed {one} not found")
            refresh_seed(one, ref, every_byte=False)
        except (OSError, ValueError, SystemExit) as exc:
            print(f"{PREFIX} seed NOT refreshed after the v0.4 deploy ({exc}); run: {refresh_command(one)}")
            good = False
    return good


def require_parity(install: Path, ref: Path | None = None) -> None:
    """Fail (SystemExit 3) when a freshly built lane install's parity data differs from v0.4's."""
    ref = Path(ref) if ref else default_ref()
    if not ref.is_dir():
        print(f"{PREFIX} SKIPPED: reference {ref} not found")
        return
    problems = [f"{kind} {rel}" for kind, rel in differing(Path(install), ref)]
    if problems:
        shown = "\n  ".join(problems[:20])
        raise SystemExit(
            f"{PREFIX} FAIL: {len(problems)} data file(s) of {install} differ from {ref}:\n  {shown}"
            + ("\n  ..." if len(problems) > 20 else "")
            + f"\n  fix: py -3 scripts/seed_parity.py --refresh-seed D:/mc2-installs/_lean-seed, then rebuild the install")  # drive-path: ok PC path in user-facing help
    print(f"{PREFIX} OK: {install} matches {ref} for the shared data set")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ref", default=str(DEFAULT_REF), help="reference install (read only)")
    group = ap.add_mutually_exclusive_group(required=True)
    group.add_argument("--check", metavar="INSTALL")
    group.add_argument("--refresh-seed", metavar="SEED")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args(argv)
    ref = Path(args.ref)
    if args.check:
        require_parity(Path(args.check), ref)
    else:
        refresh_seed(Path(args.refresh_seed), ref, args.dry_run)
    return 0


if __name__ == "__main__":
    sys.exit(main())
