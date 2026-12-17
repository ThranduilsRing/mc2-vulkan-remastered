#!/usr/bin/env python3
"""resume_check - reconcile orchestration state against git after a compaction / at session resume / before a merge dispatch.

WHY (compaction audit 12-11, E:/mc2-live/proofs/compaction-audit/REPORT.md section 6, priority 3): summaries carried stale SHAs, dropped holds and
"merged" claims across compactions (VEG-06.2: reviewed fixes never landed; orphan-reap-1: a landed merge re-dispatched for hours). This tool
re-derives the facts from files and git, and runs tools/merge_receipt_check.py for every lane / merge item it can find.

Reads (ops dir default A:/Games/mc2-ops, env MC2_OPS_DIR):
  state/NOW.md                  MERGE-PENDING names
  state/*.until                 leases (epoch seconds or ISO local time); an expired lease file still present is a finding
  owner-directives.md, W135-queue.txt   last --tail lines each: HOLD mentions are listed; a hold citing an expired/missing lease is a finding
  merge-queue.txt               every entry: pending entries already on main are STALE-QUEUE; DONE lines that claim a merge
                                (pushed / MERGED / patch-equivalent) name SHAs that must be on main (CLAIMED-MERGED-MISSING)
  state/lanes.jsonl             recent lanes: branch tip must equal the lane worktree HEAD
  git worktree list             a worktree whose HEAD differs from its same-named claude/* branch, or an unnamed detached worktree
                                carrying commits that are not on main (WORKTREE-DIVERGED / ORPHAN-WORKTREE; the VEG-06.2 pattern)

Usage: py -3 tools/resume_check.py [--root DIR] [--ops DIR] [--main origin/main] [--tail 40] [--no-fetch]
Exit 0 = no finding, 1 = at least one finding (the text report lists each), 2 = cannot run (no repo / main ref).
"""
from __future__ import annotations

import argparse
import json
import os
import re
import sys
import time
from datetime import datetime

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import _git_util  # noqa: E402
import merge_receipt_check as mrc  # noqa: E402

DEFAULT_OPS = os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops")
HEX = re.compile(r"\b[0-9a-f]{9,40}\b")
CLAIM = re.compile(r"\b(pushed|MERGED|patch-equivalent|already on main|landed)\b", re.I)
HOLD = re.compile(r"\b(HOLD|AWAIT-OWNER)\b")
LEASE_NAME = re.compile(r"([A-Za-z0-9_.-]+\.until)")


class Report:
    def __init__(self) -> None:
        self.findings: list[str] = []
        self.info: list[str] = []

    def find(self, kind: str, msg: str) -> None:
        self.findings.append(f"{kind}: {msg}")

    def note(self, msg: str) -> None:
        self.info.append(msg)

    def text(self) -> str:
        out = ["resume_check", *[f"  . {i}" for i in self.info]]
        out += [f"  ! {f}" for f in self.findings]
        out.append(f"FINDINGS: {len(self.findings)}")
        return "\n".join(out)


def read_lines(path: str) -> list[str]:
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read().splitlines()
    except OSError:
        return []


def lease_expiry(text: str) -> float | None:
    """Epoch seconds from a lease body (epoch int or ISO local time), None when unparseable."""
    t = text.strip().split()[0] if text.strip() else ""
    if re.fullmatch(r"\d{9,11}(\.\d+)?", t):
        return float(t)
    try:
        return datetime.fromisoformat(t).timestamp()
    except ValueError:
        return None


def leases(state_dir: str, now: float) -> dict[str, float | None]:
    out = {}
    try:
        names = sorted(os.listdir(state_dir))
    except OSError:
        return out
    for n in names:
        if n.endswith(".until"):
            try:
                with open(os.path.join(state_dir, n), encoding="utf-8", errors="replace") as f:
                    out[n] = lease_expiry(f.read())
            except OSError:
                out[n] = None
    return out


def check_leases(rep: Report, ls: dict[str, float | None], now: float, now_md: str) -> None:
    live = [n for n, e in ls.items() if e is not None and e >= now]
    rep.note(f"leases: {len(ls)} files, {len(live)} live ({', '.join(live) or 'none'})")
    for n, e in ls.items():
        if e is None:
            rep.find("BAD-LEASE", f"{n} has no parseable expiry (a pause without a valid lease is a defect)")
        elif e < now:
            used = " and NOW.md still mentions it" if n[:-6] in now_md else ""
            rep.find("STALE-LEASE", f"{n} expired {datetime.fromtimestamp(e):%m-%d %H:%M}{used}; remove the file and anything it gated")


