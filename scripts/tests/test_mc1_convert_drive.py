"""Lane 601: per-objective drive targets (tools/mc1_convert/drive.py)."""
import json
from types import SimpleNamespace

from tools.mc1_convert import drive
from tools.mc1_convert.actor_ids import IdPlan
from tools.mc1_convert.geom import cell_center_world
from tools.mc1_convert.mission_src import Mc1Group, Mc1Mission


def _mission(parts=(), groups=()):
    return Mc1Mission(script="s", map_file="m", briefing_file="b", terrain_file="t", max_tonnage=0, allied_team=False,
                      objectives=[], warriors=[], drop_zones=[], parts=list(parts), groups=list(groups))


def test_tile_to_world_known_points():
    # 0101 garrison: source (block 9, vertex 337) == rewritten cell (109,232) on the 120-vertex map -> world (2240, 3008).
    assert drive.tile_to_world(9, 337, 120) == (2240.0, 3008.0)
    assert cell_center_world(109, 232, 120) == (2240.0, 3008.0)


def test_destroy_capture_area_group():
    src = """
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        x = getterrainobjectpartid(109,232);
        if (isDead(x)) then a = 1; endif;
    endif;
    if (checkObjectiveStatus(1) == INCOMPLETE) then
        x = getterrainobjectpartid(1,2);
        if (IsCaptured(x) == 1) then a = 1; endif;
    endif;
    if (checkObjectiveStatus(2) == INCOMPLETE) then
        aPoint[0] = 1509; aPoint[1] = 2731; aPoint[2] = 0.0;
        if (mc1IsWithinArea(PLAYER_FORCE,aPoint,50)) then a = 1; endif;
    endif;
    if (checkObjectiveStatus(3) == INCOMPLETE) then
        if (isDead(ClanStar(1))) then a = 1; endif;
    endif;
    """
    anchors = {(109, 232): SimpleNamespace(x=10.0, y=20.0), (1, 2): SimpleNamespace(x=30.0, y=40.0)}
    m = _mission(parts=[SimpleNamespace(index=5, x=300.0, y=400.0, exists=True, commander_id=1),
                        SimpleNamespace(index=6, x=100.0, y=200.0, exists=True, commander_id=1)],
                 groups=[Mc1Group(1, 1, (5, 6))])
    t = drive.drive_targets([src], anchors, m, 120)
    assert [(x["objective"], x["kind"], x["x"], x["y"]) for x in t] == [
        (0, "destroy", 10.0, 20.0), (1, "capture", 30.0, 40.0), (2, "area", 1509.0, 2731.0), (3, "group", 100.0, 200.0), (3, "group", 300.0, 400.0)]   # every member, nearest first, not the centroid


def test_write_drive_goto_first_and_empty(tmp_path):
    p = drive.write_drive(tmp_path, "mc1_0101", [{"objective": 0, "kind": "destroy", "x": 10.04, "y": -2.0, "ref": "r"}])
    assert json.loads(p.read_text())["mc1_0101"]["goto"] == "10,-2"
    assert json.loads(p.read_text())["mc1_0101"]["route"] == "10,-2@0u"
    assert drive.write_drive(tmp_path, "mc1_0101", []) is None and not p.exists()


def test_sleeping_unit_the_script_looks_up_is_the_place_of_an_objective_without_one():
    src = """
    if (objecttypeID(teamlist[curobj]) == raven_type) then raven = teamlist[curobj]; endif;
    if (checkObjectiveStatus(0) == INCOMPLETE) then if (flag9) then a = 1; endif; endif;
    if (checkObjectiveStatus(1) == INCOMPLETE) then a = 1; endif;
    """
    m = _mission(parts=[SimpleNamespace(index=1, x=1.0, y=2.0, exists=1, active=1, player_part=True),
                        SimpleNamespace(index=2, x=-4214.0, y=2678.0, exists=1, active=0, player_part=True),
                        SimpleNamespace(index=3, x=9.0, y=9.0, exists=1, active=0, player_part=False)])
    assert drive.find_fallback([src], {1}, m) == [{"objective": 0, "kind": "find", "x": -4214.0, "y": 2678.0, "ref": "sleeping unit 2"}]
    assert drive.find_fallback([src], {0, 1}, m) == []                                   # every objective has a place
    assert drive.find_fallback([src.replace("objecttypeID", "other")], {1}, m) == []     # nothing is looked up


