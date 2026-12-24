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


# ---- lane 916: captures count, NumCaptureDeadorFled, UnitVehicleID -------------------------------------------------
# A tiny evaluator for the ABL subset the generated helpers use, so their behaviour is tested, not just their text.

import re as _re

_STATUS = dict(OBJECT_STATUS_NORMAL=0, OBJECT_STATUS_STARTING_UP=1, OBJECT_STATUS_SHUTTING_DOWN=2, OBJECT_STATUS_SHUTDOWN=3,
               OBJECT_STATUS_NONEXIST=4, OBJECT_STATUS_INACTIVE=5, OBJECT_STATUS_DISABLED=6, OBJECT_STATUS_DESTROYED=7)
_CONSTS = dict(PLAYER_FORCE=500, CLAN_FORCE=501, ALLIED_FORCE=502, TRUE=True, FALSE=False, **_STATUS)


def _py_expr(e):
    e = _re.sub(r"\bAND\b", " and ", e)
    e = _re.sub(r"\bOR\b", " or ", e)
    e = _re.sub(r"\bNOT\b", " not ", e)
    return e.replace("<>", "!=")


def load_abl(src, natives):
    """Compile every `function ...endfunction;` in `src` to Python; returns {lowercase name: callable}.
    @integer parameters are outputs: a call statement `f(a, o1, o2);` assigns the returned tuple to o1, o2."""
    env = {k: v for k, v in _CONSTS.items()}
    env.update(natives)
    env.update({k.lower(): v for k, v in natives.items()})
    outs_of = {}
    for m in _re.finditer(r"^function (\w+)\((.*?)\)\s*(?::\s*\w+)?;\s*$", src, _re.M):
        outs_of[m.group(1).lower()] = [p.split()[-1] for p in m.group(2).split(",") if p.strip().startswith("@")]
    for m in _re.finditer(r"^function (\w+)\(([^)]*)\)\s*(?::\s*\w+)?;\s*\n(.*?)^endfunction;", src, _re.M | _re.S):
        name, params, body = m.group(1), [p for p in m.group(2).split(",") if p.strip()], m.group(3)
        pnames = [p.split()[-1] for p in params]
        outs = [p.split()[-1] for p in params if p.strip().startswith("@")]
        ins = [p for p in pnames if p not in outs]
        lines = [f"def {name.lower()}({', '.join(ins)}):"]
        for o in outs:
            lines.append(f"    {o} = 0")
        depth, in_code = 1, False
        for raw in body.splitlines():
            line = raw.split("//")[0].strip()
            if not line:
                continue
            low = line.lower()
            if low == "var":
                continue
            if low == "code":
                in_code = True
                continue
            pad = "    " * depth
            if not in_code:
                d = _re.match(r"^(integer|real|boolean)(?:\[(\d+)\])?\s+(\w+);$", line)
                assert d, f"{name}: bad declaration {line!r}"
                lines.append(f"{pad}{d.group(3)} = {'[0] * ' + d.group(2) if d.group(2) else '0'}")
                continue
            line = line.rstrip(";")
            if (i := _re.match(r"^if \((.*)\) then$", line)):
                lines.append(f"{pad}if {_py_expr(i.group(1))}:")
                lines.append(f"{pad}    pass")
                depth += 1
            elif line == "else":
                lines.append("    " * (depth - 1) + "else:")
                lines.append(pad + "pass")
            elif line == "endif":
                depth -= 1
            elif (f := _re.match(r"^for (\w+) = (.*) to (.*) do$", line)):
                lines.append(f"{pad}for {f.group(1)} in range({_py_expr(f.group(2))}, ({_py_expr(f.group(3))}) + 1):")
                depth += 1
            elif line == "endfor":
                depth -= 1
            elif (r := _re.match(r"^return\((.*)\)$", line)):
                lines.append(f"{pad}return {_py_expr(r.group(1))}")
            elif (c := _re.match(r"^(\w+)\((.*)\)$", line)) and c.group(1).lower() in outs_of and outs_of[c.group(1).lower()]:
                args = [a.strip() for a in c.group(2).split(",")]
                n = len(outs_of[c.group(1).lower()])
                call_in = args[:len(args) - n]
                lines.append(f"{pad}{', '.join(args[len(args) - n:])}, = {c.group(1).lower()}({', '.join(call_in)})")
            elif (c := _re.match(r"^(\w+)\((.*)\)$", line)):
                lines.append(f"{pad}{c.group(1).lower()}({_py_expr(c.group(2))})")
            else:
                lines.append(f"{pad}{_py_expr(line)}")
        if outs:
            lines.append(f"    return ({', '.join(outs)},)")
        ns = dict(env)
        exec("\n".join(lines), ns)
        env[name.lower()] = env[name] = ns[name.lower()]
    return env


