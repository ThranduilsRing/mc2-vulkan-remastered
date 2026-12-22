"""Pick an MC2-side stand-in mech for each MC1 mech profile (owner 12-14: nearest BattleValue + range bins).

Order: manual override, exact chassis match (best variant by BV then bins), else nearest by
(dominant range bin, BV, tonnage, speed, role). Every tie ends on the candidate key, so the
result is deterministic.

BV is NOT canon (no canon table is in the data): the documented formula below is applied to both
games' own numbers. MC1 armor and structure run about 1.9x the MC2 values for the same chassis, so
MC1 defence is divided by a calibration ratio measured from same-chassis pairs (``calibrate``).

    defence = 2.5 * armor + 1.5 * structure
    offence = 6.0 * sum(dps10 * reach)          reach: short 1.0, medium 1.25, long 1.5
    BV      = (defence + offence) * (1 + run_speed / 100)

Run: py -3 -m tools.mc1_convert.standin_pick --mc1 A:/Games/MechCommander --write
"""

from __future__ import annotations

import argparse
import csv
import io
import json
import re
import statistics
from dataclasses import dataclass
from pathlib import Path

from .fst import Mc1Fst

STAND_INS_PATH = Path(__file__).with_name("stand_ins.json")
REACH = (1.0, 1.25, 1.5)
BIN_NAMES = ("short", "medium", "long")
WEAPON_TYPES = {"BallisticWeapon", "EnergyWeapon", "MissileWeapon"}


@dataclass(frozen=True)
class Unit:
    pool: str            # stock | mco | mc2x-<name> | mc1
    key: str             # MC2 csv name or MC1 profile id
    variant: int
    name: str
    tonnage: float
    speed: float
    armor: float
    structure: float
    bins: tuple[float, float, float]   # dps10 per range bin
    object_number: int = -1
    weapon_count: int = 0
    movement: str = "unknown"

    @property
    def dominant(self) -> int:
        return max(range(3), key=lambda i: (self.bins[i], i)) if any(self.bins) else 0

    def bv(self, defence_scale: float = 1.0) -> int:
        defence = (2.5 * self.armor + 1.5 * self.structure) / defence_scale
        offence = 6.0 * sum(d * r for d, r in zip(self.bins, REACH))
        return round((defence + offence) * (1 + self.speed / 100))


def _num(s: str, default: float = 0.0) -> float:
    try:
        return float(s)
    except ValueError:
        return default


def _bin_of_reach(longest: float) -> int:
    return 0 if longest <= 75 else 1 if longest <= 150 else 2


def mc1_components(text: str) -> dict[int, tuple[str, float, tuple[int, float]]]:
    """MC1 compbas.csv -> {id: (type, dps10, (bin,))} for weapons: dmg * missiles * 10 / recycle."""
    out = {}
    for line in text.splitlines():
        c = next(csv.reader([line]), [])
        if len(c) < 32 or not c[0].strip().isdigit() or c[3] not in WEAPON_TYPES:
            continue
        dmg, rec, miss = _num(c[23]), _num(c[24]), _num(c[26], 1.0)
        if dmg <= 0 or rec <= 0:
            continue
        out[int(c[0])] = (c[1], dmg * max(miss, 1.0) * 10.0 / rec, _bin_of_reach(_num(c[31])))
    return out


_SECTION = re.compile(r"^\[([\w:]+)\]")
_KV = re.compile(r"^\w+(?:\[\d+\])?\s+([\w:]+)\s*=\s*(.*?)\s*(?://.*)?$")