def test_part_id_target():
    src = """
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        getObjectPosition(512001,apoint);
        if (isDead(512001)) then a = 1; endif;
        if (isDead(999)) then a = 1; endif;
    endif;
    """
    m = _mission(parts=[SimpleNamespace(index=0, x=1.0, y=2.0, exists=1, commander_id=1),
                        SimpleNamespace(index=1, x=11.0, y=22.0, exists=1, commander_id=1)])
    t = drive.drive_targets([src], {}, m, 120)
    assert [(x["objective"], x["kind"], x["x"], x["y"]) for x in t] == [(0, "part", 11.0, 22.0)]


def _force_mission():
    parts = [SimpleNamespace(index=0, x=0.0, y=0.0, exists=1, commander_id=0),
             SimpleNamespace(index=1, x=1000.0, y=0.0, exists=1, commander_id=1),
             SimpleNamespace(index=2, x=300.0, y=400.0, exists=1, commander_id=1),
             SimpleNamespace(index=3, x=50.0, y=50.0, exists=0, commander_id=1),
             SimpleNamespace(index=4, x=9.0, y=9.0, exists=1, commander_id=2)]
    return _mission(parts=parts, groups=[Mc1Group(0, 1, (0,)), Mc1Group(1, 1, (1, 2))])


def _kinds(t):
    return [(x["objective"], x["kind"], x["x"], x["y"]) for x in t]


def test_force_destroy_units_nearest_first():
    src = """
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        if (mc1IsDead(CLAN_FORCE)) then a = 1; endif;
    endif;
    """
    t = drive.drive_targets([src], {}, _force_mission(), 120)
    assert _kinds(t) == [(0, "destroy", 300.0, 400.0), (0, "destroy", 1000.0, 0.0)]
    assert t[0]["ref"] == "CLAN_FORCE unit 2"


def test_force_capture_units():
    src = """
    if (checkObjectiveStatus(1) == INCOMPLETE) then
        if (isCaptured(CLAN_FORCE) >= 4) then a = 1; endif;
        if (7 - NumCaptureDeadorFled(CLAN_FORCE) < 4) then a = 2; endif;
    endif;
    """
    t = drive.drive_targets([src], {}, _force_mission(), 120)
    assert _kinds(t) == [(1, "capture", 300.0, 400.0), (1, "capture", 1000.0, 0.0)]


def test_force_ignores_failure_only_calls_and_player_force():
    src = """
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        if (mc1IsDeadOrFled(PLAYER_FORCE)) then a = 1; endif;
        if (NumWithdrawn(CLAN_FORCE) > 0) then a = 1; endif;
    endif;
    """
    assert drive.drive_targets([src], {}, _force_mission(), 120) == []


def test_force_escort_allied_force_path_end():
    src = """
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        if (mc1IsDeadOrFled(ALLIED_FORCE)) then a = 1; endif;
        aPoint[0] = 700; aPoint[1] = 800; aPoint[2] = 0.0;
        if (mc1IsWithinArea(ALLIED_FORCE,aPoint,50)) then a = 1; endif;
    endif;
    """
    t = drive.drive_targets([src], {}, _force_mission(), 120)
    assert _kinds(t) == [(0, "area", 700.0, 800.0)]


def test_hintless_stems_get_a_drive_file(tmp_path):
    # the four 606 hintless stems (0303 0405 0502 dm_06) only name CLAN_FORCE; each must now yield targets
    for stem, call in (("0303", "isCaptured(CLAN_FORCE) >= 4"), ("0405", "mc1IsDead(CLAN_FORCE)"),
                       ("0502", "isDead(CLAN_FORCE)"), ("dm_06", "isCaptured(CLAN_FORCE) >= 7")):
        src = f"if (checkObjectiveStatus(0) == INCOMPLETE) then\n if ({call}) then a = 1; endif;\nendif;\n"
        t = drive.drive_targets([src], {}, _force_mission(), 120)
        p = drive.write_drive(tmp_path, stem, t)
        assert p is not None and json.loads(p.read_text())[stem]["goto"] == "300,400"


