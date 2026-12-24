"""mw4_convert map emitter on synthetic data only: orientation, cliffs, regions, pak/FIT round trip."""
from __future__ import annotations

import io
import json
import struct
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
from tools.mw4_convert import armature, heights, mission, play, vbd  # noqa: E402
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
    unit = "ul ObjectNumber = 1\nul Pilot = 9\nf PositionX = 0\nf PositionY = 0\nul SquadNum = 0\nul AlternativeStartIndex = 5\nst CSVFile = \"Werewolf\"\nul VariantNumber = 5\n"
    fit = ("FITini\n[Cameras]\nf PositionX = 1\nf PositionY = 1\nf StartRotation = 9\nf NewScale = 1\n[Water]\nf Elevation = 350\n"
           "[Terrain]\nf TerrainMinX = 0\nf TerrainMinY = 0\n[Artillery]\nl NumLargeStrikes = 0\n[MissionSettings]\n"
           'st MissionName = "x"\nb MissionNameUseResourceString = TRUE\nb BlurbUseResourceString = TRUE\n'
           "b Blurb2UseResourceString = TRUE\n[Weather]\nul MaxRainDrops = 0\n[TheSky]\nl SkyNumber = 4\n[Music]\nuc scenarioTuneNum = 0\n"
           "[Objectives Version]\nul Version = 3\n[Part2]\n" + unit + "[Part6]\n" + unit +
           '[Team0Objective1]\nst Title = "a"\nst Description = "b"\nb TitleUseResourceString = TRUE\nb DescriptionUseResourceString = TRUE\n'
           "b ActivateOnFlag = TRUE\nul NumConditions = 4\nul NumActions = 1\nul NumFailureConditions = 2\nul NumFailureActions = 2\n"
           "f MarkerX = 0\nf MarkerY = 0\nFITend\n")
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
    with pytest.raises(mission.MissionError, match="no AA..DD"):
        mission.tile_grid(vbd.Vbd(build_vbd([("x", b"y", 1)])), "m")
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


def chassis_mod(mods, name="argus", ident=None, stem=None, manifest=None):
    stem = stem or "mw4_" + name
    manifest = {"id": stem, "type": "assets", "capabilities": ["package_chassis"]} if manifest is None else manifest
    for rel, text in (("mod.json", json.dumps(manifest)), ("data/defs/chassis/mw4/%s/chassisdef.fit" % name,
                                           'FITini\n[Chassis]\nst ChassisId = "%s"\nst Stem = "%s"\nf Payload = 10\n' % (ident or "mw4:" + name, stem)),
                      ("data/objects/%s.csv" % stem, "x"), ("data/tgl/%s.glb" % stem, "x")):
        f = mods / stem / rel
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_text(text)


class Stock:
    def __init__(self, gone=()):
        self.gone = gone

    def has(self, name):
        return name.rsplit("/", 1)[1] not in self.gone


def test_objective_can_complete_the_fit_has_its_version_block_and_counts(tmp_path):
    files, pak, rep = mission.build(raster(), None, None, "mw4_x", "MW4 x", *template(tmp_path), chassis=("mw4_argus", 1190),
                                    enemies=1)
    fit = fit_sections(files["data/missions/mw4_x.fit"])
    assert fit["objectives version"]["version"] == 3 and fit["team0objectives"]["numobjectives"] == 1
    goal = fit["team0objective0"]
    assert (goal["numconditions"], goal["numfailureconditions"], goal["numfailureactions"], goal["numactions"]) == (1, 0, 0, 0)
    assert fit["team0objective0condition0"]["conditionspeciesstring"] == "DestroyAllEnemyUnits"
    me = fit["part1"]
    assert (me["objectnumber"], me["csvfile"], me["variantnumber"]) == (1190, "mw4_argus", mission.VARIANT)
    assert fit["part2"]["objectnumber"] == 1  # the others stay what the template had