def parse_mc1_profile(key: str, text: str, comps: dict) -> Unit | None:
    """Armor from [MaxArmorPoints], structure per location, weapons from the [Item:n] MasterIDs."""
    sec, kv, items = "", {}, []
    structure = armor = 0.0
    for line in text.splitlines():
        m = _SECTION.match(line.strip())
        if m:
            sec = m.group(1)
            continue
        m = _KV.match(line.strip())
        if not m:
            continue
        k, v = m.groups()
        if k == "MasterID" and sec.startswith("Item:"):
            items.append(int(v.split()[0]))
        elif k == "CurInternalStructure":
            structure += _num(v)
        elif sec == "MaxArmorPoints":
            armor += _num(v)
        else:
            kv.setdefault((sec, k), v.strip('"'))
    if ("General", "CurTonnage") not in kv:
        return None
    bins = [0.0, 0.0, 0.0]
    n = 0
    for i in items:
        if i in comps:
            bins[comps[i][2]] += comps[i][1]
            n += 1
    return Unit("mc1", key.upper(), 0, kv.get(("General", "Name"), key), _num(kv[("General", "CurTonnage")]),
                _num(kv.get(("Engine", "MaxRunSpeed"), "0")), armor, structure, tuple(bins), weapon_count=n)


def read_mc1_units(mc1_root: Path) -> list[Unit]:
    comps = mc1_components(Mc1Fst.open(mc1_root / "MISC.FST").read("data/objects/compbas.csv").decode("latin-1"))
    fst = Mc1Fst.open(mc1_root / "MISSION.FST")
    units = []
    for e in sorted(fst.entries, key=lambda e: getattr(e, "name", e)):
        name = getattr(e, "name", e)
        m = re.fullmatch(r"data/missions/profiles/(pm\w+)\.fit", name)
        if m:
            u = parse_mc1_profile(m.group(1), fst.read(name).decode("latin-1"), comps)
            if u:
                units.append(u)
    return units


def parse_mc2_csv(pool: str, stem: str, text: str, object_number: int) -> list[Unit]:
    """One Unit per variant of an MC2 mech csv (chassis block, then VariantID blocks)."""
    rows = list(csv.reader(io.StringIO(text)))
    chassis, variants, cur = {}, [], None
    for r in rows:
        if not r:
            continue
        r = [x.strip() for x in r] + [""] * 14
        if r[0] == "MechName":
            chassis["name"] = r[1]
        for i in (3,):
            if r[i] in ("Tonnage", "MaxRunSpeed"):
                chassis[r[i]] = _num(r[i + 1])
        if r[0] == "BaseInternalStructure":
            chassis["structure"] = sum(_num(x) for x in r[1:9])
        elif r[0] == "BaseArmorPoints":
            chassis["armor"] = sum(_num(x) for x in r[1:12])
        elif r[0] == "VariantID":
            cur = {"bins": [0.0, 0.0, 0.0], "n": 0, "name": ""}
            variants.append(cur)
        elif r[0] == "VariantName" and cur is not None:
            cur["name"] = r[1]
        elif cur is not None and re.fullmatch(r"Item\d+MasterId", r[0]) and r[6] in BIN_NAMES:
            dps = _num(r[10])
            if dps > 0:
                cur["bins"][BIN_NAMES.index(r[6])] += dps
                cur["n"] += 1
    if "Tonnage" not in chassis:
        return []
    return [Unit(pool, stem, i, f"{chassis.get('name', stem)} {v['name']}".strip(), chassis["Tonnage"],
                 chassis.get("MaxRunSpeed", 0.0), chassis.get("armor", 0.0), chassis.get("structure", 0.0),
                 tuple(v["bins"]), object_number, v["n"]) for i, v in enumerate(variants)]


# Pools, preference order for an exact match: stock first, then Omnitech, then MC2X mods.
POOLS = (
    ("stock", Path("A:/Games/mc2-srcdata"), Path("A:/Games/mc2-opengl/mc2-win64-v0.4c")),  # drive-path: ok owner's read-only installs, tool is PC-only
    ("mco", Path("A:/Games/MechCommanderOmnitech"), Path("A:/Games/MechCommanderOmnitech")),  # drive-path: ok owner's read-only installs, tool is PC-only
    ("mc2x-REAP3", Path("A:/Games/mc2-opengl/MC2X-REAP3"), Path("A:/Games/mc2-opengl/MC2X-REAP3")),  # drive-path: ok owner's read-only installs, tool is PC-only
    ("mc2x-CVE-G", Path("A:/Games/mc2-opengl/MC2X-CVE-G"), Path("A:/Games/mc2-opengl/MC2X-CVE-G")),  # drive-path: ok owner's read-only installs, tool is PC-only
)


