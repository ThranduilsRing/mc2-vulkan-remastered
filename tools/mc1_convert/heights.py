"""MC1 level -> MC2 world height, with the water body lowered (T15), and the flood guard (lane 343)."""

from __future__ import annotations

from dataclasses import dataclass

from .elv import ElvMap
from .water import WaterPlan

LEVEL_WU = 22.0                 # world units per MC1 level (tunable, visual check)
WET_DROP_WU = 22.0
SHALLOW_WU = 4.0
PLANE_BELOW_LEVEL_WU = 6.0      # Elevation = body_level*LEVEL_WU - this
BED_BELOW_PLANE_WU = WET_DROP_WU - PLANE_BELOW_LEVEL_WU
FLOOD_EPS_WU = 0.5              # dry land is kept at least this far above the plane
MAX_LIFT_WU = LEVEL_WU          # a dry dip deeper than one MC1 level lowers the pond, not raises the land


@dataclass
class HeightPlan:
    heights: list[float]
    wblock: dict[str, float] | None
    below_before: int           # dry vertices under the default plane, before the fix
    below_after: int            # dry vertices under the final plane (must be 0)
    max_lift_wu: float          # largest rise of a dry vertex
    plane_drop_wu: float        # how far the plane (and the body bed with it) moved down
    mode: str                   # "none" | "lift" | "lower"


def water_block(water: WaterPlan, drop: float = 0.0) -> dict[str, float] | None:
    if water.body_level is None or not any(water.body):
        return None
    return {"Elevation": water.body_level * LEVEL_WU - PLANE_BELOW_LEVEL_WU - drop,
            "ShallowDepth": SHALLOW_WU}


def below_plane(heights: list[float], water: WaterPlan, plane: float | None = None) -> int:
    """Dry vertices (MC1 not wet) under the water plane; the engine floods them (MapData::calcWater).

    Wet vertices outside the body (``painted``) are MC1 water already and are not counted.
    """
    wb = water_block(water)
    if wb is None:
        return 0
    plane = wb["Elevation"] if plane is None else plane
    return sum(1 for i, h in enumerate(heights) if not water.wet[i] and h < plane)


def _raw_heights(elv: ElvMap, water: WaterPlan) -> list[float]:
    return [v.elev * LEVEL_WU - (WET_DROP_WU if water.body[i] else 0.0) for i, v in enumerate(elv.vertices)]


def solve(elv: ElvMap, water: WaterPlan, guard: bool = True) -> HeightPlan:
    """Heights and water block with no dry MC1 land under the plane.

    Per-map rule (one plane per map, at the most common wet level):
    * dry land under the plane by at most MAX_LIFT_WU: lift it to plane + eps;
    * deeper than that (a small perched pond, e.g. mis0303 with a 95-vertex body):
      lower the plane to the lowest dry vertex - eps and sink the body bed by the
      same amount, so the water stays where MC1 has it and the dry land keeps its height.
    Wet vertices outside the body (painted) are never moved.
    """
    h = _raw_heights(elv, water)
    wb = water_block(water)
    if wb is None:
        return HeightPlan(h, None, 0, 0, 0.0, 0.0, "none")
    plane = wb["Elevation"]
    dry = [i for i in range(len(h)) if not water.wet[i]]
    before = sum(1 for i in dry if h[i] < plane)
    if not guard or before == 0:
        return HeightPlan(h, wb, before, before, 0.0, 0.0, "none")
    dip = plane + FLOOD_EPS_WU - min(h[i] for i in dry)
    if dip <= MAX_LIFT_WU:
        lift = 0.0
        for i in dry:
            if h[i] < plane + FLOOD_EPS_WU:
                lift = max(lift, plane + FLOOD_EPS_WU - h[i])
                h[i] = plane + FLOOD_EPS_WU
        return HeightPlan(h, wb, before, below_plane(h, water, plane), lift, 0.0, "lift")
    drop = dip
    wb = water_block(water, drop)
    plane = wb["Elevation"]
    for i in range(len(h)):
        if water.body[i]:
            h[i] = min(h[i], plane - BED_BELOW_PLANE_WU)
    return HeightPlan(h, wb, before, below_plane(h, water, plane), 0.0, drop, "lower")


def vertex_heights(elv: ElvMap, water: WaterPlan, guard: bool = True) -> list[float]:
    return solve(elv, water, guard).heights