def test_a_row_of_units_each_with_its_own_mech_the_middle_one_first(tmp_path):
    open_cells = np.ones((60, 60), bool)
    players, foes, _ = mission.pick_spots(open_cells, 1, 4, row=True)
    assert len({r for r, _ in players}) == 1 and sorted(c - min(c for _, c in players) for _, c in players) == [0, 2, 4, 6]
    assert players[0][1] == sorted(c for _, c in players)[2]  # the middle of four: the camera starts on the first unit
    chassis = [("mw4_a", 1188), ("mw4_b", 1189), ("mw4_c", 1190)]
    files, pak, rep = mission.build(raster(), None, None, "mw4_x", "MW4 x", *template(tmp_path), chassis=chassis,
                                    lance=4, enemies=1, row=True)
    fit = fit_sections(files["data/missions/mw4_x.fit"])
    assert [(fit["part%d" % i]["objectnumber"], fit["part%d" % i]["csvfile"]) for i in (1, 2, 3)] == [
        (1188, "mw4_a"), (1189, "mw4_b"), (1190, "mw4_c")]
    assert fit["part4"]["objectnumber"] == 1  # the fourth keeps the template's mech
    assert json.loads(files["mod.json"])["dependencies"] == ["mw4_a", "mw4_b", "mw4_c"]
    assert fit["cameras"]["positionx"] == pytest.approx(fit["part1"]["positionx"])


def test_named_enemies_carry_their_own_mech_and_start_far_from_the_player(tmp_path):
    foe_chassis = [("mw4_b", 1189), ("mw4_a", 1188), ("mw4_c", 1190)]
    files, pak, rep = mission.build(raster(), None, None, "mw4_x", "MW4 x", *template(tmp_path), chassis=("mw4_a", 1188),
                                    lance=1, enemies=3, foe_chassis=foe_chassis)
    fit = fit_sections(files["data/missions/mw4_x.fit"])
    assert [(fit["part%d" % i]["objectnumber"], fit["part%d" % i]["csvfile"]) for i in (1, 2, 3, 4)] == [
        (1188, "mw4_a"), (1189, "mw4_b"), (1188, "mw4_a"), (1190, "mw4_c")]
    assert json.loads(files["mod.json"])["dependencies"] == ["mw4_a", "mw4_b", "mw4_c"]
    me = (fit["part1"]["positionx"], fit["part1"]["positiony"])
    assert all(np.hypot(fit["part%d" % i]["positionx"] - me[0], fit["part%d" % i]["positiony"] - me[1]) >= mission.MIN_FOE_WU
               for i in (2, 3, 4))
    with pytest.raises(mission.MissionError, match="nearer"):
        mission.pick_spots(np.ones((60, 60), bool), 1, near_wu=100.0, far_wu=300.0)


def test_object_number_follows_the_sorted_chassis_ids(tmp_path):
    chassis_mod(tmp_path, "argus")
    chassis_mod(tmp_path, "zeta", "howto:boxwalker", stem="mw4_zeta")  # a pick, never named: not mounted
    chassis_mod(tmp_path, "yak", "zzz:yak", stem="mw5_mechs")  # not an add-on pick: always mounted
    chassis_mod(tmp_path, "abc", "aaa:abc", stem="always_on", manifest={"type": "assets", "hidden": True, "capabilities": ["package_chassis"]})  # hidden: not a pick
    ids = mission.chassis_ids(tmp_path, ("mw4_argus",))
    assert sorted(ids) == ["aaa:abc", "mw4:argus", "zzz:yak"]
    assert mission.object_number(1188, ids, "mw4:argus") == 1189
    assert mission.object_number(1188, ["mw4:argus"], "mw4:argus") == 1188
    assert mission.object_number(1188, ["aaa:abc", "mw4:argus"], "mw4:argus") == 1189
    with pytest.raises(mission.MissionError):
        mission.object_number(1188, ids, "mw4:nope")


