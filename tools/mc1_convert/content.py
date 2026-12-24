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
import re
import struct
from pathlib import Path

from .errors import ConvertError

POOL_MAP = "data/objects/mc1_pool_map.json"
STOCK_POOLS = (None, "stock")
VARIANT_MAP = "data/objects/mc1_variants.json"


def used_profiles(mission, stand_ins: dict) -> dict[str, dict]:
    """MC1 profile -> stand-in row, for every part the mission places (same lookup as parts._profile)."""
    from .parts import _profile
    return {p.profile.upper(): _profile(stand_ins, p.profile) for p in mission.parts}


def pool_key(si: dict) -> str:
    return f"{si.get('pool') or 'stock'}:{si['object_number']}"


def load_pool_map(install_root: Path) -> dict[str, int]:
    p = Path(install_root) / POOL_MAP
    return json.loads(p.read_text(encoding="utf-8")) if p.is_file() else {}


# MC1 component -> MC2 component, where MC2 removed the part or gave its number to another one; all others keep their number
# MC2 swapped the two Heavy Ultra AC20: 109 is the Clan one (ammo 212), 112 the Inner Sphere one (ammo 209).
MC2_PART = {98: 113, 198: 213, 107: 103, 207: 203, 116: 110, 216: 210, 117: 111, 217: 211, 109: 112, 112: 109, 118: 109, 218: 212, 123: 124,
            126: 130, 226: 230, 133: 135, 233: 235, 139: 151, 143: 156, 147: 155}
# first item row and number of rows of each body part in a mech csv (LA, RA, LT, RT, CT), and the csv's fixed placement table
_ROWS = {"LeftArm": (22, 8), "RightArm": (30, 8), "LeftTorso": (38, 12), "RightTorso": (50, 12), "CenterTorso": (62, 10)}
_BLOCK, _FIRST = 97, 19          # lines of one variant, lines before the first
_ARMOR, _JUMPJET, _EMPTY = 25, 10, 255


def profile_loadout(text: str) -> tuple[str, bool, list[tuple[str, int]]]:
    """(name, has jump jets, [(body part, MC2 component)]) of an MC1 mech profile: its weapons, then its ammunition."""
    item = {int(i): int(m) for i, m in re.findall(r"\[Item:(\d+)\][^\[]*?MasterID\s*=\s*(\d+)", text, re.S)}
    name = re.search(r'^st Name\s*=\s*"([^"]+)"', text, re.M)[1]
    where = {}
    for part, body in re.findall(r"^\[(\w+)\]([^\[]*(?:\[2\][^\[]*)*)", text, re.M):
        for i in re.findall(r"Component:\d+\s*=\s*(\d+)\s*,", body):
            where.setdefault(int(i), part)
    parts = [(where.get(i, "CenterTorso"), MC2_PART.get(m, m)) for i, m in sorted(item.items()) if 98 <= m < 255]
    return name, any(m in (10, 11, 12) for m in item.values()), sorted(parts, key=lambda p: p[1] >= 198)


def variant_block(base: list[str], number: int, name: str, jets: bool, parts: list[tuple[str, int]],
                  names: dict[int, str]) -> list[str]:
    """The 97 csv lines of an MC1 variant: chassis, armor and electronics of ``base`` with MC1's weapons."""
    out = list(base) + [""] * (_BLOCK - len(base))
    line = lambda i, m: f"Item{i}MasterId,0,-1,-1,{m},{names.get(m, 'EMPTY!')},NA,NA,0.00,NA,NA,0,0"
    plates = [r for r in base[28:78] if r.split(",")[4:5] == [str(_ARMOR)]]
    out[1], out[2], out[3] = "Identification,,hidden,1", f"VariantID,{number:04d},mc1", f"VariantName,{name}"
    free = {p: list(range(first, first + n)) for p, (first, n) in _ROWS.items()}
    rows = {16: _JUMPJET if jets else _EMPTY, **{i: _EMPTY for r in free.values() for i in r}}
    for part, m in parts + [("LeftTorso", _ARMOR)] * len(plates):
        spot = next((p for p in (part, "LeftTorso", "RightTorso", "CenterTorso", "LeftArm", "RightArm") if free.get(p)), None)
        if spot is None:
            break
        rows[free[spot].pop(0)] = m
    for i, m in rows.items():
        out[6 + i] = line(i, m)
    for s in range(12):
        cell = [("6", "7", "12", "13", "14", "15")[s] if s < 6 else ""]
        cell += [str(v) for v in ((8, 2, 2, 2)[s], (9, 3, 3, 3)[s])] if s < 4 else [str(18 + s), str(26 + s)]
        cell += [str(38 + s), str(50 + s), str((0, 1)[s] if s < 2 else 60 + s)]
        cell += [str(v) for v in ((10, 4, 4, 16, 18, 20)[s], (11, 5, 5, 17, 19, 21)[s])] if s < 6 else ["", ""]
        out[82 + s] = f"Slot{s + 1}," + ",".join(cell)
    return out


