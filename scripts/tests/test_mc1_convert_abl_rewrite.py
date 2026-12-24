"""Tests for tools.mc1_convert.abl_rewrite (T18)."""

import json
import os
from pathlib import Path

import pytest

from tools.mc1_convert import abl_rewrite, abl_text
from tools.mc1_convert.obj import read_obj
from tools.mc1_convert.placement import Anchor, place

SAMPLES = Path(os.environ.get("MC1_SAMPLES", "G:/mc2-tmp/mc1-convert/samples"))
INSTALL = Path(os.environ.get("MC1_INSTALL", "A:/Games/MechCommander"))
STAND_INS = json.loads((Path(__file__).parents[2] / "tools/mc1_convert/stand_ins.json").read_text())

MODULE = """module M : integer;
const
  #include_ "misconst.abi"
var
  integer x;
function init;
  code
    x = getTerrainObjectPartId(15,183);
    setPotentialContact(x,0);
    setCaptureable(x, TRUE);
    if (isDeadorFled(PLAYER_FORCE)) then x = 1; endif;
    #include_ "1_1INIT.ABI"
endfunction;
code
  init;
endmodule.
"""


def anchors():
    return {(15, 183): Anchor(15, 183, (148, 190), 110846, 640, 448.0, 1344.0)}


def test_mission_rewrite_synthetic():
    out, rep = abl_rewrite.rewrite_mission(MODULE, anchors(), {})
    assert "getTerrainObjectPartId(148,190)" in out
    assert "mc1SetPotentialContact(x,0)" in out and "setCapturable(x, TRUE)" in out
    assert "mc1IsDeadOrFled(PLAYER_FORCE)" in out
    assert out.index("function mc1IsDeadOrFled") < out.index("function init")
    assert '#include_ "mc1_1_1init.abi"' in out and '#include_ "misconst.abi"' in out
    assert rep.anchors_rewritten == 1 and not rep.unresolved
    assert rep.renamed_calls == {"setpotentialcontact": 1, "setcaptureable": 1, "isdeadorfled": 1}
    assert abl_text.module_header(out)[1] == "M"


def test_unresolved():
    src = "function f; code x = getterrainobjectpartid(a, 3); y = getterrainobjectpartid(1, 2); endfunction;"
    _, rep = abl_rewrite.rewrite_include(src, {}, {})
    assert len(rep.unresolved) == 2 and rep.anchors_rewritten == 0


def test_brain_without_helpers_is_untouched_but_includes():
    src = 'module B : integer;\n#include_ "OConst.abi"\nfunction Init;\ncode\nendfunction;\ncode\nendmodule.\n'
    out, rep = abl_rewrite.rewrite_brain(src, {})
    assert "mc1IsDeadOrFled" not in out and '"oconst.abi"' in out


def _read(name):
    p = SAMPLES / "missions" / name
    if not p.exists():
        pytest.skip(f"missing {p}")
    return p.read_text(encoding="latin-1")


def test_real_1_1init():
    from tools.mc1_convert.fst import Mc1Fst
    fst = INSTALL / "MISSION.FST"
    if not fst.exists():
        pytest.skip("no MC1 install")
    src = Mc1Fst.open(fst).read("data/missions/1_1init.abi").decode("latin-1")
    objp = SAMPLES / "terrain" / "m0101.obj"
    if not objp.exists():
        pytest.skip("no m0101.obj")
    refs = abl_rewrite.literal_anchor_refs(src)
    rank = {int(k): v for k, v in STAND_INS["class_rank"].items()}
    _, anc, _ = place(read_obj(objp.read_bytes()), 120, STAND_INS, refs, rank)
    out, rep = abl_rewrite.rewrite_include(src, anc, {})
    assert rep.anchors_rewritten == 13 and not rep.unresolved
    assert "getterrainobjectpartid(148,190)" in out
    assert rep.renamed_calls["setcaptureable"] == 2
    assert rep.renamed_calls["setpotentialcontact"] == 8


