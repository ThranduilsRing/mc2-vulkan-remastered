#!/usr/bin/env python3
"""lane_liveness - flag a claimed lane slot that shows no sign of life for N hours.

WHY (retrospective-week L04, ~22 lane-hours): lanes died (session break, hung runner, never started) while the registry still counted
them as running, and nobody noticed until a tick found no recent file. A claimed slot is ALIVE when any of these changed within
--hours: its newest commit, its scratch dir (<scratch root>/<slot>*), its Ninja build log, or its `.lane-heartbeat` file (a lane may `touch` it
during long silent work). A claim younger than --hours is never flagged.

  py -3 tools/lane_liveness.py [--hours 3]      exit 0 = every claimed slot alive, 1 = at least one DEAD line printed
"""
from __future__ import annotations

import argparse
import glob
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import lane_slot  # noqa: E402

HEARTBEAT = ".lane-heartbeat"
#: Ninja build logs a running build appends to (the warm build and the lane's own).
BUILD_LOGS = ("build64-ninja/.ninja_log", "build64-ninja/.ninja_deps")


def _mtime(path: str) -> float:
    try:
        return os.stat(path).st_mtime
    except OSError:
        return 0.0


def newest_activity(slot: str, commit_time: float, scratch_root: str) -> tuple[float, str]:
    """(epoch, which signal) of the slot's most recent sign of life; (0, "none") when there is none."""
    name = os.path.basename(slot.rstrip("/\\"))
    scratch = [(_mtime(d), "scratch") for d in glob.glob(os.path.join(scratch_root, name + "*"))]
    logs = [(_mtime(os.path.join(slot, p)), "build log") for p in BUILD_LOGS]
    signals = [(commit_time, "commit"), (_mtime(os.path.join(slot, HEARTBEAT)), "heartbeat"), *scratch, *logs]
    return max(signals, key=lambda s: s[0])


def dead_lanes(claimed: dict, hours: float, now: float, scratch_root: str, commit_time_of) -> list[str]:
    """One report line per claimed slot silent for `hours` or more. claimed = {worktree: (lane, claim_age_secs)}."""
    out = []
    for slot, (lane, claim_age) in sorted(claimed.items()):
        if claim_age is not None and claim_age < hours * 3600:
            continue
        when, what = newest_activity(slot, commit_time_of(slot), scratch_root)
        idle = now - when
        if idle >= hours * 3600:
            seen = f"last sign of life {lane_slot.fmt_age(int(idle))} ago ({what})" if when else "no sign of life at all"
            out.append(f"DEAD {lane} in {slot}: claimed {lane_slot.fmt_age(claim_age)} ago, {seen}")
    return out


def _commit_time(slot: str) -> float:
    rc, out, _ = lane_slot.git(slot, "log", "-1", "--format=%ct")
    return float(out) if rc == 0 and out.isdigit() else 0.0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="flag claimed lane slots with no commit, scratch, build-log or heartbeat activity")
    ap.add_argument("--hours", type=float, default=3.0, help="silence that counts as dead (default 3)")
    args = ap.parse_args(argv)
    lines = dead_lanes(lane_slot.claims(), args.hours, time.time(), lane_slot.SCRATCH, _commit_time)
    for line in lines:
        print(line)
    if not lines:
        print(f"lane_liveness: every claimed slot shows activity within {args.hours:g} h")
    return 1 if lines else 0


if __name__ == "__main__":
    sys.exit(main())
