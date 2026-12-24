"""Terrain look (lane 342): type mapping, colormap, row order, template and MOVE byte-identity."""

import os
from pathlib import Path
from types import SimpleNamespace as NS

import numpy as np
import pytest

from tools.mc1_convert import polyhaven_fetch, terrain_look as tl
from tools.mc1_convert.emit import convert_mission

INSTALL = Path(os.environ.get("MC1_INSTALL", "A:/Games/MechCommander"))
TEMPLATE = Path(os.environ.get("MC2_TEMPLATE", "A:/Games/mc2-srcdata"))
needs_cache = pytest.mark.skipif(bool(polyhaven_fetch.verify_cached(polyhaven_fetch.load_sets())), reason="poly haven cache missing")


def test_type_per_family_reaches_expected_material():
    want = {"grass": 1, "forest": 1, "dirt": 2, "sand": 2, "mud": 2, "concrete": 3, "road": 3, "rock": 0, "snow": 0, "ash": 0}
    for fam, mat in want.items():
        assert tl.type_material(tl.TYPE_OF_FAMILY[fam]) == mat, fam
    assert tl.TYPE_OF_FAMILY["grass"] == 9 and tl.TYPE_OF_FAMILY["forest"] == 8 and tl.TYPE_OF_FAMILY["road"] == 13


def test_water_body_is_sand_and_class0_void():
    doc = {"tiles": {"1": {"family": "grass"}}, "classes": {"1": {"family": "dirt"}}}
    elv = NS(vertices=[NS(tile=1)] * 3 + [NS(tile=9)])
    dat = NS(vertices=[NS(cls=1), NS(cls=0), NS(cls=1), NS(cls=1)])
    assert tl.vertex_families(elv, dat, [False, False, True, False], doc) == ["grass", "void", "sand", "dirt"]


def test_control_map_row_order_and_one_hot():
    fams = ["grass", "rock", "dirt", "concrete"]
    cm = tl.control_map(fams, 2)
    assert cm.shape == (2, 2, 4)
    assert cm[0, 0].tolist() == [0, 255, 0, 0] and cm[0, 1].tolist() == [255, 0, 0, 0]
    assert cm[1, 0].tolist() == [0, 0, 255, 0] and cm[1, 1].tolist() == [0, 0, 0, 255]


@needs_cache
def test_colormap_size_nonblank_and_row_order():
    side = 60
    fams = ["grass"] * (side * side // 2) + ["snow"] * (side * side // 2)   # vertex rows 0..29 grass, 30..59 snow
    lt = {"pitch": 50.0, "yaw": 11.0, **{f"{k}{c}": v for c, v in (("red", 255), ("green", 255), ("blue", 225))
                                         for k, v in (("light", v),)}, "ambientred": 71, "ambientgreen": 71, "ambientblue": 78}
    rgb, burn = tl.cook_colormap(side, fams, [False] * (side * side), [0.0] * (side * side), "plain", None, lt)
    n = tl.texture_side(side)
    assert rgb.shape == (n, n, 3) == burn.shape and rgb.std() > 5
    assert rgb[: n // 4].mean() < rgb[3 * n // 4:].mean() - 40     # image row 0 = vertex row 0 (grass dark, snow bright)


def _mission(tmp, look):
    if not (INSTALL / "MISSION.FST").exists() or not (TEMPLATE / "missions" / "mc2_01.pak").exists():
        pytest.skip("MC1 install or MC2 template missing")
    out = tmp / look / "data" / "missions"
    convert_mission(INSTALL, "mis0101", TEMPLATE, out, terrain_look=look)
    return out


@needs_cache
def test_template_terrain_packet_unchanged_and_move_identical(tmp_path):
    from tools.mission_codec import packet
    a, b = _mission(tmp_path, "template"), _mission(tmp_path, "tinted")
    pa, pb = (a / "mc1_0101.pak").read_bytes(), (b / "mc1_0101.pak").read_bytes()
    assert (tmp_path / "tinted" / "data" / "textures" / "mc1_0101.tga").stat().st_size > 1000
    assert "ColorMapName" in (b / "mc1_0101.fit").read_text(encoding="latin-1")
    assert "ColorMap" not in (a / "mc1_0101.fit").read_text(encoding="latin-1")
    assert not (tmp_path / "template" / "data" / "textures").exists()
    # packet 0 differs only in the type column; every other packet (objects, tacmap, MOVE) is byte-identical
    ta = np.frombuffer(packet(pa, 0), tl_vertex()); tb = np.frombuffer(packet(pb, 0), tl_vertex())
    assert (ta["type"] == 2).all() and set(np.unique(tb["type"])) <= set(tl.TYPE_OF_FAMILY.values())
    for f in ta.dtype.names:
        if f != "type":
            assert (ta[f] == tb[f]).all(), f
    for i in range(1, 12):
        try:
            x = packet(pa, i)
        except Exception:
            break
        assert x == packet(pb, i), i


def tl_vertex():
    from tools.mapgen.extract import VERTEX
    return VERTEX


def test_concrete_tile_off_the_paving_class_is_not_paving():
    doc = {"tiles": {"1": {"family": "concrete"}, "2": {"family": "concrete"}},
           "classes": {"1": {"family": "grass"}, "58": {"family": "concrete"}}}
    elv = NS(vertices=[NS(tile=1), NS(tile=2), NS(tile=1)])
    dat = NS(vertices=[NS(cls=1), NS(cls=58), NS(cls=9)])
    assert tl.vertex_families(elv, dat, [False] * 3, doc) == ["grass", "concrete", "dirt"]


def test_roads_become_road_pieces():
    kinds = [16, 2, 13, 41, 66, 62, 16, 0x4000 | 22, 22]
    dat = NS(vertices=[NS(cls=1, overlay_type=t) for t in kinds])
    elv = NS(vertices=[NS(overlay=3455)] * 9)
    got = tl.road_handles(elv, dat, [False] * 6 + [True] + [False] * 2)
    assert got.tolist() == [270, 256, 269, 299, 329, 0xFFFF, 0xFFFF, 276, 276]      # NS paved, EW dirt, dirt end W, rail, runway