def test_setsalvage_becomes_noop_helper():
    src = "module M : integer;\nfunction f;\ncode\n  setSalvage(x,120,2);\nendfunction;\ncode\nendmodule.\n"
    out, rep = abl_rewrite.rewrite_mission(src, {}, {})
    assert "mc1SetSalvage(x,120,2)" in out and "function mc1SetSalvage" in out
    assert rep.renamed_calls == {"setsalvage": 1}


def test_brain_patrol_calls_use_the_module_local_copy():
    # corebrain's lower-case "patrol" shadows the orders library Patrol, so the call must not stay Patrol(
    from tools.mc1_convert.abl_rewrite import rewrite_brain
    out, rep = rewrite_brain("module M : integer;\nfunction Init;\ncode\nendfunction;\ncode\n  x = Patrol(P,3,1,5);\nendmodule.\n", {})
    assert rep.renamed_calls == {"patrol": 1}
    assert "function mc1Patrol(path thisPath" in out and "= mc1Patrol(P,3,1,5)" in out
    assert out.index("function mc1Patrol(") < out.index("function Init")


def test_settrainspeed_becomes_noop_helper():
    src = "module M : integer;\nfunction f;\ncode\n  SetTrainSpeed(512000,8.0);\nendfunction;\ncode\nendmodule.\n"
    out, rep = abl_rewrite.rewrite_mission(src, {}, {})
    assert "mc1SetTrainSpeed(512000,8.0)" in out and "function mc1SetTrainSpeed" in out


def test_force_count_calls_use_group_aware_helpers():
    src = "function f;\ncode\n  x = NumAlive(ALLIED_FORCE);\n  y = NumVehicleType(APC_TYPE, PLAYER_FORCE, z);\n  w = NumDead(CLAN_FORCE);\nendfunction;\ncode\n  f;\nendmodule.\n"
    out, rep = abl_rewrite.rewrite_mission(src, {}, {})
    assert "mc1NumAlive(ALLIED_FORCE)" in out and "mc1NumVehicleType(APC_TYPE" in out and "mc1NumDead(CLAN_FORCE)" in out
    assert "mc1NumAlive" in out
    brain, brep = abl_rewrite.rewrite_brain(src, {})
    assert "NumAlive(ALLIED_FORCE)" in brain and "mc1NumAlive" not in brain


def test_a_salvaged_mech_counts_as_dead():
    from tools.mc1_convert import actor_ids
    salvaged = "if ((objectClass({0}) == 2) AND (objectSide({0}) == PLAYER_FORCE)) then"
    body = abl_rewrite.MC1_HELPERS.split("function mc1NumDead")[1].split("endfunction;")[0]
    assert salvaged.format("x") in body and salvaged.format("Unit") in actor_ids._IS_DEAD


def test_trunc_of_integer_random_is_dropped():
    src = "function f;\ncode\n  x = trunc(random(35));\n  y = trunc(r);\nendfunction;\ncode\n  f;\nendmodule.\n"
    out, _ = abl_rewrite.rewrite_mission(src, {}, {})
    assert "x = random(35);" in out and "y = trunc(r);" in out


def test_scripted_strikes_use_our_numbers():
    src = "module b : integer;\ncode\n  CallStrikeEx(507,-1,1.0,2.0,-1.0,TRUE,4.0);\n  callstrike (508,-1,507.0,2.0,0.0,true);\nendmodule.\n"
    out, _ = abl_rewrite.rewrite_brain(src, {})
    assert "CallStrikeEx(0,-1,1.0" in out and "callstrike (0,-1,507.0" in out


def test_a_spotter_calls_strikes_unless_its_brain_says_otherwise():
    brain = 'function Init;\n  code\n    #include_ "ubinit.abi"\n    SetEngageRadius(275);\nendfunction;\ncode\n  initOrders;\n'
    out = abl_rewrite.spotter(brain, [4] * 8 + [8] * 25)
    assert "if (here[2] > 154.5) then\n\t\t\tsight = 200.0;" in out and "initOrders;\n  if (mc1SpotterCalls) then" in out
    assert out.index("ubinit") < out.rindex("TACTIC_CALL_STRIKE") < out.index("SetEngageRadius(275)")