def check_holds(rep: Report, label: str, tail: list[str], ls: dict[str, float | None], now: float) -> None:
    for line in tail:
        if not HOLD.search(line):
            continue
        short = line.strip()[:140]
        rep.note(f"{label} hold mention: {short}")
        for name in LEASE_NAME.findall(line):
            e = ls.get(name)
            if e is None or e < now:
                rep.find("STALE-HOLD", f"{label} line cites lease {name} which is {'missing' if name not in ls else 'expired'}: {short}")


def resolves(root: str, sha: str) -> bool:
    try:
        mrc.rev(root, sha)
        return True
    except mrc.RefError:
        return False


def check_queue(rep: Report, root: str, main: str, queue: list[str], now_md: str) -> None:
    n_pending = n_done = 0
    for raw in queue:
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        shas = [s for s in HEX.findall(line) if resolves(root, s)]
        if line.startswith("DONE"):
            n_done += 1
            if not CLAIM.search(line):
                continue
            m = re.match(r"DONE ([0-9a-f]{9,40})\b", line)
            push = m.group(1) if m else None            # the merge/push commit itself, not a reviewed tip
            for s in [x for x in shas if x != push]:
                rc = mrc.check(root, s, item=line.split()[1][:20], main=main, phase="post")
                if not rc.ok and rc.missing:
                    miss = ", ".join(m[:10] for m, _ in rc.missing)
                    rep.find("CLAIMED-MERGED-MISSING", f"queue line claims merged but {s[:10]} has commits not on main ({miss}): {line[:110]}")
            continue
        n_pending += 1
        name = line.split()[0]
        for s in shas[:1]:
            rc = mrc.check(root, s, item=name, main=main, phase="post")
            if rc.ok:
                rep.find("STALE-QUEUE", f"{name} {s[:10]} is pending in merge-queue.txt but every commit is already on main (git cherry all '-')")
            else:
                rep.note(f"pending {name} {s[:10]}: {len(rc.missing)} commit(s) not on main (receipt would FAIL until merged)")
            br = f"claude/{name}"
            if resolves(root, br):
                tip = mrc.rev(root, br)
                if not tip.startswith(s[:9]) and not tip.startswith(s):
                    rep.find("BRANCH-NE-REVIEWED", f"{br} tip {tip[:10]} != queued reviewed {s[:10]}")
    rep.note(f"merge-queue.txt: {n_pending} pending, {n_done} DONE entries checked")


def now_pending(now_md: list[str]) -> list[str]:
    out = []
    for line in now_md:
        m = re.search(r"MERGE-PENDING \d+: (.*)", line)
        if m:
            out += [p.strip().split()[0] for p in m.group(1).split(";") if p.strip()]
    return out


def worktrees(root: str) -> list[dict]:
    r = _git_util.git(root, "worktree", "list", "--porcelain")
    out, cur = [], {}
    for line in r.stdout.splitlines() + [""]:
        if not line.strip():
            if cur:
                out.append(cur)
            cur = {}
            continue
        k, _, v = line.partition(" ")
        cur[k] = v
    return out


def check_worktrees(rep: Report, root: str, main: str) -> None:
    wts = worktrees(root)
    heads = {os.path.normcase(w["worktree"]): w.get("HEAD", "") for w in wts}
    branches = {}
    r = _git_util.git(root, "for-each-ref", "--format=%(refname:short) %(objectname)", "refs/heads/claude/")
    for line in r.stdout.splitlines():
        b, _, sha = line.partition(" ")
        branches[b] = sha
    tips = set(branches.values())
    n = 0
    for w in wts:
        path, head = w["worktree"], w.get("HEAD", "")
        if not head or "bare" in w or "prunable" in w or not os.path.isdir(path):
            continue
        n += 1
        base = re.sub(r"^(wt-|wt-pool-\d+-?)", "", os.path.basename(path.rstrip("/\\")))
        same = branches.get("claude/" + base)
        if "branch" in w or "_precheck" in path:
            continue                    # a checked-out branch: HEAD is the branch tip by definition
        if same and same != head:
            rc = mrc.check(path, head, item=base, branch="claude/" + base, worktree=path, main=main, phase="post")
            if rc.missing:
                miss = ", ".join(f"{m[:10]}" for m, _ in rc.missing)
                rep.find("WORKTREE-DIVERGED", f"{path} HEAD {head[:10]} != claude/{base} {same[:10]}; HEAD carries commits not on main ({miss}); "
                         f"the branch does not have the reviewed work")
        elif not same and head not in tips:
            try:
                missing = mrc.missing_on_main(path, main, head)
            except mrc.RefError:
                continue
            if missing:
                rep.find("ORPHAN-WORKTREE", f"{path} detached at {head[:10]} with {len(missing)} commit(s) on no claude/* branch and not on main "
                         f"({', '.join(m[:10] for m, _ in missing[:4])})")
    rep.note(f"worktrees: {n} scanned")
    _ = heads


