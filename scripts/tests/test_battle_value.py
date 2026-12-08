"""Hand-checked stock snapshots and the failure-prone input/aggregation seams."""
import pytest

import math

from tools.battle_value import (classify_turret, clusters, encounter_labels, expected_dps_scale, lance_value, mech_variants,
                                missiles_on_hit, number, objective_points, object_unit, peak, rack_size, rate, referenced_stems,
                                refit_estimate, role_for, side_for, turret_reach, weapon_value)

BANDS = {"short": 60, "medium": 120, "long": 180}


def component(ordinal, kind, cycle=0, heat=0, damage=0, weight=0, band="short", name="0", ammo="0", flags=0):
    c = ["0"] * 29
    for i, v in {0: ordinal, 1: kind, 2: name, 3: 1, 4: cycle, 5: heat, 6: weight,
                 7: damage, 10: band, 19: ammo, 20: flags}.items():
        c[i] = str(v)
    return c


# Relevant rows transcribed from original compbas.csv, not generated expectations.
COMPS = {c[0]: c for c in (
    component(13, "Sensors", damage=1), component(10, "JumpJet", heat=7),
    component(25, "Bulk", damage=32), component(7, "HeatSink", damage=4),
    component(155, "EnergyWeapon", 5.8, 7, 3.5, 2),
    component(114, "BallisticWeapon", 2.5, 0, 1, 2),
    component(156, "EnergyWeapon", 4.2, 3, 2.5, 2),
    component(102, "BallisticWeapon", 5.88, 7, 12, 16),
    component(143, "EnergyWeapon", 4.2, 5, 2.5, 2, "medium"),
    component(120, "MissileWeapon", 9.5, 2, 3, 4, "long", "LRM5 Rack", "LRM"),
    component(124, "MissileWeapon", 3.57, 2, 1, 2, "short", "SRM2 Pack", "SRM"),
    component(125, "MissileWeapon", 3.3, 2, 2, 2, "short", "Streak SRM2 Pack", "ST", 1),
    component(130, "MissileWeapon", 4.75, 4, 3, 4, "long", "Clan LRM5 Rack", "LRM"),
    component(161, "MissileWeapon", 6, 8, 13, 20, "medium", "Thunderbolt Missile", "LRM"))}
COMPS = {int(k): v for k, v in COMPS.items()}


def test_missile_volley_is_what_the_engine_delivers():
    # code/mech_weapons.cpp: a streak lands its whole rack; any other rack lands trunc(rack/2 + 0.5), at least 1.
    assert [missiles_on_hit(COMPS[o]) for o in (120, 130, 125, 124, 161, 156)] == [3, 3, 2, 1, 1, 1]
    assert weapon_value(COMPS[120], BANDS) == pytest.approx(100 * 3 * 3 / 9.5 * math.sqrt(3))
    assert weapon_value(COMPS[125], BANDS) == pytest.approx(100 * 2 * 2 / 3.3)
    assert weapon_value(COMPS[124], BANDS) == pytest.approx(100 * 1 / 3.57)
    assert weapon_value(COMPS[161], BANDS) == pytest.approx(100 * 13 / 6 * math.sqrt(2))
    assert [rack_size(n) for n in ("LRM5 Rack", "Swarm LRM5 Rack", "SRM2 Pack", "Thunderbolt Missile", "LRM/15", "Long Tom Cannon")] == [5, 5, 2, 1, 15, 1]


# Hand arithmetic, not generated expectations. Lab heat budget = Heat Index + sink Damage; weapons within it keep full value.
FIRE_ANT = (120 + 3 * 100 * 3.5 / 5.8)                       # 3 machine guns (no heat) + 3 medium lasers: 22 heat <= budget 22
HUNCHBACK = 2 * 100 * 2.5 / 4.2 + 100 * 12 / 5.88            # 2 lasers + AC20: 13 heat, jump jets take 7 of 24 -> 17 left: all full
ATLAS = (4 * 100 * 2.5 / 4.2 * math.sqrt(2) + 4 * 100 * 9 / 9.5 * math.sqrt(3) + 4 * 100 * 4 / 3.3
         + 100 * 12 / 5.88 + 3 * 40)                         # 4 ER lasers, 4 LRM5, 4 Streak SRM2, AC20, 3 MG: heat 20+8+8+7 = 43 = index


