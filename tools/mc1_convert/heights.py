"""MC1 level -> MC2 world height, with the water body lowered (T15)."""

from __future__ import annotations

from .elv import ElvMap
from .water import WaterPlan

LEVEL_WU = 22.0                 # world units per MC1 level (tunable, visual check)
WET_DROP_WU = 22.0
SHALLOW_WU = 4.0
PLANE_BELOW_LEVEL_WU = 6.0      # Elevation = body_level*LEVEL_WU - this


def vertex_heights(elv: ElvMap, water: WaterPlan) -> list[float]:
    heights: list[float] = []
    for i, v in enumerate(elv.vertices):
        h = v.elev * LEVEL_WU
        if water.body[i]:
            h -= WET_DROP_WU
        heights.append(h)
    return heights


def water_block(water: WaterPlan) -> dict[str, float] | None:
    if water.body_level is None or not any(water.body):
        return None
    return {"Elevation": water.body_level * LEVEL_WU - PLANE_BELOW_LEVEL_WU,
            "ShallowDepth": SHALLOW_WU}
