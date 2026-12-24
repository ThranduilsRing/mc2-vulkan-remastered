"""Tests for tools.mc1_convert water, heights and move (T14-T16)."""

import os
from collections import Counter
from pathlib import Path

import pytest

from tools.mc1_convert import heights, move, water
from tools.mc1_convert.dat import DatMap, DatVertex
from tools.mc1_convert.elv import ElvMap, ElvVertex

SAMPLES = Path(os.environ.get("MC1_SAMPLES", "G:/mc2-tmp/mc1-convert/samples"))


def _dv(level, wet=False, cls=1):
    sub = (2,) * 9 if wet else (3,) * 9
    return DatVertex(0, 0, 43 if wet else cls, level - 1, sub, 0, False)


def _grid(levels, wet, side=6):
    return DatMap(side, side, [_dv(lv, w) for lv, w in zip(levels, wet)])


def _elv(levels, side):
    return ElvMap(side, 1, [ElvVertex(lv, 0, 0, 0, 0, 0) for lv in levels])


def test_water_small_component_is_painted():
    side = 6
    wet = [False] * 36
    for i in (0, 1):
        wet[i] = True
    levels = [1] * 36
    plan = water.plan_water(_grid(levels, wet))
    assert plan.body_level == 1
    assert not any(plan.body) and sum(plan.painted) == 2


def test_water_large_component_is_body():
    side = 6
    wet = [r < 4 and c < 4 for r in range(side) for c in range(side)]   # 16 vertices
    plan = water.plan_water(_grid([1] * 36, wet))
    assert sum(plan.body) == 16 and not any(plan.painted)


def test_heights_plane_between_bed_and_dry():
    side = 6
    wet = [r < 4 and c < 4 for r in range(side) for c in range(side)]
    levels = [1] * 36
    dat = _grid(levels, wet)
    plan = water.plan_water(dat)
    h = heights.vertex_heights(_elv(levels, side), plan)
    plane = heights.water_block(plan)["Elevation"] + 0.0
    top = plane + heights.water_block(plan)["ShallowDepth"] * 0   # plane elevation
    dry = [h[i] for i in range(36) if not plan.body[i]]
    bed = [h[i] for i in range(36) if plan.body[i]]
    assert max(bed) < plane < min(dry)
    assert top == plane


def test_heights_no_body():
    plan = water.plan_water(_grid([1] * 36, [False] * 36))
    assert plan.body_level is None and heights.water_block(plan) is None


def test_move_flags_synthetic():
    side = 6
    wet = [False] * 36
    dat = _grid([1] * 36, wet)
    plan = water.plan_water(dat)
    flags = move.cell_flags(dat, plan, move.load_table())
    assert len(flags) == (3 * side) ** 2
    assert flags[(3 * 2 + 1) * 18 + 3 * 2 + 1] == 0x402


def test_move_forest_overlay_62():
    dat = _grid([1] * 36, [False] * 36)
    dat.vertices[7] = DatVertex(0, 0, 1, 0, (0,) * 9, 62, False)
    dat.vertices[8] = DatVertex(0, 0, 1, 0, (0,) * 9, 0, False)
    dat.vertices[9] = DatVertex(0, 0, 0, 0, (0,) * 9, 62, False)
    flags = move.cell_flags(dat, water.plan_water(dat), move.load_table())
    cell = lambda i: flags[(3 * (i // 6) + 1) * 18 + 3 * (i % 6) + 1]
    assert cell(7) == 1026 and cell(8) == 2 and cell(9) == 2


@pytest.fixture(scope="module")
def m0101():
    from tools.mc1_convert.dat import read_dat
    from tools.mc1_convert.elv import read_elv
    p = SAMPLES / "terrain" / "m0101.dat"
    if not p.exists():
        pytest.skip(f"missing {p}")
    return read_dat(p.read_bytes()), read_elv(p.with_suffix(".elv").read_bytes())


def test_m0101_water(m0101):
    dat, elv = m0101
    plan = water.plan_water(dat)
    assert sum(plan.wet) == 2126
    assert Counter(plan.levels[i] for i in range(len(plan.wet)) if plan.wet[i]) == \
        {1: 1942, 4: 81, 2: 59, 6: 26, 3: 10, 9: 4, 5: 4}
    assert plan.body_level == 1
    assert 1800 <= sum(plan.body) <= 1942
    wb = heights.water_block(plan)
    h = heights.vertex_heights(elv, plan)
    dry1 = [h[i] for i in range(len(h)) if plan.levels[i] == 1 and not plan.wet[i]]
    assert dry1 and min(dry1) > wb["Elevation"]


def test_m0101_move(m0101):
    dat, _ = m0101
    plan = water.plan_water(dat)
    flags = move.cell_flags(dat, plan, move.load_table())
    assert len(flags) == 360 * 360
    n_water = sum(1 for f in flags if f & 0x08000000)
    assert n_water >= 9 * sum(plan.body)


def test_low_walls_close_only_when_nothing_is_cut_off():
    import numpy as np
    flags = np.full((9, 9), move.OPEN, np.int64)
    across = [(4, c) for c in range(9)]
    assert not move.block_walls(flags, across, [(0, 0), (8, 8)]) and (flags == move.OPEN).all()
    assert move.block_walls(flags, across[:-1], [(0, 0), (8, 8)]) and flags[4, 0] == 2
    assert move.path_points(["Path1[0,0] = -10.5;\n Path1[0,1] = 20;\n"]) == [(-10.5, 20.0)]
