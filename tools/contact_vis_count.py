#!/usr/bin/env python3
"""contact_vis_count - GAMEPLAY-04.1 done test from [CONTACT_VIS v1] rows.

WHAT: reads a game stderr log run with MC2_DIAG_TAGS=CONTACT_VIS (rows from Mover::traceDisplayContact, one per change of
an enemy's raw (detected) or shown level: 0 nothing, 1 sensor icon, 2 model) and checks, per contact and per approach:
  * the model comes up at most once in the first 60 s of the approach ("changes visible state at most once per approach");
  * the contact is first shown on the row it is first detected, and a detected approach whose first detection row shows nothing
    FAILs, even if the log ends mid-approach. The verdict covers PRESENTATION TIMING only; dist/range are nearest-home-mover context (that
    mover may not be the detecting sensor), not sensor-edge evidence.
An approach starts at a row with raw > 0 and ends once raw has stayed 0 for more than 3 s (the next raw > 0 row starts a
new one).
WHY: the owner's report was enemies popping between model and icon on approach; the hold fix (DisplayContactHold) has
synthetic unit traces (tests/unit/test_contact_transitions.cpp), this turns a scripted mc2_01 run into the same verdict.

  py -3 tools/contact_vis_count.py <stderr.log> [--json out.json] [--window 60] [--gap 3]
exit 0 PASS, 1 FAIL, 2 no CONTACT_VIS rows (tag not requested or no enemy seen).
"""
from __future__ import annotations

import argparse
import json
import os
import re
import sys
from dataclasses import dataclass, field

ROW = re.compile(r"\[CONTACT_VIS v1\] part=(-?\d+) t=(-?[\d.]+) raw=(\d) shown=(\d) dist=(-?[\d.]+) range=(-?[\d.]+)")


@dataclass
class Approach:
    part: int
    start: float
    first_raw: float
    first_shown: float | None = None
    start_row: int = 0
    first_shown_row: int | None = None
    closed: bool = False        # raw stayed 0 past the gap, or a later approach began; False = log ended mid-approach
    first_dist: float | None = None
    first_range: float | None = None
    model_ups: int = 0          # shown went to 2 inside the window
    model_ups_total: int = 0
    shown_changes: int = 0
    raw_changes: int = 0


@dataclass
class _Track:
    raw: int = 0
    shown: int = 0
    zero_since: float | None = None   # t of the row where raw went to 0
    approach: Approach | None = None
    done: list = field(default_factory=list)


def parse(lines):
    for line in lines:
        m = ROW.search(line)
        if m:
            yield int(m[1]), float(m[2]), int(m[3]), int(m[4]), float(m[5]), float(m[6])


def count(lines, window=60.0, gap=3.0):
    tracks: dict[int, _Track] = {}
    for row_no, (part, t, raw, shown, dist, rng) in enumerate(parse(lines)):
        tr = tracks.setdefault(part, _Track())
        if raw > 0 and (tr.approach is None or (tr.zero_since is not None and t - tr.zero_since > gap)):
            if tr.approach is not None:
                tr.approach.closed = True
                tr.done.append(tr.approach)
            tr.approach = Approach(part, t, t, start_row=row_no)
        a = tr.approach
        if a is not None:
            if raw != tr.raw:
                a.raw_changes += 1
            if shown != tr.shown:
                a.shown_changes += 1
                if shown == 2:
                    a.model_ups_total += 1
                    if t - a.start <= window:
                        a.model_ups += 1
            if shown > 0 and a.first_shown is None:
                a.first_shown, a.first_dist, a.first_range = t, dist, rng
                a.first_shown_row = row_no
        tr.zero_since = t if raw == 0 and tr.raw > 0 else (None if raw > 0 else tr.zero_since)
        tr.raw, tr.shown = raw, shown
    approaches = []
    for tr in tracks.values():
        if tr.approach is not None and tr.zero_since is not None and tr.raw == 0 and tr.shown == 0:
            tr.approach.closed = True   # ended cleanly (raw 0 and nothing shown) before the log ended
        approaches += tr.done + ([tr.approach] if tr.approach else [])
    return approaches


def verdict(approaches):
    pops = [a for a in approaches if a.model_ups > 1]
    # Compare row order, not the rounded t: a detection row and a later display row can print the same t.
    late = [a for a in approaches if a.first_shown_row is not None and a.first_shown_row > a.start_row]
    never = [a for a in approaches if a.first_shown_row is None]
    return ("PASS" if not pops and not late and not never else "FAIL"), pops, late + never


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("--json")
    ap.add_argument("--window", type=float, default=60.0)
    ap.add_argument("--gap", type=float, default=3.0)
    args = ap.parse_args(argv)
    if args.json and os.path.exists(args.json) and os.path.exists(args.log) and os.path.samefile(args.log, args.json):
        print("[CONTACT_VIS_COUNT v1] error: --json must not be the input log", file=sys.stderr)
        return 2
    with open(args.log, encoding="utf-8", errors="replace") as f:
        approaches = count(f, args.window, args.gap)
    if not approaches:
        print("[CONTACT_VIS_COUNT v1] verdict=NO_ROWS parts=0 approaches=0")
        return 2
    result, pops, late = verdict(approaches)
    for a in sorted(approaches, key=lambda a: (a.part, a.start)):
        print(f"part={a.part} start={a.start:.2f} model_ups={a.model_ups} total_ups={a.model_ups_total} "
              f"shown_changes={a.shown_changes} raw_changes={a.raw_changes} first_raw={a.first_raw:.2f} "
              f"first_shown={'-' if a.first_shown is None else f'{a.first_shown:.2f}'} "
              f"dist={'-' if a.first_dist is None else f'{a.first_dist:.0f}'} "
              f"range={'-' if a.first_range is None else f'{a.first_range:.0f}'}")
    parts = len({a.part for a in approaches})
    print(f"[CONTACT_VIS_COUNT v1] verdict={result} parts={parts} approaches={len(approaches)} "
          f"max_model_ups={max(a.model_ups for a in approaches)} popping={len(pops)} late_first={len(late)}")
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump({"verdict": result, "approaches": [a.__dict__ for a in approaches]}, f, indent=1)
    return 0 if result == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
