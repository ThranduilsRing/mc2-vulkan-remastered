#!/usr/bin/env python3
"""wait_job.py -- block on a log or condition, print ONE result line, return before any tool timeout.

WHY: a subagent may not use sleep loops or Monitor (hooks deny them), and a single foreground call must return before the tool
timeout. This polls internally for at most --timeout seconds (hard cap 540) and says whether the job is done, failed, or still
running, so the caller re-runs it until it is not WAITING. It writes nothing and kills nothing.

USAGE (conditions are OR-ed; the first to hold decides):
  py -3 scripts/wait_job.py --warm <tree-dir>                       # <tree>/warm.log: DONE on "[warm] done rc=0", FAILED on a non-zero rc
  py -3 scripts/wait_job.py --log build.log --done "rc=0" --fail "FAILED:|Traceback"
  py -3 scripts/wait_job.py --pid 1234                              # DONE when that process has exited
  py -3 scripts/wait_job.py --exists out.json                       # DONE when the file exists
  py -3 scripts/wait_job.py --tokens                                # DONE when no build is queued for the host pool
Exit codes: 0 DONE, 1 FAILED, 2 WAITING (timeout reached; run again), 3 usage error.
"""
from __future__ import annotations

import argparse
import os
import re
import sys
import time

MAX_WAIT_S = 540.0
WARM_DONE = r"\[warm\] done rc=0\b"
WARM_FAIL = r"\[warm\] done rc=(?!0\b)\d+|^Traceback|warm: (?:skipped|yielded|tracked changes|host busy)"


def pid_alive(pid: int) -> bool:
    if os.name == "nt":
        import ctypes
        kernel32 = ctypes.windll.kernel32
        handle = kernel32.OpenProcess(0x1000, False, pid)   # PROCESS_QUERY_LIMITED_INFORMATION
        if not handle:
            return False
        try:
            code = ctypes.c_ulong()
            return bool(kernel32.GetExitCodeProcess(handle, ctypes.byref(code))) and code.value == 259   # STILL_ACTIVE
        finally:
            kernel32.CloseHandle(handle)
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def read_tail(path: str, limit: int = 2_000_000) -> str:
    try:
        with open(path, "rb") as fh:
            fh.seek(0, os.SEEK_END)
            size = fh.tell()
            fh.seek(max(0, size - limit))
            return fh.read().decode("utf-8", "replace")
    except OSError:
        return ""


def check(args, now=None):
    """(verdict, detail) with verdict in DONE / FAILED / WAITING."""
    text = read_tail(args.log) if args.log else ""
    if args.log:
        if args.fail and (m := re.search(args.fail, text, re.M)):
            return "FAILED", f"{args.log}: {m.group(0).strip()[:160]}"
        if args.done and (m := re.search(args.done, text, re.M)):
            return "DONE", f"{args.log}: {m.group(0).strip()[:160]}"
    if args.exists and os.path.exists(args.exists):
        return "DONE", f"{args.exists} exists"
    if args.pid is not None and not pid_alive(args.pid):
        return "DONE", f"pid {args.pid} exited"
    if args.tokens:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import build_tokens
        snap = build_tokens.status()
        if not snap["waiters"]:
            return "DONE", f"no build queued (holders={len(snap['holders'])})"
    return "WAITING", "not yet"


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--log")
    parser.add_argument("--done", help="regex that means success when it appears in --log")
    parser.add_argument("--fail", help="regex that means failure when it appears in --log")
    parser.add_argument("--warm", metavar="TREE", help="shorthand for the warm.log of a build tree")
    parser.add_argument("--pid", type=int)
    parser.add_argument("--exists")
    parser.add_argument("--tokens", action="store_true")
    parser.add_argument("--timeout", type=float, default=MAX_WAIT_S, help=f"seconds to poll (capped at {MAX_WAIT_S:g})")
    parser.add_argument("--poll", type=float, default=5.0)
    args = parser.parse_args(argv)
    if args.warm:
        args.log = args.log or os.path.join(args.warm, "warm.log")
        args.done = args.done or WARM_DONE
        args.fail = args.fail or WARM_FAIL
    if not (args.log and (args.done or args.fail)) and args.pid is None and not args.exists and not args.tokens:
        parser.print_usage(sys.stderr)
        print("wait_job: name a condition: --warm, --log with --done/--fail, --pid, --exists or --tokens", file=sys.stderr)
        return 3
    timeout = max(0.0, min(args.timeout, MAX_WAIT_S))
    start = time.monotonic()
    while True:
        verdict, detail = check(args)
        if verdict != "WAITING":
            print(f"{verdict} after {time.monotonic() - start:.0f}s: {detail}", flush=True)
            return 0 if verdict == "DONE" else 1
        left = timeout - (time.monotonic() - start)
        if left <= 0:
            print(f"WAITING after {time.monotonic() - start:.0f}s: still running; run wait_job again with the same arguments", flush=True)
            return 2
        time.sleep(min(args.poll, left))


if __name__ == "__main__":
    sys.exit(main())