@pytest.mark.parametrize("name,structure,speed,heat,items,defense,raw_offense", [
    ("Fire Ant Prime", 51, 27, 22, [13]+[155]*3+[114]*3, 351.155, FIRE_ANT),
    ("Hunchback Prime", 83, 19, 24, [13, 10, 156, 156, 25, 25, 102], 625.005, HUNCHBACK),
    ("Atlas Prime", 152, 15, 43, [13]+[143]*4+[120]*4+[125]*4+[102]+[114]*3+[25]*7, 1136.2, ATLAS),
])
def test_three_stock_mechs(name, structure, speed, heat, items, defense, raw_offense):
    u = dict(variant=name, armor=80, structure=structure, speed=speed, heat=heat,
             tonnage=100, items=items)
    result = rate(u, COMPS, BANDS)
    offense = raw_offense * (1 + speed / 200) * 1.0000625
    assert result["defense"] == pytest.approx(defense)
    assert result["offense"] == pytest.approx(offense)
    assert result["bv"] == pytest.approx(defense + offense)


def test_heat_budget_is_the_lab_sum_with_half_value_beyond_it():
    # 10 damage per 2 s = 500 BV; each shot is 10 lab heat.
    c = {1: component(1, "EnergyWeapon", 2, 10, 10)}
    u = dict(armor=0, structure=0, speed=0, heat=25, tonnage=10, items=[1])
    assert rate(u, c, BANDS)["bv"] == 500                    # 10 of 25 heat: full value
    u["items"].append(1)
    assert rate(u, c, BANDS)["bv"] == 1000                   # 20 of 25: still lab legal
    u["items"].append(1)
    assert rate(u, c, BANDS)["bv"] == 1375                   # 30 of 25: the third fires 5/10 sustained, the rest at half
    u["items"].append(1)
    assert rate(u, c, BANDS)["bv"] == 1375 + 250             # a further weapon adds, never erases (fully over budget: half value)


def test_a_lab_legal_loadout_gets_full_offense_and_an_authored_overheater_does_not():
    legal = dict(armor=0, structure=0, speed=0, heat=43, tonnage=100, items=[143]*4+[120]*4+[125]*4+[102]+[114]*3)
    assert rate(legal, COMPS, BANDS)["offense"] == pytest.approx(ATLAS)       # sum(Heat) == Heat Index
    over = dict(legal, heat=40)                                               # Renard's Atlas shape: 43 of heat on a 40 budget
    loss = rate(legal, COMPS, BANDS)["offense"] - rate(over, COMPS, BANDS)["offense"]
    assert 0 < loss < rate(legal, COMPS, BANDS)["offense"] * 0.1              # only the excess is halved


def test_jump_jet_heat_comes_off_the_budget():
    c = COMPS | {1: component(1, "EnergyWeapon", 2, 10, 10)}
    u = dict(armor=0, structure=0, speed=0, heat=10, tonnage=10, items=[1])
    assert rate(u, c, BANDS)["offense"] == 500
    with_jets = rate(dict(u, items=[1, 10]), c, BANDS)["offense"]            # 7 of the 10 go to the jets: 3/10 sustained
    assert with_jets == pytest.approx(500 * (0.5 + 0.5 * 0.3))
    granted = rate(dict(u, jump=True), c, BANDS)["offense"]                   # Jump Jets for All pays the same stock heat
    assert granted == pytest.approx(with_jets)


def test_dev_chassis_is_not_fieldable():
    purchase = [{"mechs": {"mech0": "Atlas", "mech1": "madcat"}}]
    missions = [{"part1": {"csvfile": "Urbanmech"}, "partsx": {"csvfile": "ignored"}, "parts": {"numparts": 2}}]
    assert referenced_stems(purchase, missions) == {"atlas", "madcat", "urbanmech"}
    assert "mech_talon" not in referenced_stems(purchase, missions)


