"""Tests for the MC1 building kinds (queue 237): classify_building, rematch, and the shipped stand_ins.json."""

import json
import re
from types import SimpleNamespace

import pytest

from tools.mc1_convert import extend_stand_ins as ext
from tools.mc1_convert import standin_pick as sp

TABLE = json.loads(sp.STAND_INS_PATH.read_text(encoding="utf-8"))
TABLE["object_names"] = json.loads(sp.STAND_INS_PATH.with_name("object_names.json").read_text(encoding="utf-8"))


def kind(name, cls=18, dmg=None):
    return sp.classify_building(name, cls, dmg)


def test_classes_without_a_building_keep_their_rows():
    assert kind("tree_a1", 0) is None and kind("rocks", 11) is None and kind("xboulder_1_1", 11) is None


@pytest.mark.parametrize("name,cls,dmg,want", [
    ("xheadquarters_1", 18, 97, ("hq", 439)),
    ("maincntrl", 18, 46, ("hq", 439)),
    ("barracks", 18, 22, ("barracks", 30)),
    ("isbarracksa1", 18, 46, ("barracks", 30)),
    ("hangar", 18, 46, ("hangar", 111)),
    ("ismechbay", 18, 120, ("mech_bay", 33)),
    ("xmech_bay_1", 18, 120, ("mech_bay", 33)),
    ("hvindya_a3", 1, 78, ("factory", 324)),
    ("hvindyb_a2", 1, 61, ("factory", 325)),
    ("hvindyc_a1", 1, 46, ("factory", 326)),
    ("hbfueltank_a5", 18, 6, ("fuel_small", 186)),
    ("boomtank", 18, 13, ("fuel_large", 185)),
    ("egate", 22, 46, ("gate_light", 153)),
    ("nhgate", 22, 61, ("gate_heavy", 159)),
    ("xgate_ew", 22, 46, ("gate_medium", 155)),
    ("xgate_hvy_ns", 22, 61, ("gate_heavy", 159)),
    ("canturt", 21, 22, ("turret_cannon", 173)),
    ("mslturt", 21, 33, ("turret_missile", 175)),
    ("lasturt", 21, 13, ("turret_laser", 171)),
    ("pop3d", 21, 33, ("turret_popup_lrm", 350)),
    ("comm_a1", 1, 22, ("comm", 432)),
    ("gtower", 18, 46, ("tower", 28)),
    ("ofc1bA3", 18, 22, ("office_small", 614)),
])
def test_known_types(name, cls, dmg, want):
    assert kind(name, cls, dmg) == want


def test_variants_of_one_chassis_share_a_kind():
    for stem in ("hvindya", "barna", "urbana", "hbgeodesic", "frmhsa"):
        assert len({kind(f"{stem}_a{n}", 1, 40)[0] for n in range(1, 9)}) == 1


def test_unknown_name_is_sized_by_damage_and_flagged():
    assert kind("zzzz", 18, 70) == ("unsorted", 326)
    assert kind("zzzz", 18, 30) == ("unsorted", 335)
    assert kind("zzzz", 18, None) == ("unsorted", 338)


def test_no_control_building_or_hidden_special_type_is_used():
    controls = {23, 36, 70, 71, 72, 103, 108, 110, 209, 212, 213, 214, 218, 543}
    used = {t for _k, _r, tiers in sp.BUILDING_RULES for _lo, t in tiers}
    assert not used & controls
    assert used <= set(sp.MC2_NAMES)


def test_rules_are_valid_and_kinds_are_unique():
    kinds = [k for k, _r, _t in sp.BUILDING_RULES]
    assert len(kinds) == len(set(kinds))
    for _k, rx, tiers in sp.BUILDING_RULES:
        re.compile(rx)
        assert [lo for lo, _t in tiers] == sorted((lo for lo, _t in tiers), reverse=True) and tiers[-1][0] == 0


def packets(*texts):
    return [SimpleNamespace(data=t.encode()) for t in texts]


def test_rematch_points_buildings_at_their_kind_and_leaves_trees():
    table = {"objects": {"0": 1, "1": 2, "2": 3}, "object_names": {"0": ["tree_a1", 0], "1": ["xheadquarters_1", 18],
                                                                    "2": ["hvindya_a3", 1]}}
    counts = ext.rematch(table, packets("", "DmgLevel = 97", "ul DmgLevel = 78"))
    assert table["objects"] == {"0": 1, "1": 439, "2": 324}
    assert table["object_kinds"] == {"1": "hq", "2": "factory"} and counts == {"hq": 1, "factory": 1}


def test_extend_uses_the_kind_for_a_new_building():
    table = {"objects": {"0": 30}, "object_names": {"0": ["barracks", 18]}}
    added = ext.extend(table, packets("", 'Name = "xfurnace_1"\nObjectTypeNum = 18\nDmgLevel = 46\n'), {1})
    assert added == [1] and table["objects"]["1"] == 244 and table["object_kinds"]["1"] == "heavy_industry"


def test_shipped_table_gives_every_building_a_kind_and_only_buildings():
    names, kinds = TABLE["object_names"], TABLE["object_kinds"]
    for k, (_name, cls) in names.items():
        assert (k in kinds) == (cls in sp.BUILDING_CLASSES)


def test_shipped_table_one_name_one_building():
    seen = {}
    for k, (name, cls) in TABLE["object_names"].items():
        if cls in sp.BUILDING_CLASSES:
            seen.setdefault(sp.building_base(name), set()).add(TABLE["object_kinds"][k])
    assert all(len(v) == 1 for v in seen.values())


def test_building_rows_never_become_a_prop_or_tree():
    # script anchors (objectives, captures) sit on these tiles: the stand-in must be a destroyable building
    props = {114, 263, 284, 377, 378, 444, 568, 271, 277, 252, 302}
    assert not {t for _k, _r, tiers in sp.BUILDING_RULES for _lo, t in tiers} & props


def test_shipped_building_rows_use_only_ruled_types():
    for k, (name, cls) in TABLE["object_names"].items():
        if cls in sp.BUILDING_CLASSES:
            assert TABLE["objects"][k] in sp.MC2_NAMES, name
