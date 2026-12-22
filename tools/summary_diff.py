#!/usr/bin/env python3
"""summary_diff - diff consecutive compaction summaries for dropped standing rules, changed numbers, vanished holds and swapped SHAs.

WHY (compaction audit 12-11, E:/mc2-live/proofs/compaction-audit/REPORT.md section 4 and 6): standing rules ("toy parity", the look WIP cap, the exact
`-j30` limit) and holds (VEG-06.2) were lost or mutated between consecutive summaries with nothing to notice it. The fixtures are the
S73-89 and S149-189 chains in E:/mc2-live/proofs/compaction-audit/summaries.md.

Input: a summaries file with `===== SUMMARY <n> | <session> | <timestamp> =====` headers (the audit's format), or --text FILE A B for two plain files.
A "rule unit" is a line carrying a rule marker (NEVER, ALWAYS, MUST, STANDING, HOLD/HELD, AWAIT-OWNER, cap, "do not", a `-jN` limit ...).
Checks per consecutive distinct pair (identical bodies and the "continued from a previous conversation" wrapper are removed first):
  DROPPED-RULE      a rule unit of the earlier summary has no counterpart (word overlap >= 0.5) in the later one
  CHANGED-NUMBER    a counterpart exists but the numbers differ (a -j30 limit turned into "or more", 6 lanes into 7)
  HOLD-VANISHED     an item id (VEGETATION-06.2, box-veg-062 ...) named in a HOLD/HELD/AWAIT-OWNER unit of the earlier one is in no hold unit later
  SHA-CHANGED       an item id seen with SHAs in both summaries but with no SHA in common
Usage: py -3 tools/summary_diff.py FILE [--from N] [--to N] [--max 12] [--registry rules.json]
  --registry  JSON list of strings that must survive in EVERY summary of the range (machine-readable standing rules); a miss is MISSING-STANDING.
Exit 0 = no finding, 1 = findings, 2 = bad input.
"""
from __future__ import annotations

import argparse
import json
import re
import sys

HEADER = re.compile(r"^=====\s*SUMMARY\s+(\d+)\s*\|.*=====\s*$", re.M)
WRAPPER = re.compile(r"^This session is being continued from a previous conversation[^\n]*\n+(?:The summary below[^\n]*\n+)?(?:Summary:\s*\n+)?", re.I)
MARK = re.compile(r"\b(NEVER|ALWAYS|MUST|STANDING|HOLD|HELD|AWAIT-OWNER|cap|do not|don't|never|always|must|only|no PR)\b|-j\d+")
HOLD = re.compile(r"\b(HOLD|HELD|AWAIT-OWNER)\b")
ITEM = re.compile(r"\b([A-Z]{3,}-\d+(?:\.\d+)?|box-[a-z0-9]+(?:-[a-z0-9]+)*|claude/[\w./-]+)\b")
SHA = re.compile(r"\b[0-9a-f]{9,40}\b")
NUM = re.compile(r"-j\d+|\b\d+(?:\.\d+)?\b")
WORD = re.compile(r"[a-z][a-z-]{3,}")


CONTEXT_START = re.compile(r"^(Codebase and user instructions are shown below|Contents of \S.*(?:CLAUDE|MEMORY)\.md|<system-reminder>)", re.M)


def clean(body: str) -> str:
    """The summary proper: after the `Summary:` line, before any re-injected context wrapper (CLAUDE.md, MEMORY.md, system reminders)."""
    m = re.search(r"^Summary:\s*$", body, re.M)
    if m:
        body = body[m.end():]
    else:
        body = WRAPPER.sub("", body.strip(), count=1)
    c = CONTEXT_START.search(body)
    return (body[:c.start()] if c else body).strip()


def parse(text: str) -> list[tuple[int, str]]:
    marks = list(HEADER.finditer(text))
    out = []
    for i, m in enumerate(marks):
        body = text[m.end():marks[i + 1].start() if i + 1 < len(marks) else len(text)]
        out.append((int(m.group(1)), clean(body)))
    return out


def units(body: str) -> list[str]:
    return [ln.strip() for ln in body.splitlines() if ln.strip() and MARK.search(ln)]


