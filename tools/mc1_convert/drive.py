"""Per-objective drive targets for the headless player brain (MC1 port lane 601).

The brain (code/player_unit_intent.h) only walks to a marker carried by a non-gating objective condition, and every
converted objective holds BooleanFlagIsSet(mc1_script_hold) (objectives.py), so it never goes to the building, capture
target or extraction point an MC1 objective names. This module reads the MC1 mission script for those places and
writes them beside the mission as mc1_<stem>.drive.json. It never touches the .fit: the script, not the engine,
decides the objectives.

File format ({"<stem>": {...}}): "goto" = "X,Y" of the first target (what tools/play_mission.py --goto takes);
"route" = every target as "X,Y@N[u|k|a|b|c|e<ids>];..." (N = script objective, u/k = dwell tag, b/c = the building at the point to destroy/capture, e = the units with these runtime part ids ("e704+705") to kill, p = the same to capture, n = objects the script needs alive (ids, or none for the building at the point; never walked to, the squads leave them alone), a = an area to hold until the objective resolves; the engine walks it in order, MC2_PLAY_MISSION_GOTO); "targets" = ordered list of {objective, kind, x, y, ref[, id]}, kind = destroy | capture | area | group | part | marker; id = the runtime part id of a unit target.
"""

from __future__ import annotations

import json
import re
from pathlib import Path

from . import abl_text
from .actor_ids import MC1_LOOSE_BASE, mover_id
from .geom import anchor_cell, cell_center_world, vertex_of
from .mission_src import Mc1Mission

_INT = re.compile(r"^\s*(\d+)\s*$")
_INCOMPLETE = re.compile(r"\s*==\s*INCOMPLETE\b", re.IGNORECASE)
_APOINT = re.compile(r"aPoint\s*\[\s*([01])\s*\]\s*=\s*(-?\d+(?:\.\d*)?)\s*;", re.IGNORECASE)
_GROUP = re.compile(r"^\s*(ClanStar|AlliedLance)\s*\(\s*(\d+)\s*\)\s*$", re.IGNORECASE)
DWELL_TAG = {"destroy": "u", "group": "u", "part": "", "area": "a"}   # engine walker leg tag after "@<objective>": u = dwell 30 s, k = dwell 90 s (capture, marker: the lance must stay), a = hold the area until its objective resolves, none = advance on arrival (0205 train cars move on)
BUILDING_TAG = {"destroy": "b", "capture": "c"}   # a leg on a building the script names: the player brain aims at (b) or captures (c) the building at the point (code/player_unit_intent.h routeBuildingOrder)
ROUTE_MERGE = 200.0   # world units: a leg this close to the previous one of the same objective and kind adds no reach
_GROUP_COMMANDER = {"clanstar": 1, "alliedlance": 2}
_FORCE = re.compile(r"^\s*CLAN_FORCE\s*$", re.IGNORECASE)   # the whole enemy force: 0303, 0405, 0502, dm_06 name nothing else
_CLAN_DEAD_FLAG = re.compile(r"\bClanForceDead\b", re.IGNORECASE)
_FORCE_FLAG_SET = re.compile(r"\bif\s*\([^;]*?\bCLAN_FORCE\b[^;]*?\)\s*then\s*(flag\d+)\s*=\s*true\s*;", re.IGNORECASE)   # 0504: `if (mc1NumAlive(clan_force) <= numinactive(clan_force)) then Flag8 = TRUE;`
_LIST_CAPTURED = re.compile(r"\bNumObjectListCaptured\b", re.IGNORECASE)
_LIST_ENTRY = re.compile(r"\bobjectlist\s*\[\s*\d+\s*\]\s*=\s*getTerrainObjectPartId\s*\(\s*(\d+)\s*,\s*(\d+)\s*\)", re.IGNORECASE)
_FAILS = re.compile(r"^[^;]*?\bthen\s*SetObjectiveStatus\s*\(\s*\d+\s*,\s*FAILED\b", re.IGNORECASE)
_FAILS_AFTER_ASSIGN = re.compile(r"^[^;]*;\s*if\s*\(+\s*\w*isdead\w*\s*\(\s*\w+\s*\)\s*\)+\s*then\s*SetObjectiveStatus\s*\(\s*\d+\s*,\s*FAILED\b", re.IGNORECASE)
_CAPTURE_CALLS = ("iscaptured", "mc1iscaptured", "numcapturedeadorfled", "mc1numcapturedeadorfled")
_ONLY_FAILS = re.compile(r"\s*==\s*INCOMPLETE\s*\)\s*then\s*SetObjectiveStatus\s*\(\s*\d+\s*,\s*FAILED\s*\)\s*;\s*endif", re.IGNORECASE)
_CAPTURE_BEFORE = re.compile(r"\biscaptured\s*\(\s*$", re.IGNORECASE)
_ACTIVATE_BEFORE = re.compile(r"\bsetobjectactive\s*\(\s*$", re.IGNORECASE)
_FORCE_CALLS = ("isdead", "isdeadorfled", "numdead", "numdeadorfled", "mc1isdead", "mc1numdead", "mc1isdeadorfled",
                "iscaptured", "numcapturedeadorfled")