def check_lanes(rep: Report, root: str, main: str, lanes_path: str) -> None:
    last: dict[str, dict] = {}
    for line in read_lines(lanes_path)[-300:]:
        try:
            d = json.loads(line)
        except ValueError:
            continue
        if d.get("branch"):
            last[d["branch"]] = d
    n = 0
    for br, d in last.items():
        wt = d.get("worktree")
        if not wt or not os.path.isdir(wt) or not resolves(root, br):
            continue
        cur = _git_util.git(wt, "symbolic-ref", "-q", "--short", "HEAD").stdout.strip()
        if cur and cur != br:
            continue                    # the worktree was reused: it now holds another lane's branch
        n += 1
        try:
            head = mrc.rev(wt, "HEAD")
        except mrc.RefError:
            continue
        rc = mrc.check(root, head, item=br, branch=br, worktree=wt, main=main, phase="post")
        # Only a divergence that hides unmerged work counts: pool worktrees are reused, so HEAD != branch with HEAD fully on main is normal.
        if not rc.ok and rc.missing and mrc.rev(root, br) != head:
            rep.find("LANE-BRANCH-NE-WORKTREE", f"lane {d.get('name', br)}: " + "; ".join(rc.problems[:-1] or rc.problems))
    rep.note(f"lanes.jsonl: {len(last)} recent lanes, {n} with a live worktree and branch compared")


def run(root: str, ops: str, main: str, tail: int, now: float | None = None) -> Report:
    now = time.time() if now is None else now
    rep = Report()
    state = os.path.join(ops, "state")
    now_lines = read_lines(os.path.join(state, "NOW.md"))
    now_md = "\n".join(now_lines)
    if not now_lines:
        rep.find("NO-NOW", f"{state}/NOW.md missing or empty: state is UNKNOWN until it regenerates")
    else:
        rep.note("NOW.md: " + now_lines[0][:90])
    ls = leases(state, now)
    check_leases(rep, ls, now, now_md)
    d_tail = read_lines(os.path.join(ops, "owner-directives.md"))[-tail:]
    q_tail = read_lines(os.path.join(ops, "W135-queue.txt"))[-tail:]
    rep.note(f"read tails: owner-directives {len(d_tail)} lines, W135-queue {len(q_tail)} lines")
    check_holds(rep, "owner-directives", d_tail, ls, now)
    check_holds(rep, "W135-queue", q_tail, ls, now)
    queue = read_lines(os.path.join(ops, "merge-queue.txt"))
    pend = now_pending(now_lines)
    if pend:
        rep.note("NOW.md MERGE-PENDING: " + ", ".join(pend))
    check_queue(rep, root, main, queue, now_md)
    check_lanes(rep, root, main, os.path.join(state, "lanes.jsonl"))
    check_worktrees(rep, root, main)
    return rep


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--root", default=os.path.join(HERE, ".."), help="repo to run git in (default: this checkout)")
    ap.add_argument("--ops", default=DEFAULT_OPS)
    ap.add_argument("--main", default=mrc.DEFAULT_MAIN)
    ap.add_argument("--tail", type=int, default=40, help="last N lines of owner-directives.md and W135-queue.txt")
    ap.add_argument("--no-fetch", action="store_true", help="do not `git fetch` before comparing against origin/main")
    a = ap.parse_args(argv)
    if not a.no_fetch:
        _git_util.git(a.root, "fetch", "-q", "origin")
    try:
        mrc.rev(a.root, a.main)
    except mrc.RefError as e:
        print(f"resume_check: {e}", file=sys.stderr)
        return 2
    rep = run(a.root, a.ops, a.main, a.tail)
    print(rep.text())
    return 1 if rep.findings else 0


if __name__ == "__main__":
    sys.exit(main())