class World:
    """Runtime state the helpers query: id -> side (team, objectSide = 500 + team), captured flag, exists, status."""

    def __init__(self):
        self.u = {}

    def add(self, i, team, status=0, exists=True, flag=False):
        self.u[i] = dict(team=team, status=status, exists=exists, flag=flag)

    def natives(self):
        def side(i):
            return 500 + self.u[i]["team"] if i in self.u else -1

        def tally(i, t):
            if i in self.u and self.u[i]["exists"]:
                t[self.u[i]["status"]] += 1
        return dict(objectSide=side, isCaptured=lambda i: int(i in self.u and self.u[i]["flag"]),
                    wasEverCapturable=lambda i: i in self.u and self.u[i]["exists"] and self.u[i].get("cap", True),
                    objectExists=lambda i: int(i in self.u and self.u[i]["exists"]), objectStatusCount=tally,
                    isDead=lambda i: int(i in self.u and self.u[i]["status"] >= 6), isAlive=lambda i: 0,
                    distanceToPosition=lambda i, p: -1)


def _plan916():
    ps = [_part(i, c) for i, c in ((1, 0), (2, 0), (3, 1), (4, 1), (5, 1), (6, 1), (7, 1), (8, 1), (9, 1), (10, 2))]
    ps[8] = Mc1Part(9, 46, 0, False, 0, 0, 1, "PV", 0, 0.0, 0.0, 0.0, 1, 0, {})     # part 9 placed with Exists = 0
    return actor_ids.build_plan(_mission([_g(0, 0, 1, 2), _g(1, 0, 3, 4, 5), _g(1, 1, 6, 7), _g(1, 2, 8, 9), _g(2, 0, 10)], ps))


def _abl916(plan, world):
    return load_abl(actor_ids.helpers(plan, False), world.natives())


def test_iscaptured_counts_by_side_for_building_vehicle_group_and_force():
    plan = _plan916()
    w = World()
    for i, t in ((512, 0), (513, 0), (704, 0), (705, 1), (706, 0), (716, 1), (717, 0), (728, 1), (896, 0), (20000, 0), (20001, 1)):
        w.add(i, t)
    w.add(729, 1, exists=False)
    a = _abl916(plan, w)
    cap = a["mc1iscaptured"]
    assert cap(20000) == 1 and cap(20001) == 0                         # a building id
    assert cap(704) == 1 and cap(705) == 0                             # a vehicle id
    assert cap(165) == 2 and cap(166) == 1 and cap(167) == 0           # CLAN_STAR0/1/2 (the absent unit 729 is not counted)
    assert cap(501) == 3                                               # CLAN_FORCE: 704, 706, 717
    assert cap(1) == 0 and cap(329) == 0 and cap(500) == 0 and cap(502) == 0   # player and allied units start on side 500
    w.u[705]["flag"] = True                                            # the script called setCaptured on a still-clan unit
    w.u[704]["flag"] = True                                            # ... and on one that also changed side: counted once
    w.u[512]["flag"] = True                                            # a flag on a player unit still counts (script said so)
    assert cap(165) == 3 and cap(501) == 4 and cap(1) == 1
    w.u[729].update(exists=True, team=0)                               # the deferred unit is created, then captured
    assert cap(167) == 1 and cap(501) == 5


