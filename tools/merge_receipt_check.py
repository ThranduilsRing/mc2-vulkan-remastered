#!/usr/bin/env python3
"""merge_receipt_check - prove that the SHA a lane was reviewed at is the SHA that gets (or got) merged.

WHY (compaction audit 12-11, E:/mc2-live/proofs/compaction-audit/REPORT.md sections 2-3, priority 1): VEGETATION-06.2 was reported merged at
48b0e082e8 although only its first tip (93fbc1fe80, branch claude/box-veg-062) landed; the reviewed fixes lived in a detached worktree at
49f414558b and two commits (9e522a3896, 49f414558b) never reached main. A prose summary had carried a stale SHA through several
compactions. This tool replaces the prose with git facts.

Checks (all by git, never by memory):
  identity (--phase pre|post): when --branch is given the branch tip (origin/<branch> when no local branch) must equal --reviewed; when --worktree is given its HEAD must equal
          --reviewed (a detached worktree HEAD is the usual reviewed state; a branch that points elsewhere is the VEG-06.2 failure).
  landed   (--phase post, the default): `git cherry <main> <reviewed>` must show no '+' line, i.e. every reviewed commit is on main by
          patch equivalence (a rebased push still passes). Missing commits are listed by sha and subject.

Usage:
  py -3 tools/merge_receipt_check.py --reviewed <sha> [--item NAME] [--branch B] [--worktree DIR] [--main origin/main] [--phase pre|post] [--root DIR]
  --phase pre   before a merge: identity only (the commits are expected to be missing from main).
  --phase post  after a merge/rebase+push, or when re-verifying a "merged" claim: identity plus the cherry check.

Exit codes: 0 PASS, 1 FAIL (reasons and missing commits printed), 2 usage / unresolvable ref.
Final line: RECEIPT PASS|FAIL <item> reviewed=<sha12> main=<sha12> missing=<n>
Importable: check(...) -> Receipt (resume_check uses it).
"""
from __future__ import annotations

import argparse
import os
import sys
from dataclasses import dataclass, field

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import _git_util  # noqa: E402

DEFAULT_MAIN = "origin/main"


@dataclass
class Receipt:
    item: str
    reviewed: str = ""
    main: str = ""
    ok: bool = True
    problems: list[str] = field(default_factory=list)
    missing: list[tuple[str, str]] = field(default_factory=list)   # (sha, subject) of reviewed commits not on main

    def fail(self, msg: str) -> None:
        self.ok = False
        self.problems.append(msg)

    def lines(self) -> list[str]:
        out = [f"  - {p}" for p in self.problems]
        out += [f"  - MISSING from main: {sha[:10]} {subj}" for sha, subj in self.missing]
        out.append(f"RECEIPT {'PASS' if self.ok else 'FAIL'} {self.item} reviewed={self.reviewed[:12] or '?'} main={self.main[:12] or '?'} "
                   f"missing={len(self.missing)}")
        return out


class RefError(Exception):
    pass


def rev(root: str, ref: str) -> str:
    """Full commit SHA of ref, or RefError."""
    r = _git_util.git(root, "rev-parse", "--verify", "--quiet", ref + "^{commit}")
    sha = r.stdout.strip()
    if r.returncode != 0 or len(sha) != 40:
        raise RefError(f"cannot resolve {ref!r} to a commit in {root}")
    return sha


def missing_on_main(root: str, main: str, reviewed: str) -> list[tuple[str, str]]:
    """Commits of `reviewed` that `git cherry main reviewed` marks '+' (no patch-equivalent commit on main), oldest first."""
    r = _git_util.git(root, "cherry", main, reviewed)
    if r.returncode != 0:
        raise RefError(f"git cherry {main} {reviewed} failed: {r.stderr.strip()}")
    out = []
    for line in r.stdout.splitlines():
        mark, _, sha = line.partition(" ")
        if mark == "+":
            sha = sha.strip()
            subj = _git_util.git(root, "log", "-1", "--format=%s", sha).stdout.strip()
            out.append((sha, subj))
    return out


def check(root: str, reviewed: str, *, item: str = "", branch: str | None = None, worktree: str | None = None,
          main: str = DEFAULT_MAIN, phase: str = "post") -> Receipt:
    """Run the receipt checks. Raises RefError when `reviewed` or `main` does not resolve."""
    rc = Receipt(item=item or branch or reviewed[:12])
    rc.reviewed = rev(root, reviewed)
    if phase == "post":
        rc.main = rev(root, main)
    if branch:
        tip = ""
        for ref in (branch, "origin/" + branch):   # 12-17 199g: a tip pushed from another clone has only origin/<branch> here
            try:
                tip = rev(root, ref)
                break
            except RefError:
                continue
        if not tip:
            rc.fail(f"branch {branch} does not exist (nor origin/{branch})")
        elif tip != rc.reviewed:
            rc.fail(f"branch {branch} tip {tip[:10]} != reviewed {rc.reviewed[:10]}")
    if worktree:
        try:
            head = rev(worktree, "HEAD")
        except RefError:
            rc.fail(f"worktree {worktree} has no readable HEAD")
        else:
            if head != rc.reviewed:
                rc.fail(f"worktree {worktree} HEAD {head[:10]} != reviewed {rc.reviewed[:10]}")
    if phase == "post":
        rc.missing = missing_on_main(root, main, rc.reviewed)
        if rc.missing:
            rc.fail(f"{len(rc.missing)} reviewed commit(s) not on {main} (git cherry shows '+')")
    return rc


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--reviewed", required=True, help="the SHA the lane was reviewed/CHECKED at")
    ap.add_argument("--item", default="", help="label for the output")
    ap.add_argument("--branch", help="named lane branch; its tip must equal --reviewed")
    ap.add_argument("--worktree", help="lane worktree; its HEAD must equal --reviewed")
    ap.add_argument("--main", default=DEFAULT_MAIN, help="integration ref (default origin/main)")
    ap.add_argument("--phase", choices=("pre", "post"), default="post")
    ap.add_argument("--root", default=os.path.join(HERE, ".."), help="repo to run git in (default: this checkout)")
    a = ap.parse_args(argv)
    try:
        rc = check(a.root, a.reviewed, item=a.item, branch=a.branch, worktree=a.worktree, main=a.main, phase=a.phase)
    except RefError as e:
        print(f"merge_receipt_check: {e}", file=sys.stderr)
        return 2
    print("\n".join(rc.lines()))
    return 0 if rc.ok else 1


if __name__ == "__main__":
    sys.exit(main())
