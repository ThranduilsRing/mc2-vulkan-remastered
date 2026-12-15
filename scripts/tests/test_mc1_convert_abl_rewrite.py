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


def test_undeclared_scratch_integers_get_declared():
    src = "module M : integer;\nvar\n  static integer a;\nfunction f;\ncode\n  TimeDead = 3;\nendfunction;\ncode\n  f;\nendmodule.\n"
    out, _ = abl_rewrite.rewrite_mission(src, {}, {})
    assert out.index("static integer TimeDead;") < out.index("function f")
    assert "ThatNumber" not in out


def test_no_allied_commander_counts_zero_without_group_walk():
    src = "function f;\ncode\n  x = NumAlive(ALLIED_FORCE);\nendfunction;\ncode\n  f;\nendmodule.\n"
    out, _ = abl_rewrite.rewrite_mission(src, {}, {})
    assert "ALLIED_LANCE0 + 15" not in out and "MC1_ALLIED_RANGE" not in out
    with_allies, _ = abl_rewrite.rewrite_mission(src, {}, {}, allied=True)
    assert "ALLIED_LANCE0 + 15" in with_allies
