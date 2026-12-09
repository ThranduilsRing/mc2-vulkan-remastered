"""Offline, BV2-shaped MC2 DPS rating; see docs/battle-value.md for assumptions."""
from __future__ import annotations

import argparse
import copy
import csv
import hashlib
import io
import json
import math
from pathlib import Path
import re
import statistics
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.mission_codec import Install, fit_sections, object_records, packet


def number(value):
    if str(value).strip().lower() in ("", "na", "n/a"):
        return 0.0
    result = float(value)
    if not math.isfinite(result) or result < 0:
        raise ValueError(f"invalid nonnegative statistic: {value}")
    return result


def csv_rows(raw):
    return [r for r in csv.reader(io.StringIO(raw.decode("latin-1"), newline=""))
            if r and any(c.strip() for c in r)]


def components(raw):
    return {int(r[0]): r for r in csv_rows(raw) if r[0].strip().isdigit()}


def ranges(fit):
    return {k: float(fit["weaponranges"][k].split(",")[-1])
            for k in ("short", "medium", "long")}


def rack_size(name):
    """Missiles in a rack, parsed from the authored CSV name exactly as code/component_rules.h rackSize does."""
    m = re.search(r"LRM|SRM|Missile/", name)
    d = re.compile(r"\d+").search(name, m.start()) if m else None
    if not d:
        return 1
    count = int(d.group())
    return count if 0 < count <= 32 else 1


def missiles_on_hit(row):
    """Missiles one volley delivers (code/mech_weapons.cpp): a streak lands its whole rack, other racks half rounded up."""
    if "missile" not in row[1].lower():
        return 1
    rack = rack_size(row[2])
    streak = row[19].strip().upper() == "ST" or int(number(row[20])) & 1
    return rack if streak else min(rack, max(1, int(rack / 2 + 0.5)))


def weapon_value(row, bands):
    """Unconstrained weapon BV, before chassis heat and mobility: damage per volley over recycle, reach-weighted."""
    if "weapon" not in row[1].lower():
        return 0.0
    cycle = number(row[4])
    if cycle <= 0:
        raise ValueError(f"weapon {row[0]} has no recycle time")
    return 100 * number(row[7]) * missiles_on_hit(row) / cycle * math.sqrt(bands[row[10].strip().lower()] / 60)


def rate(unit, comps, bands):
    """Fractional sustainable fire plus half-value excess; all terms nonnegative."""
    armor, heat, speed = unit["armor"], unit["heat"], unit["speed"]
    weapons, jump, ecm, sensor = [], unit.get("jump", False), 0.0, 0.0
    cost = unit.get("base_cost", 0)
    fixed_heat = 0  # lab heat of the non-weapon parts (jump jets): it comes off the sink budget before any weapon
    for ordinal in unit["items"]:
        c = comps[ordinal]
        kind = c[1].lower()
        cost += number(c[9])
        if kind == "bulk":
            armor += number(c[7])
        elif kind == "heatsink":
            heat += int(number(c[7]))
        elif kind == "jumpjet":
            jump = True
            fixed_heat += int(number(c[5]))
        elif kind == "engine" and ordinal != 1:
            speed = next((b for a, b in zip((5, 10, 15, 19, 23, 27, 31),
                                          (10, 15, 19, 23, 27, 31, 35)) if speed <= a), speed)
        elif kind == "ecm":
            ecm = max(ecm, number(c[7]))
        elif kind == "sensors":
            sensor = max(sensor, number(c[7]))
        elif "weapon" in kind:
            weapons.append((weapon_value(c, bands), int(number(c[5]))))
    if unit.get("jump", False) and not any(comps[o][1].lower() == "jumpjet" for o in unit["items"]):
        fixed_heat += 7  # a granted jump jet (Jump Jets for All) still costs its stock lab heat (compbas row 10)
    # The rule the lab enforces (code/logisticsvariant_stats.cpp): sum(Heat) <= Heat Index + sum(sink Damage), each
    # term truncated. Runtime heat is compiled out, so this is the only live heat limit. Weapons in BV-per-heat
    # order take the budget at full value; what does not fit keeps half value (as mc2bv does).
    budget = max(0, heat - fixed_heat)
    offense = 0.0
    for value, demand in sorted(weapons, key=lambda w: w[0] / w[1] if w[1] else math.inf,
                                reverse=True):
        fraction = min(1.0, budget / demand) if demand else 1.0
        offense += value * (0.5 + 0.5 * fraction)
        budget = max(0.0, budget - demand * fraction)
    offense *= (1 + speed / 200) * (1 + min(sensor, 800) / 16000)
    defense = (2.5 * armor + 1.5 * unit["structure"]) * (1 + speed / 100 + 0.1 * jump)
    defense *= 1 + 0.1 * ecm
    return {"bv": offense + defense, "offense": offense, "defense": defense,
            "cbills": cost, "bv_per_cbill": (offense + defense) / cost if cost else "",
            "bv_per_ton": (offense + defense) / unit["tonnage"] if unit["tonnage"] else ""}