def read_pool_units() -> list[Unit]:
    """MC2-side candidates. Read only: csv from the pool tree, object ids from the pool install catalog."""
    from tools.mission_codec import Install, catalog
    out: list[Unit] = []
    for pool, data_root, install_root in POOLS:
        objects = data_root / "data" / "objects" if (data_root / "data" / "objects").is_dir() else data_root / "objects"
        if not objects.is_dir():
            continue
        cat, _ = catalog(Install(install_root))
        ids = {}
        for i, v in sorted(cat.items()):
            if v["class"] == "mech":
                ids.setdefault(v["type_name"].lower(), i)
        for p in sorted(objects.glob("*.csv"), key=lambda p: p.name.lower()):
            stem = p.stem
            if stem.lower() not in ids or stem.lower() in NOT_WALKERS:
                continue
            out.extend(parse_mc2_csv(pool, stem, p.read_text(encoding="latin-1"), ids[stem.lower()]))
    return out


def _norm(s: str) -> str:
    return re.sub(r"[^a-z0-9]", "", s.lower())


# MC1 names the light mechs by designation; map the ones the data identifies (tonnage agrees).
DESIGNATION = {"COM": "commando", "FS9": "firestarter", "RVN": "raven", "HBK": "hunchback", "CN9": "centurion",
               "CLPT": "catapult", "CPLT": "catapult", "JM6": "jaegermech", "AWS": "awesome", "AS7": "atlas",
               "BSW": "bushwacker", "MAL": "mauler"}
# Clan unit names that are another chassis in the MC2 data.
ALIAS = {"masakari": "warhawk"}

# object2.pak mech-class entries that are not walkers
NOT_WALKERS = frozenset({"carrier", "elemental", "kamikaze", "warship", "drone", "lander", "transport", "deployer",
                         "jamfly", "lightning", "fortress", "vtol2", "supplycopter", "assaultcopter", "heavycopter",
                         "lightcopter", "mediumcopter", "scoutcopter", "cargodropship", "cargodropship2"})


def chassis_of(mc1: Unit, candidates: list[Unit]) -> list[Unit]:
    """Candidates sharing the MC1 unit's chassis: longest csv stem that prefixes the MC1 name."""
    head = mc1.name.split("-")[0].upper()
    n = _norm(DESIGNATION.get(head, mc1.name))
    for a, b in ALIAS.items():
        if n.startswith(a):
            n = b
    best = max((len(_norm(c.key)) for c in candidates if n.startswith(_norm(c.key))), default=0)
    return [c for c in candidates if best and n.startswith(_norm(c.key)) and len(_norm(c.key)) == best]


POOL_RANK = {p[0]: i for i, p in enumerate(POOLS)}


def calibrate(mc1: list[Unit], candidates: list[Unit]) -> float:
    """Median MC1/MC2 defence ratio over same-chassis pairs (stock pool only)."""
    stock = [c for c in candidates if c.pool == "stock"]
    ratios = []
    for u in mc1:
        mates = chassis_of(u, stock)
        if mates:
            d2 = 2.5 * mates[0].armor + 1.5 * mates[0].structure
            if d2:
                ratios.append((2.5 * u.armor + 1.5 * u.structure) / d2)
    return statistics.median(ratios) if ratios else 1.0


def _distance(u: Unit, c: Unit, scale: float) -> tuple:
    ub, cb = u.bv(scale), c.bv()
    return (u.dominant != c.dominant, abs(ub - cb) / max(ub, 1), abs(u.tonnage - c.tonnage),
            abs(u.speed - c.speed), POOL_RANK.get(c.pool, 99), c.key.lower(), c.variant)


def pick(u: Unit, candidates: list[Unit], scale: float = 1.0) -> tuple[Unit, str]:
    mates = chassis_of(u, candidates)
    if mates:
        best_pool = min(POOL_RANK.get(c.pool, 99) for c in mates)
        mates = [c for c in mates if POOL_RANK.get(c.pool, 99) == best_pool]
        return min(mates, key=lambda c: (u.dominant != c.dominant, abs(u.bv(scale) - c.bv()), c.variant)), "exact"
    return min(candidates, key=lambda c: _distance(u, c, scale)), "nearest"