def test_an_unnamed_chassis_pick_does_not_move_the_number(tmp_path):
    """The howto's own chassis mod is an add-on pick: the game mounts it only when named, so it cannot move mw4:argus."""
    chassis_mod(tmp_path, "argus")
    chassis_mod(tmp_path, "boxwalker", "howto:boxwalker", stem="howto-chassis")
    ids = mission.chassis_ids(tmp_path, ("mw4_argus",))
    assert ids == ["mw4:argus"]
    assert mission.object_number(1188, ids, "mw4:argus") == 1188
    named = mission.chassis_ids(tmp_path, ("mw4_argus", "howto-chassis"))
    assert mission.object_number(1188, named, "mw4:argus") == 1189


@pytest.mark.parametrize("manifest", [
    {"type": "assets", "capabilities": []},                                      # no package_chassis capability
    {"type": "campaign", "capabilities": ["package_chassis"]},                   # a campaign never registers as an add-on
    {"type": "assets", "capabilities": ["package_chassis"], "campaign": "x"},
])
def test_a_mod_the_game_does_not_mount_for_chassis_adds_no_id(tmp_path, manifest):
    chassis_mod(tmp_path, "argus")
    chassis_mod(tmp_path, "aaa", "aaa:first", stem="always_on", manifest=manifest)
    assert mission.chassis_ids(tmp_path, ("mw4_argus",)) == ["mw4:argus"]


def test_a_folder_without_a_readable_mod_json_adds_no_id(tmp_path):
    chassis_mod(tmp_path, "argus")
    chassis_mod(tmp_path, "aaa", "aaa:first", stem="always_on")
    (tmp_path / "always_on" / "mod.json").write_text("not json")
    assert mission.chassis_ids(tmp_path, ("mw4_argus",)) == ["mw4:argus"]


def test_object2_packet_count():
    assert mission.object2_count(struct_header(1188)) == 1188
    with pytest.raises(mission.MissionError):
        mission.object2_count(b"\x00" * 16)


def struct_header(n):
    import struct
    return struct.pack("<II", 0xFEEDFACE, (n + 2) * 4) + b"\x00" * (n * 4)


@pytest.mark.parametrize("gone", ["mod.json", "data/defs/chassis/mw4/argus/chassisdef.fit", "data/objects/mw4_argus.csv",
                                  "data/tgl/mw4_argus.glb"])
def test_a_missing_mech_file_stops_with_its_name(tmp_path, gone):
    chassis_mod(tmp_path)
    mission.require_files(tmp_path, "argus", Stock())
    (tmp_path / "mw4_argus" / gone).unlink()
    with pytest.raises(mission.MissionError, match=gone.replace("\\", "/")):
        mission.require_files(tmp_path, "argus", Stock())


@pytest.mark.parametrize("gone", list(mission.STOCK_PILOTS))
def test_a_missing_stock_pilot_or_brain_stops_with_its_name(tmp_path, gone):
    chassis_mod(tmp_path)
    with pytest.raises(mission.MissionError, match=gone):
        mission.require_files(tmp_path, "argus", Stock((gone,)))


def test_cli_refuses_a_missing_mech_file_before_reading_the_mw4_install(tmp_path):
    with pytest.raises(SystemExit, match="refused: run the mech command"):
        cli.main(["mission", str(tmp_path / "mw4"), "x", "--mc2", str(tmp_path), "--mods", str(tmp_path / "mods"),
                  "--mech", "argus"])


def play_pack(mods, number=1188):
    for rel in play.expected_files(mods, "m", "argus"):
        f = mods / rel
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(b"x")
    chassis_mod(mods)  # the real mod.json and chassis id over the placeholders
    fit = mods / "mw4_m/data/missions/mw4_m.fit"
    fit.write_bytes(b"[Part1]\r\nul ObjectNumber = %d\r\n[Part2]\r\nul ObjectNumber = 1\r\n" % number)


