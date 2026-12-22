"""Tests for tools.mc1_convert.vehicle_types (lane 345): mc1NumVehicleType counts by MC1 type."""

import os
from pathlib import Path

import pytest

from tools.mc1_convert import abl_rewrite, vehicle_types as vt
from tools.mc1_convert.fit import parse_fit
from tools.mc1_convert.fst import Mc1Fst
from tools.mc1_convert.mission_src import Mc1Group, Mc1Mission, Mc1Part, read_mission

MC1 = Path(os.environ.get("MC1_ROOT", "A:/Games/MechCommander"))
needs_mc1 = pytest.mark.skipif(not (MC1 / "MISSION.FST").exists(), reason="MC1 install not present")


def _part(i, obj, cmdr=0):
    return Mc1Part(i, obj, 0, False, 0, 0, cmdr, "PV", 0, 0.0, 0.0, 0.0, 1, 1, {})


def _mission():
    parts = [_part(1, 46), _part(2, 402), _part(3, 402, 1), _part(4, 403)]
    groups = [Mc1Group(0, 0, (1, 2, 4)), Mc1Group(1, 0, (3,))]
    return Mc1Mission("s", "m", "b", "t", 0, False, [], [], parts, groups, [])


def test_mover_ids_follow_engine_formula():
    assert vt.mover_id(0, 0, 0) == 512
    assert vt.mover_id(1, 0, 0) == 512 + 16 * 12      # CLAN commander
    assert vt.mover_id(0, 2, 5) == 512 + 2 * 12 + 5


def test_table_groups_by_type_and_commander():
    t = vt.type_table(_mission())
    assert t[(402, 0)] == [513] and t[(402, 1)] == [704] and t[(403, 0)] == [514]


def test_apc_count_ignores_surviving_mech_and_other_vehicles():
    body = vt.helper_body(_mission(), ["x = NumVehicleType(APC_TYPE,PLAYER_FORCE,y);\n  APC_TYPE = 402;\n"])
    assert "VehicleType == 402" in body and "513" in body
    assert "(512)" not in body and "(514)" not in body        # the mech and the artillery are not counted
    assert body.index("PLAYER_FORCE") < body.index("(513)") < body.index("CLAN_FORCE") < body.index("(704)")
    out, _ = abl_rewrite.rewrite_mission("const\n APC_TYPE = 402;\ncode\n x = 1;\n", {}, {}, vehicle_body=body)
    assert "Start = PLAYER_VEHICLE0_LANCE0" not in out and "objectTypeId(513)" in out


def test_default_body_unchanged():
    out, _ = abl_rewrite.rewrite_mission("code\n x = 1;\n", {}, {})
    assert "Start = 512;" in out and "Start = 896;" in out and "MC1_VEHICLE_TABLE" not in out


def test_unresolved_type_emits_every_type():
    body = vt.helper_body(_mission(), ["x = NumVehicleType(t,PLAYER_FORCE,y);"])
    assert "VehicleType == 403" in body and "VehicleType == 46" in body


def test_object_type_query_answers_with_the_mc1_number():
    """MIS0401 looks for unit type 53 and MIS0103 for RAVEN_TYPE; a stand-in answers with its MC2 number."""
    src = "code\n if (objecttypeID(teamlist[curobj]) == 53) then\n  atlas = 1;\n endif;\n"
    body = vt.type_body(_mission(), [src])
    assert "if (Obj == 512) then\n\t\t\treturn(46);" in body and "if (Obj == 704) then\n\t\t\treturn(402);" in body
    out, _ = abl_rewrite.rewrite_mission(src, {}, {}, type_body=body)
    assert "mc1ObjectTypeID(teamlist[curobj]) == 53" in out and "return(46);" in out and "MC1_TYPE_TABLE" not in out
    assert out.count("return(objectTypeID(Obj));") == 1        # any other object still asks the engine
    assert vt.type_body(_mission(), ["x = NumVehicleType(APC_TYPE,PLAYER_FORCE,y);"]) == ""


@needs_mc1
@pytest.mark.parametrize("script, unit, typ", [("mis0103", 524, 48), ("mis0401", 524, 53), ("mis0401", 525, 402)])
def test_link_up_unit_is_found_by_type(script, unit, typ):
    fst = Mc1Fst.open(MC1 / "MISSION.FST")
    m = read_mission(parse_fit(fst.read(f"data/missions/{script}.fit").decode("latin-1")))
    body = vt.type_body(m, [fst.read(f"data/missions/{script}.abl").decode("latin-1")])
    assert f"if (Obj == {unit}) then\n\t\t\treturn({typ});" in body


@needs_mc1
def test_mis0102_real_table():
    fst = Mc1Fst.open(MC1 / "MISSION.FST")
    m = read_mission(parse_fit(fst.read("data/missions/mis0102.fit").decode("latin-1")))
    src = [fst.read("data/missions/mis0102.abl").decode("latin-1")]
    assert vt.queried_types(src, fst.read("data/missions/misconst.abi").decode("latin-1")) == {402}
    body = vt.helper_body(m, src, fst)
    assert "VehicleType == 402" in body and "VehicleType == 46" not in body