def build(mc1_root: Path) -> dict:
    mc1, cands = read_mc1_units(mc1_root), read_pool_units()
    scale = calibrate(mc1, cands)
    picks = {}
    for u in mc1:
        c, how = pick(u, cands, scale)
        picks[u.key] = {"object_number": c.object_number, "profile": "PM207300", "csv": c.key, "variant": c.variant,
                        "pool": c.pool, "how": how, "mc1": [u.name, u.bv(scale), u.tonnage, u.speed, u.dominant,
                                                              [round(b, 1) for b in u.bins]],
                        "mc2": [c.name, c.bv(), c.tonnage, c.speed, c.dominant, [round(b, 1) for b in c.bins]]}
    return {"scale": round(scale, 3), "picks": picks}


def render_review(data: dict) -> str:
    lines = ["# MC1 port: stand-in mechs by nearest BattleValue and range bins", "",
             "Generated by `py -3 -m tools.mc1_convert.standin_pick --write`. BV is the non-canon formula in "
             "`standin_pick.py` (no canon BV table exists in the game data); MC1 defence is divided by "
             f"{data['scale']} (median MC1/MC2 armor+structure ratio over same-chassis pairs). "
             "Bins are dps per 10 s as short/medium/long; `dom` is the dominant bin.", "",
             "| MC1 unit | profile | stand-in (pool) | BV MC1 / MC2 | tons | bins MC1 | bins MC2 | why |",
             "|---|---|---|---|---|---|---|---|"]
    needs = {}
    for key, p in sorted(data["picks"].items()):
        a, b = p["mc1"], p["mc2"]
        why = "exact chassis, best variant" if p["how"] == "exact" else "nearest: same dominant bin, then BV, tons, speed"
        lines.append(f"| {a[0]} | {key} | {b[0]} ({p['pool']}) | {a[1]} / {b[1]} | {a[2]:g} / {b[2]:g} | "
                     f"{a[5]} dom {BIN_NAMES[a[4]]} | {b[5]} dom {BIN_NAMES[b[4]]} | {why} |")
        if p["pool"] != "stock":
            needs.setdefault(p["pool"], set()).add(p["csv"])
    lines += ["", "## Files the port install must carry (not copied yet)", ""]
    for pool, names in sorted(needs.items()):
        lines.append(f"- {pool}: data/objects/{{{', '.join(sorted(names))}}}.csv, their object2.pak entries, "
                     "tgl shapes and textures, plus the pool's compbas.csv rows if they differ")
    if not needs:
        lines.append("- none: every stand-in is a stock MC2 mech")
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------------------------------------------
# Buildings (queue 237): MC1 object types sorted by what they are, then matched to the nearest MC2 type that ships
# art. Purpose first, size second (DmgLevel tier where a kind spans sizes). One MC1 type is one row, so the same
# type always becomes the same MC2 type. Trees, rocks and loose props (MC1 classes 0 and 11) keep their old rows.
# Only plain MC2 types are used: no control building (GATE_CONTROL, TURRET_CONTROL, SENSOR_CONTROL), so no link
# is created or broken (the converter writes no parent link).
# ---------------------------------------------------------------------------------------------------------------

BUILDING_CLASSES = frozenset({1, 18, 21, 22})

