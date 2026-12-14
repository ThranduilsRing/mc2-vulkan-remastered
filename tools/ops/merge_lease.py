#!/usr/bin/env python3
"""merge_lease - the one exclusive lease that says "a merge session owns the integration slot" (state/merge.lease).

  py -3 tools/ops/merge_lease.py acquire --window merge-1214-1200 [--pid N]   exit 0 = you hold it, 1 = another live session holds it
  py -3 tools/ops/merge_lease.py release [--session ID]                       drop it (also done automatically by the dispatcher on a failed launch)
  py -3 tools/ops/merge_lease.py status                                       exit 0 = held by a live owner, 1 = free

Taken by the dispatcher BEFORE its eligibility checks and slot claim, and by a manually started merge session before it touches the queue;
ordinary integration admission (dispatch.decide) and `dispatch.py started` honor it. Content: session id, owner pid, the owner's process start time
(a reused pid has another start time: the owner is fenced), window, taken-at. The lease is FREE at once when: the file is gone, the owner pid is dead,
the pid's start time differs (fenced), the window's heartbeat (state/hb/<window>, which `lanes.py hb <window> done` removes) is gone after the owner
handed off, or it is older than LEASE_MAX_S. A stale lease is renamed away (atomic, one winner) before a new one is created with O_EXCL.
"""
from __future__ import annotations

import argparse
import json
import os
import sys
import time
import uuid
from pathlib import Path

OPS_DEFAULT = os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops")  # drive-path: ok
LEASE_MAX_S = 3 * 3600      # a merge that holds the lease longer than this is hung: fenced
HB_LIVE_S = 1800            # a pid-less (hand-started) session is alive while its heartbeat is younger than this (a 1000 s det run must not fence it)
HANDOFF_GRACE_S = 120       # a window's heartbeat file may be missing this long after the lease was taken (the agent writes the first one)


def lease_path(ops=OPS_DEFAULT) -> Path:
    return Path(ops) / "state" / "merge.lease"


def pid_start(pid: int) -> int | None:
    """Process creation time as an opaque integer (Windows FILETIME, Linux starttime ticks); None when the pid is gone or unreadable."""
    if pid <= 0:
        return None
    if os.name == "nt":
        import ctypes  # noqa: PLC0415
        from ctypes import wintypes  # noqa: PLC0415
        k = ctypes.windll.kernel32
        k.OpenProcess.restype = wintypes.HANDLE
        h = k.OpenProcess(0x1000, False, pid)
        if not h:
            return None
        try:
            c, e, kt, ut = (wintypes.FILETIME() for _ in range(4))
            code = wintypes.DWORD()
            if not k.GetExitCodeProcess(h, ctypes.byref(code)) or code.value != 259:
                return None
            if not k.GetProcessTimes(h, ctypes.byref(c), ctypes.byref(e), ctypes.byref(kt), ctypes.byref(ut)):
                return None
            return (c.dwHighDateTime << 32) | c.dwLowDateTime
        finally:
            k.CloseHandle(h)
    try:
        return int(Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[19])
    except (OSError, ValueError, IndexError):
        return None


def read(ops=OPS_DEFAULT) -> dict | None:
    try:
        d = json.loads(lease_path(ops).read_text(encoding="utf-8"))
        return d if isinstance(d, dict) else None
    except (OSError, ValueError):
        return None


