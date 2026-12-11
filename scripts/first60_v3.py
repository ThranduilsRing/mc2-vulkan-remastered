#!/usr/bin/env python3
"""Parse the `[FIRST60 v3]` ordered 60-sample line from game logs and report the frames over a threshold.

    py -3 scripts/first60_v3.py LOG [LOG...] [--from 4] [--to 60] [--over 15.0]

v3 line: `[FIRST60 v3] n=60 frames=<sim frame of sample 1> ms=<60 comma-separated values>`; indices are one-based visible frames
(warm-up frames behind the loading screen are not samples). The v1/v2 lines are unchanged and parsed elsewhere
(scripts/smoke_lib/via_menu.py). Exit 0 = every log had a v3 line and no violation; 1 = violation; 2 = a log had no v3 line.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

V3_RE = re.compile(r"\[FIRST60 v3\] n=(?P<n>\d+) frames=(?P<frames>-?\d+) ms=(?P<ms>[\d.,]+)")


def parse_v3(text: str):
    """(first_sim_frame, [ms...]) from the last v3 line in text, or None."""
    found = None
    for m in V3_RE.finditer(text):
        vals = [float(x) for x in m.group("ms").split(",") if x]
        if len(vals) == int(m.group("n")):
            found = (int(m.group("frames")), vals)
    return found


def violations(vals, lo: int = 4, hi: int = 60, over: float = 15.0):
    """[(one_based_index, ms)] for samples in [lo, hi] strictly above `over`."""
    return [(i, v) for i, v in enumerate(vals, 1) if lo <= i <= hi and v > over]


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("logs", nargs="+")
    ap.add_argument("--from", dest="lo", type=int, default=4)
    ap.add_argument("--to", dest="hi", type=int, default=60)
    ap.add_argument("--over", type=float, default=15.0)
    a = ap.parse_args(argv)
    rc = 0
    for p in a.logs:
        r = parse_v3(Path(p).read_text(encoding="utf-8", errors="replace"))
        if r is None:
            print(f"{p}: NO [FIRST60 v3] line")
            rc = max(rc, 2)
            continue
        first, vals = r
        window = vals[a.lo - 1:a.hi]
        bad = violations(vals, a.lo, a.hi, a.over)
        print(f"{p}: n={len(vals)} first_frame={first} max[{a.lo}..{a.hi}]={max(window):.2f} over{a.over:g}={len(bad)} " +
              (",".join(f"{i}:{v:.2f}" for i, v in bad) or "-"))
        if bad:
            rc = max(rc, 1)
    return rc


if __name__ == "__main__":
    sys.exit(main())
