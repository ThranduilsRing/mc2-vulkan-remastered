"""Extend stand_ins.json with the object ids a campaign uses that the table lacks.

py -3 -m tools.mc1_convert.extend_stand_ins --mc1 A:/Games/MechCommander --campaign dm

Buildings and turrets (MC1 classes 1, 18, 21, 22) are matched by what they are (standin_pick.classify_building):
the same MC1 type always becomes the same MC2 type. ``--rematch`` redoes every building row from the MC1 names and
DmgLevel and writes ``object_kinds``. Trees, rocks and props (classes 0, 11) keep their rows; an unseen one reuses
the mapped type of the same base name (trailing _<n> variant stripped), else a same-class type from the pool
already used for that class (round-robin by id). Mines (class 13) and ids without a class stay unmapped and are
dropped by placement.

py -3 -m tools.mc1_convert.extend_stand_ins --mc1 A:/Games/MechCommander --rematch
"""

from __future__ import annotations

import argparse
import json
import re
from pathlib import Path

from .campaign import CAMPAIGNS, campaign_stems
from .fit import parse_fit
from .fst import Mc1Fst
from .mission_src import read_mission
from .obj import read_obj
from .pak import read_packets
from .standin_pick import classify_building

STAND_INS_PATH = Path(__file__).with_name("stand_ins.json")
NAMES_PATH = Path(__file__).with_name("object_names.json")   # MC1's own names, for us only: never shipped
_VARIANT = re.compile(r"_\d+$")


def _name_class(packet: bytes) -> tuple[str | None, int | None]:
    n = re.search(rb"Name\s*=\s*\"([^\"]+)\"", packet)
    c = re.search(rb"ObjectTypeNum\s*=\s*(\d+)", packet)
    return (n.group(1).decode("latin-1").lower() if n else None, int(c.group(1)) if c else None)


def campaign_object_ids(mc1: Path, key: str) -> set[int]:
    mfst, tfst = Mc1Fst.open(mc1 / "MISSION.FST"), Mc1Fst.open(mc1 / "TERRAIN.FST")
    ids: set[int] = set()
    for _stem, scenario in campaign_stems(mc1, key):
        mission = read_mission(parse_fit(mfst.read(f"data/missions/{scenario}.fit").decode("latin-1")))
        ids |= {r.obj_id for r in read_obj(tfst.read(f"data/terrain/{mission.map_file.lower()}.obj"))}
    return ids


def _dmg_level(packet: bytes) -> int | None:
    m = re.search(rb"DmgLevel\s*=\s*(\d+)", packet)
    return int(m.group(1)) if m else None


def rematch(table: dict, packets) -> dict[str, int]:
    """Point every building, turret and gate row at the MC2 type of its kind; returns kind -> MC1 type count."""
    kinds, counts = table.setdefault("object_kinds", {}), {}
    for k, (name, cls) in table["object_names"].items():
        i = int(k)
        hit = classify_building(name, cls, _dmg_level(packets[i].data) if i < len(packets) else None)
        if hit:
            kinds[k] = hit[0]
            table["objects"][k] = hit[1]
            counts[hit[0]] = counts.get(hit[0], 0) + 1
    table["object_kinds"] = dict(sorted(kinds.items(), key=lambda kv: int(kv[0])))
    return counts


def extend(table: dict, packets, ids: set[int]) -> list[int]:
    """Add every id in ``ids`` missing from ``table``; returns the ids added."""
    objects, names = table["objects"], table["object_names"]
    by_name = {n: objects[k] for k, (n, _c) in names.items()}
    pool: dict[int, list[int]] = {}
    for k, (_n, c) in names.items():
        if objects[k] not in pool.setdefault(c, []):
            pool[c].append(objects[k])
    added = []
    for i in sorted(ids - {int(k) for k in objects}):
        name, cls = _name_class(packets[i].data) if i < len(packets) else (None, None)
        if name is None or cls is None or cls not in pool:
            continue
        hit = classify_building(name, cls, _dmg_level(packets[i].data))
        if hit:
            table.setdefault("object_kinds", {})[str(i)] = hit[0]
        mapped = hit[1] if hit else by_name.get(name) or by_name.get(_VARIANT.sub("", name)) or pool[cls][i % len(pool[cls])]
        objects[str(i)] = mapped
        names[str(i)] = [name, cls]
        added.append(i)
    return added


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--mc1", type=Path, required=True)
    ap.add_argument("--campaign", choices=sorted(CAMPAIGNS))
    ap.add_argument("--rematch", action="store_true", help="redo every building, turret and gate row by kind")
    args = ap.parse_args()
    if not args.campaign and not args.rematch:
        ap.error("--campaign or --rematch is required")
    table = json.loads(STAND_INS_PATH.read_text(encoding="utf-8"))
    table["object_names"] = json.loads(NAMES_PATH.read_text(encoding="utf-8"))
    packets = read_packets((args.mc1 / "DATA/OBJECTS/OBJECT2.PAK").read_bytes())
    if args.rematch:
        print(json.dumps(rematch(table, packets), indent=1, sort_keys=True))
    if not args.campaign:
        table["objects"] = dict(sorted(table["objects"].items(), key=lambda kv: int(kv[0])))
        del table["object_names"]
        STAND_INS_PATH.write_text(json.dumps(table, indent=1) + "\n", encoding="utf-8")
        return
    added = extend(table, packets, campaign_object_ids(args.mc1, args.campaign))
    table["objects"] = dict(sorted(table["objects"].items(), key=lambda kv: int(kv[0])))
    NAMES_PATH.write_text(json.dumps(dict(sorted(table.pop("object_names").items(), key=lambda kv: int(kv[0]))), indent=0) + "\n", encoding="utf-8")
    STAND_INS_PATH.write_text(json.dumps(table, indent=1) + "\n", encoding="utf-8")
    print(f"added {len(added)} ids")


if __name__ == "__main__":
    main()
