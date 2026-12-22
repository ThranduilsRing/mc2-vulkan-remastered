# scripts/smoke_lib/install_seal.py
"""A cheap stamp of an install, so run_smoke can check it BEFORE it waits for the graphics card (launch queue slice 2).

WHY: the install checks (deploy coherence, shader BOM, asset parity, staleness) take 16-24 s and used to run while the run held the host game
lease. run_smoke now stamps the install, checks it, waits for the card, and stamps again under the folder lock: the same stamp means the
checks still hold, a different one means they run again under the card, as before. A third stamp after the game shows a change DURING the run
(outcome VOID: the verdict belongs to no install).

THE STAMP: sha256 of the exe, the deploy manifest, the deploy inputs and options.cfg; size and mtime of every manifest file, of every other file
under data/ and mods/, and of prefs.cfg, system.cfg and the *.fst archives; and the text of the deploy-in-progress marker. It leaves out what a
run itself writes (RUN_DIRS, RUN_FILES, COOKED).
It never says "same" by accident: a missing file is recorded as missing, and take() returns None when the stamp itself failed, which equals
nothing (see same()).
Sizes and times come from the directory listings (0.1-0.3 s; one os.stat per file takes 2-6 s on a full PC). A listing does not show a write
that came through a hard link in ANOTHER install; no folder lock covers that either (scripts/check-hardlink-isolation.py does).
"""
from __future__ import annotations

import csv
import hashlib
import json
import os
import shutil
import time
from pathlib import Path
from typing import Iterable, List, Optional

MANIFEST = ".deployed_manifest.csv"
MARKER = ".deploy_in_progress"            # scripts/deploy_coherence_gate.py MARKER_NAME (a test holds them equal)
HASHED = (MANIFEST, ".deploy-inputs.json", "options.cfg")
RUN_DIRS = frozenset({"cache", "debug_state", "crashes", "savegame", "logs"})
RUN_FILES = frozenset({".modindex-cache", ".campaign-auto.json"})   # the game rebuilds the first, the front end writes the second
COOKED = (("data/textures/", (".txm", ".lst")), ("data/tgl/", (".cookstamp",)))   # the game cooks these; one the deploy listed still counts
SETTINGS = ("options.cfg", "prefs.cfg")   # the game writes a missing one at its start, and its options page saves both
TRIES = 3                                 # a virus scanner or an indexer can hold a file for a moment
DISK_FLOOR = 2 * 2**30                   # the floor deploy_payload uses; a run writes logs, a save and at worst a crash dump


def _sha256(path: str) -> Optional[str]:
    h = hashlib.sha256()
    try:
        with open(path, "rb") as f:
            while chunk := f.read(1 << 20):
                h.update(chunk)
    except FileNotFoundError:
        return None
    return h.hexdigest()


def _written_by_a_run(rel: str) -> bool:
    """`rel` is lower case. The run folders count at the top of the install and at the top of one mod."""
    parts = rel.split("/")
    return parts[-1] in RUN_FILES or parts[0] in RUN_DIRS or (parts[0] == "mods" and len(parts) > 3 and parts[2] in RUN_DIRS)


def _is_content(rel: str) -> bool:
    """A file the game reads although the deploy manifest does not list it. `rel` is lower case."""
    if "/" not in rel:
        return rel in ("prefs.cfg", "system.cfg") or rel.endswith(".fst")
    return rel.startswith(("data/", "mods/")) and not any(rel.startswith(top) and rel.endswith(kinds) for top, kinds in COOKED)


def _manifest_files(root: str) -> List[str]:
    try:
        with open(os.path.join(root, MANIFEST), newline="", encoding="utf-8", errors="replace") as f:
            return [row[0].replace("\\", "/").lower() for row in list(csv.reader(f))[2:] if len(row) >= 3]
    except FileNotFoundError:
        return []


def _listing(root: str, tops: Iterable[str]) -> dict:
    """{lower-case relative path: [size, mtime_ns]} of the files under the given top folders, and of the root itself. A folder that exists but
    cannot be read raises: an incomplete stamp must not pass for a whole one."""
    out: dict = {}
    stack = [("", False)] + [(top, True) for top in tops]
    while stack:
        rel, deep = stack.pop()
        try:
            entries = os.scandir(os.path.join(root, rel))
        except (FileNotFoundError, NotADirectoryError):
            continue
        with entries:
            for e in entries:
                name = f"{rel}/{e.name}" if rel else e.name
                if e.is_dir(follow_symlinks=False):
                    if deep:
                        stack.append((name, True))
                    continue
                try:
                    st = e.stat()
                except FileNotFoundError:      # deleted between the listing and the look: then it is missing
                    continue
                out[name.lower()] = [st.st_size, st.st_mtime_ns]
    return out


