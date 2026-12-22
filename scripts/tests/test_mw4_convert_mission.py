"""mw4_convert map emitter on synthetic data only: orientation, cliffs, regions, pak/FIT round trip."""
from __future__ import annotations

import io
import sys
from pathlib import Path

import numpy as np
import pytest
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(Path(__file__).resolve().parent)]
from test_mw4_convert_readers import T, arm_entry, build_vbd, rec  # noqa: E402
from tools.mapgen.extract import VERTEX  # noqa: E402
from tools.mission_codec import fit_sections, packet  # noqa: E402
from tools.mw4_convert import __main__ as cli  # noqa: E402
from tools.mw4_convert import armature, heights, mission, vbd  # noqa: E402
from tools.pak_append import PacketRecord, make_zlib_payload, write_pak  # noqa: E402

BS = chr(92)
SIDE_M = 1280.0


def raster(bumps=()):
    """Flat 1280 m map on its 60-vertex lattice with raised vertices [(iz, ix, height)]."""
    n = heights.lattice_n(SIDE_M)
    pos = (np.arange(n) - n // 2) * heights.SPACING / heights.UNITS_PER_M
    ok = np.abs(pos) <= SIDE_M / 2
    h = np.zeros((n, n), np.float32)
    for iz, ix, v in bumps:
        h[iz, ix] = v
    return heights.Raster(n, SIDE_M, -(n // 2) * heights.SPACING, heights.SPACING, heights.UNITS_PER_M, h,
                          ok[:, None] & ok[None, :], 0, 1.0, 0, 0, 0, 1)


def template(tmp_path):
    v = np.zeros((4, 4), VERTEX)
    v["type"], v["texture"], v["light"] = 2, 0xFFFF0005, 77
    write_pak([PacketRecord(0, 4, make_zlib_payload(v.tobytes()))], tmp_path / "t.pak")
    unit = "ul ObjectNumber = 1\nul Pilot = 9\nf PositionX = 0\nf PositionY = 0\nul SquadNum = 0\nul AlternativeStartIndex = 5\n"
    fit = ("FITini\n[Cameras]\nf PositionX = 1\nf PositionY = 1\nf StartRotation = 9\nf NewScale = 1\n[Water]\nf Elevation = 350\n"
           "[Terrain]\nf TerrainMinX = 0\nf TerrainMinY = 0\n[Artillery]\nl NumLargeStrikes = 0\n[MissionSettings]\n"
           'st MissionName = "x"\nb MissionNameUseResourceString = TRUE\nb BlurbUseResourceString = TRUE\n'
           "b Blurb2UseResourceString = TRUE\n[Weather]\nul MaxRainDrops = 0\n[TheSky]\nl SkyNumber = 4\n[Music]\nuc scenarioTuneNum = 0\n"
           "[Part2]\n" + unit + "[Part6]\n" + unit +
           '[Team0Objective1]\nst Title = "a"\nst Description = "b"\nb TitleUseResourceString = TRUE\nb DescriptionUseResourceString = TRUE\n'
           "b ActivateOnFlag = TRUE\nul NumActions = 1\nf MarkerX = 0\nf MarkerY = 0\nFITend\n")
    return (tmp_path / "t.pak").read_bytes(), fit.encode()


def test_hill_and_colour_land_in_the_same_quarter_and_survive_the_round_trip(tmp_path):
    iz, ix = 20, 42  # north (Z < 0) and east (X > 0)
    r = raster([(iz, ix, 60.0)])
    ground = np.full((64, 64, 3), (150, 130, 90), np.uint8)
    ground[8:24, 40:56] = (200, 40, 40)
    files, pak, rep = mission.build(r, ground, np.zeros((64, 64), np.uint8), "mw4_x", "MW4 x", *template(tmp_path))
    mission.write(tmp_path / "out", "mw4_x", files, pak)
    raw = (tmp_path / "out/data/missions/mw4_x.pak").read_bytes()
    v = np.frombuffer(packet(raw, 0), VERTEX).reshape(60, 60)
    assert np.unravel_index(np.argmax(v["height"]), (60, 60)) == (iz, ix) and v["height"].max() == 60.0
    assert v["normal"][iz, ix + 1][0] > 0 and v["normal"][iz - 1, ix][1] > 0  # east and north faces of the hill
    assert (v["light"] == 77).all() and (v["water"] == 0).all()
    im = np.asarray(Image.open(tmp_path / "out/data/textures/mw4_x.tga").convert("RGB"))
    assert im.shape == (1024, 1024, 3)
    t = im[int((iz + 0.5) * 1024 / 60), int((ix + 0.5) * 1024 / 60)]
    assert tuple(t) == (200, 40, 40)
    fit = fit_sections((tmp_path / "out/data/missions/mw4_x.fit").read_bytes())
    assert fit["parts"]["numparts"] == mission.PLAYERS + rep["enemies"]
    assert fit["terrain"]["terrainminx"] == -60 * 64 and fit["water"]["elevation"] == -10000
    x, y = fit["part1"]["positionx"], fit["part1"]["positiony"]
    assert (x, y) == pytest.approx(rep["player_wu"], abs=1e-3)
    assert not list((tmp_path / "out").rglob("*.tmp"))


def test_cliff_blocks_its_quads_and_the_border_is_closed():
    gentle = mission.cell_flags(raster([(30, 30, 80.0)]).heights, raster().inside)
    steep = mission.cell_flags(raster([(30, 30, 100.0)]).heights, raster().inside)
    assert (gentle[87:93, 87:93] == mission.OPEN).all()
    assert (steep[87:93, 87:93] == mission.BLOCKED).all() and (steep[84:87, 87:93] == mission.OPEN).all()
    assert (steep[0] == mission.BLOCKED | mission.BORDER).all()
    outside = np.argmax(raster().inside[30])
    assert (steep[90, 1:outside * 3] == mission.BLOCKED).all()


def test_units_stand_in_the_largest_region():
    open_cells = np.zeros((180, 180), bool)
    open_cells[80:100, 80:100] = True  # small island at the centre
    open_cells[110:170, 10:170] = True
    players, foes, sizes = mission.pick_spots(open_cells)
    assert sizes == [0, 400, 9600]
    assert all(r >= 112 for r, _ in players + foes) and len(set(players)) == mission.PLAYERS
    with pytest.raises(mission.MissionError):
        mission.pick_spots(np.zeros((60, 60), bool))


def test_units_start_on_level_ground_when_there_is_room():
    heights = np.zeros((60, 60), np.float32)
    heights[29:32, 29:32] = 27.0  # a walkable bump in the middle, too narrow for a level top
    level = mission.level_cells(heights)
    assert not level[27 * 3:32 * 3, 27 * 3:32 * 3].any() and level[10 * 3, 10 * 3] and not level[0].any()
    open_cells = np.ones((180, 180), bool)
    open_cells[[0, -1]] = open_cells[:, [0, -1]] = False
    bump = mission.pick_spots(open_cells)[0]
    flat, foes, _ = mission.pick_spots(open_cells, level=level)
    assert not level[bump[0]] and all(level[p] for p in flat + foes)
    assert mission.pick_spots(open_cells, level=np.zeros_like(level))[0] == bump  # no level ground: old rule


def _tga(rgb):
    s = io.BytesIO()
    Image.fromarray(rgb).save(s, format="TGA")
    return s.getvalue()


def map_archive():
    """One tile whose turned images have a marker in the Z < 0, X > 0 corner of the map."""
    items = [("maps" + BS + "m" + BS + "aa.erf", b"x")]
    want = np.zeros((32, 32, 3), np.uint8)
    want[0:4, 28:32] = 255
    stored = want[::-1, ::-1]
    for qr in (0, 1):
        for qc in (0, 1):
            items.append((BS.join(("textures", "maps", "m", "aa", "m_aa_1_%02d%02d.tga" % (qc, qr))),
                          _tga(stored[qr * 16:qr * 16 + 16, qc * 16:qc * 16 + 16])))
    mat = np.zeros((256, 256), np.uint8)
    mat[0, 255] = 7
    items.append(("maps" + BS + "m" + BS + "aa.material", mat[::-1, ::-1].tobytes()))
    return vbd.Vbd(build_vbd([(n, d, len(d)) for n, d in items])), want, mat


def test_ground_image_and_materials_are_turned_back():
    v, want, mat = map_archive()
    assert mission.tile_grid(v, "m") == 1
    assert (mission.ground_image(v, "m", 1) == want).all()
    assert (mission.material_grid(v, "m", 1) == mat).all()


def test_missing_tile_and_short_material_refused():
    names = ["maps" + BS + "m" + BS + t + ".erf" for t in ("aa", "ab", "ba")]
    with pytest.raises(mission.MissionError):
        mission.tile_grid(vbd.Vbd(build_vbd([(n, b"x", 1) for n in names])), "m")
    short = vbd.Vbd(build_vbd([("maps" + BS + "m" + BS + "aa.material", b"abc", 3)]))
    with pytest.raises(mission.MissionError):
        mission.material_grid(short, "m", 1)


def skeleton(left_x):
    p = "mechs%sm%sm.contents" % (BS, BS)
    items = [(p, arm_entry(rec("joint_world", T(0, 0, 0)))),
             (p + "[joint_world]{armature}", arm_entry(rec("joint_luleg", T(left_x, 0, 0)), rec("joint_ruleg", T(-left_x, 0, 0))))]
    return armature.read_armature(vbd.Vbd(build_vbd([(n, d, len(d)) for n, d in items])), "m")


def test_chirality_reads_the_left_side():
    assert mission.chirality(skeleton(0.5)) == 1
    assert mission.chirality(skeleton(-0.5)) == -1


def test_output_inside_the_mw4_install_refused(tmp_path):
    with pytest.raises(SystemExit, match="inside the MW4 install"):
        cli.main(["mission", str(tmp_path), "x", "--mc2", str(tmp_path), "--mods", str(tmp_path / "mods")])
    with pytest.raises(mission.MissionError):
        mission.stem_of("..%sx" % BS)
