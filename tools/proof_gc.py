#!/usr/bin/env python3
"""proof_gc: retention for E:/mc2-live/proofs plus the nightly symbol-store pack/prune (DISK-G-RCA-1211 fixes 2 and 4).

  py -3 tools/proof_gc.py            dry run (default): GB per category, nothing deleted
  py -3 tools/proof_gc.py --apply    delete

Categories (each reported in GB):
  part    dead `.<name>.part` partial downloads (box_run.copy_part leftovers) not written for > 1 h
  raw     raw png/tga/mci/dmp/tar/zip/gz scratch inside proof units whose newest file is older than --days (7)
Kept, always: logs, md/tsv/json/txt/csv, ack files, sheet/contact/montage images, any unit holding a KEEP marker file,
and any unit cited by an owner-facing artifact (owner-directives.md, plans/**, STATUS*.md, Look-decision notes under the ops dir).
A "unit" is a top-level dir of the proofs root; the containers box/ and pc-run/ are walked one level down.
Never touched: A:/mc2-cook-cache, installs, anything outside the proofs root.
When a citation file, a folder or the type of an entry cannot be read (or the ledger is missing or empty), --apply deletes nothing, names it
and exits 2.

proof_gc_launch(state_dir) is the claudewatch hook: at most once per 24 h (lease file proof-gc.until, written first) it starts a detached
`proof_gc.py --log <state>/proof-gc.log --apply --symbols` (sweep, then `symstore prune --days 7` and pack); the ~20 min scan never runs
inside the tick. A BLOCKED line of the last run is repeated in the next day's report. It never raises."""
from __future__ import annotations

import argparse
import os
import re
import stat
import sys
import time
from fnmatch import fnmatch
from pathlib import Path

PROOFS_ROOT = os.environ.get("MC2_PROOFS_ROOT", "E:/mc2-live/proofs")  # drive-path: ok
OPS_DIR = os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops")  # drive-path: ok
CONTAINERS = ("box", "pc-run")
RAW_EXT = {".png", ".tga", ".mci", ".dmp", ".mdmp", ".tar", ".zip", ".gz", ".bmp", ".dds"}
KEEP_NAME = re.compile(r"(sheet|contact|montage|summary|grid|compare|ack)", re.I)
PART_MIN_AGE_S = 3600
SYMBOL_PRUNE_DAYS = 7
DAILY_GAP_S = 24 * 3600
CITE_EXT = (".md", ".txt", ".tsv", ".json")
CITE_RE = re.compile(r"(?:mc2-proofs|mc2-live[/\\]proofs)[/\\]([^\s`\"'|)<>,;\]\[]+)")
GB = 2 ** 30


def _norm(rel: str) -> str:
    return rel.replace("\\", "/").strip("/").rstrip(".:*").lower()


def _is_link(st: os.stat_result) -> bool:
    """A symlink, or a Windows junction (any reparse point whose tag says that it stands for another path)."""
    return stat.S_ISLNK(st.st_mode) or bool(getattr(st, "st_reparse_tag", 0) & 0x20000000)


def entries(folder, unreadable: list, wanted=lambda name: True):
    """Yield (path, name, lstat, kind) for each entry of `folder` whose name is `wanted`; kind is "dir", "file" or "link".
    The ONE place that lists and classifies. os.walk, Path.glob, DirEntry.is_dir and os.path.isdir call an entry that they may not look at
    a file or absent, without a word; here a folder that cannot be listed and an entry that is none of the three go to `unreadable`."""
    try:
        with os.scandir(folder) as listing:
            names = sorted(e.name for e in listing if wanted(e.name))
    except OSError:
        unreadable.append(str(folder))
        return
    for name in names:
        path = os.path.join(folder, name)
        try:
            st = os.lstat(path)
        except OSError:
            unreadable.append(path)
            continue
        if _is_link(st):
            yield path, name, st, "link"
        elif stat.S_ISDIR(st.st_mode):
            yield path, name, st, "dir"
        elif stat.S_ISREG(st.st_mode):
            yield path, name, st, "file"
        else:
            unreadable.append(path)