def test_play_pack_check_names_wrong_and_missing_files(tmp_path):
    play_pack(tmp_path)
    assert play.check(tmp_path, "m", "argus") == []
    log = tmp_path / "stderr.log"
    line = "[PACKAGE_CHASSIS] registered mw4:argus stem=mw4_argus objType=%d regions=1 hardpoints=1 payload=1.0\n"
    log.write_text(line % 1188)
    assert play.check(tmp_path, "m", "argus", log) == []
    log.write_text(line % 1189)
    assert "game registered 1189" in play.check(tmp_path, "m", "argus", log)[0]
    (tmp_path / "mw4_argus/data/tgl/mw4_argus.glb").unlink()
    assert play.check(tmp_path, "m", "argus") == ["missing: mw4_argus/data/tgl/mw4_argus.glb"]


def test_exact_names_are_not_picks_but_a_longer_name_is(tmp_path):
    chassis_mod(tmp_path, "argus")
    chassis_mod(tmp_path, "a", "bt:a", stem="bt2018_mechs")
    chassis_mod(tmp_path, "b", "bt:b", stem="bt2018_mechs_test")  # not the exact name: a pick, so not mounted
    chassis_mod(tmp_path, "c", "bt:c", stem="sample_x")  # sample_ is a prefix: not a pick
    assert sorted(mission.chassis_ids(tmp_path, ("mw4_argus",))) == ["bt:a", "bt:c", "mw4:argus"]


BROKEN_CHASSISDEFS = (
    'FITini\nst ChassisId = "aaa:b"\nst Stem = "s"\nf Payload = 1\n',            # no [Chassis] block
    '[Chassis]\nst ChassisId = "aaa:b"\nst Stem = "s"\n',                         # no Payload
    '[Chassis]\nst ChassisId = "aaa:b"\nf Payload = 1\n',                         # no Stem
    '[Chassis]\nst ChassisId = "hunchback"\nst Stem = "s"\nf Payload = 1\n',      # a core id
    '[Chassis]\nst ChassisId = "aaa:b"\nst Stem = "s"\nf Payload = 0\n',          # no payload
    '[Chassis]\nst ChassisId = "aaa:some-mech"\nst Stem = "s"\nf Payload = 1\n',  # '-' is not an id character
    '[Chassis]\nst ChassisId = "aaa:2x"\nst Stem = "s"\nf Payload = 1\n',         # a name starts with a letter
    '[Chassis]\nst ChassisId = "aaa:%s"\nst Stem = "s"\nf Payload = 1\n' % ("x" * 65),  # a name has at most 64 characters
)


@pytest.mark.parametrize("text", BROKEN_CHASSISDEFS)
def test_a_chassisdef_the_registry_rejects_adds_no_id(tmp_path, text):
    chassis_mod(tmp_path, "argus")
    chassis_mod(tmp_path, "q", "aaa:q", stem="mw5_mechs")
    (tmp_path / "mw5_mechs/data/defs/chassis/mw4/q/chassisdef.fit").write_text(text)
    assert mission.chassis_ids(tmp_path, ("mw4_argus",)) == ["mw4:argus"]


def test_ids_sort_in_lowercase(tmp_path):
    chassis_mod(tmp_path, "argus")
    chassis_mod(tmp_path, "z", "Zeta:x", stem="mw5_mechs")
    ids = mission.chassis_ids(tmp_path, ("mw4_argus",))
    assert sorted(ids) == ["mw4:argus", "zeta:x"]  # lowercase, as the registry reads it
    assert mission.object_number(1188, ["Zeta:x", "mw4:argus"], "mw4:argus") == 1188


def test_a_second_chassis_with_the_same_stem_is_dropped(tmp_path):
    chassis_mod(tmp_path, "argus")
    chassis_mod(tmp_path, "one", "aaa:one", stem="mw5_mechs")
    chassis_mod(tmp_path, "two", "aaa:two", stem="mw5_mechs")  # both chassisdefs say Stem = "mw5_mechs"
    assert sorted(mission.chassis_ids(tmp_path, ("mw4_argus",))) == ["aaa:one", "mw4:argus"]  # the first of the pair wins