# MC2 type id -> name, for the review table
MC2_NAMES = {
    173: "MediumAutoCannonTurret", 175: "srmturret", 171: "PulseLaserTurret", 349: "AutoCannonPopup",
    351: "SRMPopup", 350: "LRMPopup", 68: "Spotlight", 153: "L_LightGate", 155: "L_MediumGate", 159: "L_HeavyGate",
    439: "L_HQ", 595: "s_gov1", 407: "MeetHall", 33: "RepairBay", 111: "VehicleHangar", 30: "Barracks",
    540: "s_barracks", 544: "GenericMilitary", 324: "FactoryLg", 325: "FactoryMd", 326: "FactorySm",
    244: "HeavyIndustrial", 323: "ProcessingPlant", 32: "PowerGenerator", 28: "LookoutTower", 432: "RelayStation",
    31: "PerimeterAlarm", 436: "HPGStation", 545: "OrbitalTurret", 546: "Portable", 186: "SmallFuelTank",
    185: "LargeFuelTank", 334: "PipeTank", 333: "LiquidStorage", 428: "GrainStorage", 400: "WaterTower",
    404: "CivStorageA", 405: "CivStorageB", 406: "CivStorageC", 262: "MunitionsCrates",
    300: "TinShack", 523: "Shack", 410: "DummyBuilding",
    154: "L_MediumWall", 342: "StraightPipe1", 329: "CornerPipe", 331: "EndPipe", 332: "FourWayPipe",
    345: "ThreeWayPipe", 338: "SingleCivLivingA", 339: "SingleCivLivingB", 340: "SingleCivLivingC",
    341: "SingleCivLivingD", 403: "2StoryCivLiving", 614: "City2StoryB", 619: "City6StoryA", 563: "Terminal1",
    260: "GeodesicDome", 429: "GreenHouse", 434: "ValveStation", 537: "S_admin_core", 558: "Gantry",
    559: "Hangar", 565: "Trafcon", 335: "Quonset",
}

