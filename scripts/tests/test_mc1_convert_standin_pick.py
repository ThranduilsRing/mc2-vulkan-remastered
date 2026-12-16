"""Tests for tools.mc1_convert.standin_pick (stand-in mechs by BV and range bins)."""

from pathlib import Path

import pytest

from tools.mc1_convert import standin_pick as sp

MC1 = Path("A:/Games/MechCommander")


def U(pool, key, name, tons, speed, armor, struct, bins, variant=0):
    return sp.Unit(pool, key, variant, name, tons, speed, armor, struct, bins, object_number=1)


CANDS = [
    U("stock", "madcat", "Mad Cat Prime", 75, 23, 130, 120, (8, 21, 56)),
    U("stock", "hunchback", "Hunchback Prime", 50, 20, 100, 90, (30, 0, 0)),
    U("stock", "hunchback", "Hunchback Alt", 50, 20, 100, 90, (0, 0, 30), variant=1),
    U("stock", "atlas", "Atlas Prime", 100, 17, 200, 150, (30, 0, 45)),
    U("mco", "commando", "Commando", 25, 38, 60, 40, (15, 0, 0)),
    U("mco", "zeus", "Zeus", 80, 17, 150, 120, (10, 20, 30)),
]


def test_bv_and_dominant_bin():
    u = U("mc1", "X", "X", 50, 20, 100, 90, (30, 0, 0))
    assert u.dominant == 0 and U("mc1", "Y", "Y", 50, 20, 1, 1, (0, 0, 5)).dominant == 2
    assert u.bv() == round((2.5 * 100 + 1.5 * 90 + 6.0 * 30) * 1.2)
    assert u.bv(2.0) < u.bv()


def test_exact_chassis_picks_variant_with_same_bin():
    mc1 = U("mc1", "PM104100", "Hunchback A", 50, 20, 100, 90, (0, 0, 28))
    c, how = sp.pick(mc1, CANDS)
    assert how == "exact" and c.key == "hunchback" and c.variant == 1


def test_designation_and_alias_are_exact_matches():
    assert sp.pick(U("mc1", "A", "COM-A", 25, 38, 60, 40, (14, 0, 0)), CANDS)[0].key == "commando"
    assert sp.pick(U("mc1", "B", "Mad Cat J", 75, 23, 130, 120, (8, 12, 50)), CANDS)[0].key == "madcat"
    assert sp.chassis_of(U("mc1", "C", "Masakari A", 85, 0, 0, 0, (0, 0, 0)),
                         [U("mco", "warhawk", "W", 85, 0, 0, 0, (0, 0, 0))])


def test_nearest_prefers_same_bin_then_bv_and_is_deterministic():
    mc1 = U("mc1", "Q", "Zorg", 78, 17, 150, 120, (12, 20, 28))
    c, how = sp.pick(mc1, CANDS)
    assert how == "nearest" and c.key == "zeus"
    assert sp.pick(mc1, list(reversed(CANDS)))[0] == c
    long_only = U("mc1", "R", "Zorg2", 78, 17, 150, 120, (0, 0, 60))
    assert sp.pick(long_only, [CANDS[0], CANDS[4]])[0].key == "madcat"


def test_exact_prefers_stock_pool_over_mod():
    cands = CANDS + [U("mc2x-REAP3", "atlas", "Atlas Mod", 100, 17, 200, 150, (30, 0, 45))]
    assert sp.pick(U("mc1", "S", "Atlas A", 100, 17, 200, 150, (30, 0, 45)), cands)[0].pool == "stock"


def test_parse_mc2_csv_variants():
    rows = ["MechName,Foo,,Tonnage,30,,", ",,,MaxRunSpeed,35,,", "BaseInternalStructure,3,5,5,7,7,10,7,7,,,,",
            "BaseArmorPoints,9,10,10,11,11,13,11,11,3,3,4,,", "VariantID,0000", "VariantName,Foo One",
            "Item22MasterId,6,-1,-1,140,Large Laser,medium,8,4,4,8.00,276,3800,x",
            "Item38MasterId,57,-1,-1,120,LRM5,long,2,4,3,3.16,174,1700,x", "VariantID,0001", "VariantName,Foo Two"]
    a, b = sp.parse_mc2_csv("stock", "foo", "\n".join(rows), 7)
    assert (a.tonnage, a.speed, a.armor, a.structure, a.bins, a.object_number) == (30, 35, 96, 51, (0, 8.0, 3.16), 7)
    assert b.bins == (0, 0, 0) and b.variant == 1


@pytest.mark.skipif(not MC1.exists() or not Path("A:/Games/mc2-srcdata/objects").exists(), reason="needs installs")
def test_real_data_known_pairs():
    data = sp.build(MC1)["picks"]
    for profile, csv_name in (("PM207300", "madcat"), ("PM206100", "thor"), ("PM200100", "uller"),
                              ("PM204100", "vulture"), ("PM100100", "commando")):
        assert data[profile]["csv"].lower() == csv_name and data[profile]["how"] == "exact"
    assert all(p["object_number"] >= 0 for p in data.values())


def test_vehicle_armed_constraint_and_nearest_bv():
    from dataclasses import replace
    source = U('mc1', 'PV1', 'Civilian', 5, 20, 10, 5, (0, 0, 0))
    close = replace(source, pool='stock', key='near')
    far = replace(close, key='far', armor=100)
    armed = replace(close, key='armed', weapon_count=1)
    assert sp.pick_vehicle(source, [armed, far, close]) == close
    assert sp.pick_vehicle(source, [armed, far]) == far
    with pytest.raises(ValueError, match='armed status'):
        sp.pick_vehicle(source, [armed])


def test_vehicle_fit_stats():
    u = sp.parse_vehicle('mc1', 'PV1', '''FITini
[General]
st Name="Truck"
f CurTonnage=5
[Engine]
uc MaxMoveSpeed=20
[Front]
uc MaxArmorPoints=10
uc CurInternalStructure=2
[Item:0]
uc MasterID=143
FITend
''', {143: ('MG', 4, 0)})
    assert (u.armor, u.structure, u.speed, u.weapon_count, u.bins) == (10, 2, 20, 1, (4, 0, 0))
    assert u.movement == 'wheeled'