def test_difficulty_scales_expected_dps_by_skill_and_weapon_percent():
    ds = {"playerskills": "125,100,75,50", "enemyskills": "50,100,125,150",
          "playerweapons": "125,100,75,50", "enemyweapons": "50,100,125,150"}
    assert expected_dps_scale(ds, "player", 1) == 1 and expected_dps_scale(ds, "enemy", 1) == 1
    assert expected_dps_scale(ds, "player", 2) == pytest.approx(0.75 * 0.75)
    assert expected_dps_scale(ds, "enemy", 2) == pytest.approx(1.25 * 1.25)


def test_chassis_parser_line_endings_and_component_column():
    text = "\n".join(("BaseChassisInfo", "MechName,Example,,Tonnage,50",
                      "HouseID,1,,Heat Index,24", "x,,,Total Armor,80",
                      "x,,,MaxRunSpeed,19", "x,,,ChassisC-Bills,20000",
                      "BaseInternalStructure,3,8,8,12,12,16,12,12",
                      "VariantName,Example Prime", "Item0MasterId,999,-1,-1,156",
                      "VariantID,0001", "VariantName,Example B",
                      "Item0MasterId,888,-1,-1,114", "Item1MasterId,0,-1,-1,255"))
    variants = mech_variants("example", text.replace("\n", "\r\r\n").encode())
    assert [u["items"] for u in variants] == [[156], [114]]
    assert variants[1]["variant_index"] == 1
    assert variants[0]["structure"] == 83


def test_vehicle_and_multiweapon_turret():
    v = object_unit(1, {"objectclass": {"objecttypenum": 3},
                        "front": {"maxarmorpoints": 6}, "rear": {"maxarmorpoints": 4},
                        "internalstructure": {"front": 1, "rear": 1},
                        "item:0": {"masterid": 114}, "item:1": {}})
    assert (v["armor"], v["structure"], v["items"]) == (10, 2, [114])
    t = object_unit(2, {"objectclass": {"objecttypenum": 21},
                        "turretdata": {"dmglevel": 13, "weapontype": 114, "weapontype1": 156,
                                       "weapontype2": -1}})
    assert t["items"] == [114, 156]
    assert t["armor"] == 13
    assert object_unit(3, {"objectclass": {"objecttypenum": 21}, "turretdata": {"weapontype": -1}}) is None


def test_initial_sp_relations():
    assert [side_for(t) for t in (-1, 0, 1, 2, 3)] == ["neutral", "ally", "enemy", "neutral", "enemy"]
    assert side_for(0, True) == "player"


def test_lance_has_tonnage_and_twelve_pilot_caps():
    u = dict(armor=40, structure=0, speed=0, heat=0, tonnage=10, items=[])
    assert lance_value([u], {}, BANDS, 25) == 200
    assert lance_value([u], {}, BANDS, 1000) == 1200


def test_refit_respects_availability_and_does_not_mutate_source():
    c = {1: component(1, "EnergyWeapon", 2, 1, 2, 2),
         2: component(2, "EnergyWeapon", 2, 1, 4, 2)}
    u = dict(armor=0, structure=0, speed=0, heat=10, tonnage=10, items=[1])
    assert refit_estimate(u, c, {1}, BANDS)["items"] == [1]
    assert refit_estimate(u, c, {1, 2}, BANDS)["items"] == [2]
    assert u["items"] == [1]
    c[2][6] = "3"
    assert refit_estimate(u, c, {1, 2}, BANDS)["items"] == [1]


@pytest.mark.parametrize("invalid", ["nan", "inf", "-1"])
def test_bad_numeric_data_is_not_silently_zero(invalid):
    with pytest.raises(ValueError):
        number(invalid)


def test_zero_recycle_is_rejected_and_na_is_only_for_unused_stats():
    assert number("NA") == 0
    with pytest.raises(ValueError, match="recycle"):
        weapon_value(component(1, "EnergyWeapon", damage=5), BANDS)