# (kind, regex fullmatch on the lowercased base name, ((min DmgLevel, MC2 type id), ...) highest tier first).
# First match wins. The base name drops a trailing _a<n>.
BUILDING_RULES: tuple[tuple[str, str, tuple[tuple[int, int], ...]], ...] = (
    ("turret_cannon", r"canturt", ((0, 173),)),
    ("turret_missile", r"mslturt", ((0, 175),)),
    ("turret_laser", r"lasturt", ((0, 171),)),
    ("turret_popup_cannon", r"pop1[gd]", ((0, 349),)),
    ("turret_popup_srm", r"pop2[gd]", ((0, 351),)),
    ("turret_popup_lrm", r"pop3[gd]", ((0, 350),)),
    ("turret_spotlight", r"xturret_sl", ((0, 68),)),
    ("gate_heavy", r"[nsew]hgate|xgate_hvy_(ew|ns)", ((0, 159),)),
    ("gate_medium", r"xgate_(ew|ns)", ((0, 155),)),
    ("gate_light", r"[nsew]gate", ((0, 153),)),
    ("wall", r"blastdef", ((0, 154),)),
    ("hq", r"xheadquarters_\d|maincntrl|miscontrol", ((0, 439),)),
    ("government", r"govbldg", ((0, 595),)),
    ("town_hall", r"village hall|toadhall", ((0, 407),)),
    ("mech_bay", r"ismechbay|xmech_bay_\d|mechbarn", ((0, 33),)),
    ("hangar", r"hangar|xhanger_\d", ((0, 111),)),
    ("barracks_mech", r"xbarracks_(mech|toad)_\d", ((0, 540),)),
    ("barracks", r"barracks|isbarracks|hbbarrack|xbarracks_\d|xbarracks_crew_\d", ((0, 30),)),
    ("bunker", r"pillbox|hbtrkbunker", ((0, 544),)),
    ("control", r"gatecon|gateconsm|xgate_ctrl_\w+|xturret_ctrl_hvy_\d|xsupport_building_\d", ((0, 544),)),
    ("administration", r"xadmin_building_\d", ((0, 537),)),
    ("factory", r"hvindy[a-d]|indyplant|clanhvyindy|xindustrial_\d", ((78, 324), (55, 325), (0, 326))),
    ("factory_light", r"ltindysimple|indyhouse", ((0, 326),)),
    ("heavy_industry", r"xfurnace_\d", ((0, 244),)),
    ("processing", r"xengine_drill_\d|derrick", ((0, 323),)),
    ("power", r"pwrplt|auxplant|mainplant|xgenerator_\w+", ((0, 32),)),
    ("tower", r"gtower|istower\d|obstower|xwatch_tower_\d|xobservation_twr_\d|xsensor_ctrl_twr_\d", ((0, 28),)),
    ("perimeter_alarm", r"xperimeter_alarm_\d", ((0, 31),)),
    ("comm", r"comm|comm2|radiotwr|xcomm_tower_\d|xsensor_array_\d|xsensor_control_\d|xseismic_sensor_\d|"
             r"xdata_center_\d", ((0, 432),)),
    ("hpg", r"xhpg_\d|hpg", ((0, 436),)),
    ("orbital", r"as_gun|xmobile_orbital_\d", ((0, 545),)),
    ("mog", r"mog", ((0, 546),)),
    ("fuel_small", r"hbfueltank|xfuel_tank_\d", ((0, 186),)),
    ("fuel_large", r"boomtank|natgas", ((0, 185),)),
    ("pressure_tank", r"xpressure_tank_\d", ((0, 334),)),
    ("liquid_storage", r"xliquid_storage_\d", ((0, 333),)),
    ("silo", r"grnstr|silob|tomsilo|trnldsilos|ugstr", ((0, 428),)),
    ("water_tower", r"wtrtwr|wtrcans", ((0, 400),)),
    ("pump", r"hydropmps[ab]|hpmpb", ((0, 434),)),
    ("pipe_straight", r"xpipe_straight_\d", ((0, 342),)),
    ("pipe_elbow", r"xpipe_elbow_\d", ((0, 329),)),
    ("pipe_end", r"xpipe_end_\d", ((0, 331),)),
    ("pipe_fourway", r"xpipe_fourway_\d", ((0, 332),)),
    ("pipe_threeway", r"xpipe_threeway_\d", ((0, 345),)),
    ("storage", r"stgbox|stra|cargo[12]", ((0, 404),)),
    ("warehouse", r"warehouse|xwarehouse_\w+|xstorage_\d|hbwarehsea", ((0, 405),)),
    ("dock", r"dockside|dockfac|ldockno", ((0, 406),)),
    ("crates", r"cargostack[12]|xcontainer_stack_\d", ((0, 262),)),
    ("barn", r"barn[abc]", ((0, 405),)),
    ("barn_grain", r"barnd", ((0, 428),)),
    ("dome", r"hbgeodesic|xhabitat_dome_\d", ((0, 260),)),
    ("greenhouse", r"xgreenhouse_\d", ((0, 429),)),
    ("house_a", r"frmhsa|larryhouse|urbnhm|fastfood", ((0, 338),)),
    ("house_b", r"frmhsb", ((0, 339),)),
    ("house_c", r"japhouse", ((0, 340),)),
    ("house_d", r"frmhsd", ((0, 341),)),
    ("house_two_storey", r"urbana|urbanb|urbane|stripmall", ((0, 403),)),
    ("office_small", r"ofc[123]|ofc[12]b|office_a", ((0, 614),)),
    ("apartment", r"apartmenta", ((0, 619),)),
    ("terminal", r"trainstres|trainsturb", ((0, 563),)),
    ("starport_tower", r"xstarport_tower_\d", ((0, 565),)),
    ("starport_gantry", r"xstarport_gantry_\d|xskeletal_(small|large)_\d", ((0, 558),)),
    ("starport_depot", r"xstarport_depot_\d", ((0, 559),)),
    ("ruin", r"xruin_(small|medium|large)_\d", ((0, 523),)),
    ("barrels", r"kegs|xkeg", ((0, 262),)),
    ("hazmat", r"hazmat", ((0, 262),)),
    ("billboard", r"billboard", ((0, 300),)),
    ("junk", r"carheap", ((0, 300),)),
    ("wreck", r"deadturret", ((0, 300),)),
    ("marker", r"marker|dyegren", ((0, 410),)),
    ("runway_light", r"runlight", ((0, 410),)),
    ("windmill", r"wmill", ((0, 400),)),
    ("fountain", r"fountain", ((0, 339),)),
)
_COMPILED = tuple((k, re.compile(r), t) for k, r, t in BUILDING_RULES)
_BASE = re.compile(r"_?a\d$")
# kinds with no close MC2 building: the row exists but the look is a stand-in by size or by a loose prop
NO_CLOSE = {
    "ruin": "MC2 ruin buildings ship no art; shack", "starport_gantry": "no frame structure; gantry",
    "windmill": "no windmill; water tower", "fountain": "no fountain; small house", "billboard": "no billboard; tin shack",
    "wreck": "no wrecked turret; tin shack", "junk": "no scrap heap; tin shack", "marker": "script marker; MC2 dummy building", "runway_light": "no light object; MC2 dummy building", "orbital": "no anti-ship gun; orbital turret",
    "mog": "purpose not in the data; portable", "unsorted": "name not recognised; sized by DmgLevel",
    "wall": "MC1 has no wall objects; blast deflector piece as a wall piece",
}