def test_play_check_recomputes_the_number_from_the_mounted_chassis(tmp_path):
    play_pack(tmp_path, 1189)
    chassis_mod(tmp_path, "boxwalker", "howto:boxwalker", stem="howto-chassis")  # a pick that start never names
    bad = play.check(tmp_path, "m", "argus", count=1188)
    assert bad and "ObjectNumber 1189, the mounted chassis mods give 1188" in bad[0]
    play_pack(tmp_path, 1188)
    assert play.check(tmp_path, "m", "argus", count=1188) == []


def test_play_check_names_a_fit_without_part1(tmp_path):
    play_pack(tmp_path)
    (tmp_path / "mw4_m/data/missions/mw4_m.fit").write_bytes(b"[Part2]\r\nul ObjectNumber = 1\r\n")
    assert play.check(tmp_path, "m", "argus") == ["wrong: Part1 has no ObjectNumber"]


def test_play_start_is_the_direct_mission_start_the_proofs_use(tmp_path, monkeypatch):
    """--mission needs MC2_SMOKE_MODE (GameOS/gameos/gos_smoke.cpp); the mounted mods are the mission's and its deps only."""
    play_pack(tmp_path / "mods")
    seen = {}
    monkeypatch.setattr(play, "object2_count", lambda mc2: 1188)
    monkeypatch.setattr(play.subprocess, "call", lambda argv, cwd, env, stdout, stderr: seen.update(argv=argv, env=env) or 0)
    with pytest.raises(SystemExit) as stop:
        play.main(["start", "--mc2", str(tmp_path), "--map", "m"])
    assert stop.value.code == 0
    assert seen["argv"][1:] == ["--profile", "stock", "--mission", "mw4_m", "--duration", "86400"]
    env = seen["env"]
    assert (env["MC2_SMOKE_MODE"], env["MC2_ACTIVE_MOD"], env["MC2_MOD_DEPS"], env["MC2_PILOT_MODE"]) == ("1", "mw4_m", "mw4_argus", "1")
    assert (env["MC2_LOG"], env["MC2_NO_LAUNCHER"], env["MC2_LAUNCHER_ENV_JSON"]) == ("1", "1", "0")  # a log, no launcher, no saved picks


def test_play_start_refuses_a_number_the_mounted_chassis_do_not_give(tmp_path, monkeypatch):
    play_pack(tmp_path / "mods", 1189)
    monkeypatch.setattr(play, "object2_count", lambda mc2: 1188)
    monkeypatch.setattr(play.subprocess, "call", lambda *a, **k: pytest.fail("the game must not start"))
    with pytest.raises(SystemExit, match="refused: wrong: Part1 ObjectNumber 1189"):
        play.main(["start", "--mc2", str(tmp_path), "--map", "m"])


def test_first_enemy_lies_on_the_asked_bearing():
    open_cells = np.ones((180, 180), bool)
    open_cells[[0, -1]] = open_cells[:, [0, -1]] = False
    for deg in (0.0, 6.0, -20.0):
        players, foes, _ = mission.pick_spots(open_cells, 1, 1, foe_deg=deg)
        (r0, c0), (r1, c1) = players[0], foes[0]
        assert np.degrees(np.arctan2(r1 - r0, c1 - c0)) == pytest.approx(deg, abs=1.5)


HOST_TABLE = "\r\n".join((
    "BaseChassisInfo,,,,,,,", "Identification,,,ChasisStats,,,AllowComponents,", "MechName,Argus (MW4),,Tonnage,65,,x,",
    "HouseID,0,,Heat Index,40,,x,", "DescIndex,28925,,Load Index,32,,x,", "AbbrIndex,28959,,Total Armor,80,,x,",
    "EncyclopediaID,-1,,a,1,,x,", "HelpId,-1,,a,1,,x,", "LittleIcon,I,,a,1,,x,", "Animation,w,,a,1,,x,",
    "BigIcon,B,,a,1,,x,", "MechParts,4,,a,1,,x,", "LogisticsX,4,,,,,,", "")).encode("latin-1")