def referenced_stems(purchase_fits, mission_fits):
    """Chassis a purchase list or a mission Part names; anything else (mech_talon) cannot be fielded."""
    stems = set()
    for fit in purchase_fits:
        stems |= {str(v).lower() for v in fit.get("mechs", {}).values()}
    for fit in mission_fits:
        stems |= {str(v.get("csvfile", "")).lower() for k, v in fit.items() if k.startswith("part") and k[4:].isdigit()}
    return stems


def expected_dps_scale(difficulty_settings, side, level):
    """Offense multiplier of a difficulty level: the game scales hit chance by the skill percent and damage by the
    weapon percent (code/mission.cpp applyDifficultySkill / applyDifficultyWeapon), so expected DPS moves by their product."""
    pick = lambda key: float(difficulty_settings[side + key].split(",")[level]) / 100
    return pick("weapons") * pick("skills")


def mech_variants(stem, raw):
    rows = csv_rows(raw)
    if not rows or rows[0][0] != "BaseChassisInfo":
        return []
    fields = {r[0].strip(): r for r in rows}
    if "BaseInternalStructure" not in fields:
        return []
    stats = {r[3].strip(): number(r[4]) for r in rows[:15]
             if len(r) > 4 and r[3].strip() in
             ("Tonnage", "Heat Index", "Total Armor", "MaxRunSpeed", "ChassisC-Bills")}
    result, current = [], None
    for r in rows:
        if r[0] == "VariantName":
            current = {"stem": stem, "variant": r[1], "variant_index": len(result),
                       "tonnage": stats["Tonnage"], "armor": stats["Total Armor"],
                       "structure": sum(number(x) for x in fields["BaseInternalStructure"][1:9]),
                       "speed": stats["MaxRunSpeed"], "heat": int(stats["Heat Index"]),
                       "base_cost": stats["ChassisC-Bills"], "items": []}
            result.append(current)
        elif current is not None and r[0].startswith("Item") and "MasterId" in r[0]:
            ordinal = int(r[4])  # compbas ordinal, NOT the logistics Load# in column 1
            if ordinal != 255:
                current["items"].append(ordinal)
    return result


def object_unit(index, sections):
    cls = sections.get("objectclass", {}).get("objecttypenum")
    if cls not in (3, 21):
        return None
    general = sections.get("general", {})
    turret = sections.get("turretdata", {})
    items = [v["masterid"] for k, v in sections.items() if k.startswith("item:") and v]
    if cls == 21:
        items = [v for k, v in turret.items() if k.startswith("weapontype") and v >= 0]
        if not items:
            return None  # spotlights have no combat BV
    return {"stem": f"object_{index}", "variant": sections.get("objecttype", {}).get("name", str(index)),
            "variant_index": 0, "kind": "turret" if cls == 21 else "vehicle",
            "tonnage": general.get("curtonnage", turret.get("tonnage", 0)),
            "armor": turret.get("dmglevel", 0) if cls == 21 else
            sum(v.get("maxarmorpoints", 0) for v in sections.values()),
            "structure": sum(sections.get("internalstructure", {}).values()),
            "speed": sections.get("vehicledynamics", {}).get("maxvelocity", 0),
            "heat": 1e9, "items": items}  # stock vehicle/turret weapons have no mech heat cap


def side_for(team, player=False):
    # Mission::initTeamRelations SP matrix: team 2 is initially neutral to team 0.
    return "player" if player else "ally" if team == 0 else "neutral" if team in (-1, 2) else "enemy"


WAVE_BRAIN = re.compile(r"rein|wv\d|wav|ambush|swarm", re.I)  # authored brain names; estimate only
PAD = 25  # meters of building footprint and lance frontage beyond weapon range
SUPPORT = 1  # mutual support: units this many long ranges apart can fire on each other's position
WORLD_UNITS_PER_METER = 5.01  # mclib/terrain.cpp: gamesys ranges are meters, FIT positions are world units
TURRET_CLASSES = ("guards-objective", "on-path", "guards-secondary", "avoidable", "unclassified")
AVOIDABLE = ("avoidable", "guards-secondary")  # classes left out of the unavoidable BV


def role_for(unit, part, brain):
    """mobile | static | wave. Flags are authored; the brain-name convention is an estimate."""
    if unit["kind"] == "turret":
        return "static"
    if part is not None and not (part.get("exists", 1) and part.get("active", 1)):
        return "wave"  # absent or dormant at mission start; a script creates or activates it
    if WAVE_BRAIN.search(str(brain)):
        return "wave"
    return "mobile"


def objective_points(fit):
    """Visible player objective targets in authored order: (index, x, y, radius, title, primary)."""
    points = []
    for name, v in fit.items():
        m = re.fullmatch(r"team0objective(\d+)", name)
        if not m or v.get("hiddentrigger"):
            continue
        spots = []
        for i in range(v.get("numconditions", 0)):
            c = fit.get(f"team0objective{m[1]}condition{i}", {})
            if "positionx" in c:
                spots.append((float(c["positionx"]), float(c["positiony"]), 0.0))
            elif "targetcenterx" in c:
                spots.append((float(c["targetcenterx"]), float(c["targetcentery"]), float(c.get("targetradius", 0))))
        if not spots and v.get("displaymarker"):
            spots.append((float(v["markerx"]), float(v["markery"]), 0.0))
        points += [(int(m[1]), x, y, r, v.get("title", ""), v.get("priority") == 1) for x, y, r in spots]
    return points