def building_base(name: str) -> str:
    return _BASE.sub("", name.strip().lower())


def classify_building(name: str, cls: int, dmg: int | None = None) -> tuple[str, int] | None:
    """(kind, MC2 type id) for an MC1 object type, or None when the class keeps its old row (trees, rocks, props)."""
    if cls not in BUILDING_CLASSES:
        return None
    base = building_base(name)
    for kind, rx, tiers in _COMPILED:
        if rx.fullmatch(base):
            return kind, next(t for lo, t in tiers if (dmg or 0) >= lo)
    d = dmg or 0
    return "unsorted", 326 if d >= 61 else 335 if d >= 22 else 338


def write_stand_ins(data: dict, path: Path = STAND_INS_PATH) -> None:
    doc = json.loads(path.read_text(encoding="utf-8"))
    overrides = doc.setdefault("profile_overrides", {})
    # first run: hand-picked vehicle entries become overrides (the picker only does mechs)
    for k, v in list(doc.get("profiles", {}).items()):
        if not k.upper().startswith("PM") and k not in overrides:
            overrides[k] = v
    profiles = {k: {f: p[f] for f in ("object_number", "profile", "csv", "variant", "pool")} for k, p in data["picks"].items()}
    profiles.update(overrides)
    doc["profiles"] = profiles
    path.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")


def parse_vehicle(pool: str, key: str, text: str, comps: dict, object_number: int = -1) -> Unit:
    """Both games store vehicle armor by facing and inventory by component ID."""
    from tools.mission_codec import fit_sections
    d = fit_sections(text.encode("latin-1"))
    g = d.get("general", {})
    bins = [0.0, 0.0, 0.0]
    count = 0
    for section, fields in d.items():
        if section.startswith("item:") and fields.get("masterid") in comps:
            _, damage, bin_id = comps[fields["masterid"]]
            bins[bin_id] += damage
            count += 1
    name = str(g.get("name", d.get("objecttype", {}).get("name", key)))
    movement = "unknown"
    if g.get("hovercraft") or "hover" in name.lower() or "edgar" in name.lower():
        movement = "hover"
    elif any(w in name.lower() for w in ("infantry", "elemental")):
        movement = "foot"
    elif name.lower() in ("car", "sports car") or any(w in name.lower() for w in ("armored car", "armoredcar", "truck", "jeep")):
        movement = "wheeled"
    elif "tracked" in name.lower():
        movement = "tracked"
    return Unit(pool, key, 0, name, float(g.get("curtonnage", 0)),
                float(d.get("engine", {}).get("maxmovespeed", d.get("vehicledynamics", {}).get("maxvelocity", 0))),
                sum(float(v.get("maxarmorpoints", 0)) for v in d.values()),
                sum(float(v.get("curinternalstructure", 0)) for v in d.values()),
                tuple(bins), object_number, count, movement)


def pick_vehicle(u: Unit, candidates: list[Unit]) -> Unit:
    eligible = [c for c in candidates if bool(c.weapon_count) == bool(u.weapon_count)]
    if not eligible:
        raise ValueError(f"No vehicle candidate with matching armed status for {u.key}")
    movement = [c for c in eligible if c.movement == u.movement]
    if u.movement != "unknown" and movement:
        eligible = movement
    exact = chassis_of(u, eligible)
    return min(exact or eligible, key=lambda c: (abs(u.bv() - c.bv()),
               sum(abs(a-b) for a, b in zip(u.bins, c.bins)), abs(u.tonnage-c.tonnage),
               abs(u.speed-c.speed), c.key, c.object_number))