def test_hint_source_summary():
    t = [{"objective": 0, "kind": "destroy", "x": 1.0, "y": 2.0, "ref": "CLAN_FORCE unit 2"},
         {"objective": 1, "kind": "area", "x": 1.0, "y": 2.0, "ref": "extraction area"},
         {"objective": 2, "kind": "marker", "x": 1.0, "y": 2.0, "ref": "SetObjectivePos"}]
    assert drive.hint_source(t) == "targets=3 objectives=3 kinds=area:1,destroy:1,marker:1"
    assert drive.hint_source([]) == "none"


def test_force_units_spawned_by_script_use_their_placed_position():
    # 0405: every enemy part is exists=0 (the script creates them), the spawn point is still the place to go
    m = _mission(parts=[SimpleNamespace(index=0, x=0.0, y=0.0, exists=1, commander_id=0),
                        SimpleNamespace(index=1, x=500.0, y=600.0, exists=0, commander_id=1)])
    src = "if (checkObjectiveStatus(0) == INCOMPLETE) then\n if (mc1IsDead(CLAN_FORCE)) then a = 1; endif;\nendif;\n"
    assert _kinds(drive.drive_targets([src], {}, m, 120)) == [(0, "destroy", 500.0, 600.0)]


def test_clan_force_dead_flag_hunts_the_force():
    src = """
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        x = getterrainobjectpartid(1,2);
        if (isDead(x)) then a = 1; else if ((gettimeleft == 0.0) OR (ClanForceDead)) then b = 1; endif; endif;
    endif;
    """
    m = _mission(parts=[SimpleNamespace(index=5, x=7.0, y=8.0, exists=True, commander_id=1)])
    t = drive.drive_targets([src], {(1, 2): SimpleNamespace(x=30.0, y=40.0)}, m, 120)
    assert [(x["kind"], x["x"], x["y"]) for x in t] == [("destroy", 30.0, 40.0), ("destroy", 7.0, 8.0)]


def test_route_tags_dwell_by_kind(tmp_path):
    targets = [{"objective": 0, "kind": "part", "x": 1.0, "y": 2.0, "ref": "r"}, {"objective": 1, "kind": "area", "x": 3.0, "y": 4.0, "ref": "r"},
               {"objective": 1, "kind": "group", "x": 5.0, "y": 6.0, "ref": "r"}]
    p = drive.write_drive(tmp_path, "mc1_x", targets)
    assert json.loads(p.read_text())["mc1_x"]["route"] == "1,2@0;3,4@1a;5,6@1u"   # moving cars: no dwell; an area is held until its objective resolves


def test_route_one_leg_per_moving_part_objective(tmp_path):
    targets = [{"objective": 0, "kind": "part", "x": 775.0, "y": 9448.0, "ref": "r"}, {"objective": 0, "kind": "part", "x": 775.0, "y": 9648.0, "ref": "r"}]
    p = drive.write_drive(tmp_path, "mc1_0205", targets)
    data = json.loads(p.read_text())["mc1_0205"]
    assert data["route"] == "775,9448@0" and len(data["targets"]) == 2


def test_route_names_the_building_and_its_order(tmp_path):
    # 0101: two buildings 90 m apart serve one objective; each is its own leg, so the driver aims at both; a unit the script wants captured gets the capture order (2p), one it wants dead is attacked (3e)
    targets = [{"objective": 0, "kind": "destroy", "x": 0.0, "y": 0.0, "ref": "building 9,337"},
               {"objective": 0, "kind": "destroy", "x": 90.0, "y": 0.0, "ref": "building 9,338"},
               {"objective": 1, "kind": "capture", "x": 500.0, "y": 0.0, "ref": "building 1,2"},
               {"objective": 2, "kind": "capture", "x": 900.0, "y": 0.0, "ref": "CLAN_FORCE unit 4"},
               {"objective": 3, "kind": "destroy", "x": 1500.0, "y": 0.0, "ref": "CLAN_FORCE unit 5"}]
    p = drive.write_drive(tmp_path, "mc1_x", targets)
    assert json.loads(p.read_text())["mc1_x"]["route"] == "0,0@0b;90,0@0b;500,0@1c;900,0@2p;1500,0@3e"