def test_sink_and_ecm_change_only_the_relevant_terms():
    c = COMPS | {38: component(38, "ECM", damage=.5)}
    u = dict(armor=80, structure=50, speed=19, heat=0, tonnage=50, items=[155])
    base = rate(u, c, BANDS)
    cooled = rate(dict(u, items=[155, 7]), c, BANDS)
    protected = rate(dict(u, items=[155, 38, 38]), c, BANDS)
    assert cooled["offense"] > base["offense"]
    assert cooled["defense"] == base["defense"]
    assert protected["defense"] == pytest.approx(base["defense"] * 1.05)
    assert protected["offense"] == base["offense"]


def test_refit_compares_whole_unit_when_a_hotter_weapon_hurts_other_weapons():
    c = {1: component(1, "EnergyWeapon", 2, 1, 10, 2),
         2: component(2, "EnergyWeapon", 2, 100, 11, 2)}
    u = dict(armor=0, structure=0, speed=0, heat=10, tonnage=10, items=[1, 1])
    assert weapon_value(c[2], BANDS) > weapon_value(c[1], BANDS)
    assert refit_estimate(u, c, {1, 2}, BANDS)["items"] == [1, 1]


# Hand-built FIT: primary target at (1000,0), primary area at (1000,4000) r=500, optional and hidden targets elsewhere.
OBJECTIVES = objective_points({
    "team0objective0": {"title": "Take the depot", "priority": 1, "hiddentrigger": False, "numconditions": 1,
                        "displaymarker": True, "markerx": 950.0, "markery": 0.0},
    "team0objective0condition0": {"positionx": 1000.0, "positiony": 0.0},
    "team0objective1": {"title": "Reach extraction", "priority": 1, "hiddentrigger": False, "numconditions": 1,
                        "displaymarker": True, "markerx": 1000.0, "markery": 4000.0},
    "team0objective1condition0": {"targetcenterx": 1000.0, "targetcentery": 4000.0, "targetradius": 500.0},
    "team0objective2": {"title": "Bonus", "priority": 2, "hiddentrigger": False, "numconditions": 1, "displaymarker": False},
    "team0objective2condition0": {"positionx": -3000.0, "positiony": 0.0},
    "team0objective3": {"title": "Alarm", "priority": 1, "hiddentrigger": True, "numconditions": 1, "displaymarker": False},
    "team0objective3condition0": {"positionx": 5000.0, "positiony": 5000.0},
    "team0objective4": {"title": "Marker only", "priority": 1, "hiddentrigger": False, "numconditions": 0,
                        "displaymarker": True, "markerx": 0.0, "markery": -2000.0},
    "team0objective5": {"title": "Bonus on route", "priority": 2, "hiddentrigger": False, "numconditions": 1, "displaymarker": True},
    "team0objective5condition0": {"positionx": 1000.0, "positiony": 3000.0}})
ROUTE = [[0.0, 0.0], [1000.0, 0.0], [1000.0, 4000.0], [0.0, -2000.0]]  # drop zone, then targets in order


def test_only_visible_objectives_count_and_primary_ones_set_the_route():
    assert OBJECTIVES == [(0, 1000.0, 0.0, 0.0, "Take the depot", True), (1, 1000.0, 4000.0, 500.0, "Reach extraction", True),
                          (2, -3000.0, 0.0, 0.0, "Bonus", False), (4, 0.0, -2000.0, 0.0, "Marker only", True),
                          (5, 1000.0, 3000.0, 0.0, "Bonus on route", False)]


@pytest.mark.parametrize("x,y,verdict", [
    (1100, 0, "guards-objective"),  # 100 from the depot
    (1000, 4400, "guards-objective"),  # inside the 500-radius area
    (1000, 4900, "avoidable"),  # 400 beyond the area edge, 900 off the route
    (1000, 2000, "on-path"),  # on the route between depot and extraction
    (1150, 2000, "on-path"),  # 150 off the route: still inside a 180 reach
    (1200, 2000, "avoidable"),  # 200 off the route
    (50, 0, "on-path"),  # the drop zone is the first route point
    (-3000, 0, "guards-secondary"),  # covers only an optional objective
    (5000, 5000, "avoidable"),  # only a hidden trigger
    (1100, 3000, "on-path"),  # optional target on the route: the route, not the bonus, makes it unavoidable
    (1200, 3000, "avoidable"),  # 200 from the optional target and 200 off the route
])
def test_turret_classifier(x, y, verdict):
    assert classify_turret(x, y, 180, OBJECTIVES, ROUTE)[0] == verdict