def test_the_figure_table_names_the_argus_with_its_weight_and_no_host_figure():
    """The game's cells: (row 5, col 2) is the string slot that names the host, (3, 5) the weight, (12, 2) the figure cell."""
    from tools.mw4_convert import mech
    rows = [r.split(",") for r in mech.chassis_table(HOST_TABLE, "Argus (MW4)", 60.0, 17.0).decode("latin-1").split("\r\n") if r]
    assert (rows[4][1], rows[2][4], rows[11][1]) == ("0", "60", str(mech.NO_ICON))  # no slot of the host's, 60 t, no host figure
    assert rows[2][1] == "Argus (MW4)" and rows[2][3] == "Tonnage" and rows[4][3] == "Load Index"  # nothing else moved
    with pytest.raises(mech.MechError):
        mech.chassis_table(b"MechName,x\r\n", "x", 60.0, 17.0)


def table_bytes(*sections):
    out = b"\0\0\0\0"
    for k, names in enumerate(sections):
        out += struct.pack("<I", len(names))
        for i, n in enumerate(names):
            out += struct.pack("<I", len(n)) + n.encode() + b"\0" + struct.pack("<HH", i, 256 * k)
    return out


def contents_rec(cls, ident, tag, x=0.0, z=0.0, size=100):
    b = bytearray(size)
    struct.pack_into("<I", b, 2, size)
    struct.pack_into("<I", b, 18, cls)
    struct.pack_into("<12f", b, 30, 1, 0, 0, x, 0, 1, 0, 5, 0, 0, 1, z)
    struct.pack_into("<HH", b, 94, ident, tag)
    return bytes(b)


def test_name_table_reads_sections_and_refuses_a_wrong_id():
    assert mission.name_table(table_bytes(["a", "bb"], ["c"])) == [["a", "bb"], ["c"]]
    bad = bytearray(table_bytes(["a", "bb"]))
    bad[-4] = 5
    with pytest.raises(mission.MissionError):
        mission.name_table(bytes(bad))


def test_contents_walk_names_buildings_and_props_skips_units_and_refuses_a_double_name():
    table = [["b0"]] + [[]] * 11 + [["p0", "p1"]]
    raw = contents_rec(mission.BUILDING, 0, 0) + contents_rec(0x1D5, 0, 0) + contents_rec(mission.PROP, 1, 0xC00, x=9) + b"\0\0"
    got = mission.placements(raw, table)
    assert [(g[0], g[3]) for g in got] == [("b0", mission.BUILDING), ("p1", mission.PROP)] and got[1][2][0, 3] == 9
    with pytest.raises(mission.MissionError):  # an entry named twice
        mission.placements(raw[:-2] + contents_rec(mission.BUILDING, 0, 0) + b"\0\0", table)
    with pytest.raises(mission.MissionError):  # the walk ends exactly 2 bytes before the file's end
        mission.contents_records(raw + b"\0")


@pytest.mark.parametrize("r00, r20, deg", [(1, 0, 0.0), (0, -1, 90.0), (0, 1, -90.0)])
def test_yaw_turns_the_game_way(r00, r20, deg):
    mat = np.zeros((3, 4))
    mat[0, 0], mat[2, 0] = r00, r20
    assert abs(mission.yaw_deg(mat) - deg) < 1e-6