def tile_to_world(block: int, vertex: int, side: int) -> tuple[float, float]:
    """MC1 (block, vertex) tile reference -> MC2 world X,Y of the tile's anchor cell centre."""
    row, col = vertex_of(block, vertex, side // 20)
    return cell_center_world(*anchor_cell(row, col), side)


def _segments(src: str) -> list[tuple[int, int, int]]:
    """(objective index, start, end) of every `if (checkObjectiveStatus(N) == INCOMPLETE)` block, to the next one."""
    marks = []
    for c in abl_text.find_calls(src, "checkobjectivestatus"):
        m = _INT.match(c.args[0]) if len(c.args) == 1 else None
        if m and _INCOMPLETE.match(src, c.close_paren + 1) and not _ONLY_FAILS.match(src, c.close_paren + 1):   # a one-line "fail what is undecided" block opens no objective
            marks.append((int(m.group(1)), c.name_start))
    return [(n, s, marks[i + 1][1] if i + 1 < len(marks) else len(src)) for i, (n, s) in enumerate(marks)]


def _building_kind(seg: str, at: int, until: int) -> str | None:
    """capture when a capture call names this building (wraps the call, or follows it before the next building call), None for an activation (SetObjectActive), else destroy."""
    before = seg[max(0, at - 40):at]
    if _ACTIVATE_BEFORE.search(before):
        return None
    if _CAPTURE_BEFORE.search(before) or re.search(r"\biscaptured\s*\(", seg[at:min(until, at + 400)], re.IGNORECASE):
        return "capture"
    return "destroy"


def _protects(seg: str, at: int) -> bool:
    """The object named at `at` is one the script needs alive: its death fails the objective (0305: `if (isDead(x)) then SetObjectiveStatus(0,FAILED)`)."""
    tail = seg[at:at + 400]
    return _FAILS.match(tail) is not None or _FAILS_AFTER_ASSIGN.match(tail) is not None


def _part_ids(plan) -> dict[int, int]:
    """Placed part index -> runtime part id (what findByPartId takes); parts no group holds have none."""
    return {m: mover_id(g.commander, g.group, i) for g in plan.groups for i, m in enumerate(g.mates) if m} if plan else {}


def _group_units(mission: Mc1Mission, commander: int, group: int) -> list:
    """Placed members of one script group, chained nearest-neighbour from the player lance (the driver walks the list in order).

    A group objective completes only when every member is dead, so the lance has to reach each member, not the centroid."""
    by_index = {p.index: p for p in mission.parts}
    mates = [by_index[m] for g in mission.groups if g.commander == commander and g.group == group for m in g.mates if m in by_index]
    own = [p for p in mission.parts if p.exists and p.commander_id == 0]
    at = (sum(p.x for p in own) / len(own), sum(p.y for p in own) / len(own)) if own else (0.0, 0.0)
    chain = []
    while mates:
        nxt = min(mates, key=lambda p: ((p.x - at[0]) ** 2 + (p.y - at[1]) ** 2, p.index))
        mates.remove(nxt)
        chain.append(nxt)
        at = (nxt.x, nxt.y)
    return chain


def _force_units(mission: Mc1Mission, commander: int) -> list:
    """Placed units of one force, nearest to the player lance first (the driver walks the list in order)."""
    own = [p for p in mission.parts if p.exists and p.commander_id == 0]
    cx = sum(p.x for p in own) / len(own) if own else 0.0
    cy = sum(p.y for p in own) / len(own) if own else 0.0
    units = [p for p in mission.parts if p.exists and p.commander_id == commander]
    units = units or [p for p in mission.parts if p.commander_id == commander]   # 0405: the force is spawned by the script
    return sorted(units, key=lambda p: ((p.x - cx) ** 2 + (p.y - cy) ** 2, p.index))


_FLAG_SET = re.compile(r"\b(flag\d+)\s*=\s*true\s*;", re.IGNORECASE)


def _flag_items(src: str, anchors: dict, mission: Mc1Mission, plan, calls: list, segments: list) -> list[tuple[float, dict]]:
    """Custom-block flags (0105: `if (true) then <calls> flag7 = true;` ahead of the objective block, which reads `if (flag7)` / `if (flag11) then
    SetObjectiveStatus(0,FAILED)`): the buildings and units in the calls that set a flag are keep legs when the flag fails an objective, else
    destroy legs of the objective whose block reads it."""
    by_id = {i: m for m, i in _part_ids(plan).items()}
    parts = {p.index: p for p in mission.parts}
    out: list[tuple[float, dict]] = []
    for s in _FLAG_SET.finditer(src):
        use = re.search(r"\bif\s*\(\s*" + s.group(1) + r"\s*\)\s*then\s*(\w+)\s*(?:\(\s*(\d+)\s*,\s*(\w+))?", src[s.end():], re.IGNORECASE)
        block = src.rfind("if (true) then", 0, s.start())
        if use is None or block < 0:
            continue
        at = s.end() + use.start()
        failing = use.group(1).lower() == "setobjectivestatus" and (use.group(3) or "").upper() == "FAILED"
        obj = int(use.group(2)) if failing else next((n for n, a, b in segments if a <= at < b), None)
        if obj is None:
            continue
        for c in calls:
            if not block <= c.name_start < s.start() or not c.args:
                continue
            low = c.name.lower()
            m = [_INT.match(a) for a in c.args]
            if low == "getterrainobjectpartid" and len(c.args) == 2 and all(m) and (int(m[0].group(1)), int(m[1].group(1))) in anchors:
                a = anchors[(int(m[0].group(1)), int(m[1].group(1)))]
                out.append((c.name_start, {"objective": obj, "kind": "keep" if failing else "destroy", "x": a.x, "y": a.y,
                                           "ref": f"building {m[0].group(1)},{m[1].group(1)}"}))
            elif low in ("isdead", "mc1isdead") and by_id:
                pid = int(m[0].group(1)) if m[0] else plan.vehicle_const(c.args[0].strip())   # a literal part id, or CLAN_VEHICLE0_STAR4
                if pid in by_id and by_id[pid] in parts:
                    p = parts[by_id[pid]]
                    out.append((c.name_start, {"objective": obj, "kind": "keep" if failing else "destroy", "x": p.x, "y": p.y, "id": pid,
                                               "ref": f"CLAN_FORCE unit {p.index}"}))
    return out


def drive_targets(sources: list[str], anchors: dict, mission: Mc1Mission, side: int, plan=None) -> list[dict]:
    """Ordered targets (by objective index, then script order). `anchors`: (block, vertex) -> placement Anchor; `plan`: the id plan (unit targets carry their runtime part id)."""
    found: list[dict] = []
    ids = _part_ids(plan)

    def unit(u, ref: str, kind: str) -> dict:
        t = {"kind": kind, "x": u.x, "y": u.y, "ref": ref}
        if u.index in ids:
            t["id"] = ids[u.index]
        return t

    placed = {m for g in mission.groups for m in g.mates if m}
    listed = [(int(m.group(1)), int(m.group(2))) for src in sources for m in _LIST_ENTRY.finditer(src)]   # 0504: the four derricks sit in the init include's object list
    force_flags = {m.group(1).lower() for src in sources for m in _FORCE_FLAG_SET.finditer(src)}
    loose = [p for p in mission.parts if p.index not in placed and p.exists and p.commander_id in (0, 1, 2)]
    for src in sources:
        calls = abl_text.find_calls(src)
        for obj, start, end in _segments(src):
            seg = src[start:end]
            building_calls = [o.name_start - start for o in calls if start <= o.name_start < end and o.name.lower() == "getterrainobjectpartid"]
            items: list[tuple[int, dict]] = []
            for c in calls:
                if not start <= c.name_start < end:
                    continue
                low = c.name.lower()
                if low == "getterrainobjectpartid" and len(c.args) == 2:
                    m = [_INT.match(a) for a in c.args]
                    a = anchors.get((int(m[0].group(1)), int(m[1].group(1)))) if all(m) else None
                    off = c.name_start - start
                    kind = _building_kind(seg, off, min([b for b in building_calls if b > off], default=len(seg)))
                    if a is not None and kind:
                        items.append((c.name_start, {"kind": "keep" if _protects(seg, off) else kind, "x": a.x, "y": a.y,
                                                     "ref": f"building {m[0].group(1)},{m[1].group(1)}"}))
                elif low in ("isdead", "mc1isdead", "getobjectposition") and c.args and _INT.match(c.args[0])                         and 0 <= int(c.args[0]) - MC1_LOOSE_BASE < len(loose):
                    p = loose[int(c.args[0]) - MC1_LOOSE_BASE]   # an ungrouped mover named 512000 + k (0205 train cars)
                    items.append((c.name_start, {"kind": "part", "x": p.x, "y": p.y, "ref": f"part {p.index} (loose {int(c.args[0])})"}))
                elif low in _FORCE_CALLS and c.args and _FORCE.match(c.args[0]):
                    named_captured = any(o.name.lower() in _CAPTURE_CALLS and o.args and o.args[0].strip().lower() == c.args[0].strip().lower()
                                         for o in calls if start <= o.name_start < end)   # only a capture call on this very force makes its units capture targets
                    keep = _protects(seg, c.name_start - start)   # a capture leg on the same units already keeps the squads off them
                    for k, u in enumerate([] if keep and named_captured else _force_units(mission, 1)):
                        items.append((c.name_start + k * 1e-6, unit(u, f"CLAN_FORCE unit {u.index}", "keep" if keep else "capture" if named_captured else "destroy")))
                elif low in ("isdead", "isdeadorfled", "numdead", "numdeadorfled", "mc1isdead", "mc1numdead", "mc1isdeadorfled", "mc1numdeadorfled") + _CAPTURE_CALLS and c.args:
                    g = _GROUP.match(c.args[0])
                    group_captured = any(o.name.lower() in _CAPTURE_CALLS and o.args and o.args[0].strip().lower() == c.args[0].strip().lower()
                                         for o in calls if start <= o.name_start < end)
                    keep = _protects(seg, c.name_start - start)
                    units = _group_units(mission, _GROUP_COMMANDER[g.group(1).lower()], int(g.group(2))) if g and not (keep and group_captured) else []
                    for k, u in enumerate(units):
                        items.append((c.name_start + k * 1e-6, unit(u, f"{g.group(1)}({g.group(2)}) unit {u.index}", "keep" if keep else "capture" if group_captured else "group")))
            if _LIST_CAPTURED.search(seg):
                for k, (b, v) in enumerate(listed):
                    if (b, v) in anchors:
                        items.append((end - 1 + k * 1e-6, {"kind": "capture", "x": anchors[(b, v)].x, "y": anchors[(b, v)].y, "ref": f"building {b},{v}"}))
            reads_force_flag = any(re.search(r"\bif\s*\(+\s*" + f + r"\b", seg, re.IGNORECASE) for f in force_flags)
            if not any("CLAN_FORCE" in t["ref"] and t["kind"] != "keep" for _, t in items) and (_CLAN_DEAD_FLAG.search(seg) or reads_force_flag):
                for k, u in enumerate(_force_units(mission, 1)):   # 0305: success is ClanForceDead, the protected buildings only fail
                    items.append((end - 1 + k * 1e-6, unit(u, f"CLAN_FORCE unit {u.index}", "destroy") | ({"late": True} if reads_force_flag and not _CLAN_DEAD_FLAG.search(seg) else {})))
            if re.search(r"iswithinarea\s*\(", seg, re.IGNORECASE):
                xy = {m.group(1): float(m.group(2)) for m in _APOINT.finditer(seg)}
                if "0" in xy and "1" in xy:
                    items.append((start, {"kind": "area", "x": xy["0"], "y": xy["1"], "ref": "extraction area"}))
            for _, t in sorted(items, key=lambda i: i[0]):
                found.append({"objective": obj, **t})
        found.extend({**t} for _, t in _flag_items(src, anchors, mission, plan, calls, _segments(src)))
    out: list[dict] = []
    seen = set()
    for t in sorted(found, key=lambda t: (t.get("late", False), t["objective"])):   # 0504: the kill-all leg goes last, its fire would destroy the derricks and the HQ the later objectives capture   # stable: script order inside an objective
        key = (t["objective"], t["kind"], round(t["x"]), round(t["y"]), t.get("id"))   # units stacked on one spawn point are still each a target
        if key not in seen:
            seen.add(key)
            out.append(t)
    secondary = {o.index for o in mission.objectives if o.type != 0}
    for area in [t for t in out if t["kind"] == "area" and t["objective"] not in secondary]:   # 0306: the extraction ends the mission, so a secondary goal that comes later is done first
        later = [i for i, t in enumerate(out) if t["objective"] in secondary and t["objective"] > area["objective"]]
        if later:
            out.remove(area)
            out.insert(later[-1], area)
    kept = {t["id"] for t in out if t["kind"] == "keep" and "id" in t}
    return [t for t in out if not (t["kind"] == "capture" and t.get("id") in kept)]   # dm_06: a captured minelayer leaves its force, which is "dead or fled" for the objectives that need ClanStar(1) alive


def marker_fallback(sources: list[str], have: set[int]) -> list[dict]:
    """Objectives with no target of their own but a literal SetObjectivePos(N, x, y, z) in the script."""
    out = []
    for src in sources:
        for c in abl_text.find_calls(src, "setobjectivepos"):
            if len(c.args) >= 3:
                try:
                    n, x, y = int(c.args[0]), float(c.args[1]), float(c.args[2])
                except ValueError:
                    continue
                if n not in have:
                    have.add(n)
                    out.append({"objective": n, "kind": "marker", "x": x, "y": y, "ref": "SetObjectivePos"})
    return out


def find_fallback(sources: list[str], have: set[int], mission: Mc1Mission) -> list[dict]:
    """The sleeping player units of a script that looks one up by type, for the first objective that names no place (0103: link up
    with the Raven). They go before the other targets: the script wakes the unit when the lance stands beside it."""
    objectives = {n for s in sources for n, _, _ in _segments(s)} - have
    if not objectives or not any(True for s in sources for _ in abl_text.find_calls(s, "objecttypeid")):
        return []
    return [{"objective": min(objectives), "kind": "find", "x": p.x, "y": p.y, "ref": f"sleeping unit {p.index}"}
            for p in mission.parts if p.player_part and p.exists and not p.active]


def hint_source(targets: list[dict]) -> str:
    """One-line log of where a stem's drive hint came from (per-stem source log)."""
    if not targets:
        return "none"
    kinds: dict[str, int] = {}
    for t in targets:
        kinds[t["kind"]] = kinds.get(t["kind"], 0) + 1
    return (f"targets={len(targets)} objectives={len({t['objective'] for t in targets})} kinds="
            + ",".join(f"{k}:{n}" for k, n in sorted(kinds.items())))


def _building(t: dict) -> bool:
    return t["kind"] in BUILDING_TAG and t["ref"].startswith("building ")


def _unit_leg(t: dict) -> bool:
    return t["ref"].startswith(("CLAN_FORCE unit", "ClanStar(", "AlliedLance("))


def _unit_tag(t: dict) -> str:
    """e = attack until dead, p = capture, n = keep alive (dm_06: four dead or fled fail the objective, so the squads never shoot at those)."""
    return {"capture": "p", "keep": "n"}.get(t["kind"], "e")


def leg_tag(t: dict) -> str:
    """Route tag after "@<objective>": a building to destroy or capture carries its order, units their part ids (the player brain attacks them
    until dead), every other kind its dwell."""
    if t["kind"] == "keep" and not _unit_leg(t):
        return "n"   # a protected building: the engine finds it at the point
    if _unit_leg(t):
        return _unit_tag(t) + "+".join(str(i) for i in t.get("ids", []))
    return BUILDING_TAG[t["kind"]] if _building(t) else DWELL_TAG.get(t["kind"], "k")


def write_drive(out_missions: Path, stem: str, targets: list[dict]) -> Path | None:
    """mc1_<stem>.drive.json; no file when the script names nothing to walk to."""
    path = out_missions / f"{stem}.drive.json"
    if not targets:
        path.unlink(missing_ok=True)
        return None
    rounded = [{**t, "x": round(t["x"], 1), "y": round(t["y"], 1)} for t in targets]
    first = next((t for t in rounded if t["kind"] != "keep"), rounded[0])   # a keep-alive leg is never walked to
    legs, parted = [], set()
    for t in rounded:
        if t["kind"] == "part":   # moving cars: one leg per objective, the lance holds the first car's start and the cars come to it (0205 won this way; a leg to the second car's start pulled the lance back around a ridge)
            if t["objective"] in parted:
                continue
            parted.add(t["objective"])
        if _unit_leg(t) and "id" in t:
            t = {**t, "ids": [t["id"]]}
        if legs and legs[-1]["objective"] == t["objective"] and _unit_leg(legs[-1]) == _unit_leg(t) and legs[-1]["kind"] == t["kind"] \
                and not _building(t) and (t["kind"] != "keep" or _unit_leg(t)) and (legs[-1]["x"] - t["x"]) ** 2 + (legs[-1]["y"] - t["y"]) ** 2 < ROUTE_MERGE ** 2:
            if _unit_leg(t):
                legs[-1] = {**legs[-1], "ids": legs[-1].get("ids", []) + [i for i in t.get("ids", []) if i not in legs[-1].get("ids", [])]}
            continue   # within weapon reach of the previous leg: the remote command line carries the whole route (dm_10 had 60 legs and overran cmd's limit)
        legs.append(t)
    route = ";".join(f"{t['x']:g},{t['y']:g}@{t['objective']}{leg_tag(t)}" for t in legs)
    path.write_text(json.dumps({stem: {"goto": f"{first['x']:g},{first['y']:g}", "route": route, "targets": rounded}}, indent=1) + "\n",
                    encoding="utf-8")
    return path