def test_route_merges_near_legs_of_one_objective(tmp_path):
    targets = [{"objective": 3, "kind": "destroy", "x": 0.0, "y": 0.0, "ref": "r"}, {"objective": 3, "kind": "destroy", "x": 100.0, "y": 100.0, "ref": "r"},
               {"objective": 3, "kind": "destroy", "x": 900.0, "y": 0.0, "ref": "r"}, {"objective": 4, "kind": "destroy", "x": 900.0, "y": 50.0, "ref": "r"}]
    p = drive.write_drive(tmp_path, "mc1_x", targets)
    data = json.loads(p.read_text())["mc1_x"]
    assert data["route"] == "0,0@3u;900,0@3u;900,50@4u" and len(data["targets"]) == 4


def test_unit_legs_carry_the_runtime_part_ids_and_merge_into_one_leg(tmp_path):
    plan = SimpleNamespace(groups=[Mc1Group(1, 1, (5, 6, 7))])
    src = """
    if (checkObjectiveStatus(3) == INCOMPLETE) then
        if (isDead(ClanStar(1))) then a = 1; endif;
    endif;
    """
    m = _mission(parts=[SimpleNamespace(index=5, x=300.0, y=400.0, exists=True, commander_id=1),
                        SimpleNamespace(index=6, x=350.0, y=400.0, exists=True, commander_id=1),
                        SimpleNamespace(index=7, x=3000.0, y=400.0, exists=True, commander_id=1)],
                 groups=[Mc1Group(1, 1, (5, 6, 7))])
    t = drive.drive_targets([src], {}, m, 120, plan)
    ids = [x["id"] for x in t]
    assert len(ids) == 3 and len(set(ids)) == 3
    p = drive.write_drive(tmp_path, "mc1_x", t)
    route = json.loads(p.read_text())["mc1_x"]["route"].split(";")
    assert len(route) == 2 and route[0].endswith(f"@3e{ids[0]}+{ids[1]}") and route[1].endswith(f"@3e{ids[2]}")   # members 50 apart share a leg, the far one has its own


def test_a_building_whose_death_fails_the_objective_is_not_a_target():
    # 0305: the protected buildings only fail the objective, success is ClanForceDead
    src = """
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        x = getterrainobjectpartid(49,151);
        if (isDead(x)) then
            SetObjectiveStatus(0,FAILED);
        else
            if ((gettimeleft == 0.0) OR (ClanForceDead)) then SetObjectiveStatus(0,SUCCESS); endif;
        endif;
    endif;
    """
    m = _mission(parts=[SimpleNamespace(index=5, x=7.0, y=8.0, exists=True, commander_id=1)])
    t = drive.drive_targets([src], {(49, 151): SimpleNamespace(x=30.0, y=40.0)}, m, 120)
    assert [(x["kind"], x["x"], x["y"]) for x in t] == [("keep", 30.0, 40.0), ("destroy", 7.0, 8.0)]


def test_a_building_whose_death_succeeds_the_objective_is_still_a_target():
    src = """
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        x = getterrainobjectpartid(49,151);
        if (isDead(x)) then
            SetObjectiveStatus(0,SUCCESS);
        else
            SetObjectiveStatus(0,FAILED);
        endif;
    endif;
    """
    t = drive.drive_targets([src], {(49, 151): SimpleNamespace(x=30.0, y=40.0)}, _mission(), 120)
    assert [(x["kind"], x["x"]) for x in t] == [("destroy", 30.0)]


def test_only_a_capture_call_on_the_same_force_makes_its_units_capture_targets():
    src = """
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        x = getterrainobjectpartid(1,2);
        if (IsCaptured(x) == 1) then a = 1; endif;
        if (mc1IsDead(CLAN_FORCE)) then a = 2; endif;
    endif;
    if (checkObjectiveStatus(1) == INCOMPLETE) then
        if (isCaptured(CLAN_FORCE) >= 4) then a = 1; endif;
    endif;
    """
    t = drive.drive_targets([src], {(1, 2): SimpleNamespace(x=30.0, y=40.0)}, _force_mission(), 120)
    assert [(x["objective"], x["kind"]) for x in t if "CLAN_FORCE" in x["ref"]] == [(0, "destroy"), (0, "destroy"), (1, "capture"), (1, "capture")]


