"""MC2 cell flags from an MC1 .dat (T16), driven by passability.json."""

from __future__ import annotations

import json
import re
from collections import deque
from pathlib import Path

from .dat import DatMap
from .water import WaterPlan

OPEN = 0x400
_PATH_POINT = re.compile(r"\[\s*\d+\s*,\s*0\s*\]\s*=\s*(-?[\d.]+)\s*;[^\n]*\n\s*\w+\s*\[\s*\d+\s*,\s*1\s*\]\s*=\s*(-?[\d.]+)")

TABLE_PATH = Path(__file__).with_name("passability.json")


def load_table(path: Path = TABLE_PATH) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def cell_flags(dat: DatMap, water: WaterPlan, table: dict) -> list[int]:
    """(3*width)*(3*height) cell flags, row-major. Cell (3r+sr, 3c+sc) takes sub[sr*3+sc]."""
    w, h = dat.width, dat.height
    cw = 3 * w
    out = [0] * (cw * 3 * h)
    sub_flags = {int(k): v["flags"] for k, v in table["sub"].items()}
    cls0 = table["class0"]["flags"]
    ring = table["class0"].get("border_ring_extra", 0)
    water_flags = sub_flags[2]
    forest = table.get("forest_overlay_62", {})
    forest_flags = forest.get("flags", 0)
    forest_overlay = forest.get("overlay", -1)
    for r in range(h):
        for c in range(w):
            i = r * w + c
            v = dat.vertices[i]
            on_ring = r in (0, h - 1) or c in (0, w - 1)
            for sr in range(3):
                for sc in range(3):
                    s = v.sub[sr * 3 + sc]
                    if v.cls == 0:
                        f = cls0 | (ring if on_ring else 0)
                    elif water.painted[i]:
                        f = water_flags
                    elif s == 0 and v.overlay_type == forest_overlay:
                        f = forest_flags   # MC1 forest overlay: walkable although the sub-cell reads off-map
                    else:
                        f = sub_flags[s]
                    out[(3 * r + sr) * cw + 3 * c + sc] = f
    return out


def path_points(sources: list[str]) -> list[tuple[float, float]]:
    """World points of the scripts' path tables (Path1[k,0] = x; Path1[k,1] = y;)."""
    return [(float(x), float(y)) for s in sources for x, y in _PATH_POINT.findall(s)]


def regions(flags, cells: list[tuple[int, int]]) -> list[int]:
    """The connected open region (8 neighbours) each cell lies in, 0 for a cell with no open ground within two cells."""
    h, w = flags.shape
    label, n, out = {}, 0, []
    free = (flags & OPEN) != 0
    for r, c in cells:
        near = sorted(((dr * dr + dc * dc, r + dr, c + dc) for dr in range(-2, 3) for dc in range(-2, 3)))
        start = next(((a, b) for _d, a, b in near if 0 <= a < h and 0 <= b < w and free[a, b]), None)
        if start is None:
            out.append(0)
            continue
        if start not in label:
            n += 1
            label[start], todo = n, deque([start])
            while todo:
                a, b = todo.popleft()
                for q in ((a + i, b + j) for i in (-1, 0, 1) for j in (-1, 0, 1)):
                    if 0 <= q[0] < h and 0 <= q[1] < w and free[q] and q not in label:
                        label[q] = n
                        todo.append(q)
        out.append(label[start])
    return out


def block_walls(flags, wall_cells: list[tuple[int, int]], cells: list[tuple[int, int]]) -> bool:
    """Close the ground under the low walls (the .dat leaves it open). Taken back when it would cut one of the mission's
    starts or path points (``cells``) off from another it could reach before."""
    before = regions(flags, cells)
    keep = flags.copy()
    for cell in wall_cells:
        flags[cell] = 2
    after = regions(flags, cells)
    if len(set(zip(before, after))) != len(set(before)) or any(a and not b for a, b in zip(before, after)):
        flags[:] = keep
        return False
    return True


def _cut(before: list[int], after: list[int]) -> bool:
    return len(set(zip(before, after))) != len(set(before)) or any(a and not b for a, b in zip(before, after))


def close_footprints(flags, closed: list, probes: list[tuple[int, int]], line_cells=frozenset()) -> int:
    """Close the cells every stand-in building covers (``closed``: (placement, cells)), so vehicles and 'Mechs meet the walls and the
    ruin that is left, not the one anchor cell. The cells of a start or a path point stay open. When the closing would cut one of the
    mission's starts or path points off from another it could reach before, buildings are closed one at a time and one that cuts
    stays closed on its anchor cell only. Returns the number of buildings left that way."""
    h, w = flags.shape
    skip = set(probes)

    def close(cells):
        for r, c in cells:
            if 0 <= r < h and 0 <= c < w and (r, c) not in skip:
                flags[r, c] = 2
    before, snap = regions(flags, probes), flags.copy()
    for _p, cells in closed:
        close(cells)
    if not _cut(before, regions(flags, probes)):
        return 0
    flags[:] = snap
    left = 0
    for _p, cells in closed:
        keep = flags.copy()
        close(cells)
        if _cut(before, regions(flags, probes)):
            flags[:] = keep
            left += 1
    return left
