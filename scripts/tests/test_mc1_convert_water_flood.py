"""Water flood guard: no dry MC1 land under the water plane (lane 343)."""

import os
from pathlib import Path

import pytest

from tools.mc1_convert import heights, water
from tools.mc1_convert.dat import DatMap, DatVertex
from tools.mc1_convert.elv import ElvMap, ElvVertex

MC1 = Path(os.environ.get("MC1_INSTALL", "A:/Games/MechCommander"))


def _dv(level, wet):
    sub = (2,) * 9 if wet else (3,) * 9
    return DatVertex(0, 0, 43 if wet else 1, level - 1, sub, 0, False)


def _setup(dip):
    side = 6
    wet = [r < 4 and c < 4 for r in range(side) for c in range(side)]
    dat = DatMap(side, side, [_dv(2, w) for w in wet])
    levels = [2] * 36
    levels[5 * 6 + 5] = dip                      # dry corner, lower than the plane
    elv = ElvMap(side, 1, [ElvVertex(lv, 0, 0, 0, 0, 0) for lv in levels])
    return elv, water.plan_water(dat)


def test_dry_dip_is_lifted():
    elv, plan = _setup(1)
    raw = heights.solve(elv, plan, guard=False)
    assert raw.below_after == 1
    hp = heights.solve(elv, plan)
    plane = hp.wblock["Elevation"]
    assert (hp.mode, hp.below_before, hp.below_after) == ("lift", 1, 0)
    assert hp.heights[35] == pytest.approx(plane + heights.FLOOD_EPS_WU)
    assert hp.max_lift_wu == pytest.approx(plane + heights.FLOOD_EPS_WU - raw.heights[35])
    assert hp.heights[:35] == raw.heights[:35]       # body and other dry vertices untouched


def test_no_change_when_dry_above_plane():
    elv, plan = _setup(2)
    hp = heights.solve(elv, plan)
    assert hp.mode == "none" and hp.heights == heights.solve(elv, plan, guard=False).heights


def test_deep_dip_lowers_pond_not_land():
    elv, plan = _setup(2)
    elv.vertices[35] = ElvVertex(-3, 0, 0, 0, 0, 0)      # 5 levels under the body level
    raw = heights.solve(elv, plan, guard=False)
    hp = heights.solve(elv, plan)
    assert hp.mode == "lower" and hp.below_after == 0 and hp.max_lift_wu == 0.0
    assert hp.wblock["Elevation"] < raw.wblock["Elevation"]
    dry = [i for i in range(36) if not plan.body[i]]
    assert [hp.heights[i] for i in dry] == [raw.heights[i] for i in dry]     # dry land keeps its height
    bed = max(hp.heights[i] for i in range(36) if plan.body[i])
    assert bed < hp.wblock["Elevation"]


def test_real_maps_below_plane_zero():
    if not (MC1 / "TERRAIN.FST").exists():
        pytest.skip("MC1 install missing")
    from tools.mc1_convert.dat import read_dat
    from tools.mc1_convert.elv import read_elv
    from tools.mc1_convert.fst import Mc1Fst
    from tools.mc1_convert.tiles import campaign_terrain_stems
    terrain = Mc1Fst.open(MC1 / "TERRAIN.FST")
    stems = campaign_terrain_stems(MC1)
    assert len(stems) >= 40
    for stem in stems:
        dat = read_dat(terrain.read(f"data/terrain/{stem}.dat"))
        elv = read_elv(terrain.read(f"data/terrain/{stem}.elv"))
        hp = heights.solve(elv, water.plan_water(dat))
        assert hp.below_after == 0, stem
