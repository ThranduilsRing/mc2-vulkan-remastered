"""Player deployment (queue lane 162): the player lance starts at the MC1 drop zone with the campaign lance.

MC1 deploys the player force at [DropZone0] (PositionX/Y plus per-slot OffsetXn/OffsetYn and Rotationn); the
mission FIT's own player parts carry the designer's debug positions and debug pilots. The starting lance
(callsigns and pilot files) is not in the mission data at all (purchase00.fit lists every warrior as UNSEEN);
it comes from mission_overrides.json, which records the owner's reference ruling per scenario.
"""

from __future__ import annotations

import json
from dataclasses import replace
from pathlib import Path

from .errors import ConvertError
from .mission_src import Mc1Mission

OVERRIDES_PATH = Path(__file__).with_name("mission_overrides.json")


def load_overrides(scenario: str, path: Path = OVERRIDES_PATH) -> dict:
    if not path.is_file():
        return {}
    return json.loads(path.read_text(encoding="utf-8")).get(scenario.lower(), {})


def _f(raw: dict, key: str, default: float = 0.0) -> float:
    v = raw.get(key.lower())
    return float(getattr(v, "value", v)) if v is not None else default


def slots(zone: dict) -> list[tuple[float, float, float]]:
    """World (x, y, rotation) of each slot of one MC1 drop zone block."""
    n = int(_f(zone, "NumSlots"))
    x0, y0 = _f(zone, "PositionX"), _f(zone, "PositionY")
    return [(x0 + _f(zone, f"OffsetX{i}"), y0 + _f(zone, f"OffsetY{i}"), _f(zone, f"Rotation{i}")) for i in range(n)]


def deploy_player(m: Mc1Mission, overrides: dict | None = None) -> Mc1Mission:
    """Copy of m with the player parts moved to DropZone0's slots and, if the overrides name a lance, the
    player warriors' pilot profiles replaced in slot order. A mission with no drop zone is returned unchanged."""
    overrides = overrides or {}
    # Active=0 player parts are the units the mission has you find or escort: they keep their own position
    player = [p for p in m.parts if p.player_part and p.active]
    if not m.drop_zones or not player:
        return m
    # one zone per force group: fill DropZone0's slots, then DropZone1's, ...; parts past the last slot keep
    # their FIT position (MC1 would not have deployed them; mis0403c has 11 player parts for 8 slots)
    zone = [s for z in m.drop_zones for s in slots(z)]
    moved = {p.index: replace(p, x=sx, y=sy, rotation=rot) for p, (sx, sy, rot) in zip(player, zone)}
    parts = [moved.get(p.index, p) for p in m.parts]
    warriors = list(m.warriors)
    lance = overrides.get("lance") or []
    if lance:
        if len(lance) != len(player):
            raise ConvertError(f"override lance has {len(lance)} pilots for {len(player)} player parts")
        by_index = {w.index: i for i, w in enumerate(warriors)}
        for p, entry in zip(player, lance):
            if p.pilot not in by_index:
                raise ConvertError(f"player part {p.index} names missing warrior {p.pilot}")
            i = by_index[p.pilot]
            warriors[i] = replace(warriors[i], profile=entry["pilot"].upper())
    return replace(m, parts=parts, warriors=warriors)


def start_position(m: Mc1Mission) -> tuple[float, float]:
    """Camera start: the first drop zone, else the first player part."""
    if m.drop_zones:
        return _f(m.drop_zones[0], "PositionX"), _f(m.drop_zones[0], "PositionY")
    p = next(p for p in m.parts if p.player_part)
    return p.x, p.y
