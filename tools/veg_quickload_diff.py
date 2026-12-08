#!/usr/bin/env python3
"""veg_quickload_diff - does a quickload register the same vegetation as the fresh load before it?

WHAT: reads a mission log that holds two loads (the fresh load, then the quickload of tools/saveload_roundtrip.py) with
MC2_DIAG_TAGS=VEG_REG, splits it at each `[VEG_REG v1] stage=finalized` block and diffs the `stage=loaded` blocks of the first
two loads line by line. Equal = the quickload baked the forest like the fresh load did (recipe flags 8..31, RT recipes, groups).
WHY: the quickload path used to skip bakeForestOcclusion, so every tree recipe kept bake=0 after a load.

  py -3 tools/veg_quickload_diff.py MISSION.log [--min-baked N]
Exit 0 = equal and at least N trees baked (default 1); 1 = differ or nothing baked; 2 = fewer than two loads in the log.
"""
from __future__ import annotations

import argparse
import re
import sys

_LINE = re.compile(r"\[VEG_REG v1\] stage=(\w+) (.*)")
_BAKED = re.compile(r"summary .*bake_nonzero=(\d+)")


def loads(text: str):
    """-> [{stage: [payload lines]}], one dict per load, in log order"""
    out = []
    for raw in text.splitlines():
        m = _LINE.search(raw)
        if not m:
            continue
        stage, payload = m.group(1), m.group(2).rstrip()
        if not out or (stage == "finalized" and "loaded" in out[-1]):
            out.append({})
        out[-1].setdefault(stage, []).append(payload)
    return out


def verdict(text: str, min_baked: int = 1):
    ls = loads(text)
    if len(ls) < 2 or "loaded" not in ls[0] or "loaded" not in ls[1]:
        return 2, [f"need two loads with a loaded stage, found {len(ls)}"]
    a, b = ls[0]["loaded"], ls[1]["loaded"]
    baked = [int(m.group(1)) for m in (_BAKED.search(x) for x in a[-1:] + b[-1:]) if m]
    report = [f"fresh load: {len(a)} lines, quickload: {len(b)} lines, bake_nonzero fresh/quickload: {baked}"]
    diff = [(x, y) for x, y in zip(a, b) if x != y]
    if len(a) != len(b):
        report.append(f"line count differs {len(a)} vs {len(b)}")
    for x, y in diff[:10]:
        report += [f"  fresh:     {x}", f"  quickload: {y}"]
    ok = not diff and len(a) == len(b) and len(baked) == 2 and min(baked) >= min_baked
    report.append(f"veg_quickload_diff: {'EQUAL' if ok else 'DIFFERENT'} ({len(diff)} differing lines)")
    return (0 if ok else 1), report


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("log")
    ap.add_argument("--min-baked", type=int, default=1)
    args = ap.parse_args(argv)
    with open(args.log, encoding="utf-8", errors="replace") as fh:
        rc, lines = verdict(fh.read(), args.min_baked)
    print("\n".join(lines))
    return rc


if __name__ == "__main__":
    sys.exit(main())