def test_numcapturedeadorfled_counts_only_capturable_units_that_are_gone():
    # 0303, dm_06: "7 - NumCaptureDeadorFled(CLAN_FORCE) < 4" loses the mission; captured trucks and dead escorts are not lost trucks
    plan = _plan916()
    w = World()
    w.add(704, 0)                                  # captured
    w.add(705, 1, status=_STATUS["OBJECT_STATUS_DESTROYED"])      # dead
    w.add(706, 1, status=_STATUS["OBJECT_STATUS_DISABLED"])       # fled
    w.add(716, 1)                                  # live
    w.add(717, 0, status=_STATUS["OBJECT_STATUS_DESTROYED"])      # captured AND dead: once
    w.add(728, 1)                                  # live
    w.add(729, 1, exists=False)                    # deferred, not created yet
    w.add(512, 0, status=_STATUS["OBJECT_STATUS_DESTROYED"])      # a dead player unit: never made capturable
    w.u[512]["cap"] = False
    a = _abl916(plan, w)
    n = a["mc1numcaptureddeadorfled"]
    assert n(165) == 2 and n(166) == 1 and n(167) == 0
    assert n(501) == 3 and n(500) == 0
    w.u[729].update(exists=True, status=_STATUS["OBJECT_STATUS_DESTROYED"])
    assert n(167) == 1 and n(501) == 4
    w.u[706]["flag"] = True                         # fled and flagged: still once
    assert n(501) == 4
    w.u[705]["cap"] = False                         # a dead escort the script never made capturable
    assert n(165) == 1 and n(501) == 3


def test_unit_vehicle_id_matches_the_fit_member_for_both_start_modes():
    plan = _plan916()
    a = _abl916(plan, World())
    vid = a["mc1unitvehicleid"]
    assert vid(167, 1, 0) == plan.part_id(1, 2, 1) == 729
    assert vid(167, 1, 1) == 728 and vid(165, 2, 0) == 706 and vid(329, 0, 0) == 896 and vid(1, 1, 0) == 513
    assert vid(500, 0, 0) == 0 and vid(900, 0, 0) == 0         # not a group id: stock returns 0
    by_id = {actor_ids.mover_id(g.commander, g.group, s): mate for g in plan.groups for s, mate in enumerate(g.mates)}
    assert by_id[vid(167, 1, 0)] == 9 and by_id[vid(167, 0, 0)] == 8


def test_unit_vehicle_id_resolves_folded_groups():
    ps = [_part(i, 1, x=float(i), y=0.0) for i in range(1, 23)]
    plan = actor_ids.build_plan(_mission([_g(1, g, *(g + 1,)) for g in range(22)], ps))
    vid = load_abl(actor_ids.helpers(plan, False), World().natives())["mc1unitvehicleid"]
    by_id = {actor_ids.mover_id(g.commander, g.group, s): mate for g in plan.groups for s, mate in enumerate(g.mates)}
    for g in range(22):
        assert by_id[vid(165 + g, 0, 0)] == g + 1                      # the mate the MC1 group names, wherever it was folded
        assert vid(165 + g, 0, 0) == plan.part_id(1, g, 0)
        assert by_id[vid(165 + g, 1, 1)] == g + 1                      # StartAt <> 0: member 1 is slot 0


@needs_mc1
def test_every_group_member_of_every_campaign_mission_resolves_to_its_own_part():
    fst = Mc1Fst.open(MC1 / "MISSION.FST")
    from tools.mc1_convert.campaign import campaign_stems
    names = sorted({scen for _, scen in campaign_stems(MC1, "dm")} | {f"mis0{c}{m:02d}" for c in range(1, 6) for m in range(1, 7)}
                   - {"mis0506x"})
    names = [n for n in names if fst.has(f"data/missions/{n}.fit")]
    assert len(names) >= 30
    checked = 0
    for scen in names:
        m = read_mission(parse_fit(fst.read(f"data/missions/{scen}.fit").decode("latin-1")))
        plan = actor_ids.build_plan(m)
        vid = load_abl(actor_ids.helpers(plan, False), World().natives())["mc1unitvehicleid"]
        by_id = {actor_ids.mover_id(g.commander, g.group, s): mate for g in plan.groups for s, mate in enumerate(g.mates)}
        base = {0: 1, 1: 165, 2: 329}
        for g in m.groups:
            for slot, mate in enumerate(g.mates):
                if mate:
                    assert by_id[vid(base[g.commander] + g.group, slot, 0)] == mate, (scen, g.commander, g.group, slot)
                    assert by_id[vid(base[g.commander] + g.group, slot + 1, 1)] == mate, (scen, g.commander, g.group, slot)
                    checked += 1
    assert checked