def write_variants(profiles: dict[str, str], stand_ins: dict, install_root: Path, stock_root: Path,
                   base_root: Path | None = None) -> dict[str, dict]:
    """Put MC1's variants (profile id -> text of its .fit) after the variants the stand-in chassis' csv has, in ``install_root``,
    and record {profile: {csv, variant}} in VARIANT_MAP. The csv is the install's own, else base_root's (the compat pack that is
    loaded under the campaign), else stock's. Saves name a variant, so every old byte stays and no name may exist twice."""
    from tools.mission_codec import Install
    inst = Install(install_root, fallback=Install(stock_root))
    comps = [r.split(",") for r in inst.read("data/objects/compbas.csv")[0].decode("latin-1").splitlines()]
    names = {int(r[0]): r[2] for r in comps if r[0].isdigit() and len(r) > 2}
    out, old, new = {}, {}, {}
    for profile, text in sorted(profiles.items()):
        si = stand_ins["profiles"].get(profile)
        if not si:
            continue
        rel = f"data/objects/{si['csv']}.csv"
        if rel not in old:
            loose = next((p for r in (install_root, base_root) if r and (p := Path(r) / rel).is_file()), None)
            old[rel] = _old_rows(rel, loose.read_bytes() if loose else inst.read(rel)[0])
            new[rel] = []
        base, blocks = old[rel][1], new[rel]
        short, jets, parts = profile_loadout(text)
        chassis = base[2].split(",")[1]
        name = short if _alnum(short).startswith(_alnum(chassis)) else f"{chassis} {short}"
        name += (f"-{profile[-3:]}" if not profile.endswith("00") else "") + " MC1"   # MC1's special mechs carry the common name
        n = (len(base) - _FIRST) // _BLOCK
        at = _FIRST + min(si.get("variant", 0), n - 1) * _BLOCK
        have = [b[3].split(",")[1] for b in blocks]
        if name not in have:
            blocks.append(variant_block(base[at:at + _BLOCK], n + len(blocks), name, jets, parts, names))
            have.append(name)
        out[profile] = {"csv": si["csv"], "variant": n + have.index(name)}
    seen = {r.split(",")[1].strip().lower() for _, lines in old.values() for r in lines[_FIRST + 3::_BLOCK]}
    for rel, blocks in new.items():
        for name in (b[3].split(",")[1].lower() for b in blocks):
            if name in seen:
                raise ConvertError(f"{rel}: variant name {name!r} exists twice")
            seen.add(name)
        raw = old[rel][0] + "".join(r + "\r\n" for b in blocks for r in b).encode("latin-1")
        if _old_rows(rel, raw)[1][:len(old[rel][1])] != old[rel][1] or not raw.startswith(old[rel][0]):
            raise ConvertError(f"{rel}: an old row changed")
        p = Path(install_root) / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(raw)
    (Path(install_root) / VARIANT_MAP).write_text(json.dumps(out, indent=1), encoding="utf-8")
    return out


def _old_rows(rel: str, raw: bytes) -> tuple[bytes, list[str]]:
    """(the file up to the end of its last variant that is not MC1's, those lines); only empty cells may follow the last variant."""
    keep = raw.splitlines(keepends=True)
    lines = [r.decode("latin-1").rstrip("\r\n") for r in keep]
    n = 0
    while _FIRST + n * _BLOCK + 3 < len(lines) and lines[_FIRST + n * _BLOCK + 3].startswith("VariantName,"):
        n += 1
    end = _FIRST + n * _BLOCK
    if not n or any(r.strip(", ") for r in lines[end:]):
        raise ConvertError(f"{rel}: {n} variants, then rows of another kind")
    own = next((v for v in range(n) if lines[_FIRST + v * _BLOCK + 2].split(",")[2:3] == ["mc1"]), n)
    end = _FIRST + own * _BLOCK
    head = b"".join(keep[:end])
    if keep[:end] and not keep[min(end, len(keep)) - 1].endswith(b"\n"):
        head += b"\r\n"
    head += b"\r\n" * (end - len(keep[:end]))
    return head, lines[:end] + [""] * (end - len(lines[:end]))


def apply_variant_map(stand_ins: dict, install_root: Path) -> dict:
    """Copy of stand_ins whose mech rows name MC1's own variant, where the install has it."""
    p = Path(install_root) / VARIANT_MAP
    if not p.is_file():
        return stand_ins
    own = {k: v["variant"] for k, v in json.loads(p.read_text(encoding="utf-8")).items()
           if stand_ins["profiles"].get(k, {}).get("csv") == v["csv"]}
    return dict(stand_ins, profiles={k: dict(si, variant=own[k]) if k in own else si for k, si in stand_ins["profiles"].items()})


def apply_pool_map(stand_ins: dict, pool_map: dict[str, int]) -> dict:
    """Copy of stand_ins whose non-stock rows carry the object id the install appended them at."""
    if not pool_map:
        return stand_ins
    out = dict(stand_ins)
    out["profiles"] = {}
    out["strengths"] = {k.partition(":")[2]: v for k, v in pool_map.items() if k.startswith("strength:")}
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
    stand_ins = apply_variant_map(apply_pool_map(stand_ins, load_pool_map(install_root)), install_root)
    problems = check_content(used_profiles(mission, stand_ins), install_root, stock_root)
    if problems:
        raise ConvertError("stand-in content missing in the target install (run tools.mc1_convert.install_pool, "
                           "or pass --no-content-check):\n  " + "\n  ".join(problems))
    return stand_ins