def test_0403_shape_activation_calls_and_other_buildings_are_no_capture_legs():
    # 0403: the objective block holds alarm SetObjectActive(building) calls and one captured building; only the captured one is a leg
    src = """
    if (checkObjectiveStatus(2) == INCOMPLETE) then setObjectiveStatus(2, FAILED); endif;
    if (checkObjectiveStatus(1) == INCOMPLETE) then
        SetObjectActive(getTerrainObjectPartID(5,6), TRUE);
        x = getterrainobjectpartid(1,2);
        if (isDead(x)) then a = 1; endif;
        y = getterrainobjectpartid(3,4);
        if (IsCaptured(y) == 1) then a = 2; endif;
    endif;
    """
    anchors = {(5, 6): SimpleNamespace(x=1.0, y=1.0), (1, 2): SimpleNamespace(x=30.0, y=40.0), (3, 4): SimpleNamespace(x=70.0, y=80.0)}
    t = drive.drive_targets([src], anchors, _mission(), 120)
    assert [(x["objective"], x["kind"], x["x"]) for x in t] == [(1, "destroy", 30.0), (1, "capture", 70.0)]


def test_a_group_named_by_a_capture_call_gets_capture_legs():
    src = """
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        if (mc1IsCaptured(ClanStar(1)) >= 2) then a = 1; endif;
        if (NumDeadorFled(ClanStar(1)) >= 4) then SetObjectiveStatus(0,FAILED); endif;
    endif;
    """
    m = _mission(parts=[SimpleNamespace(index=5, x=300.0, y=400.0, exists=True, commander_id=1)], groups=[Mc1Group(1, 1, (5,))])
    t = drive.drive_targets([src], {}, m, 120)
    assert t and {x["kind"] for x in t} == {"capture"}


def test_protected_objects_get_keep_legs_the_walker_never_visits(tmp_path):
    # dm_06: four dead or fled fail objective 2, so the squads must leave them alone; 0305: the building whose death fails objective 0
    src = """
    if (checkObjectiveStatus(2) == INCOMPLETE) then
        if (NumDeadorFled(ClanStar(1)) >= 1) then SetObjectiveStatus(2,FAILED); endif;
    endif;
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        x = getterrainobjectpartid(49,151);
        if (isDead(x)) then SetObjectiveStatus(0,FAILED); endif;
    endif;
    """
    plan = SimpleNamespace(groups=[Mc1Group(1, 1, (5, 6))])
    m = _mission(parts=[SimpleNamespace(index=5, x=300.0, y=400.0, exists=True, commander_id=1),
                        SimpleNamespace(index=6, x=300.0, y=400.0, exists=True, commander_id=1)], groups=[Mc1Group(1, 1, (5, 6))])   # stacked on one spawn point, as dm_06's seven
    t = drive.drive_targets([src], {(49, 151): SimpleNamespace(x=30.0, y=40.0)}, m, 120, plan)
    assert {x["kind"] for x in t} == {"keep"}
    ids = [x["id"] for x in t if "id" in x]
    data = json.loads(drive.write_drive(tmp_path, "mc1_x", t).read_text())["mc1_x"]
    assert data["route"] == f"30,40@0n;300,400@2n{ids[0]}+{ids[1]}" and data["goto"] == "30,40"


def test_a_unit_another_objective_needs_alive_is_no_capture_target():
    # dm_06: capture 4 of the CLAN_FORCE, but a captured ClanStar(1) unit is "dead or fled" and fails objectives 1 and 2
    src = """
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        if (isCaptured(CLAN_FORCE) >= 4) then a = 1; endif;
    endif;
    if (checkObjectiveStatus(2) == INCOMPLETE) then
        if (NumDeadorFled(ClanStar(1)) >= 1) then SetObjectiveStatus(2,FAILED); endif;
    endif;
    """
    plan = SimpleNamespace(groups=[Mc1Group(1, 1, (5,)), Mc1Group(1, 2, (6,))])
    parts = [SimpleNamespace(index=5, x=300.0, y=400.0, exists=True, commander_id=1), SimpleNamespace(index=6, x=900.0, y=400.0, exists=True, commander_id=1)]
    t = drive.drive_targets([src], {}, _mission(parts=parts, groups=[Mc1Group(1, 1, (5,)), Mc1Group(1, 2, (6,))]), 120, plan)
    capture = [x for x in t if x["kind"] == "capture"]
    keep = [x for x in t if x["kind"] == "keep"]
    assert keep and capture and not {x["id"] for x in capture} & {x["id"] for x in keep}


