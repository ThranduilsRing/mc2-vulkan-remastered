#!/usr/bin/env python3
"""lane_bg.py: record a lane's own background wait/poll helpers, and end exactly those at slot release.

WHY: finished lanes left 85 background tasks, 21 orphan pollers and 9 duplicate watchers running (THROUGHPUT-REVIEW 2026-12-09, Q6311).
Nothing recorded whose they were, so nothing could end them safely. Here every helper a lane starts for its wait/poll scripts is
recorded under the slot's scratch root, and `lane_slot release` ends those pids and nothing else.

Safety (check-background-launch RULE 13b): a kill is per recorded pid, never per image name. A record is honoured only while
  - the pid is alive AND its creation time still matches the record (a reused pid is someone else's process), AND
  - its command line names a scratch root (.../mc2-tmp), the lane's own wait/poll script location.
Anything else is reported "not touched" and its record dropped.

  py -3 tools/lane_bg.py spawn <slot> [--label L] -- <cmd...>   # start a helper and record it
  py -3 tools/lane_bg.py register <slot> <pid> [--label L]      # record a helper that already runs
  py -3 tools/lane_bg.py list <slot>
  py -3 tools/lane_bg.py reap <slot> [--dry-run]
"""
from __future__ import annotations

import argparse
import json
import os
import sys
import time
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "scripts"))
import proc  # noqa: E402
from smoke_lib.paths import SCRATCH_ROOT  # noqa: E402

CREATE_TIME_TOLERANCE_S = 2.0
SCRATCH_MARK = "mc2-tmp"


def slot_name(arg) -> str:
    import re  # noqa: PLC0415
    m = re.fullmatch(r"(?:mc2-)?(?:slot)?0*(\d{1,2})", str(arg).replace("\\", "/").rstrip("/").split("/")[-1], re.I)
    if not m:
        raise ValueError(f"not a slot: {arg}")
    return f"slot{int(m.group(1)):02d}"


def record_dir(slot, root=None) -> Path:
    return Path(root or SCRATCH_ROOT) / slot_name(slot) / ".bg_pids"


def _create_time(pid: int):
    try:
        return float(proc._psutil().Process(pid).create_time())
    except Exception:  # noqa: BLE001 -- gone or unreadable
        return None


def register(slot, pid: int, label: str = "", root=None) -> Path:
    created = _create_time(pid)
    if created is None:
        raise ValueError(f"pid {pid} is not running; nothing to record")
    d = record_dir(slot, root)
    d.mkdir(parents=True, exist_ok=True)
    path = d / f"{pid}.json"
    path.write_text(json.dumps({"pid": pid, "create_time": created, "label": label, "recorded": time.time()}), encoding="utf-8")
    return path


def records(slot, root=None) -> list:
    out = []
    d = record_dir(slot, root)
    for path in sorted(d.glob("*.json")) if d.is_dir() else []:
        try:
            rec = json.loads(path.read_text(encoding="utf-8"))
            out.append({**rec, "_path": path})
        except (OSError, ValueError):
            path.unlink(missing_ok=True)
    return out


def _is_ours(rec) -> tuple[bool, str]:
    """(alive and still the recorded process, why not)."""
    try:
        p = proc._psutil().Process(int(rec["pid"]))
    except Exception:  # noqa: BLE001
        return False, "already gone"
    try:
        if abs(float(p.create_time()) - float(rec["create_time"])) > CREATE_TIME_TOLERANCE_S:
            return False, "pid reused by another process"
    except Exception:  # noqa: BLE001
        return False, "unreadable"
    if SCRATCH_MARK not in proc.command_line(p).replace("\\", "/").casefold():
        return False, f"command line does not name {SCRATCH_MARK}"
    return True, ""


def reap(slot, apply=True, root=None) -> list:
    """End the slot's recorded helpers. -> [(pid, label, verdict)]; verdict is 'killed' / 'would kill' / 'not touched: why'."""
    out = []
    for rec in records(slot, root):
        ours, why = _is_ours(rec)
        if ours:
            if apply:
                proc.kill_tree(int(rec["pid"]))
            verdict = "killed" if apply else "would kill"
        else:
            verdict = f"not touched: {why}"
        out.append((rec["pid"], rec.get("label", ""), verdict))
        if apply:
            rec["_path"].unlink(missing_ok=True)
    return out


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("spawn", "register", "list", "reap"):
        s = sub.add_parser(name)
        s.add_argument("slot")
        if name == "register":
            s.add_argument("pid", type=int)
        if name in ("spawn", "register"):
            s.add_argument("--label", default="")
        if name == "reap":
            s.add_argument("--dry-run", action="store_true")
        if name == "spawn":
            s.add_argument("argv", nargs=argparse.REMAINDER)
    a = ap.parse_args(argv)
    if a.cmd == "spawn":
        cmd = [x for x in a.argv if x != "--"]
        if not cmd:
            ap.error("give the helper command after --")
        p = proc.spawn(cmd, redirected=False)  # background-launch: allow a lane's own wait/poll helper, recorded for release
        register(a.slot, p.pid, a.label)
        print(f"started pid {p.pid}")
    elif a.cmd == "register":
        print(register(a.slot, a.pid, a.label))
    elif a.cmd == "list":
        for rec in records(a.slot):
            print(f"pid {rec['pid']} {rec.get('label', '')} {'ours' if _is_ours(rec)[0] else 'not running/not ours'}")
    else:
        for pid, label, verdict in reap(a.slot, apply=not a.dry_run):
            print(f"[lane_bg] pid {pid} {label}: {verdict}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
