#!/usr/bin/env python3
"""owner_approval - the permission receipt: does the owner-directives ledger hold a dated line that covers this action?

WHY (compaction audit 12-11, priority 2, chain 3A): a lane fabricated an owner quote ("box retired"), an orchestrator repeated it, and
compaction turned it into operational truth. An approval counts only if THIS tool finds it in A:/Games/mc2-ops/owner-directives.md
(lane-rules.md, "Permission receipts"). A lane report, a summary or a memory note is not a receipt.

Usage:
  py -3 tools/owner_approval.py check "<action>" [--ledger PATH] [--all] [--since YYYY-MM-DD] [--today YYYY-MM-DD]
Matching: a ledger line counts when it starts with a date (`2026-12-11`, `[2026-12-11 22:07]` or `[12-11]`), names the owner in its first 60 characters (a line reporting what a lane/summary/agent said does not count), is not marked
SUPERSEDED, is not past an `until YYYY-MM-DD` expiry, and contains EVERY significant word of the action (case-insensitive substring; words under
3 letters and filler words are ignored). Prints the newest covering line (--all: every one, newest first) or the single word NONE.
Exit 0 = a covering line found, 1 = NONE, 2 = usage / ledger unreadable. A hit is evidence a covering line exists, not that its scope fits:
read the line.
"""
from __future__ import annotations

import argparse
import os
import re
import sys
from datetime import date

LEDGER = os.environ.get("MC2_OWNER_LEDGER", "A:/Games/mc2-ops/owner-directives.md")
STOP = frozenset("the and for with from that this are was not any all may can per via into onto over under its his her out off one new has have "
                 "will our your their than then also only just when what which who how why but you".split())
DATE_AT_START = re.compile(r"^\s*(?:-\s*)?\[?\s*(?:(\d{4})-)?(\d{2})-(\d{2})")
SECOND_HAND = re.compile(r"\b(lane|summary|orchestrator|agent|memory|handback)\b[^.:]{0,20}\b(said|says|claimed|claims|reported|reports|wrote)\b", re.I)
UNTIL = re.compile(r"\buntil\s+(\d{4})-(\d{2})-(\d{2})", re.I)


def keywords(action: str) -> list[str]:
    words = re.findall(r"[A-Za-z0-9_./:+-]+", action.lower())
    return [w.strip(".,:;") for w in words if len(w.strip(".,:;")) >= 3 and w.strip(".,:;") not in STOP]


def line_date(line: str, today: date) -> date | None:
    m = DATE_AT_START.match(line)
    if not m:
        return None
    year = int(m.group(1)) if m.group(1) else today.year
    try:
        return date(year, int(m.group(2)), int(m.group(3)))
    except ValueError:
        return None


def find(lines: list[str], action: str, today: date, since: date | None = None) -> list[str]:
    """Covering ledger lines, newest first."""
    kws = keywords(action)
    if not kws:
        return []
    hits = []
    for i, line in enumerate(lines):
        d = line_date(line, today)
        if d is None or (since and d < since) or "owner" not in line.lower()[:60] or SECOND_HAND.search(line) \
                or "superseded" in line.lower():
            continue
        low = line.lower()
        if not all(k in low for k in kws):
            continue
        m = UNTIL.search(line)
        if m and date(int(m.group(1)), int(m.group(2)), int(m.group(3))) < today:
            continue                      # an expired approval is not an approval
        hits.append((d, i, line.rstrip()))
    hits.sort(key=lambda t: (t[0], t[1]), reverse=True)
    return [h[2] for h in hits]


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("check", help="print the ledger line covering ACTION, or NONE")
    c.add_argument("action")
    c.add_argument("--ledger", default=LEDGER)
    c.add_argument("--all", action="store_true", help="print every covering line, newest first")
    c.add_argument("--since", help="ignore lines dated before YYYY-MM-DD")
    c.add_argument("--today", help="override today's date (tests)")
    a = ap.parse_args(argv)
    try:
        with open(a.ledger, encoding="utf-8", errors="replace") as f:
            lines = f.read().splitlines()
    except OSError as e:
        print(f"owner_approval: cannot read ledger: {e}", file=sys.stderr)
        return 2
    today = date.fromisoformat(a.today) if a.today else date.today()
    hits = find(lines, a.action, today, date.fromisoformat(a.since) if a.since else None)
    if not hits:
        print("NONE")
        return 1
    print("\n".join(hits if a.all else hits[:1]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
