"""mw4_convert map (S3) on synthetic MW4 meshes only: exact hill round trip, axes, border, passability, plain ground."""
from __future__ import annotations

import sys
from pathlib import Path

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(Path(__file__).resolve().parent)]
from test_mw4_convert_mission import template  # noqa: E402
from tools.mw4_convert import heights, mission  # noqa: E402
from tools.mw4_convert import map as mw4map  # noqa: E402
from tools.mw4_convert import terrain_packet as tp  # noqa: E402

SIDE_M = 1280.0
STEP_M = heights.SPACING / heights.UNITS_PER_M


def mesh(height_m):
    """Triangles (metres, MW4 axes: X right, Y up, Z towards the viewer) over a centred 1280 m square.
    Mesh vertices sit on every lattice vertex inside the map plus the map edge, so the lattice
    samples the mesh exactly. height_m(x, z) gives Y."""
    n = heights.lattice_n(SIDE_M)
    c = (np.arange(n) - n // 2) * STEP_M
    c = np.unique(np.concatenate((c[np.abs(c) < SIDE_M / 2], [-SIDE_M / 2, SIDE_M / 2])))
    x, z = np.meshgrid(c, c)
    y = height_m(x, z)
    p = np.stack((x, y, z), -1)
    a, b, d, e = p[:-1, :-1], p[:-1, 1:], p[1:, :-1], p[1:, 1:]
    return np.concatenate((np.stack((a, b, e), -2).reshape(-1, 3, 3), np.stack((a, e, d), -2).reshape(-1, 3, 3)))


def spike(x0, z0, top_m):
    return lambda x, z: np.where((np.abs(x - x0) < 1) & (np.abs(z - z0) < 1), top_m, 0.0)


def vertex_of(x_m, z_m, n):
    return int(round(z_m / STEP_M)) + n // 2, int(round(x_m / STEP_M)) + n // 2


def convert(tmp_path, r, ground=None, materials=None):
    files, pak, rep = mission.build(r, ground, materials, "mw4_t", "MW4 t", *template(tmp_path), lance=1, enemies=1)
    mission.write(tmp_path / "out", "mw4_t", files, pak)
    return (tmp_path / "out/data/missions/mw4_t.pak").read_bytes(), rep


def test_made_up_hill_survives_the_round_trip_exactly(tmp_path):
    n = heights.lattice_n(SIDE_M)
    hill = lambda x, z: 40.0 * np.clip(1 - np.hypot(x - 300, z + 200) / 250, 0, None)  # noqa: E731
    r = heights.rasterise(mesh(hill))
    assert (r.n, r.holes, r.err_max_m) == (n, 0, pytest.approx(0, abs=1e-9))
    raw, rep = convert(tmp_path, r)
    back = tp.read_heights(raw)
    assert back.dtype == np.float32 and (back == r.heights).all()
    c = (np.arange(n) - n // 2) * STEP_M
    want = np.float32(hill(*np.meshgrid(np.clip(c, -640, 640), np.clip(c, -640, 640))) * heights.UNITS_PER_M)
    assert np.abs(back - want).max() <= 1e-4 * want.max() and back.max() > 150
    assert rep["holes"] == 0 and rep["err_median_m"] == pytest.approx(0, abs=1e-9)


def test_landmark_that_is_not_symmetric_fixes_both_axes(tmp_path):
    """A spike at MW4 X = +300 m, Z = -200 m (right, away from the viewer) must stand at MC2 x > 0 (east),
    y > 0 (north); a lower one at X = -300 m only tells the two apart."""
    n = heights.lattice_n(SIDE_M)
    tall, low = (300 // STEP_M * STEP_M, -(200 // STEP_M) * STEP_M), (-(300 // STEP_M) * STEP_M, 0.0)
    shape = lambda x, z: spike(*tall, 60.0)(x, z) + spike(*low, 20.0)(x, z)  # noqa: E731
    raw, rep = convert(tmp_path, heights.rasterise(mesh(shape)))
    back = tp.read_heights(raw)
    row, col = np.unravel_index(np.argmax(back), back.shape)
    assert (row, col) == vertex_of(*tall, n)
    x, y = mw4map.vertex_world(row, col, n)
    assert (x, y) == pytest.approx(mw4map.mw4_to_mc2(*tall)) and x > 0 and y > 0
    assert rep["landmark"]["mc2_xy_wu"] == pytest.approx([x, y]) and rep["landmark"]["height_m"] == pytest.approx(60)
    lr, lc = vertex_of(*low, n)
    assert back[lr, lc] == np.float32(20 * heights.UNITS_PER_M) and mw4map.vertex_world(lr, lc, n)[0] < 0
    from tools.mapgen.extract import VERTEX
    from tools.mission_codec import packet
    v = np.frombuffer(packet(raw, 0), VERTEX).reshape(n, n)
    assert v["normal"][row, col + 1][0] > 0 and v["normal"][row - 1, col][1] > 0  # east and north faces


def test_border_repeats_the_edge_height_and_is_blocked():
    ramp = lambda x, z: 0.02 * (x + SIDE_M / 2) + 0.01 * (z + SIDE_M / 2)  # noqa: E731
    r = heights.rasterise(mesh(ramp))
    inside = np.flatnonzero(r.inside[r.n // 2])
    lo, hi = inside[0], inside[-1]
    assert lo > 0 and hi < r.n - 1
    assert (r.heights[:, :lo] == r.heights[:, [lo]]).all() and (r.heights[:, hi + 1:] == r.heights[:, [hi]]).all()
    assert (r.heights[:lo] == r.heights[[lo]]).all() and (r.heights[hi + 1:] == r.heights[[hi]]).all()
    flags = mw4map.cell_flags(r.heights, r.inside)
    c = mw4map.CELLS
    assert (flags[:, :lo * c] & mw4map.PASSABLE == 0).all() and (flags[:, hi * c:] & mw4map.PASSABLE == 0).all()
    assert (flags[:lo * c] & mw4map.PASSABLE == 0).all() and (flags[hi * c:] & mw4map.PASSABLE == 0).all()
    assert (flags[lo * c:hi * c, lo * c:hi * c] == mw4map.OPEN).all()
    rep = mw4map.passability(r.heights, r.inside, flags)
    assert rep["passable_share"] == 1.0 and rep["regions"] == 1 and rep["trapped_by"].startswith("nothing")


def test_steep_stands_that_trap_name_the_slope_limit():
    """A ring wall steeper than the cliff rule cuts the arena floor (and bits of its flat top) off the outer ring."""
    wall_m = mw4map.CLIFF_RISE / heights.UNITS_PER_M + 5
    ring = lambda x, z: np.where(np.abs(np.hypot(x, z) - 400) < STEP_M, wall_m, 0.0)  # noqa: E731
    r = heights.rasterise(mesh(ring))
    flags = mw4map.cell_flags(r.heights, r.inside)
    rep = mw4map.passability(r.heights, r.inside, flags)
    assert rep["regions"] >= 2 and rep["cut_off_share"] > 0.1 and rep["slope_blocked_share"] > 0
    assert rep["passable_share"] == pytest.approx(rep["largest_region_share"] + rep["cut_off_share"], abs=2e-4)
    assert rep["trapped_by"] == mw4map.SLOPE_LIMIT and "45 deg" in rep["trapped_by"]
    gentle = heights.rasterise(mesh(lambda x, z: ring(x, z) * 0.5))
    assert mw4map.passability(gentle.heights, gentle.inside, mw4map.cell_flags(gentle.heights, gentle.inside))[
        "regions"] == 1


def test_unreadable_ground_gives_plain_ground_and_says_so(tmp_path):
    from PIL import Image
    r = heights.rasterise(mesh(lambda x, z: 0 * x))
    _, rep = convert(tmp_path, r)
    assert rep["ground"].startswith("plain") and rep["players"] == 1 and rep["enemies"] == 1
    im = np.asarray(Image.open(tmp_path / "out/data/textures/mw4_t.tga").convert("RGB"))
    assert (im == mission.PLAIN_GROUND).all()
    _, rep = convert(tmp_path, r, np.full((32, 32, 3), 90, np.uint8), np.zeros((32, 32), np.uint8))
    assert rep["ground"] == "map ground images"


def test_bad_height_grid_refused():
    from tools.mapgen.extract import VERTEX
    with pytest.raises(tp.PacketError):
        tp.terrain_packet(np.full((4, 4), np.nan, np.float32), np.zeros((4, 4), "<u4"), np.zeros((), VERTEX))