def test_custom_block_flags_make_keep_and_destroy_legs():
    # 0105: `if (true) then <calls> flagN = true;` ahead of the objective block; flag11 fails the objective, flag7 completes it
    src = """
    if (true) then
        if (isdead(CLAN_VEHICLE0_STAR1)) then flag7 = true; endif;
    endif;
    if (true) then
        x = getTerrainObjectPartID(133,214);
        if (getObjectDamage(x) > 99) then flag11 = true; endif;
    endif;
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        if (flag7) then Obj_0_Action_1_Success = TRUE; endif;
        if (flag11) then
            SetObjectiveStatus(0,FAILED);
        endif;
    endif;
    """
    m = _mission(parts=[SimpleNamespace(index=5, x=7.0, y=8.0, exists=True, commander_id=1)])
    plan = IdPlan(groups=[Mc1Group(1, 1, (5,))])
    pid = plan.part_id(1, 1, 0)
    t = drive.drive_targets([src], {(133, 214): SimpleNamespace(x=30.0, y=40.0)}, m, 120, plan)
    assert sorted((x["kind"], x["x"], x.get("id")) for x in t if x["objective"] == 0) == [("destroy", 7.0, pid), ("keep", 30.0, None)]


def test_object_list_and_force_flag_give_capture_and_destroy_legs():
    # 0504: the derricks sit in the init include's objectlist, the clan wipe-out is a flag the custom block sets
    init = "objectlist[0] = getTerrainObjectPartId(283,163); objectlist[1] = getTerrainObjectPartId(238,226);"
    src = """
    if (mc1NumAlive(clan_force) <= numinactive(clan_force)) then Flag8 = TRUE; endif;
    if (checkObjectiveStatus(0) == INCOMPLETE) then
        if (flag8) then SetObjectiveStatus(0,SUCCESS); endif;
    endif;
    if (checkObjectiveStatus(1) == INCOMPLETE) then
        if (NumObjectListCaptured >= ObjectListSize) then SetObjectiveStatus(1,SUCCESS); endif;
    endif;
    """
    m = _mission(parts=[SimpleNamespace(index=5, x=7.0, y=8.0, exists=True, commander_id=1)])
    anchors = {(283, 163): SimpleNamespace(x=1.0, y=2.0), (238, 226): SimpleNamespace(x=3.0, y=4.0)}
    t = drive.drive_targets([src, init], anchors, m, 120, IdPlan(groups=[Mc1Group(1, 1, (5,))]))
    assert [(x["objective"], x["kind"], x["x"]) for x in t] == [(1, "capture", 1.0), (1, "capture", 3.0), (0, "destroy", 7.0)]   # the kill-all leg goes last


def test_a_secondary_goal_after_the_extraction_area_is_walked_before_it():
    # 0306: objective 1 (primary) is the extraction, objective 2 (secondary) a capture: the extraction ends the mission, so the capture goes first
    src = """
    if (checkObjectiveStatus(1) == INCOMPLETE) then
        aPoint[0] = 5; aPoint[1] = 6; aPoint[2] = 0.0;
        if (mc1IsWithinArea(PLAYER_FORCE,aPoint,50)) then a = 1; endif;
    endif;
    if (checkObjectiveStatus(2) == INCOMPLETE) then
        x = getterrainobjectpartid(1,2);
        if (IsCaptured(x) == 1) then a = 1; endif;
    endif;
    """
    m = _mission()
    m.objectives.extend(SimpleNamespace(index=i, type=ty) for i, ty in ((1, 0), (2, 1)))
    t = drive.drive_targets([src], {(1, 2): SimpleNamespace(x=30.0, y=40.0)}, m, 120)
    assert [(x["objective"], x["kind"]) for x in t] == [(2, "capture"), (1, "area")]
