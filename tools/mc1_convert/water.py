"""Wet mask and dominant water body for an MC1 .dat map (T14)."""

from __future__ import annotations

from collections import Counter
from dataclasses import dataclass, field

from .dat import DatMap

MIN_BODY_VERTICES = 16


@dataclass
class WaterPlan:
    width: int
    height: int
    wet: list[bool]             # per vertex, row-major
    body_level: int | None      # dominant wet level (1 on m0101)
    body: list[bool]            # wet AND level == body_level, in a large 4-connected component
    painted: list[bool]         # wet but not in body -> impassable, no plane
    levels: list[int] = field(default_factory=list)   # dat level per vertex


def plan_water(dat: DatMap) -> WaterPlan:
    n = len(dat.vertices)
    wet = [v.all_wet for v in dat.vertices]
    levels = [v.level for v in dat.vertices]
    counts = Counter(levels[i] for i in range(n) if wet[i])
    body_level = None
    if counts:
        # most common level; ties go to the lower level
        body_level = min(counts, key=lambda lv: (-counts[lv], lv))
    body = [False] * n
    if body_level is not None:
        cand = [wet[i] and levels[i] == body_level for i in range(n)]
        seen = [False] * n
        for start in range(n):
            if not cand[start] or seen[start]:
                continue
            comp = [start]
            seen[start] = True
            k = 0
            while k < len(comp):
                i = comp[k]
                k += 1
                r, c = divmod(i, dat.width)
                for rr, cc in ((r - 1, c), (r + 1, c), (r, c - 1), (r, c + 1)):
                    if 0 <= rr < dat.height and 0 <= cc < dat.width:
                        j = rr * dat.width + cc
                        if cand[j] and not seen[j]:
                            seen[j] = True
                            comp.append(j)
            if len(comp) >= MIN_BODY_VERTICES:
                for i in comp:
                    body[i] = True
    painted = [wet[i] and not body[i] for i in range(n)]
    return WaterPlan(dat.width, dat.height, wet, body_level, body, painted, levels)
