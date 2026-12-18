"""Tests for tools.mc1_convert.actor_ids (lane 346): runtime part ids, allied queries, folded MIS0505 groups."""

import os
from pathlib import Path

import pytest

from tools.mc1_convert import abl_rewrite, actor_ids, parts
from tools.mc1_convert.fit import parse_fit
from tools.mc1_convert.fst import Mc1Fst
from tools.mc1_convert.mission_src import Mc1Group, Mc1Mission, Mc1Part, read_mission

MC1 = Path(os.environ.get("MC1_ROOT", "A:/Games/MechCommander"))
needs_mc1 = pytest.mark.skipif(not (MC1 / "MISSION.FST").exists(), reason="MC1 install not present")


def _part(i, cmdr=0, x=0.0, y=0.0):
    return Mc1Part(i, 46, 0, False, 0, 0, cmdr, "PV", 0, x, y, 0.0, 1, 1, {})


def _g(cmdr, group, *mates):
    """An MC1 group: 12 slots, 0 = empty."""
    return Mc1Group(cmdr, group, tuple(mates) + (0,) * (12 - len(mates)))


def _mission(groups, parts_=None):
    ps = parts_ or [_part(i) for i in range(1, 100)]
    return Mc1Mission("s", "m", "b", "t", 0, False, [], [], ps, groups, [])


def test_commander2_first_actor_is_896():
    plan = actor_ids.build_plan(_mission([_g(0, 0, *(1,)), _g(1, 0, *(2,)), _g(2, 0, *(3, 4))]))
    assert plan.part_id(2, 0, 0) == 896 and plan.part_id(1, 0, 0) == 704 and plan.part_id(0, 0, 0) == 512
    out, _ = abl_rewrite.rewrite_mission("code\n x = getVehicleID(ALLIED_FORCE,0,0);\n", {}, {}, plan=plan)
    assert "x = mc1VehicleID(ALLIED_FORCE,0,0);" in out and "function mc1VehicleID" in out
    assert "First = 512 + (Cmdr * 192) + (Group * 12);" in out     # runtime arithmetic, not the stock 1280


def test_vehicle_constants_become_runtime_ids():
    plan = actor_ids.build_plan(_mission([_g(2, 0, *(1,))]))
    out, rep = abl_rewrite.rewrite_mission("code\n APC = ALLIED_VEHICLE0_LANCE0;\n y = PLAYER_VEHICLE1_LANCE2;\n", {}, {}, plan=plan)
    assert "APC = 896;" in out and "y = 537;" in out and rep.vehicle_consts == 2


def test_allied_spatial_queries_use_mc1_helpers():
    plan = actor_ids.build_plan(_mission([_g(2, 0, *(1,))]))
    src = "code\n if (inHotSpot(ALLIED_FORCE,-2208,-3902,30)) then x = 1; endif;\n if (isWithinArea(ALLIED_FORCE,aPoint,75)) then x = 2; endif;\n"
    out, rep = abl_rewrite.rewrite_mission(src, {}, {}, plan=plan)
    assert "mc1InHotSpot(ALLIED_FORCE,-2208,-3902,30)" in out and "mc1IsWithinArea(ALLIED_FORCE,aPoint,75)" in out
    assert "Unit - 500) * 192" in out                                # a force is its commander's 192 ids
    brain, rep = abl_rewrite.rewrite_brain("module B : integer;\ncode\n if (inHotSpot(ALLIED_FORCE,1,2,3)) then x = 1; endif;\n", {}, {}, plan)
    assert "mc1InHotSpot(ALLIED_FORCE,1,2,3)" in brain and "function mc1InHotSpot" in brain
    assert "mc1IsWithinArea" not in brain                            # brains have no `position` type


def test_brain_without_id_calls_gets_no_helpers():
    plan = actor_ids.build_plan(_mission([_g(2, 0, *(1,))]))
    brain, _ = abl_rewrite.rewrite_brain("module B : integer;\ncode\n x = 1;\n", {}, {}, plan)
    assert "mc1VehicleID" not in brain


def test_groups_past_16_fold_into_the_nearest_group_and_ids_follow():
    ps = [_part(i, 1, x=float(i), y=0.0) for i in range(1, 23)]
    m = _mission([_g(1, g, *(g + 1,)) for g in range(22)], ps)
    plan = actor_ids.build_plan(m)
    placed = sorted(x for g in plan.groups for x in g.mates)
    placed = [x for x in placed if x]
    assert placed == list(range(1, 23)) and len(plan.groups) == 16     # no part loses its group
    assert all(len(g.mates) == 12 for g in plan.groups)
    s = plan.slots(1, 16)                                              # group 16 (part 17, x=17) joins group 15 (x=16)
    assert s.group == 15 and s.offset == 1 and s.count == 1
    assert plan.part_id(1, 16, 0) == actor_ids.mover_id(1, 15, 1)
    assert plan.part_id(1, 15, 0) == actor_ids.mover_id(1, 15, 0)
    # the part ids in the FIT groups match the id the script computes
    by_id = {actor_ids.mover_id(g.commander, g.group, s_): mate for g in plan.groups for s_, mate in enumerate(g.mates)}
    assert by_id[plan.part_id(1, 16, 0)] == 17
    blocks = parts.group_blocks(m, plan)
    assert len(blocks) == 16