def cited_paths(ops_dir: str | os.PathLike = OPS_DIR, unreadable: list | None = None) -> set[str]:
    """Proof paths (relative to the proofs root, lowercased) cited by owner-facing artifacts.
    A ledger that is missing or empty, a missing plans/, every citation file or folder that cannot be read, every entry below the citation
    folders that cannot be classified (whatever its name) and every link that does not lead to a file go to `unreadable`: the citations
    are then incomplete."""
    ops = Path(ops_dir)
    unreadable = [] if unreadable is None else unreadable
    ledger = str(ops / "owner-directives.md")
    files, folders = [ledger], [str(ops / "plans")]

    def take(path, kind, citations):
        if kind == "link":
            try:
                kind = "file" if stat.S_ISREG(os.stat(path).st_mode) else kind
            except OSError:
                pass
        if kind == "dir":
            folders.append(path)
        elif kind == "link":
            unreadable.append(path)   # a linked folder is not entered (it may lead anywhere, or round in a circle)
        elif citations:
            files.append(path)

    for path, _name, _st, kind in entries(ops, unreadable, lambda name: fnmatch(name, "STATUS*.md") or fnmatch(name, "*ook*ecision*")):
        take(path, kind, True)
    for folder in folders:   # the list grows while it is read
        for path, name, _st, kind in entries(folder, unreadable):
            take(path, kind, os.path.splitext(name)[1].lower() in CITE_EXT)
    out: set[str] = set()
    for f in files:
        try:
            text = Path(f).read_text(encoding="utf-8", errors="replace")
        except OSError:
            unreadable.append(f)
            continue
        if f == ledger and not text.strip():
            unreadable.append(f)
        for m in CITE_RE.finditer(text):
            rel = _norm(m.group(1))
            if rel:
                out.add(rel)
    return out


def _is_cited(unit_rel: str, cites: set[str]) -> bool:
    u = unit_rel.lower()
    return any(c == u or c.startswith(u + "/") or u.startswith(c + "/") for c in cites)


def units(root: Path, unreadable: list):
    """Yield (relative path, absolute dir) for every proof unit; what cannot be listed or classified is appended to `unreadable`.
    A link is no unit: it leads out of the proofs root, where nothing may be deleted."""
    for path, name, _st, kind in entries(root, unreadable):
        if kind != "dir":
            continue
        if name in CONTAINERS:
            for sub, sub_name, _sub_st, sub_kind in entries(path, unreadable):
                if sub_kind == "dir":
                    yield f"{name}/{sub_name}", Path(sub)
        else:
            yield name, Path(path)


def walk_files(d: Path, unreadable: list | None = None):
    """Yield (path, name, lstat) of the files and links below `d` (links are not entered); what cannot be listed or classified is appended
    to `unreadable`."""
    unreadable = [] if unreadable is None else unreadable
    folders = [str(d)]
    for folder in folders:   # the list grows while it is read
        for path, name, st, kind in entries(folder, unreadable):
            if kind == "dir":
                folders.append(path)
            else:
                yield path, name, st


def sweep(root=PROOFS_ROOT, ops_dir=OPS_DIR, days: float = 7, apply: bool = False, now: float | None = None) -> dict:
    """Returns {'part': bytes, 'raw': bytes, 'kept_cited': n units, 'kept_marker': n, 'kept_young': n, 'files': n, 'deleted': [paths]}.
    'unread' lists the citation sources and the entries of the proofs root that could not be read or classified: with any, `apply` deletes
    nothing and the sweep only counts. Nothing is deleted in a unit that holds such an entry ('kept_unreadable'): it may be a KEEP marker or
    a young file. A link is never deleted and never followed."""
    now = time.time() if now is None else now
    root = Path(root)
    unread: list = []
    cites = cited_paths(ops_dir, unread)
    apply = apply and not unread
    res = {"unread": [str(p) for p in unread], "part": 0, "raw": 0, "part_files": 0, "raw_files": 0, "kept_cited": 0, "kept_marker": 0,
           "kept_young": 0, "kept_unreadable": 0, "units": 0, "deleted": [], "errors": 0, "kept_cited_gb": 0.0}
    cutoff = now - days * 86400

    def remove(fp: str) -> bool:
        if not apply:
            return True
        try:
            os.chmod(fp, 0o600)
            os.remove(fp)
            res["deleted"].append(fp)
            return True
        except OSError:
            res["errors"] += 1
            return False

    unlisted: list = []
    found = list(units(root, unlisted))   # the whole list before the first delete: an entry of the root that cannot be read stops them all
    if unlisted:
        apply = False
        res["unread"] += [str(p) for p in unlisted]
        res["errors"] += len(unlisted)
    for rel, d in found:
        res["units"] += 1
        hidden: list = []
        files = list(walk_files(d, hidden))
        if hidden:
            res["kept_unreadable"] += 1
            continue
        # dead partial downloads (whether or not the unit is cited: a .part is never a proof)
        for fp, n, st in files:
            if n.startswith(".") and n.endswith(".part") and now - st.st_mtime > PART_MIN_AGE_S and not _is_link(st):
                if remove(fp):
                    res["part"] += st.st_size
                    res["part_files"] += 1
        if not files:
            continue
        newest = max(st.st_mtime for _, _, st in files)
        if newest > cutoff:
            res["kept_young"] += 1
            continue
        if any(n.upper().startswith("KEEP") for _, n, _ in files):
            res["kept_marker"] += 1
            continue
        if _is_cited(rel, cites):
            res["kept_cited"] += 1
            res["kept_cited_gb"] += sum(st.st_size for fp, n, st in files if os.path.splitext(n)[1].lower() in RAW_EXT) / GB
            continue
        for fp, n, st in files:
            if n.endswith(".part") and n.startswith("."):
                continue  # counted above
            if os.path.splitext(n)[1].lower() in RAW_EXT and not KEEP_NAME.search(n) and st.st_size > 0 and not _is_link(st):
                if remove(fp):
                    res["raw"] += st.st_size
                    res["raw_files"] += 1
    return res