def _take(root: str, exe_name: str) -> dict:
    try:
        marker = Path(root, MARKER).read_text(encoding="utf-8", errors="replace")
    except FileNotFoundError:
        marker = None
    hashes = {name: _sha256(os.path.join(root, name)) for name in (exe_name, *HASHED)}
    wanted = _manifest_files(root)
    found = _listing(root, {rel.split("/", 1)[0] for rel in wanted if "/" in rel} | {"data", "mods"})
    rels = {rel for rel in (*wanted, *(r for r in found if _is_content(r))) if not _written_by_a_run(rel)}
    return {"marker": marker, "hashes": hashes, "files": {rel: found.get(rel, "missing") for rel in rels - {n.lower() for n in hashes}}}


def take(install, exe_name: str = "mc2.exe") -> Optional[dict]:
    """The stamp of `install` now, or None when it could not be taken."""
    for attempt in range(TRIES):
        if attempt:
            time.sleep(0.3)
        try:
            return _take(str(install), exe_name)
        except (OSError, ValueError, csv.Error):
            continue
    return None


def same(a: Optional[dict], b: Optional[dict]) -> bool:
    return a is not None and a == b


def changes(before: Optional[dict], after: Optional[dict]) -> List[str]:
    """What differs, for the log line: the marker and the hashed files first."""
    if before is None or after is None:
        return ["the stamp could not be taken"]
    out = ["a deploy started or ended"] if before["marker"] != after["marker"] else []
    for part in ("hashes", "files"):
        a, b = before[part], after[part]
        out += sorted(rel for rel in a.keys() | b.keys() if a.get(rel) != b.get(rel))
    return out


def foreign_changes(before: Optional[dict], after: Optional[dict], menus: bool = False) -> List[str]:
    """changes() without what the run did to the SETTINGS itself: the game writes a missing one, and a run through the menus may save them."""
    out = changes(before, after)
    if before is None or after is None:
        return out
    had = {**before["files"], **before["hashes"]}
    return [rel for rel in out if rel not in SETTINGS or not (menus or had.get(rel) in (None, "missing"))]


def describe(changed: List[str], limit: int = 6) -> str:
    return ", ".join(changed[:limit]) + (f" and {len(changed) - limit} more" if len(changed) > limit else "")


def seal_id(seal: Optional[dict]) -> Optional[str]:
    """A short name of a stamp for the launch history."""
    return hashlib.sha256(json.dumps(seal, sort_keys=True).encode("utf-8")).hexdigest()[:16] if seal else None


# One check for a list of runs (tools/pc_run.py, 12-22): the checks take 23 s at the median and 71 s at the 90th percentile per run [launch-history], and
# in a list of games on one install every run repeated them.
CHECKED_ENV = "MC2_CHECKED_INSTALL"   # a file the list's owner names; the first run whose checks pass writes there what they hold for


def check_key(seal: dict, *others) -> str:
    """Name of everything a verdict of the install checks depends on: the stamp and what the caller adds (HEAD, switches)."""
    return hashlib.sha256(json.dumps([seal, *others], sort_keys=True).encode("utf-8")).hexdigest()


def recall_check(key: Optional[str]) -> Optional[dict]:
    """The earlier passed check with the same key, or None."""
    try:
        first = json.loads(Path(os.environ[CHECKED_ENV]).read_text(encoding="utf-8"))
        return first if key and first["key"] == key else None
    except (OSError, ValueError, KeyError, TypeError):
        return None


def remember_check(key: Optional[str]) -> None:
    if key and os.environ.get(CHECKED_ENV):
        try:
            Path(os.environ[CHECKED_ENV]).write_text(json.dumps({"key": key, "pid": os.getpid(), "at": time.strftime("%H:%M:%S")}), encoding="utf-8")
        except OSError:   # the next run checks for itself
            pass


def disk_refusal(folders: Iterable, floor: int = DISK_FLOOR, usage=shutil.disk_usage) -> str:
    """'' or why no run may start: a drive a run writes to is nearly full. An unreadable drive passes (the run itself then says what is wrong).
    The words "not enough space on the disk" are what merge_gate.INFRA_RE reads as the environment's fault, never a branch's."""
    for folder in folders:
        probe = Path(folder)
        while not probe.exists() and probe != probe.parent:
            probe = probe.parent
        try:
            free = usage(str(probe)).free
        except OSError:
            continue
        if free < floor:
            return f"not enough space on the disk: {probe.anchor or probe} has {free / 2**30:.1f} GB free, a game run needs {floor / 2**30:.0f} GB"
    return ""