def test_no_allied_commander_counts_zero_without_group_walk():
    src = "function f;\ncode\n  x = NumAlive(ALLIED_FORCE);\nendfunction;\ncode\n  f;\nendmodule.\n"
    out, _ = abl_rewrite.rewrite_mission(src, {}, {})
    assert "ALLIED_LANCE0 + 15" not in out and "MC1_ALLIED_RANGE" not in out
    with_allies, _ = abl_rewrite.rewrite_mission(src, {}, {}, allied=True)
    assert "ALLIED_LANCE0 + 15" in with_allies


def test_mis0101_cache_and_audio():
    from tools.mc1_convert.fst import Mc1Fst
    if not (INSTALL / "MISSION.FST").exists():
        pytest.skip("MC1 archive unavailable")
    source = Mc1Fst.open(INSTALL / "MISSION.FST").read("data/missions/mis0101.abl").decode("latin1")
    out, _ = abl_rewrite.rewrite_mission(source, {}, {})
    for name, value in abl_rewrite.MC1_AUDIO_IDS.items():
        assert f"MC1_{name} = {value};" in out
        assert f"(MC1_{name})" in out
    for obj, flag, component in (("LRMStack", "mc1LRMPaid", 120), ("Rbunker", "mc1BunkerPaid", 143)):
        assert f"static boolean {flag};" in out
        assert f"{flag} = FALSE;" in out
        assert f"NOT {flag}" in out
        assert f"mc1SetSalvage({obj},{component},2);" in out
        assert f"{flag} = TRUE;" in out
        assert f"objectSide({obj}) == PLAYER_FORCE" in out and f"objectSide({obj}) == 0" not in out
    assert "Reward = Count * 1000;" in out
    assert "objectSide(Obj) == PLAYER_FORCE" in abl_rewrite.MC1_HELPERS and "objectSide(Obj) == 0" not in abl_rewrite.MC1_HELPERS
    assert "addResourcePoints(Reward);" in out


def test_lookout_preserves_sensor_reveal_arguments():
    source = "setRevealed(1,200.0,aPoint); // lookout\n"
    out, report = abl_rewrite.rewrite_include(source, {}, {})
    assert out == source
    assert not report.unresolved


def _plan():
    from tools.mc1_convert import actor_ids
    from tools.mc1_convert.mission_src import Mc1Group, Mc1Mission, Mc1Part
    ps = [Mc1Part(1, 46, 0, False, 0, 0, 1, "PV", 0, 0.0, 0.0, 0.0, 1, 1, {})]
    return actor_ids.build_plan(Mc1Mission("s", "m", "b", "t", 0, False, [], [], ps, [Mc1Group(1, 0, (1,) + (0,) * 11)], []))


def test_capture_and_vehicleid_calls_use_unit_aware_helpers():
    src = "code\n n = isCaptured(CLAN_FORCE);\n k = NumCaptureDeadorFled(CLAN_STAR1);\n id = VehicleID(CLAN_STAR2, 1, 0);\n"
    out, rep = abl_rewrite.rewrite_mission(src, {}, {}, plan=_plan())
    assert "n = mc1IsCaptured(CLAN_FORCE);" in out
    assert "mc1NumCapturedDeadOrFled(CLAN_STAR1)" in out and "id = mc1UnitVehicleID(CLAN_STAR2, 1, 0);" in out
    body = out[out.index("code\n n ="):]
    for raw in ("isCaptured(CLAN_FORCE)", "NumCaptureDeadorFled(", "VehicleID(CLAN_STAR2"):
        assert raw not in body.replace("mc1IsCaptured(", "").replace("mc1UnitVehicleID(", "")
    for fn in ("mc1IsCaptured", "mc1NumCapturedDeadOrFled", "mc1UnitVehicleID"):
        assert f"function {fn}(" in out
    assert out.index("function mc1UnitRange(") < out.index("function mc1IsCaptured(") < out.index("code\n n =")


