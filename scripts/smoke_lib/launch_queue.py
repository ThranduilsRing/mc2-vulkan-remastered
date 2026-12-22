# scripts/smoke_lib/launch_queue.py
"""The launch queue's off switch and its history (A:/Games/mc2-ops/plans/launch-queue-1221/SPEC.md, sections 3 and 6).

OFF SWITCH: the file <ops>/LAUNCH-QUEUE-OFF, read at every launch. A word of PARTS in it turns off that part; a file without one (an empty
file) turns everything off. Off means the behaviour before the launch queue.
HISTORY: <ops>/state/launch-history.jsonl, one JSON row per hold of the card (and per run refused before it joined the line). A time nobody
observed is null, never a guess. Writing it never stops a run.
"""
from __future__ import annotations

import atexit
import json
import os
import re
import socket
import sys
import time
from pathlib import Path

try:
    from . import host_lease
except ImportError:                       # imported as a top-level module from scripts/
    import host_lease                     # type: ignore

PARTS = frozenset({"order", "history", "checks", "guard", "headless", "refuse", "wait"})
HISTORY_MAX = 5 * 2**20
FIELDS = ("id", "class", "lane", "sha", "exe_sha", "install", "seal", "tool", "host", "batch", "queued", "checked", "granted", "game_start",
          "ready", "game_exit", "released", "waited_behind", "outcome", "reason", "log", "rerun_of", "contended")
_warned = False


def ops_dir() -> Path:
    return Path(os.environ.get("MC2_OPS_DIR") or "A:/Games/mc2-ops")  # drive-path: ok the ops folder, as in host_lease.lease_hog_alarm


def part_on(part: str) -> bool:
    """False when LAUNCH-QUEUE-OFF turns `part` off. A file that is there but cannot be read turns everything off: the old behaviour is the safe one."""
    try:
        text = (ops_dir() / "LAUNCH-QUEUE-OFF").read_text(encoding="utf-8", errors="replace")
    except FileNotFoundError:
        return True
    except OSError:
        return False
    off = PARTS & set(re.findall(r"[a-z]+", text.lower()))
    return bool(off) and part not in off


def record(row: dict) -> None:
    """Append one row. A test (private lease file) writes only when it names its own MC2_OPS_DIR: the live history is never touched."""
    global _warned
    if not part_on("history") or (host_lease.redirected() and not os.environ.get("MC2_OPS_DIR")):
        return
    path = ops_dir() / "state" / "launch-history.jsonl"
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        if path.exists() and path.stat().st_size >= HISTORY_MAX:
            os.replace(path, path.with_name(f"launch-history-{time.strftime('%Y%m%d-%H%M%S')}.jsonl"))
        with path.open("ab") as f:        # one write in append mode: the rows of two runs never mix
            f.write((json.dumps({k: row.get(k) for k in FIELDS}, default=str) + "\n").encode("utf-8"))
    except OSError as exc:
        if not _warned:
            _warned = True
            print(f"[launch-queue] WARN: the launch history was not written ({exc}); the run goes on", file=sys.stderr, flush=True)


class Launch:
    """One hold of the card: its history row, written once by end(). A run that ends without saying how is UNCLEAR, never a pass."""

    def __init__(self, **known):
        now = round(time.time(), 1)
        merge = os.environ.get("MC2_IN_GATE") == "1" or os.environ.get("MC2_BOX_MERGE") == "1"
        self.row = {"id": f"{now:.0f}-{os.getpid()}", "class": os.environ.get("MC2_GAME_CLASS") or ("merge" if merge else "check"),
                    "host": socket.gethostname(), "batch": os.environ.get(host_lease.BATCH_ENV) or None, "queued": now, **known}
        self.open = True
        atexit.register(self.end, "UNCLEAR", "the run ended without a verdict")

    def note(self, **more) -> None:
        self.row.update({k: round(v, 1) if isinstance(v, float) else v for k, v in more.items()})

    def end(self, outcome: str, reason: str = "") -> None:
        if self.open:
            self.open = False
            record({**self.row, "outcome": outcome, "reason": reason[:300]})