def test_footprint_blocks_the_cells_under_a_tall_wall_and_not_a_floor():
    n, m = 60, np.hstack([np.eye(3), np.array([[40.0], [0], [30.0]])])
    wall = (np.array([[0, 0, 0], [20, 0, 0], [0, 10, 0.0]]), np.zeros((3, 3)), np.zeros((3, 2)), np.array([[0, 1, 2]]))
    floor = (np.array([[0, 0, 0], [20, 0, 0], [0, 0, 20.0]]), *wall[1:])
    hit = mission.footprint([("t", *wall)], m, n)
    rows, cols = np.nonzero(hit)
    assert len(cols) and cols.min() < cols.max() and rows.min() == rows.max()
    assert not mission.footprint([("t", *floor)], m, n).any()


def test_static_glb_carries_every_part_and_flips_the_frame():
    from tools.mw4_convert import mech
    v = np.array([[1.0, 2, 3], [4, 5, 6], [7, 8, 9]])
    prim = ("tex_a", v, np.tile([0.0, 1, 0], (3, 1)), np.zeros((3, 2)), np.array([[0, 1, 2]]))
    g = mech.static_glb("b", [prim, ("tex_b", *prim[1:])])
    jlen, = struct.unpack_from("<I", g, 12)
    doc = json.loads(g[20:20 + jlen])
    assert g[:4] == b"glTF" and len(doc["meshes"][0]["primitives"]) == 2 and len(doc["images"]) == 2
    assert doc["accessors"][0]["max"][1] < 0 < doc["accessors"][0]["max"][0]  # y and z negated, x kept


@pytest.mark.parametrize("text, level", [(b"x\r\nwaterlevel=24.000000\r\nwatertexture=a", 24.0), (b"terlevel=4.0\r\n", 4.0), (b"level=4.0", None),
                                        (b"waterlevel=-3.5\r\n", -3.5)])
def test_water_level_is_read_from_the_map_record_text(text, level):
    name = "maps" + BS + "m" + BS + "m.data{GameModel}"
    assert mission.water_level_m(vbd.Vbd(build_vbd([(name, b"\0" * 8 + text, 8 + len(text))])), "m") == level
    assert mission.water_level_m(vbd.Vbd(build_vbd([("a", b"b", 1)])), "m") is None


def test_a_map_with_water_sets_the_level_and_marks_the_vertices_at_or_below_it(tmp_path):
    r = raster([(20, 42, 100.0), (5, 5, 10 * heights.UNITS_PER_M)])  # the second stands exactly at the level
    files, pak, rep = mission.build(r, None, None, "mw4_x", "MW4 x", *template(tmp_path), water_m=10.0)
    assert fit_sections(files["data/missions/mw4_x.fit"])["water"]["elevation"] == pytest.approx(10 * heights.UNITS_PER_M, abs=1e-3)
    mission.write(tmp_path / "out", "mw4_x", files, pak)
    v = np.frombuffer(packet((tmp_path / "out/data/missions/mw4_x.pak").read_bytes(), 0), VERTEX).reshape(60, 60)
    assert v["water"].sum() == 60 * 60 - 1 and v["water"][20, 42] == 0 and rep["water_vertices"] == 60 * 60 - 1


def test_run_clips_of_the_mechs_go_into_the_mission_with_one_manifest_entry_each(tmp_path):
    for m in ("argus", "flea"):
        (tmp_path / ("mw4_" + m) / "data" / "tgl").mkdir(parents=True)
        (tmp_path / ("mw4_" + m) / "data" / "tgl" / ("mw4_%s_run.agl" % m)).write_bytes(m.encode())
    files = mission.run_overrides(tmp_path, ["argus", "flea"])
    entries = json.loads(files["data/anim_overrides/anims.json"])["overrides"]
    assert [(e["replaces"], e["gesture"], e["source"]) for e in entries] == [
        ("mech:mw4_argus", "Run", "mw4_argus_run.agl"), ("mech:mw4_flea", "Run", "mw4_flea_run.agl")]
    assert files["data/tgl/mw4_flea_run.agl"] == files["data/anim_overrides/mw4_flea_run.agl"] == b"flea"
