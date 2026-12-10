#!/usr/bin/env python3
"""main_red_alarm - after a push to main: prove the pushed tree is the tree that was gated, and flag main red or unverified.

WHY (retrospective-week L03/L12): reds reached main because nothing checked main after the push, and a merge diff once differed from the
diff the gate tested. Three checks, one record file (A:/Games/mc2-ops/state/main-verify.json, env MC2_MAIN_VERIFY_FILE):

  guard  --gated <sha> [--ref origin/main] [--remote]   the ref's tree must equal the gated tip's tree (the diff merged IS the diff gated);
                                                          --remote also needs `git ls-remote origin main` to equal the ref (the push landed)
  verify [-- <cmd> <args>...]                  run the cheapest gate on main's tip and record PASS/FAIL for that sha
  check  [--max-age-min 30]                             tick/nightly: RED when the tip's record is FAIL, UNVERIFIED when the tip has no
                                                          record and is older than --max-age-min; exit 0 = ok or still pending, 1 = flagged

Exit codes: 0 ok, 1 flagged, 2 usage/git error. Never pushes, merges or edits a branch.
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "scripts"))
import console_child  # noqa: E402

RECORD = os.environ.get("MC2_MAIN_VERIFY_FILE", "A:/Games/mc2-ops/state/main-verify.json")
DEFAULT_GATE = [sys.executable, "tools/lane_merge.py", "--lint", "origin/main"]


def git(root: str, *args: str, timeout: int = 120) -> tuple[int, str]:
    r = console_child.run_console(subprocess.run, ["git", "-C", root, *args], capture_output=True, text=True,
                                  stdin=subprocess.DEVNULL, timeout=timeout)
    return r.returncode, r.stdout.strip()


def rev(root: str, ref: str) -> str | None:
    rc, out = git(root, "rev-parse", "--verify", "-q", ref + "^{commit}")
    return out if rc == 0 else None


def tree_diff(root: str, gated: str, ref: str) -> list[str]:
    """Files whose content differs between the gated tip and the ref (empty = identical trees)."""
    rc, out = git(root, "diff", "--name-only", gated, ref)
    if rc:
        raise RuntimeError(f"git diff {gated} {ref} failed")
    return [p for p in out.splitlines() if p]


def guard(root: str, gated: str, ref: str, remote: bool = False) -> list[str]:
    """Problems found (empty = the pushed main is exactly what was gated)."""
    problems = []
    gsha, rsha = rev(root, gated), rev(root, ref)
    if not gsha or not rsha:
        return [f"cannot resolve {'gated ' + gated if not gsha else ref}"]
    changed = tree_diff(root, gsha, rsha)
    if changed:
        shown = ", ".join(changed[:8]) + (f" (+{len(changed) - 8} more)" if len(changed) > 8 else "")
        problems.append(f"{ref} {rsha[:9]} differs from the gated {gsha[:9]} in {len(changed)} file(s): {shown}")
    if remote:
        rc, out = git(root, "ls-remote", "origin", "main", timeout=60)
        remote_sha = out.split()[0] if rc == 0 and out else None
        if remote_sha != rsha:
            problems.append(f"origin main is {str(remote_sha)[:9]} but {ref} is {rsha[:9]}: the push did not land or the ref is stale")
    return problems


def load(path: str = RECORD) -> dict:
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def record(sha: str, status: str, note: str = "", path: str = RECORD) -> None:
    data = load(path)
    data[sha] = {"status": status, "when": time.time(), "note": note}
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=1)
    os.replace(tmp, path)


def state_of(tip: str, commit_time: float, data: dict, now: float, max_age_min: float) -> tuple[str, str]:
    """('RED'|'UNVERIFIED'|'OK'|'PENDING', message) for main's tip."""
    rec = data.get(tip)
    if rec and rec.get("status") == "FAIL":
        return "RED", f"main {tip[:9]} is RED: {rec.get('note') or 'gate failed'}; block the next merge until it is fixed"
    if rec and rec.get("status") == "PASS":
        return "OK", f"main {tip[:9]} verified green"
    if now - commit_time >= max_age_min * 60:
        return "UNVERIFIED", f"main {tip[:9]} has no gate record {int((now - commit_time) / 60)} min after its commit; run `main_red_alarm.py verify`"
    return "PENDING", f"main {tip[:9]} not verified yet (under {max_age_min:g} min old)"


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default=os.getcwd(), help="repo checkout (default: the CWD)")
    ap.add_argument("--record-file", default=RECORD)
    sub = ap.add_subparsers(dest="cmd", required=True)
    g = sub.add_parser("guard")
    g.add_argument("--gated", required=True)
    g.add_argument("--ref", default="origin/main")
    g.add_argument("--remote", action="store_true")
    v = sub.add_parser("verify")
    v.add_argument("gate", nargs="*", help="gate command and arguments after `--` (default: lane_merge --lint origin/main)")
    c = sub.add_parser("check")
    c.add_argument("--max-age-min", type=float, default=30.0)
    args = ap.parse_args(argv)
    if args.cmd == "guard":
        problems = guard(args.root, args.gated, args.ref, args.remote)
        for p in problems:
            print(f"main_red_alarm: GUARD FAIL: {p}")
        if not problems:
            print(f"main_red_alarm: guard ok: {args.ref} tree equals gated {args.gated}")
        return 1 if problems else 0
    git(args.root, "fetch", "--quiet", "origin", "main", timeout=300)
    tip = rev(args.root, "origin/main")
    if not tip:
        print("main_red_alarm: origin/main does not resolve", file=sys.stderr)
        return 2
    if args.cmd == "verify":
        cmd = args.gate or DEFAULT_GATE
        rc = console_child.run_console(subprocess.run, cmd, cwd=args.root, stdin=subprocess.DEVNULL).returncode
        record(tip, "PASS" if rc == 0 else "FAIL", "" if rc == 0 else f"gate `{' '.join(cmd)}` exited {rc}", args.record_file)
        print(f"main_red_alarm: {tip[:9]} {'PASS' if rc == 0 else 'FAIL'}")
        return 0 if rc == 0 else 1
    _, ct = git(args.root, "log", "-1", "--format=%ct", tip)
    state, msg = state_of(tip, float(ct or 0), load(args.record_file), time.time(), args.max_age_min)
    print(f"main_red_alarm: {state}: {msg}")
    return 1 if state in ("RED", "UNVERIFIED") else 0


if __name__ == "__main__":
    sys.exit(main())
