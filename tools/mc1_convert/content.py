"""Content gate (queue lane 161): a converted mission may only name stand-ins the target install can load.

The stand-in table mixes pools (stock MC2, MCO, MC2X). A stock-only install has neither the MCO csv nor its
object2.pak entry nor its tgl shapes, and the game crashed on a missing commando.ase (review A-R1). The gate
reads the target install (FSTs + loose data) and refuses the conversion with one line per missing file.

`install_pool.py` brings a non-stock stand-in into an install: it appends the pool's object2.pak packet at a
new id, copies the csv and tgl chain, and records the id in data/objects/mc1_pool_map.json, which
`apply_pool_map` reads so the emitted parts name the appended id.
"""

from __future__ import annotations

import json
import struct
from pathlib import Path

from .errors import ConvertError

POOL_MAP = "data/objects/mc1_pool_map.json"
STOCK_POOLS = (None, "stock")


def used_profiles(mission, stand_ins: dict) -> dict[str, dict]:
    """MC1 profile -> stand-in row, for every part the mission places (same lookup as parts._profile)."""
    from .parts import _profile
    return {p.profile.upper(): _profile(stand_ins, p.profile) for p in mission.parts}


def pool_key(si: dict) -> str:
    return f"{si.get('pool') or 'stock'}:{si['object_number']}"


def load_pool_map(install_root: Path) -> dict[str, int]:
    p = Path(install_root) / POOL_MAP
    return json.loads(p.read_text(encoding="utf-8")) if p.is_file() else {}


def apply_pool_map(stand_ins: dict, pool_map: dict[str, int]) -> dict:
    """Copy of stand_ins whose non-stock rows carry the object id the install appended them at."""
    if not pool_map:
        return stand_ins
    out = dict(stand_ins)
    out["profiles"] = {}
    for k, si in stand_ins["profiles"].items():
        hit = pool_map.get(pool_key(si))
        out["profiles"][k] = dict(si, object_number=hit) if hit is not None and si.get("pool") not in STOCK_POOLS else si
    return out


def _alnum(s: str) -> str:
    return "".join(ch for ch in s.lower() if ch.isalnum())


def _catalog_count(raw: bytes) -> int:
    return struct.unpack_from("<I", raw, 4)[0] // 4 - 2


def check_content(used: dict[str, dict], install_root: Path, stock_root: Path | None = None) -> list[str]:
    """Problems (empty = OK): csv missing, object id outside object2.pak or not a FIT, appearance tgl missing.
    stock_root: a stock install the target is deployed over (the port install holds only loose MC1 data; stock chassis
    csv/tgl come from the stock FSTs)."""
    from tools.mission_codec import Install, fit_sections, packet
    inst = Install(install_root, fallback=Install(stock_root) if stock_root else None)
    try:
        raw, _ = inst.read("data/objects/object2.pak")
    except FileNotFoundError:
        return [f"{install_root}: no data/objects/object2.pak (not an MC2 install)"]
    count = _catalog_count(raw)
    problems = []
    seen = set()
    for profile, si in sorted(used.items()):
        key = (si["csv"].lower(), si["object_number"])
        if key in seen:
            continue
        seen.add(key)
        where = f"{profile} -> {si['csv']} #{si['object_number']} (pool {si.get('pool') or 'stock'})"
        # mechs load data/objects/<CSVFile>.csv; vehicle CSVFile values (Harasser, Centipede) name no file in stock
        if profile.startswith("PM") and not inst.has(f"data/objects/{si['csv']}.csv"):
            problems.append(f"{where}: data/objects/{si['csv']}.csv missing")
        n = si["object_number"]
        if not 0 <= n < count:
            problems.append(f"{where}: object2.pak has {count} entries")
            continue
        sec = fit_sections(packet(raw, n))
        obj = sec.get("objecttype", {})
        name = str(obj.get("name", "")).lower()
        if not sec:
            problems.append(f"{where}: object2.pak entry {n} is not an object FIT")
        elif (profile.startswith("PM") and si.get("pool") not in STOCK_POOLS and name
              and _alnum(name) not in _alnum(si["csv"]) and _alnum(si["csv"]) not in _alnum(name)):
            # a mech id that names another chassis means the id belongs to a different catalog (MCO vs stock)
            problems.append(f"{where}: object2.pak entry {n} is {obj.get('name')!r}, not {si['csv']!r}")
        app = str(obj.get("appearancename", "")).strip().lower()
        ini = f"data/tgl/{app}.ini"   # the game loads the model this file names: the stock JaegerMech's is "Jagermech"
        named = fit_sections(inst.read(ini)[0]).get("tgldata", {}).get("filename0") if app and inst.has(ini) else None
        app = str(named or app).strip().lower()
        if profile.startswith("PM") and app and not inst.has(f"data/tgl/{app}.tgl"):
            problems.append(f"{where}: data/tgl/{app}.tgl missing")
    return problems


def gate(mission, stand_ins: dict, install_root: Path | None, stock_root: Path | None = None) -> dict:
    """Raise ConvertError listing every missing file; returns stand_ins with the install's pool map applied."""
    if install_root is None:
        return stand_ins
    stand_ins = apply_pool_map(stand_ins, load_pool_map(install_root))
    problems = check_content(used_profiles(mission, stand_ins), install_root, stock_root)
    if problems:
        raise ConvertError("stand-in content missing in the target install (run tools.mc1_convert.install_pool, "
                           "or pass --no-content-check):\n  " + "\n  ".join(problems))
    return stand_ins