def stale_reason(d: dict, ops=OPS_DEFAULT, now: float | None = None, start=pid_start) -> str:
    """'' when the lease's owner is live, else why it is free."""
    now = now or time.time()
    pid = d.get("pid")
    taken = float(d.get("at") or 0)
    if now - taken > LEASE_MAX_S:
        return f"held {int((now - taken) / 60)} min: hung, fenced"
    if pid is None:   # hand-started session (no stable pid): alive only while its window heartbeat is fresh
        hb = Path(ops) / "state" / "hb" / str(d.get("window") or "-")
        try:
            age = now - hb.stat().st_mtime
        except OSError:
            return "" if now - taken <= HANDOFF_GRACE_S else f"heartbeat {d.get('window')} is gone (done)"
        return "" if age <= HB_LIVE_S else f"heartbeat {d.get('window')} silent {int(age / 60)} min: fenced"
    if not isinstance(pid, int):
        return "bad owner pid"
    cur = start(pid)
    if cur is None:
        return f"owner pid {pid} is dead"
    if d.get("pid_start") is not None and cur != d["pid_start"]:
        return f"owner pid {pid} was reused (start time differs): fenced"
    win = d.get("window")
    if win and d.get("handed_off") and now - float(d.get("handoff_at") or taken) > HANDOFF_GRACE_S and not (Path(ops) / "state" / "hb" / win).exists():
        return f"heartbeat {win} is gone (done)"
    return ""


def held(ops=OPS_DEFAULT, now: float | None = None, start=pid_start) -> dict | None:
    """The live lease, or None (free, or stale)."""
    d = read(ops)
    return d if d is not None and not stale_reason(d, ops, now, start) else None


def acquire(ops=OPS_DEFAULT, window: str = "", pid: int | None = None, now: float | None = None, start=pid_start) -> tuple[bool, dict]:
    """`pid` None = governed by the window heartbeat. (True, lease) when this call now holds the lease; (False, current lease) when a live session holds it."""
    now = now or time.time()
    path = lease_path(ops)
    path.parent.mkdir(parents=True, exist_ok=True)
    mine = {"session": uuid.uuid4().hex[:12], "pid": pid, "pid_start": start(pid) if pid else None, "window": window, "at": now, "handed_off": False}
    for _ in range(3):
        try:
            fd = os.open(str(path), os.O_CREAT | os.O_EXCL | os.O_WRONLY)
        except FileExistsError:
            d = read(ops)
            if d is not None and not stale_reason(d, ops, now, start):
                return False, d
            try:   # stale or unreadable: exactly one contender wins the rename, then everyone retries the exclusive create
                os.rename(path, path.with_name(f"merge.lease.stale-{uuid.uuid4().hex[:8]}"))
            except OSError:
                pass
            continue
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(mine, f)
        return True, mine
    return False, read(ops) or {}


def handoff(ops, session: str, pid: int, window: str, now: float | None = None, start=pid_start) -> bool:
    """The dispatcher launched the merge agent: the lease's owner becomes that process. False when the lease is no longer this session's."""
    d = read(ops)
    if not d or d.get("session") != session:
        return False
    d.update(pid=pid, pid_start=start(pid), window=window, handed_off=True, handoff_at=now or time.time())
    tmp = lease_path(ops).with_name("merge.lease.tmp-" + session)
    tmp.write_text(json.dumps(d), encoding="utf-8")
    os.replace(tmp, lease_path(ops))
    return True


def release(ops=OPS_DEFAULT, session: str | None = None) -> bool:
    """Drop the lease (only this session's when `session` is given)."""
    d = read(ops)
    if d is None:
        return False
    if session and d.get("session") != session:
        return False
    try:
        lease_path(ops).unlink()
    except OSError:
        return False
    return True


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ops-dir", default=OPS_DEFAULT)
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("acquire")
    a.add_argument("--window", required=True)
    a.add_argument("--pid", type=int, help="owner pid; omit for a hand-started session (held while its window heartbeat is fresh)")
    r = sub.add_parser("release")
    r.add_argument("--session")
    sub.add_parser("status")
    args = ap.parse_args(argv)
    if args.cmd == "acquire":
        ok, d = acquire(args.ops_dir, args.window, args.pid)
        print(("merge lease acquired: " if ok else "merge lease HELD by another live session: ") + json.dumps(d))
        return 0 if ok else 1
    if args.cmd == "release":
        print("released" if release(args.ops_dir, args.session) else "nothing to release")
        return 0
    d = held(args.ops_dir)
    print(json.dumps(d) if d else "free")
    return 0 if d else 1


if __name__ == "__main__":
    sys.exit(main())
