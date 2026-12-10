#!/usr/bin/env python3
"""brief_lint - refuse a bug/look/perf brief that has no repro, no measurable acceptance number or no kill criterion, and warn when a
brief is too big for one lane.

WHY (retrospective-week L09/L23/L24/L31): ~110 lane-hours went to lanes launched without a repro, a reference target or a stop rule,
and to briefs that bundled many items. The check runs where briefs are admitted (A:/Games/mc2-ops/brief.py).

A brief declares its kind with a `KIND: bug|look|perf` line; without one the first heading/line is matched against bug/look/perf words.
Other kinds (merge, review, infra, docs) are not linted. Required lines for a linted brief:
  REPRO: <command, on-main symptom or reference image path>   (or REFERENCE: / an image path anywhere in the brief)
  ACCEPT: <a measurable number: ms, %, px, count>
  KILL: <when to stop and hand back NO-CHANGE>
`LINT-WAIVE: <reason>` skips the refusal (the reason is printed). Size findings are warnings only.

  py -3 tools/brief_lint.py <brief.md>      exit 0 = ok (warnings may print), 1 = refused, 2 = usage error
"""
from __future__ import annotations

import re
import sys

LINTED_KINDS = ("bug", "look", "perf")
#: Title words that mark a brief as a bug, look or perf lane when it declares no KIND line.
KIND_WORDS = {
    "bug": r"\b(bug|fix|crash|regress\w*|broken|wrong|missing)\b",
    "look": r"\b(look|visual|shader|shadow|lighting|artifact|texture|glow|beam|fog)\b",
    "perf": r"\b(perf\w*|fps|frame ?time|speed ?up|faster|ms)\b",
}
IMAGE_RE = re.compile(r"[\w:/\\.\-]+\.(?:png|jpe?g|webp|exr|bmp)\b", re.I)
#: Size guard thresholds (warn only): the retrospective's oversized lanes carried 9 items (small-fixes-1) and 5+ areas.
MAX_LIST_ITEMS = 5
MAX_AREAS = 4
REPO_PATH_RE = re.compile(r"(?<![\w./\\:-])((?:[A-Za-z0-9_\-]+/)+[A-Za-z0-9_.\-]+\.[A-Za-z0-9]{1,5})\b")


def _labelled(text: str, *labels: str) -> list[str]:
    """Non-empty values of `LABEL: value` lines (case-insensitive, optional bullet/bold)."""
    pat = re.compile(r"^\s*(?:[-*]\s*)?\**(?:%s)\**\s*:\**\s*(\S.*)$" % "|".join(labels), re.I | re.M)
    return [m.group(1).strip() for m in pat.finditer(text)]


def kind_of(text: str) -> str | None:
    """The declared KIND, else bug/look/perf inferred from the first heading/line; None = not linted."""
    declared = _labelled(text, "KIND")
    if declared:
        k = declared[0].lower().split()[0]
        return k if k in LINTED_KINDS else None
    for line in text.splitlines():
        s = line.strip().lstrip("#").strip()
        if not s or s.startswith("ASSIGNMENT:"):
            continue
        for kind, pat in KIND_WORDS.items():
            if re.search(pat, s, re.I):
                return kind
        return None
    return None


def refusals(text: str) -> list[str]:
    """Why the brief is refused (empty = admitted). Only bug/look/perf briefs are checked."""
    if _labelled(text, "LINT-WAIVE"):
        return []
    kind = kind_of(text)
    if kind is None:
        return []
    out = []
    if not (_labelled(text, "REPRO", "REFERENCE") or IMAGE_RE.search(text)):
        out.append("no repro: add `REPRO: <command or symptom reproduced on main in the owner's condition>` or `REFERENCE: <image path>`")
    if not any(re.search(r"\d", v) for v in _labelled(text, "ACCEPT", "ACCEPTANCE")):
        out.append("no measurable acceptance: add `ACCEPT: <a number: ms, %, px, count>`")
    if not _labelled(text, "KILL"):
        out.append("no kill criterion: add `KILL: <when to stop and hand back NO-CHANGE, e.g. first measurement moves <5%>`")
    return [f"{kind} brief: {m}" for m in out]


def warnings(text: str) -> list[str]:
    """Size warnings: more than one deliverable, a long item list, or too many repo areas."""
    out = []
    if len(_labelled(text, "DELIVERABLE")) > 1:
        out.append("more than one DELIVERABLE line: one lane, one deliverable")
    if re.search(r"walk (?:the )?items? in order", text, re.I):
        out.append("`walk items in order` list: split it into separate lanes or do the small items inline")
    items = len(re.findall(r"^\s*\d+[.)]\s+\S", text, re.M))
    if items > MAX_LIST_ITEMS:
        out.append(f"{items} numbered items (more than {MAX_LIST_ITEMS}): likely more than one lane of work")
    areas = {"/".join(p.split("/")[:2]) for p in REPO_PATH_RE.findall(text)}
    if len(areas) > MAX_AREAS:
        out.append(f"{len(areas)} repo areas named (more than {MAX_AREAS}): likely more than one lane of work")
    return out


def main(argv: list[str] | None = None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) != 1:
        print(__doc__.split("\n\n")[0], file=sys.stderr)
        return 2
    try:
        text = open(argv[0], encoding="utf-8-sig", errors="replace").read()
    except OSError as e:
        print(f"brief_lint: cannot read {argv[0]}: {e}", file=sys.stderr)
        return 2
    for w in _labelled(text, "LINT-WAIVE"):
        print(f"brief_lint: waived: {w}")
    for w in warnings(text):
        print(f"brief_lint: WARN: {w}")
    bad = refusals(text)
    for r in bad:
        print(f"brief_lint: REFUSED: {r}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