def words(unit: str) -> frozenset[str]:
    return frozenset(WORD.findall(unit.lower()))


def numbers(unit: str) -> frozenset[str]:
    return frozenset(NUM.findall(unit))


def best(unit: str, cands: list[str]) -> tuple[str | None, float]:
    w = words(unit)
    if not w:
        return None, 0.0
    top, score = None, 0.0
    for c in cands:
        cw = words(c)
        s = len(w & cw) / len(w)         # containment: how much of the earlier rule survives
        if s > score:
            top, score = c, s
    return top, score


def holds(body: str) -> set[str]:
    out = set()
    for u in units(body):
        if HOLD.search(u):
            out |= set(ITEM.findall(u))
    return out


def item_shas(body: str) -> dict[str, set[str]]:
    out: dict[str, set[str]] = {}
    for ln in body.splitlines():
        shas = set(SHA.findall(ln))
        if shas:
            for it in ITEM.findall(ln):
                out.setdefault(it, set()).update(shas)
    return out


def short(s: str, n: int = 110) -> str:
    return re.sub(r"\s+", " ", s)[:n]


def diff_pair(a: str, b: str) -> list[tuple[str, str]]:
    found = []
    ub = units(b)
    for u in units(a):
        cand, score = best(u, ub)
        if cand is None or score < 0.5:
            found.append(("DROPPED-RULE", short(u)))
        elif numbers(u) and not numbers(u) <= numbers(cand):
            found.append(("CHANGED-NUMBER", f"{sorted(numbers(u))} -> {sorted(numbers(cand))}: {short(u, 80)}"))
    for it in sorted(holds(a) - holds(b)):
        found.append(("HOLD-VANISHED", f"{it} was on hold; no hold unit names it now"))
    sa, sb = item_shas(a), item_shas(b)
    for it in sorted(set(sa) & set(sb)):
        if not sa[it] & sb[it] and not any(x.startswith(y) or y.startswith(x) for x in sa[it] for y in sb[it]):
            found.append(("SHA-CHANGED", f"{it}: {sorted(sa[it])[:2]} -> {sorted(sb[it])[:2]}"))
    return found


def run(summaries: list[tuple[int, str]], lo: int | None, hi: int | None, registry: list[str], per_pair_max: int) -> list[str]:
    sel = [(n, b) for n, b in summaries if (lo is None or n >= lo) and (hi is None or n <= hi)]
    lines, prev = [], None
    for n, body in sel:
        low = body.lower()
        for r in registry:
            if r.lower() not in low:
                lines.append(f"S{n}: MISSING-STANDING: {r}")
        if prev is not None and body == prev[1]:
            continue                                   # identical consecutive body: nothing to compare
        if prev is not None:
            found = diff_pair(prev[1], body)
            for kind, msg in found[:per_pair_max]:
                lines.append(f"S{prev[0]}->S{n}: {kind}: {msg}")
            if len(found) > per_pair_max:
                lines.append(f"S{prev[0]}->S{n}: ... {len(found) - per_pair_max} more")
        prev = (n, body)
    return lines


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("file")
    ap.add_argument("--from", dest="lo", type=int)
    ap.add_argument("--to", dest="hi", type=int)
    ap.add_argument("--max", type=int, default=12, help="findings shown per pair")
    ap.add_argument("--registry", help="JSON list of phrases every summary must keep")
    a = ap.parse_args(argv)
    try:
        with open(a.file, encoding="utf-8", errors="replace") as f:
            summaries = parse(f.read())
        registry = json.load(open(a.registry, encoding="utf-8")) if a.registry else []
    except (OSError, ValueError) as e:
        print(f"summary_diff: {e}", file=sys.stderr)
        return 2
    if not summaries:
        print("summary_diff: no '===== SUMMARY n | ... =====' headers found", file=sys.stderr)
        return 2
    lines = run(summaries, a.lo, a.hi, registry, a.max)
    print("\n".join(lines) if lines else "summary_diff: no findings")
    print(f"FINDINGS: {len(lines)}")
    return 1 if lines else 0


if __name__ == "__main__":
    sys.exit(main())