def turret_reach(unit, comps, bands):
    """Ground a turret can shoot: its longest weapon band plus footprint, in world units."""
    return (max(bands[comps[o][10].strip().lower()] for o in unit["items"]) + PAD) * WORLD_UNITS_PER_METER


def segment_distance(x, y, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    t = 0.0 if not (dx or dy) else max(0.0, min(1.0, ((x - a[0]) * dx + (y - a[1]) * dy) / (dx * dx + dy * dy)))
    return math.hypot(x - a[0] - t * dx, y - a[1] - t * dy)


def classify_turret(x, y, reach, objectives, path):
    """Why a fixed defence must be fought: it can fire on a primary target or on the route between targets."""
    def edge(p):  # distance to the target edge; negative inside an area
        return math.hypot(x - p[1], y - p[2]) - p[3]

    def text(distance):
        return "none" if distance == math.inf else f"{distance:.0f}"

    primary = [p for p in objectives if p[5]]
    near = min(map(edge, primary), default=math.inf)
    road = min((segment_distance(x, y, a, b) for a, b in zip(path, path[1:])), default=math.inf)
    if near <= reach:
        target = min(primary, key=edge)
        return "guards-objective", f"edge {near:.0f} from objective {target[0]} '{target[4]}' (reach {reach:.0f})"
    if road <= reach:
        return "on-path", f"route {road:.0f} (reach {reach:.0f}); nearest primary objective edge {text(near)}"
    bonus = min(objectives, key=edge)
    if edge(bonus) <= reach:
        return "guards-secondary", f"edge {edge(bonus):.0f} from optional objective {bonus[0]} '{bonus[4]}' (reach {reach:.0f})"
    return "avoidable", f"nearest objective {bonus[0]} edge {edge(bonus):.0f}, route {text(road)} (reach {reach:.0f})"


def clusters(points, radius):
    """Single-linkage label per point: units that can fire on the same ground join one encounter."""
    parent = list(range(len(points)))

    def root(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    for i, (x, y) in enumerate(points):
        for j in range(i):
            if math.hypot(x - points[j][0], y - points[j][1]) <= radius:
                parent[root(j)] = root(i)
    return [root(i) for i in range(len(points))]


def encounter_labels(units, radius):
    """Cluster labels of the enemy units present at start; absent or dormant units stay -1."""
    members = [i for i, e in enumerate(units) if e["present"]]
    labels = dict(zip(members, clusters([(units[i]["x"], units[i]["y"]) for i in members], radius)))
    return [labels.get(i, -1) for i in range(len(units))]


def peak(values, labels):
    """BV of the largest simultaneously engaged cluster."""
    return max((sum(v for v, l in zip(values, labels) if l == k) for k in set(labels) - {-1}), default=0.0)


def refit_estimate(unit, comps, allowed, bands):
    """Restricted search preserving ammo family, weight and critical count; grid unchecked."""
    unit = copy.deepcopy(unit)
    for i, ordinal in enumerate(unit["items"]):
        old = comps[ordinal]
        if "weapon" not in old[1].lower():
            continue
        choices = [c for n, c in comps.items() if n in allowed and "weapon" in c[1].lower()
                   and c[22] == old[22] and number(c[6]) <= number(old[6])
                   and number(c[3]) <= number(old[3])]
        best, best_value = ordinal, rate(unit, comps, bands)["bv"]
        for c in choices:
            unit["items"][i] = int(c[0])
            value = rate(unit, comps, bands)["bv"]
            if value > best_value:
                best, best_value = int(c[0]), value
        unit["items"][i] = best
    return unit


def lance_value(units, comps, bands, limit, typical=False):
    """Unlimited duplicate supply, 12 pilots, no C-bill budget; not a campaign inventory."""
    if not units:
        raise ValueError("empty player roster")
    choices = [(int(u["tonnage"]), rate(u, comps, bands)["bv"]) for u in units if u["tonnage"] > 0]
    if typical:
        remaining, total = int(limit), 0.0
        for _ in range(12):
            fits = sorted((c for c in choices if c[0] <= remaining), key=lambda c: c[1] / c[0])
            if not fits:
                break
            tons, value = fits[len(fits)//2]
            remaining -= tons
            total += value
        return total
    dp = {0: 0.0}
    for _ in range(12):
        following = dict(dp)
        for used, value in dp.items():
            for tons, bv in choices:
                if used + tons <= limit:
                    following[used + tons] = max(following.get(used + tons, 0), value + bv)
        dp = following
    return max(dp.values())


def write_csv(path, rows):
    with path.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows({k: round(v, 6) if isinstance(v, float) else v for k, v in r.items()} for r in rows)


def repo_rosters(lookup, comps, provenance):
    from tools.bt2018_mechs.compile import build_profile, emit_csv, pack_definition, resolve_item, component_stats, speed_class, convert_armor, tabletop
    from tools.bt2018_mechs.roster import WEAPONS
    from tools.bt2018_mechs.btjson import LOCATIONS
    from tools.mw5_mechs.build_pack import DONORS

    def load(path):
        raw = path.read_bytes()
        provenance[str(path.relative_to(ROOT))] = hashlib.sha256(raw).hexdigest()
        return json.loads(raw)

    wm = load(ROOT / "tools/bt2018_mechs/data/weapon_map_v1.json")
    bp = load(ROOT / "tools/bt2018_mechs/data/balance_profile_v1.json")
    bt_comps = copy.deepcopy(comps)
    for key in wm["pack_equipment"]:
        if not isinstance(wm["pack_equipment"][key], dict):
            continue
        p = pack_definition(key, wm)
        c = ["0"] * 29
        for i, v in {0: p["ordinal"], 1: p["category"] + "Weapon", 2: p["display"],
                     3: p["crit"], 4: p["recycle"], 5: p["heat"], 6: p["tonnage"],
                     7: p["damage"], 9: p["cost"], 10: p["range"], 19: p["missile_type"] or "0", 22: p["ammo_master_id"]}.items():
            c[i] = str(v)
        bt_comps[p["ordinal"]] = c
    bt = []
    for f in sorted((ROOT / "tools/bt2018_mechs/recipes").glob("*.json")):
        recipe = load(f)
        profile = build_profile(recipe, wm, bp)
        bt += mech_variants(recipe["mc2"]["stem"], emit_csv(profile, recipe, 0).encode("latin-1"))
    # Numeric projection of roster.recipes' authored curves; no model manifest required.
    for family, row in load(ROOT / "tools/bt2018_mechs/data/roster.json").items():
        if family.startswith("_") or (ROOT / f"tools/bt2018_mechs/recipes/{family}.json").exists():
            continue
        tons, walk, loadout = row
        armor = {loc: (45 if loc == "Head" else tons*(1.5 if "Arm" in loc else 2),
                       tons*0.4 if "Torso" in loc else -1) for loc in LOCATIONS}
        items = [13]  # standard sensors in the emitted fixed component list
        for group in loadout.split():
            for alias in group.split(":")[1].split(","):
                rec = resolve_item("Weapon_" + WEAPONS[alias] + "_0-STOCK", wm)
                items.append(component_stats(rec, wm)["master_id"])
        bt.append({"stem": "bt2018_"+family, "variant": family.title()+" MC2 Adaptation",
                   "variant_index": 0, "tonnage": tons, "items": items,
                   "armor": sum(convert_armor(armor, bp).values()),
                   "structure": sum(round(tabletop(15 if loc == "Head" else tons*(0.8 if "Arm" in loc else 1.2),
                                                    bp["units"]["bt_structure_per_tabletop_point"])) for loc in LOCATIONS),
                   "heat": bp["heat"]["base"]+bp["heat"]["per_sink"]*bp["heat"]["engine_sinks"],
                   "speed": speed_class({"MaxWalkDistance": walk*30}, bp)["mc2_class"],
                   "base_cost": round(tons*80000/bp["economy"]["cbill_divisor"])})
    mw = []
    for f in sorted((ROOT / "tools/mw5_mechs/recipes").glob("*.json")):
        recipe = load(f)
        if "mc2" not in recipe:
            continue  # vehicle/attachment recipes do not add purchaseable mech chassis
        host = recipe["mc2"]["model"]["host_ini"]
        donor = host if (host, 0) in lookup else DONORS[host]
        # build_pack.logistics preserves the first MC2 donor's complete gameplay CSV.
        mw.append(dict(copy.deepcopy(lookup[donor, 0]), stem=recipe["mc2"]["stem"], variant="MW5 " + recipe["family"]))
    return [("BT2018", bt, bt_comps), ("MW5", mw, comps)]


def generate(stock, object_pak, output):
    install = Install(stock, include_loose=False)
    provenance = {}

    def read(name):
        raw, source = install.read(name)
        provenance[source] = hashlib.sha256(raw).hexdigest()
        return raw

    comps = components(read("data/objects/compbas.csv"))
    gamesys = fit_sections(read("data/missions/gamesys.fit"))
    bands = ranges(gamesys)
    objects_raw = object_pak.read_bytes()
    provenance[str(object_pak)] = hashlib.sha256(objects_raw).hexdigest()
    objects = {i: fit_sections(packet(objects_raw, i))
               for i in range(struct.unpack_from("<I", objects_raw, 4)[0]//4-2)}
    mechs, lookup = [], {}
    for name in sorted(install.files):
        if name.startswith("data/objects/") and name.endswith(".csv") and Path(name).stem != "compbas":
            for u in mech_variants(Path(name).stem, read(name)):
                u["kind"] = "vehicle" if "copter" in u["stem"] else "mech"
                lookup[u["stem"], u["variant_index"]] = u
                if u["kind"] == "mech":
                    mechs.append(u)
    unit_rows = [{k: u[k] for k in ("stem", "variant", "variant_index", "tonnage")} | rate(u, comps, bands)
                 for u in mechs]
    weapons = []
    for ordinal, c in comps.items():
        if "weapon" in c[1].lower():
            bv = weapon_value(c, bands)
            weapons.append({"ordinal": ordinal, "weapon": c[2], "bv": bv, "tons": number(c[6]),
                            "cbills": number(c[9]), "bv_per_ton": bv/number(c[6]) if number(c[6]) else "",
                            "bv_per_cbill": bv/number(c[9]) if number(c[9]) else ""})
    campaign = fit_sections(read("data/campaign/campaign.fit"))
    missions = [(v["filename"].lower(), v["purchasefile"].lower()) for k, v in campaign.items()
                if "mission" in k and "filename" in v]
    # A chassis no purchase list and no mission Part names is a developer leftover (mech_talon): it cannot be fielded.
    referenced = referenced_stems(
        [fit_sections(read(n)) for n in sorted(install.files)
         if n.startswith("data/missions/purchase") and n.endswith(".fit")],
        [fit_sections(read(f"data/missions/{m}.fit")) for m, _ in missions])
    for row, u in zip(unit_rows, mechs):
        row["purchasable"] = u["stem"] in referenced
    rare = set()
    for f in sorted((ROOT / "examples/mods/core_unlocks").glob("data/defs/equipment/**/equipmentdef.fit")):
        raw = f.read_bytes()
        provenance[str(f.relative_to(ROOT))] = hashlib.sha256(raw).hexdigest()
        rare.add(fit_sections(raw)["equipment"]["legacymasterid"])
    magic_path = ROOT / "mods/magic-ballistic-weapons/data/objects/compbas.csv"
    magic_raw = magic_path.read_bytes()
    provenance[str(magic_path.relative_to(ROOT))] = hashlib.sha256(magic_raw).hexdigest()
    magic = comps | components(magic_raw)
    tweak_path = ROOT / "mods/magic-gamesys-tweaks/data/missions/gamesys.fit"
    tweak_raw = tweak_path.read_bytes()
    provenance[str(tweak_path.relative_to(ROOT))] = hashlib.sha256(tweak_raw).hexdigest()
    tweak = fit_sections(tweak_raw)
    rosters = repo_rosters(lookup, comps, provenance)
    mission_rows, balances, deployed = [], [], []
    for mission, purchase in missions:
        fit = fit_sections(read(f"data/missions/{mission}.fit"))
        read(f"data/missions/{mission}.abl")  # source receipt; no claim to execute ABL control flow
        purchasing = fit_sections(read(f"data/missions/{purchase}.fit"))
        stems = {str(v).lower() for v in purchasing["mechs"].values()}
        player = [u for u in mechs if u["stem"] in stems]
        allowed = {v for k, v in purchasing["components"].items() if k.startswith("component")}
        if purchasing["components"].get("allcomponents"):
            allowed = set(comps)
        limit = fit["missionsettings"]["dropweightlimit"]
        groups, forces = {}, []
        for k, v in fit.items():
            if not k.startswith("part") or not k[4:].isdigit():
                continue
            # Alternative records after NumParts are mutually exclusive, not extra enemies.
            if int(k[4:]) > fit["parts"]["numparts"]:
                continue
            index = v["objectnumber"]
            obj = objects[index]
            if obj.get("objectclass", {}).get("objecttypenum") == 2:
                stem = str(v.get("csvfile") or obj.get("mechprofile", {}).get("profilename", "")).lower()
                u = lookup[stem, v.get("variantnumber", 0)]
            else:
                u = object_unit(index, obj)
            if u is None:
                continue
            side = side_for(v["teamid"], v.get("playerpart", False))
            brain = fit.get(f"warrior{v.get('pilot', 0)}", {}).get("brain", "none")
            script = f"data/missions/warriors/{str(brain).lower()}.abl"
            if install.has(script):
                read(script)
            group = f"squad={v.get('squadnum', 0)};brain={brain};active={v.get('active', 1)};exists={v.get('exists', 1)}"
            forces.append((u, side, group, {"x": float(v["positionx"]), "y": float(v["positiony"]), "role": role_for(u, v, brain),
                                            "turret": "", "reason": "", "present": bool(v.get("exists", 1) and v.get("active", 1))}))
        terrain, _ = install.read(f"data/missions/{mission}.pak")
        # Packet 1 is the stock terrain object list; movable units are in FIT Parts.
        provenance[f"{mission}.pak::packet1"] = hashlib.sha256(packet(terrain, 1)).hexdigest()
        objectives = objective_points(fit)
        starts = [(e["x"], e["y"]) for _, side, _, e in forces if side == "player"]
        path = [[statistics.mean(c) for c in zip(*starts)]] if starts else []  # drop zone, then targets in order
        for n in sorted({o[0] for o in objectives if o[5]}):
            path.append([statistics.mean(c) for c in zip(*[(o[1], o[2]) for o in objectives if o[0] == n])])
        for record in object_records(packet(terrain, 1)):
            u = object_unit(record[0], objects[record[0]])
            if u is None or u["kind"] != "turret":
                continue
            side = side_for(record[6])
            turret, reason = "", ""
            if side == "enemy":
                reach = turret_reach(u, comps, bands)
                turret, reason = (("unclassified", "no positioned visible objective") if not objectives else
                                  classify_turret(record[1], record[2], reach, objectives, path))
            forces.append((u, side, f"turrets;parent={record[7]};team={record[6]}",
                           {"x": record[1], "y": record[2], "role": "static", "turret": turret, "reason": reason, "present": True}))
        for u, side, group, extra in forces:
            extra["bv"] = value = rate(u, comps, bands)["bv"]
            groups[side, group] = groups.get((side, group), 0) + value
            deployed.append({"mission": mission, "side": side, "group": group, "unit": u["variant"],
                             "kind": u.get("kind", "mech")} | extra)
        enemies = [e for _, side, _, e in forces if side == "enemy"]
        kept = [e for e in enemies if e["turret"] not in AVOIDABLE]  # not proven avoidable
        radius = SUPPORT * bands["long"] * WORLD_UNITS_PER_METER
        labels = encounter_labels(enemies, radius), encounter_labels(kept, radius)
        enemy = sum(e["bv"] for e in enemies)
        ally = sum(e["bv"] for _, side, _, e in forces if side == "ally")
        typical = lance_value([u for u in player if u["variant_index"] == 0], comps, bands, limit, True)
        best = lance_value(player, comps, bands, limit)

        def pressure(values, kept_values):
            """Cumulative, unavoidable and peak-encounter enemy BV for one damage setting."""
            return {"enemy_bv": sum(values), "enemy_unavoidable_bv": sum(kept_values),
                    "peak_enemy_bv": peak(values, labels[0]), "peak_unavoidable_bv": peak(kept_values, labels[1])}

        whole = pressure([e["bv"] for e in enemies], [e["bv"] for e in kept])
        stock = whole | {
            "enemy_mobile_bv": sum(e["bv"] for e in enemies if e["role"] == "mobile"),
            "enemy_static_bv": sum(e["bv"] for e in enemies if e["role"] == "static"),
            "enemy_wave_bv": sum(e["bv"] for e in enemies if e["role"] == "wave"),
            "peak_ratio": whole["peak_enemy_bv"]/typical if typical else "",
            "peak_unavoidable_ratio": whole["peak_unavoidable_bv"]/typical if typical else ""}
        for side, group, value in [("total", "all authored groups", enemy)] + [(s, g, v) for (s, g), v in sorted(groups.items())]:
            mission_rows.append({"mission": mission, "side": side, "spawn_group": group, "bv": value,
                                 "enemy_bv": enemy, "allied_bv": ally, "drop_tons": limit,
                                 "typical_player_bv": typical, "best_authored_player_bv": best,
                                 "enemy_typical_ratio": enemy/typical if typical else ""}
                                | (stock if side == "total" else {}))
        stock_refits = [refit_estimate(u, comps, allowed, bands) for u in player]
        scenarios = [("Stock authored", player, comps, bands, gamesys, "authored loadouts"),
                     ("Stock refit estimate", stock_refits, comps, bands, gamesys, "restricted substitutions; grid unchecked"),
                     ("Rare Weapons", [refit_estimate(u, comps, allowed | rare, bands) for u in player], comps, bands, gamesys, "core_unlocks; restricted substitutions"),
                     ("Purchase All", [refit_estimate(u, comps, set(comps), bands) for u in mechs if u["stem"] in referenced], comps, bands, gamesys, "every chassis a purchase list or mission names; restricted substitutions"),
                     ("Jump Jets for All", [dict(u, jump=True) for u in player], comps, bands, gamesys, "optimistic free JJ installation"),
                     ("Faster Weapons", player, comps, bands, gamesys, "travel speed only; DPS unchanged"),
                     ("Magic Ballistic Weapons", player, magic, bands, gamesys, "global component overlay; authored loadouts"),
                     ("Magic Gamesys Tweaks", player, comps, ranges(tweak), tweak, "global ranges and damage difficulty multipliers")]
        scenarios += [(label, player + roster, gear, bands, gamesys,
                       "repo recipes added to player purchase pool; authored converted/donor loadouts")
                      for label, roster, gear in rosters]
        refit_best = lance_value(stock_refits, comps, bands, limit)
        for label, roster, gear, rs, gs, status in scenarios:
            pv = lance_value(roster, gear, rs, limit)
            for difficulty in range(4):
                ds = gs["difficultysettings"]
                pdamage = expected_dps_scale(ds, "player", difficulty)
                edamage = expected_dps_scale(ds, "enemy", difficulty)
                # Re-evaluate the roster optimizer when damage alters the best buy.
                scaled = copy.deepcopy(gear)
                for c in scaled.values():
                    if "weapon" in c[1].lower():
                        c[7] = str(number(c[7])*pdamage)
                player_bv = lance_value(roster, scaled, rs, limit)
                values = []
                for u, side, _, e in forces:
                    if side == "enemy":
                        r = rate(u, gear, rs)
                        values.append(r["defense"] + r["offense"]*edamage)
                p = pressure(values, [v for v, e in zip(values, enemies) if e["turret"] not in AVOIDABLE])
                balances.append({"mission": mission, "option": label, "difficulty": difficulty} | p | {
                    "player_bv": player_bv,
                    "ratio": p["enemy_bv"]/player_bv if player_bv else "",
                    "ratio_unavoidable": p["enemy_unavoidable_bv"]/player_bv if player_bv else "",
                    "peak_ratio": p["peak_enemy_bv"]/player_bv if player_bv else "",
                    "peak_unavoidable_ratio": p["peak_unavoidable_bv"]/player_bv if player_bv else "",
                    "normal_player_gain_vs_authored": pv/best,
                    "normal_player_gain_vs_stock_refit": pv/refit_best,
                    "status": status})
        for roster in ("MC2X",):
            balances.append({"mission": mission, "option": roster, "difficulty": "",
                             "status": "NOT EVALUATED: repo has importer, no MC2X roster gameplay data"})
    output.mkdir(parents=True, exist_ok=True)
    roster_rows = [{"roster": label, "variant": u["variant"], "tonnage": u["tonnage"]} | rate(u, gear, bands)
                   for label, units, gear in rosters for u in units]
    for name, rows in (("mechs", unit_rows), ("weapons", weapons), ("missions", mission_rows), ("rosters", roster_rows),
                       ("balance", balances), ("units", deployed)):
        write_csv(output / f"{name}.csv", rows)
    summary(output, unit_rows, weapons, mission_rows, balances, provenance, deployed)
    print(f"PASS: {len(unit_rows)} mech variants; {len(missions)} missions; {len(weapons)} weapons; {len(deployed)} deployed units")


def summary(output, mechs, weapons, missions, balances, provenance, deployed):
    totals = [r for r in missions if r["side"] == "total"]
    normal = [r for r in balances if r["difficulty"] == 1]
    lines = ["# MC2 offline Battle Value findings", "",
             "DPS-BV v1 is an authored estimate, not canonical tabletop BV2 or a difficulty/playtest verdict.",
             f"Coverage: {len(mechs)} mech variants, {len(totals)} stock campaign missions, {len(weapons)} weapons.",
             "Stock CSV/FIT/ABL come only from packed archives; object2.pak is explicitly supplied original stock data.",
             "Unlimited ammo, neutral pilots, undamaged units; no economy, salvage or campaign inventory simulation.",
             "Groups are authored squad/brain/active/exists and turret parent IDs, not reconstructed chronological waves.",
             "All authored enemy groups are summed even if conditional; mutually exclusive alternative Parts are excluded.", "",
             "## Outliers"]
    all_mechs, mechs = mechs, [r for r in mechs if r["purchasable"]]  # outliers and medians skip unfieldable chassis
    for field in ("bv_per_ton", "bv_per_cbill"):
        for label, rows in (("Mechs", mechs), ("Weapons", weapons)):
            top = sorted((r for r in rows if r[field] != ""), key=lambda r: r[field], reverse=True)[:3]
            lines.append(f"- {label} {field}: " + "; ".join(f"{r.get('variant', r.get('weapon'))} {r[field]:.4f}" for r in top))
    share = [r["peak_enemy_bv"]/r["enemy_bv"] for r in totals if r["enemy_bv"]]
    lines += ["", "## Enemy split, unavoidable BV and peak encounter (estimates)",
              "wave = Parts absent or dormant at start (none in stock) or brain names with rein, wv#, wav, ambush, swarm: a naming estimate.",
              "peak = largest cluster of enemy units present at start within one long range (180 m) of each other; distant garrisons and script-ordered waves are not added.",
              "unavoidable = every mobile and wave unit plus turrets that can fire on a primary target or on the straight route from the drop zone through the primary targets.",
              "guards-secondary covers only optional (lettered bonus) targets and counts as avoidable; unclassified means no positioned visible objective, counted unavoidable.",
              f"Peak encounter is a median {statistics.median(share):.0%} of cumulative enemy BV (range {min(share):.0%} to {max(share):.0%})."]
    for r in totals:
        lines.append(f"- {r['mission']}: enemy {r['enemy_bv']:.0f} = mobile {r['enemy_mobile_bv']:.0f} + static {r['enemy_static_bv']:.0f} + "
                     f"wave {r['enemy_wave_bv']:.0f}; unavoidable {r['enemy_unavoidable_bv']:.0f}; cumulative ratio {r['enemy_typical_ratio']:.2f}; "
                     f"peak {r['peak_enemy_bv']:.0f} ratio {r['peak_ratio']:.2f}; peak unavoidable {r['peak_unavoidable_bv']:.0f} "
                     f"ratio {r['peak_unavoidable_ratio']:.2f}.")
    lines += ["", "## Turrets (per-turret class, reason and stock position in units.csv)"]
    for mission in dict.fromkeys(r["mission"] for r in deployed if r["side"] == "enemy" and r["kind"] == "turret"):
        rows = [r for r in deployed if r["mission"] == mission and r["side"] == "enemy" and r["kind"] == "turret"]
        lines.append(f"- {mission}: " + ", ".join(f"{c} {sum(r['bv'] for r in rows if r['turret'] == c):.0f} BV "
                                                 f"({sum(r['turret'] == c for r in rows)})" for c in TURRET_CLASSES
                                                 if any(r["turret"] == c for r in rows))
                     + f"; avoidable is {sum(r['bv'] for r in rows if r['turret'] in AVOIDABLE)/sum(r['bv'] for r in rows):.0%} of turret BV")
    lines += ["", "## Mission pressure and options (peak-encounter ratio, normal difficulty)"]

    def trivial(rows, key):  # missions whose enemy/player peak ratio is below 1
        return {r["mission"] for r in rows if r[key] < 1}

    keys = ("peak_ratio", "peak_unavoidable_ratio")
    stock_low = {key: trivial([r for r in normal if r["option"] == "Stock authored"], key) for key in keys}
    for label in dict.fromkeys(r["option"] for r in normal):
        rows = [r for r in normal if r["option"] == label]
        peak = max(rows, key=lambda r: r["normal_player_gain_vs_authored"])
        lines.append(f"- {label}: peak player BV gain {peak['normal_player_gain_vs_authored']:.2f}x ({peak['mission']}); "
                     + "; ".join(f"{name} peak enemy/player <1: {len(low)}"
                                 + ("" if low == stock_low[key] else f" (vs stock +{sorted(low - stock_low[key])} -{sorted(stock_low[key] - low)})")
                                 for key, name in zip(keys, ("all", "unavoidable")) for low in (trivial(rows, key),))
                     + ". Screening flags, not proven trivial missions.")
    stock_rows = [r for r in normal if r["option"] == "Stock authored"]
    for r in sorted((r for r in stock_rows if r["peak_ratio"] >= 1), key=lambda r: -r["peak_ratio"]):
        best = min((x for x in normal if x["mission"] == r["mission"]), key=lambda x: x["peak_ratio"])
        lines.append(f"- {r['mission']} above parity: stock peak ratio {r['peak_ratio']:.2f} (unavoidable {r['peak_unavoidable_ratio']:.2f}); "
                     f"lowest with {best['option']} {best['peak_ratio']:.2f}.")
    lines += ["- Rare Weapons means the repo core_unlocks pack (ER PPC and Clan Gauss), not an invented stat buff.",
              "- Refits preserve ammo family, weight and critical count; full-unit heat is recomputed. Grid geometry is unchecked; this restricted search is not a mathematical upper bound.",
              "- Compare Rare/Purchase against Stock refit estimate as well as authored stock; gains include optimizations anyone can make.",
              "- BT2018 uses reviewed recipes plus numeric projections of the authored roster curves (no geometry proof); MW5 uses its builder's first stock donor loadout. rosters.csv lists both. All are assumed available to purchase.",
              "- MC2X: NOT EVALUATED. Import code exists; external expansion gameplay data is outside this stock baseline.", "",
              "## Ranked balance proposals (no game data changed)"]
    density = statistics.median(r["bv_per_ton"] for r in mechs)
    price = statistics.median(r["cbills"]/r["bv"] for r in mechs)
    lines += [f"1. BV drop caps: use {density:.2f} BV per legacy ton as an initial conversion, then tune per mission against the "
               "peak-encounter ratio (unavoidable peak on turret-heavy maps; missions.csv). "
               "A fixed BV cap removes 100% of rated lance BV inflation from unlocks while allowing different tonnages.",
               f"2. Price by BV: start at {price:.2f} C-bills/BV (median stock unit cost/BV), "
               "then add rarity premiums. This equalizes rated BV/C-bill; weapons need their own budget."]
    wprice = statistics.median(r["cbills"]/r["bv"] for r in weapons if r["bv"] > 0 and r["cbills"] > 0)
    best = max((r for r in weapons if r["bv_per_cbill"] != ""), key=lambda r: r["bv_per_cbill"])
    lines += [f"3. Weapon prices: median {wprice:.2f} C-bills/BV makes {best['weapon']} cost "
              f"{wprice*best['bv']:.0f} instead of {best['cbills']:.0f}; predicts removal of its BV/C-bill advantage.",
              "4. Difficulty scaling: target the peak-encounter ratio (all enemies, or unavoidable on turret-heavy maps), not cumulative mission BV. "
              "On the peak cluster scale weapon offense by max(0,(target*playerBV-enemyDefense)/enemyOffense); "
              "recompute because defense does not scale with weapon damage. balance.csv lists cumulative, unavoidable and peak ratios "
              "for all four authored damage settings.",
              "5. One readout: C++ mc2bv is tested and evaluated offline only (stock BR ratings) and is not shown in game. "
              "Keep it as the only future UI number by giving it a v2 profile with the DPS weapon rating; "
              "mapping in docs/battle-value.md. No UI/runtime change.", "",
              "## Reproduce and proof", "",
              "Run tools/battle_value.py --stock <stock install> --object-pak <original object2.pak> --out <proof directory>.",
              "Focused pytest: scripts/tests/test_battle_value.py. See docs/battle-value.md for adaptations and hand calculations.",
              "Build, deploy, doctest, contracts and game runs: NOT RUN (Python offline analysis only).", "",
              "Input member/recipe SHA256 receipts: provenance.csv. Team 2 is initially neutral; ABL can change relations and ownership."]
    write_csv(output / "provenance.csv", [{"source": name, "sha256": digest} for name, digest in sorted(provenance.items())])
    (output / "summary.md").write_text("\n".join(lines) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stock", type=Path, required=True)
    parser.add_argument("--object-pak", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    generate(args.stock, args.object_pak, args.out)


if __name__ == "__main__":
    main()
