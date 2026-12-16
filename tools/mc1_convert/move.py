"""MC2 cell flags from an MC1 .dat (T16), driven by passability.json."""

from __future__ import annotations

import json
from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from pathlib import Path

from .dat import DatMap
from .water import WaterPlan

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
                    else:
                        f = sub_flags[s]
                    out[(3 * r + sr) * cw + 3 * c + sc] = f
    return out


# TODO(MC1-20): Report route blockers and dependencies on runtime gate behavior.
@dataclass(frozen=True)
class TraversalIssue:
    """A route's blocking cells or an unresolved runtime traversal requirement."""

    route_name: str
    cells: tuple[tuple[int, int], ...]
    detail: str
    requires_runtime_behavior: bool


def audit_routes(
    flags: Sequence[int],
    width: int,
    height: int,
    routes: Mapping[str, Sequence[tuple[int, int]]],
    object_footprints: Mapping[int, Sequence[tuple[int, int]]],
    *,
    gate_part_ids: frozenset[int],
) -> list[TraversalIssue]:
    """Reserve static route auditing with runtime-part-indexed object footprints.

    Flags are row-major; route waypoints and footprint cells use (row, column).
    """
    # TODO(MC1-20): Audit one escort route and gate without changing cell flags.
    raise NotImplementedError("MC1-20")