def test_free_group_numbers_are_used_before_merging():
    m = _mission([_g(1, 0, *(1,)), _g(1, 17, *(2,))])
    plan = actor_ids.build_plan(m)
    assert plan.slots(1, 17).group == 1 and plan.slots(1, 17).offset == 0
    assert sorted(g.group for g in plan.groups) == [0, 1]


def test_overfull_merge_fails_loudly():
    from tools.mc1_convert.errors import ConvertError
    groups = [_g(1, g, *range(g * 12 + 1, g * 12 + 13)) for g in range(16)] + [_g(1, 16, *(999,))]
    with pytest.raises(ConvertError):
        actor_ids.build_plan(_mission(groups, [_part(i, 1) for i in range(1, 1000)]))


def _real(scenario):
    fst = Mc1Fst.open(MC1 / "MISSION.FST")
    m = read_mission(parse_fit(fst.read(f"data/missions/{scenario}.fit").decode("latin-1")))
    return fst, m


@needs_mc1
def test_mis0505_drops_no_parts():
    _, m = _real("mis0505")
    plan = actor_ids.build_plan(m)
    grouped = sorted(x for g in plan.groups for x in g.mates if x)
    assert grouped == sorted(x for g in m.groups for x in g.mates if x)
    assert len(m.groups) > 16 and len({(g.commander, g.group) for g in plan.groups}) == len(plan.groups)
    assert all(g.group < 16 for g in plan.groups)
    dropped = [(g.commander, g.group) for g in m.groups if g.group >= 16]
    assert dropped and plan.folded() == len(dropped)


@needs_mc1
def test_mis0302_has_inhotspot_allied_rewrite_in_brains():
    fst, m = _real("mis0302")
    plan = actor_ids.build_plan(m)
    assert plan.part_id(2, 0, 0) == 896
    for brain in ("m0302ambush1", "m0302eletown", "m0302sneak"):
        src = fst.read(f"data/missions/warriors/{brain}.abl").decode("latin-1")
        out, rep = abl_rewrite.rewrite_brain(src, {}, {}, plan)
        assert "inhotspot" in rep.renamed_calls and "mc1InHotSpot(ALLIED_FORCE" in out
        assert "inHotSpot(ALLIED_FORCE" not in out


@needs_mc1
def test_mis0501_brain_getvehicleid_allied_resolves_to_896():
    fst, m = _real("mis0501")
    plan = actor_ids.build_plan(m)
    src = fst.read("data/missions/warriors/m0501cplt3.abl").decode("latin-1")
    out, _ = abl_rewrite.rewrite_brain(src, {}, {}, plan)
    assert "mc1VehicleID(ALLIED_FORCE, 0, 0)" in out and "getVehicleID(" not in out
    assert plan.part_id(2, 0, 0) == 896


def test_train_car_literals_become_ungrouped_mover_ids():
    """MC1 names ungrouped movers 512000 + k; the engine numbers them from 2050 in part order (0205 train cars)."""
    cars = [Mc1Part(i, 118, 2, False, 2, 1, 1, "trainone", 1, 0.0, 0.0, 0.0, 1, 1, {}) for i in range(1, 4)]
    tank = Mc1Part(4, 46, 0, False, 0, 0, 0, "PM207300", 0, 0.0, 0.0, 0.0, 1, 1, {})
    plan = actor_ids.build_plan(_mission([_g(0, 0, 4)], cars + [tank]), loose=True)
    assert plan.loose == [704, 705, 706]
    assert any(g.commander == 1 and g.mates[:3] == (1, 2, 3) for g in plan.groups)
    src = "code\n if isDead(512001) then x = 1; endif;\n for x = 512001 to 512002 do endfor;\n y = 512003;\n"
    out, report = abl_rewrite.rewrite_mission(src, {}, {}, plan=plan)
    assert "isDead(705)" in out and "for x = 705 to 706 do" in out and "y = 512003;" in out
    assert report.loose_ids == 3


def test_unborn_movers_are_not_dead_until_created():
    """Parts placed with Exists = 0 wait for objectCreate; mc1IsDead keeps them alive and only mission scripts get it."""
    absent = Mc1Part(2, 46, 0, False, 0, 1, 1, "PM", 0, 0.0, 0.0, 0.0, 1, 0, {})
    here = Mc1Part(1, 46, 0, False, 0, 1, 1, "PM", 0, 0.0, 0.0, 0.0, 1, 1, {})
    plan = actor_ids.build_plan(_mission([_g(1, 2, 1, 2)], [here, absent]))
    assert plan.deferred == [actor_ids.mover_id(1, 2, 1)]
    src = "code\n if isDead(740) then x = 1; endif;\n"
    out, _ = abl_rewrite.rewrite_mission(src, {}, {}, plan=plan)
    assert "mc1IsDead(740)" in out and f"if (Unit == {plan.deferred[0]}) then" in out and "objectExists(Unit)" in out
    brain, _ = abl_rewrite.rewrite_brain(src, {}, plan=plan)
    assert "mc1IsDead(" not in brain
    plain, _ = abl_rewrite.rewrite_mission(src, {}, {}, plan=actor_ids.build_plan(_mission([_g(1, 0, 1)], [here])))
    assert "mc1IsDead(" not in plain