def test_turret_reach_converts_meter_bands_to_world_units():
    # Long (180 m) and short (60 m) bands plus 25 m of footprint, at 5.01 world units per meter.
    assert turret_reach({"items": [120]}, COMPS, BANDS) == pytest.approx(205 * 5.01)
    assert turret_reach({"items": [125]}, COMPS, BANDS) == pytest.approx(85 * 5.01)


def test_short_reach_and_no_route_are_conservative():
    assert classify_turret(1100, 0, 50, OBJECTIVES, ROUTE)[0] == "avoidable"  # an SRM turret 100 away cannot cover the depot
    assert classify_turret(1100, 0, 180, OBJECTIVES, [[0.0, 0.0]])[0] == "guards-objective"


def test_role_split_uses_authored_flags_then_brain_names():
    mech = {"kind": "mech"}
    assert role_for(mech, {"exists": 1, "active": 1}, "mc2_01_pat1") == "mobile"
    assert role_for(mech, {"exists": 0, "active": 1}, "mc2_01_pat1") == "wave"
    assert role_for(mech, {"exists": 1, "active": False}, "mc2_01_pat1") == "wave"
    assert role_for(mech, {}, "mc2_02_nbase_rein_1") == "wave"
    assert role_for(mech, {}, "mc2_06_wv2_3a") == "wave"
    assert role_for(mech, {}, "mc2_04_e3_haras") == "mobile"
    assert role_for({"kind": "turret"}, None, "none") == "static"


def test_peak_is_the_largest_mutual_support_cluster_without_dormant_units():
    line = [(0, 0), (300, 0), (900, 0), (1300, 0)]
    assert len(set(clusters(line, 360))) == 3
    assert len(set(clusters(line, 400))) == 2
    assert len(set(clusters(line, 700))) == 1
    units = [dict(x=0, y=0, present=True, turret=""), dict(x=300, y=0, present=True, turret=""),
             dict(x=900, y=0, present=True, turret=""), dict(x=3000, y=3000, present=False, turret=""),
             dict(x=600, y=0, present=True, turret="avoidable")]
    labels = encounter_labels(units, 360)  # the avoidable turret at 600 bridges 300 and 900
    assert labels[0] == labels[1] == labels[2] == labels[4] and labels[3] == -1
    assert peak([30, 20, 40, 99, 5], labels) == 95
    kept = encounter_labels(units[:4], 360)  # without it the pair and the loner are separate encounters
    assert kept[0] == kept[1] != kept[2] and kept[3] == -1
    assert peak([30, 20, 40, 99], kept) == 50
    assert peak([10, 20, 40, 99], [-1] * 4) == 0