def test_warrior_with_only_iscaptured_gets_its_helper_chain_without_position():
    out, rep = abl_rewrite.rewrite_brain("module B : integer;\ncode\n if (isCaptured(CLAN_STAR0) > 0) then x = 1; endif;\n", {}, {}, _plan())
    assert "mc1IsCaptured(CLAN_STAR0)" in out
    for fn in ("mc1UnitRange", "mc1CapturedOne", "mc1IsCaptured"):
        assert f"function {fn}(" in out
    assert out.index("function mc1UnitRange(") < out.index("function mc1CapturedOne(") < out.index("function mc1IsCaptured(")
    assert "position" not in out and "mc1IsWithinArea" not in out
    out2, _ = abl_rewrite.rewrite_brain("module B : integer;\ncode\n x = NumCaptureDeadorFled(CLAN_FORCE);\n", {}, {}, _plan())
    assert "function mc1NumCapturedDeadOrFled(" in out2 and "position" not in out2


def test_capture_calls_are_left_alone_without_a_plan():
    out, rep = abl_rewrite.rewrite_brain("module B : integer;\ncode\n x = isCaptured(CLAN_FORCE);\n", {}, {})
    assert "isCaptured(CLAN_FORCE)" in out and "mc1IsCaptured" not in out


def test_mcx0101_has_no_polls_for_objects_it_does_not_declare():
    # dm_01 reuses module MissionBrain_1_1 but includes the 1_1MX* files: LRMStack and Rbunker are undefined there and fail the whole script
    src = """module MissionBrain_1_1 : integer;
const
    #include_ "misconst.abi"
var
    integer x;
    #include_ "1_1MXVR.ABI"
code
    x = 1;
endmodule.
"""
    out, _ = abl_rewrite.rewrite_mission(src, {}, {})
    assert "LRMStack" not in out and "Rbunker" not in out
    assert "static boolean mc1LRMPaid;" in out   # the declared state stays, only the polls that name the objects go
    declared, _ = abl_rewrite.rewrite_mission(src.replace("1_1MXVR.ABI", "1_1VAR.ABI"), {}, {})
    assert "NOT mc1LRMPaid" in declared and "(LRMStack > 0)" in declared


def test_capture_units_are_flagged_capturable_in_the_module_tick():
    # dm_06: the engine refuses a capture order on a vehicle without the flag, and the converted objective is only a script flag
    src = "module M : integer;\nvar\n  integer x;\nfunction f;\n  code\n    x = 1;\nendfunction;\ncode\n    x = 2;\nendmodule.\n"
    out, _ = abl_rewrite.rewrite_mission(src, {}, {}, capture_ids=(728, 729))
    tick = out[out.rindex("code"):]
    assert "setCapturable(728, TRUE);" in tick and "setCapturable(729, TRUE);" in tick
    assert "setCapturable" not in out[:out.rindex("code")]
    assert "setCapturable" not in abl_rewrite.rewrite_mission(src, {}, {})[0]


def test_capture_ids_are_the_vehicles_the_script_itself_makes_capturable():
    # 0303: the trucks (star 0) are capturable, the guards the objective's CLAN_FORCE count walks over are not
    inc = "setCaptureable(getVehicleID(CLAN_FORCE,0,5),TRUE);\n setCaptureable(getVehicleID(CLAN_FORCE, 0, 0), TRUE);\n setCaptureable(HQ, TRUE);\n"
    main = "code\n if (isCaptured(CLAN_FORCE) >= 4) then x = getVehicleID(CLAN_FORCE,4,0); endif;\n"
    assert abl_rewrite.capture_ids([main, inc], _plan()) == (704, 709)
