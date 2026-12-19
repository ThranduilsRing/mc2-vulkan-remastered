"""Lane 601: per-objective drive targets (tools/mc1_convert/drive.py)."""
import json
from types import SimpleNamespace

from tools.mc1_convert import drive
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
    m = _mission(parts=[SimpleNamespace(index=5, x=100.0, y=200.0), SimpleNamespace(index=6, x=300.0, y=400.0)],
                 groups=[Mc1Group(1, 1, (5, 6))])
    t = drive.drive_targets([src], anchors, m, 120)
    assert [(x["objective"], x["kind"], x["x"], x["y"]) for x in t] == [
        (0, "destroy", 10.0, 20.0), (1, "capture", 30.0, 40.0), (2, "area", 1509.0, 2731.0), (3, "group", 200.0, 300.0)]


def test_write_drive_goto_first_and_empty(tmp_path):
    p = drive.write_drive(tmp_path, "mc1_0101", [{"objective": 0, "kind": "destroy", "x": 10.04, "y": -2.0, "ref": "r"}])
    assert json.loads(p.read_text())["mc1_0101"]["goto"] == "10,-2"
    assert drive.write_drive(tmp_path, "mc1_0101", []) is None and not p.exists()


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