# The three stock units the owner named, from the original compbas.csv and chassis CSVs (variant 0 of atlas.csv, madcat.csv, urbanmech.csv).
# Columns: kind, name, recycle, heat, weight, damage, cost, range band, missile type, flags.
STOCK_ROWS = {
    1: ("Engine", "Fusion Engine", "NA", "NA", "0", "NA", "0", "0", "na", "0"), 4: ("Actuator", "Arm Actuator", "NA", "NA", "0.00", "NA", "0", "0", "na", "0"),
    5: ("Actuator", "Leg Actuator", "NA", "NA", "0.00", "NA", "0", "0", "na", "0"), 6: ("Cockpit", "Cockpit", "NA", "NA", "0.00", "NA", "0", "0", "na", "0"),
    10: ("JumpJet", "Jump Jets", "N/A", "7.00", "0.00", "NA", "6000", "0", "na", "0"),
    13: ("Sensors", "Standard Sensors", "N/A", "0.00", "0.00", "1.00", "500", "0", "na", "0"),
    22: ("Gyroscope", "Gyroscope II", "NA", "NA", "0.00", "NA", "0", "0", "na", "0"),
    25: ("Bulk", "Armor Plating", "N/A", "0.00", "2.00", "32.00", "3000", "0", "na", "0"),
    33: ("Actuator", "Shoulder", "NA", "NA", "0.00", "NA", "0", "0", "na", "0"), 34: ("Actuator", "Hip", "NA", "NA", "0.00", "NA", "0", "0", "na", "0"),
    35: ("LifeSupport", "LifeSupport", "NA", "NA", "0.00", "NA", "0", "0", "na", "0"),
    101: ("BallisticWeapon", "Autocannon (AC10)", "5.70", "2.00", "12.00", "6.00", "5300", "medium", "1", "0"),
    102: ("BallisticWeapon", "Heavy Autocannon (AC20)", "5.88", "7.00", "16.00", "12.00", "7100", "short", "1", "0"),
    114: ("BallisticWeapon", "MG Array", "2.50", "0.00", "2.00", "1.00", "900", "short", "0", "0"),
    120: ("MissileWeapon", "LRM5 Rack", "9.50", "2.00", "4.00", "3.00", "1700", "long", "LRM", "0"),
    125: ("MissileWeapon", "Streak SRM2 Pack", "3.30", "2.00", "2.00", "2.00", "2000", "short", "ST", "1"),
    130: ("MissileWeapon", "Clan LRM5 Rack", "4.75", "4.00", "4.00", "3.00", "4500", "long", "LRM", "0"),
    143: ("EnergyWeapon", "ER Laser", "4.20", "5.00", "2.00", "2.50", "3000", "medium", "0", "0"),
    152: ("EnergyWeapon", "Clan ER Laser", "3.30", "5.00", "2.00", "2.50", "4500", "medium", "0", "0"),
    154: ("EnergyWeapon", "Clan ER PPC", "4.55", "15.00", "6.00", "7.00", "14900", "long", "0", "0"),
    156: ("EnergyWeapon", "Laser", "4.20", "3.00", "2.00", "2.50", "1700", "short", "0", "0"),
}
for _ammo in (201, 202, 220, 225, 230):
    STOCK_ROWS[_ammo] = ("Ammo", "ammo", "24.00", "NA", "0.00", "1.00", "NA", "0", "na", "0")
STOCK = {o: [str(o), r[0], r[1], "1", r[2], r[3], r[4], r[5], "0", r[6], r[7]] + ["0"] * 8 + [r[8], r[9]] + ["0"] * 7
         for o, r in STOCK_ROWS.items()}
HEAD = [1, 22, 4, 4, 5, 5, 6, 35, 33, 33, 34, 34, 13]


@pytest.mark.parametrize("name,unit,bv,offense,defense", [
    ("Atlas Prime", dict(tonnage=100, armor=80, structure=152, speed=15, heat=43, base_cost=49000,
                         items=HEAD + [143]*4 + [120]*2 + [125]*2 + [220]*2 + [225]*2 + [102, 202] + [120]*2 + [125]*2 + [220]*2 + [225]*2 + [114]*3 + [25]*7),
     3073.475079566438, 1937.2750795664383, 1136.2),
    ("Mad Cat Prime", dict(tonnage=75, armor=130, structure=114, speed=23, heat=61, base_cost=47750,
                           items=HEAD + [154, 152, 154, 152, 130, 130, 230, 230, 114, 114, 130, 130, 230, 230, 114, 114, 152, 25, 25, 25]),
     3500.117495038413, 2594.837495038413, 905.28),
    ("Urbanmech Prime", dict(tonnage=30, armor=80, structure=51, speed=15, heat=22, base_cost=19000,
                             items=HEAD + [10, 156, 156, 101, 201]),
     633.6486202538636, 288.02362025386356, 345.625),
])
def test_atlas_madcat_urbanmech_are_pinned(name, unit, bv, offense, defense):
    result = rate(unit, STOCK, BANDS)
    assert result["offense"] == pytest.approx(offense, abs=1e-6)
    assert result["defense"] == pytest.approx(defense, abs=1e-6)
    assert result["bv"] == pytest.approx(bv, abs=1e-6)