def format_report(res: dict, apply: bool) -> str:
    verb = "deleted" if apply else "would free"
    return (f"proof_gc {'APPLY' if apply else 'DRY-RUN'}: {res['units']} units; "
            f"{verb} part={res['part'] / GB:.2f} GB ({res['part_files']} files), raw={res['raw'] / GB:.2f} GB ({res['raw_files']} files), "
            f"total={(res['part'] + res['raw']) / GB:.2f} GB; kept: young={res['kept_young']} units, KEEP-marker={res['kept_marker']}, "
            f"cited={res['kept_cited']} (raw {res['kept_cited_gb']:.2f} GB protected), unreadable={res['kept_unreadable']}; errors={res['errors']}")


def _lease_held(lease: Path, now: float) -> bool:
    try:
        return now < float(lease.read_text().strip())
    except (OSError, ValueError):
        return False


def symbol_maintenance(symbol_root=None, days: int = SYMBOL_PRUNE_DAYS) -> str:
    """symstore pack (LZX cabs) then prune (pinned entries survive). Failures are reported, never raised."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    try:
        import symstore  # noqa: PLC0415
        root = symbol_root or symstore.DEFAULT_ROOT
        if not os.path.isdir(root):
            return f"symbols: {root} absent"
        before = _dir_bytes(root)
        symstore.prune(root, days)
        symstore.pack(root)
        return f"symbols {before / GB:.1f} -> {_dir_bytes(root) / GB:.1f} GB (prune {days} d, pack)"
    except (SystemExit, Exception) as ex:  # noqa: BLE001
        return f"symbols FAILED: {ex}"


def _dir_bytes(root) -> int:
    return sum(st.st_size for _, _, st in walk_files(Path(root)))


def _spawn_detached(argv):
    """Detached child (no console window, never waited on): the real sweep scan takes ~20 min and must not block a claudewatch tick."""
    import subprocess  # noqa: PLC0415
    root = Path(__file__).resolve().parent.parent
    sys.path.insert(0, str(root / "scripts"))
    import console_child  # noqa: PLC0415
    return console_child.run_console(subprocess.Popen, argv, cwd=str(root), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def proof_gc_launch(state_dir, now: float | None = None, spawn=None) -> str | None:
    """claudewatch daily hook. None when the 24 h lease is held, else a one-line report. The lease is written FIRST (a hang or crash never loops);
    the sweep (apply + symbols) runs as a detached background process so the tick never waits for it. Never raises."""
    now = time.time() if now is None else now
    lease = Path(state_dir) / "proof-gc.until"
    if _lease_held(lease, now):
        return None
    try:
        lease.parent.mkdir(parents=True, exist_ok=True)
        lease.write_text(str(int(now + DAILY_GAP_S)), encoding="utf-8")
    except OSError:
        return None
    log = lease.with_name("proof-gc.log")
    try:
        blocked = [ln for ln in log.read_text(encoding="utf-8", errors="replace").splitlines() if "BLOCKED" in ln]
    except OSError:
        blocked = []
    last = f"; last run: {blocked[-1][:300]}" if blocked else ""
    try:
        proc = (spawn or _spawn_detached)([sys.executable, str(Path(__file__).resolve()), "--log", str(log), "--apply", "--symbols"])
    except Exception as ex:  # noqa: BLE001
        return f"proof_gc could not start: {ex}{last}"
    return f"proof_gc started detached (pid {getattr(proc, 'pid', '?')}, apply + symbols){last}"


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--apply", action="store_true", help="delete (default is a dry run)")
    ap.add_argument("--dry-run", action="store_true", help="explicit dry run (the default)")
    ap.add_argument("--root", default=PROOFS_ROOT)
    ap.add_argument("--ops", default=OPS_DIR)
    ap.add_argument("--days", type=float, default=7)
    ap.add_argument("--symbols", action="store_true", help="also run symstore prune + pack (with --apply only)")
    ap.add_argument("--log", help="also write the report here (the daily run has no other output)")
    a = ap.parse_args(argv)
    apply = a.apply and not a.dry_run
    res = sweep(a.root, a.ops, a.days, apply)
    unread = res["unread"]
    lines = [format_report(res, apply and not unread)]
    if unread:
        lines.append(f"proof_gc {'BLOCKED: nothing deleted' if apply else 'NOTE: --apply would stop'}; cannot read {', '.join(unread)}")
    print("\n".join(lines))
    if a.log:
        Path(a.log).write_text("\n".join(lines) + "\n", encoding="utf-8")
    if unread and apply:
        return 2
    if apply and a.symbols:
        print(symbol_maintenance())
    return 0


if __name__ == "__main__":
    sys.exit(main())