def vehicle_picks(mc1_root: Path, install_root: Path) -> list[tuple[Unit, Unit]]:
    from tools.mission_codec import Install, catalog, packet
    install = Install(install_root)
    cat, _ = catalog(install)
    raw, _ = install.read("data/objects/object2.pak")
    compraw, _ = install.read("data/objects/compbas.csv")
    comps = {}
    for row in csv.reader(io.StringIO(compraw.decode("latin-1"))):
        if len(row) > 10 and row[0].isdigit() and row[1] in WEAPON_TYPES and row[10] in BIN_NAMES:
            recycle = _num(row[4])
            if recycle > 0:
                comps[int(row[0])] = (row[2], _num(row[7])*10/recycle, BIN_NAMES.index(row[10]))
    candidates = []
    for number, entry in sorted(cat.items()):
        if entry["class"] != "vehicle" or not install.has(f"data/tgl/{entry['appearance']}.tgl"):
            continue
        content = packet(raw, number)
        if b"NumWeapons" not in content:
            continue  # Type-only FITs do not establish armed status or instance stats.
        candidates.append(parse_vehicle("stock", entry["type_name"], content.decode("latin-1"), comps, number))
    misc = Mc1Fst.open(mc1_root / "MISC.FST")
    mc1comps = mc1_components(misc.read("data/objects/compbas.csv").decode("latin-1"))
    units = {}
    for archive in (misc, Mc1Fst.open(mc1_root / "MISSION.FST")):
        for entry in sorted(archive.entries, key=lambda e: e.name):
            if re.search(r"/pv\d+\.fit$", entry.name):
                key = Path(entry.name).stem.upper()
                units[key] = parse_vehicle("mc1", key, archive.read(entry.name).decode("latin-1"), mc1comps)
    return [(u, pick_vehicle(u, candidates)) for _, u in sorted(units.items())]


def write_vehicles(pairs: list[tuple[Unit, Unit]], path: Path = STAND_INS_PATH) -> None:
    doc = json.loads(path.read_text())
    for u, c in pairs:
        doc["profiles"][u.key] = {"object_number": c.object_number, "profile": "pv20500", "csv": c.key}
        doc.get("profile_overrides", {}).pop(u.key, None)
    path.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")
    lines = ["# Vehicle stand-ins", "", "Generated from MC1 profile FITs and the port install object2.pak; candidates require a shipped TGL.",
             "BV uses the shared non-canon formula without mech defence calibration. Bins are short/medium/long DPS per 10 seconds.",
             "Selection: armed status, known movement class where available, exact name, then BV, bins, tonnage, speed.",
             "Unknown movement remains unknown; no chassis-number guesses. Harasser (118) is armed (two SRM components in its FIT).", "",
             "| MC1 unit | Profile | BV MC1 / MC2 | Bins MC1 / MC2 | Armed | Movement MC1 / MC2 | Stand-in |",
             "|---|---|---|---|---|---|---|"]
    for u, c in pairs:
        lines.append(f"| {u.name} | {u.key} | {u.bv()} / {c.bv()} | {tuple(round(b, 1) for b in u.bins)} / {tuple(round(b, 1) for b in c.bins)} | {bool(u.weapon_count)} | {u.movement} / {c.movement} | {c.key} ({c.object_number}) |")
    path.with_name("standins_vehicles.md").write_text("\n".join(lines)+"\n", encoding="utf-8")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--mc1", type=Path, default=Path("A:/Games/MechCommander"))  # drive-path: ok owner's read-only installs, tool is PC-only
    ap.add_argument("--vehicles-install", type=Path)
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--review", type=Path, default=Path("reviews/mc1-port-standins.md"))
    a = ap.parse_args()
    if a.vehicles_install:
        pairs = vehicle_picks(a.mc1, a.vehicles_install)
        if a.write:
            write_vehicles(pairs)
        return
    data = build(a.mc1)
    if a.write:
        write_stand_ins(data)
        a.review.parent.mkdir(parents=True, exist_ok=True)
        a.review.write_text(render_review(data), encoding="utf-8")
    print(render_review(data))


if __name__ == "__main__":
    main()
