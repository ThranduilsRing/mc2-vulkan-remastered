"""Tests for tools.mc1_convert.placement (T17)."""

import json
import os
from pathlib import Path

import pytest

from tools.mc1_convert.errors import ConvertError
from tools.mc1_convert.obj import ObjRecord, read_obj
from tools.mc1_convert.placement import place

SAMPLES = Path(os.environ.get("MC1_SAMPLES", "G:/mc2-tmp/mc1-convert/samples"))
STAND_INS = json.loads((Path(__file__).parents[2] / "tools/mc1_convert/stand_ins.json").read_text())
RANK = {int(k): v for k, v in STAND_INS["class_rank"].items()}


def rec(obj_id, block, vertex):
    return ObjRecord(obj_id, 0, 0, vertex, block, 0, 0, 0)


def test_collision_winner_takes_centre_loser_first_free():
    # 488 barracks (class 18) and 269 rblk (class 0) on one vertex; 269 listed first
    p, anchors, warns = place([rec(269, 15, 162), rec(488, 15, 162)], 120, STAND_INS, {(15, 162)}, RANK)
    a = anchors[(15, 162)]
    assert (a.mc1_id, a.cell, a.part_id) == (488, (145, 187), 108683)
    loser = [x for x in p if x.mc1_id == 269][0]
    assert loser.cell == (144, 186) and not loser.anchored and not warns


def test_tile_full_spills_without_dropping():
    recs = [rec(488, 15, 162)] + [rec(269, 15, 162)] * 9
    p, _, warns = place(recs, 120, STAND_INS, set(), RANK)
    assert len(p) == 10 and not warns
    assert len({x.cell for x in p}) == 10


def test_overflow_reserves_later_tiles_and_empty_script_anchors():
    recs = [rec(488, 0, 0)] * 20 + [rec(488, 0, 1)]
    p, anchors, _ = place(recs, 120, STAND_INS, {(0, 20)}, RANK)
    assert len(p) == 21 and len({x.cell for x in p}) == 21
    assert anchors[(0, 1)].cell == (1, 4)
    assert anchors[(0, 20)].cell not in {x.cell for x in p}
    assert all(0 <= x.cell[0] < 360 and 0 <= x.cell[1] < 360 for x in p)


def test_wrong_class_anchor_is_an_error_without_a_fallback():
    bare = {k: v for k, v in STAND_INS.items() if k != "anchor_fallback_type"}
    with pytest.raises(ConvertError):
        place([rec(269, 15, 183)], 120, bare, {(15, 183)}, RANK)


def test_dangling_anchor_keeps_the_cell_part_id_and_warns():
    p, anchors, warns = place([], 120, STAND_INS, {(15, 183)}, RANK)
    assert p == [] and anchors[(15, 183)].mc1_id == -1
    assert anchors[(15, 183)].part_id == 110846 and "dangling" in warns[0]


def test_prop_anchor_becomes_a_building():
    p, anchors, warns = place([rec(269, 15, 183)], 120, STAND_INS, {(15, 183)}, RANK)
    assert p[0].mc2_type == STAND_INS["anchor_fallback_type"] and "replaced" in warns[0]


def test_every_gate_is_an_anchor_class_building():
    gates = [k for k, n in STAND_INS["object_names"].items() if n[1] == 22]
    assert gates and all(str(STAND_INS["objects"][k]) for k in gates)
    assert 22 in __import__("tools.mc1_convert.placement", fromlist=["x"]).ANCHOR_CLASSES


def test_m0101_anchors():
    path = SAMPLES / "terrain" / "m0101.obj"
    if not path.exists():
        pytest.skip(f"missing {path}")
    records = read_obj(path.read_bytes())
    want = {(15, 183): 640, (15, 162): 488, (22, 102): 382, (22, 80): 296, (21, 98): 89,
            (9, 337): 488, (8, 114): 537, (20, 222): 99}
    p, anchors, _ = place(records, 120, STAND_INS, set(want), RANK)
    assert {k: anchors[k].mc1_id for k in want} == want
    a = anchors[(15, 183)]
    assert (a.cell, a.part_id, a.x, a.y) == ((148, 190), 110846, 448.0, 1344.0)
    assert len(records) == len(p) == 1250
    assert len({x.cell for x in p}) == 1250


def test_literal_anchors_are_tile_ids_not_world_positions():
    from tools.mc1_convert.abl_rewrite import literal_anchor_refs
    assert literal_anchor_refs('x = getTerrainObjectPartId(15,183); getObjectPosition(x,p);') == {(15, 183)}
