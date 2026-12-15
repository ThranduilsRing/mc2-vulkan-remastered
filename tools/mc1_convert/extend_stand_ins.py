"""Extend stand_ins.json with the object ids a campaign uses that the table lacks.

py -3 -m tools.mc1_convert.extend_stand_ins --mc1 A:/Games/MechCommander --campaign dm

Rule (same as the 12-14 base extension): an unseen id reuses the mapped type of the same base name (trailing
_<n> variant stripped), else a same-class type from the pool already used for that class (round-robin by id).
Mines (class 13) and ids without a class stay unmapped and are dropped by placement.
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

STAND_INS_PATH = Path(__file__).with_name("stand_ins.json")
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
        mapped = by_name.get(name) or by_name.get(_VARIANT.sub("", name)) or pool[cls][i % len(pool[cls])]
        objects[str(i)] = mapped
        names[str(i)] = [name, cls]
        added.append(i)
    return added


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--mc1", type=Path, required=True)
    ap.add_argument("--campaign", choices=sorted(CAMPAIGNS), required=True)
    args = ap.parse_args()
    table = json.loads(STAND_INS_PATH.read_text(encoding="utf-8"))
    packets = read_packets((args.mc1 / "DATA/OBJECTS/OBJECT2.PAK").read_bytes())
    added = extend(table, packets, campaign_object_ids(args.mc1, args.campaign))
    table["objects"] = dict(sorted(table["objects"].items(), key=lambda kv: int(kv[0])))
    table["object_names"] = dict(sorted(table["object_names"].items(), key=lambda kv: int(kv[0])))
    STAND_INS_PATH.write_text(json.dumps(table, indent=1) + "\n", encoding="utf-8")
    print(f"added {len(added)} ids")


if __name__ == "__main__":
    main()
