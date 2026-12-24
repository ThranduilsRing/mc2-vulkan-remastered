"""Bring the non-stock stand-ins one MC1 mission uses into an MC2 install (queue lane 161).

py -3 -m tools.mc1_convert.install_pool --install <port install> --scenario mis0101 \
    --pool mco=<mco-compat> [--dry-run]

For each stand-in row whose pool is not stock: append the pool's object2.pak packet to the install's loose
data/objects/object2.pak at the next free id (the pool catalog is not a superset of the stock one, so the
pool's object2.pak can never replace it), copy data/objects/<csv>.csv and the tgl chain data/tgl/<appearance>*
(+ data/tgl/128|512/<appearance>*.tga), and record "<pool>:<pool id>" -> new id in data/objects/mc1_pool_map.json.
A pool root's loose files win; a chain the pool ships only inside its *.fst archives (MC2X-REAP3: tgl.fst) is extracted from there.
Idempotent: a key already in the map is skipped. The install's object2.pak is backed up once to object2.pak.pre-mc1.
data/objects/mc1_pool_files.json lists every install file the pool stand-ins need (object2.pak, the map, csvs, tgl chains),
for tooling that stages the port install's pool content elsewhere (laptop_gate port-smoke). --scenario all = every base + DM mission.
Never point --install at v0.4, the owner's installs or a mod install: the port install only.
"""

from __future__ import annotations

import argparse
import json
import shutil
from dataclasses import dataclass
from functools import lru_cache
from pathlib import Path

from .content import POOL_MAP, STOCK_POOLS, VARIANT_MAP, pool_key, used_profiles, write_variants

FORBIDDEN = ("a:/games/mc2-opengl", "owner-test", "v0.4")
POOL_FILES = "data/objects/mc1_pool_files.json"
TGL_DIRS = ("data/tgl", "data/tgl/128", "data/tgl/512")


@dataclass(frozen=True)
class PoolFile:
    """One pool file: install-relative path + where it comes from (a loose file, or a member of a pool root's .fst)."""
    rel: str
    src: Path
    member: bool = False

    def read(self) -> bytes:
        return _archives(self.src.parent).read(self.rel)[0] if self.member else self.src.read_bytes()

    def __str__(self) -> str:
        return f"{self.src}::{self.rel}" if self.member else str(self.src)


@lru_cache(maxsize=None)
def _archives(root: Path):
    """The pool root's *.fst members only (header index; _chain scans loose files itself so .agl is kept)."""
    from tools.mission_codec import Install
    return Install(root, include_loose=False)


def _pool_roots(specs: list[str]) -> dict[str, list[Path]]:
    roots: dict[str, list[Path]] = {}
    for s in specs:
        name, _, path = s.partition("=")
        roots.setdefault(name, []).append(Path(path))
    return roots


def _find(roots: list[Path], rel: str) -> Path | None:
    for r in roots:
        p = r / rel
        if p.is_file():
            return p
        parent = p.parent
        if parent.is_dir():   # case-insensitive match (Windows data, mixed-case csv names)
            for q in parent.iterdir():
                if q.name.lower() == p.name.lower() and q.is_file():
                    return q
    return None


def _chain(roots: list[Path], app: str) -> list[PoolFile]:
    """Every data/tgl[/128|/512] file whose name starts with the appearance: the roots' loose files, then their .fst
    members; the first source of a path wins."""
    out: dict[str, PoolFile] = {}
    for r in roots:
        for sub in TGL_DIRS:
            d = r / sub
            if d.is_dir():
                for p in sorted(d.iterdir()):
                    if p.is_file() and p.name.lower().startswith(app):
                        out.setdefault(f"{sub}/{p.name}".lower(), PoolFile(f"{sub}/{p.name}", p))
    for r in roots:
        for name, rec in sorted(_archives(r.resolve()).files.items()):
            folder, _, base = name.rpartition("/")
            if len(rec) > 1 and folder in TGL_DIRS and base.startswith(app):
                out.setdefault(name, PoolFile(name, rec[0], member=True))
    return list(out.values())


def plan(used: dict[str, dict], roots: dict[str, list[Path]], pool_map: dict[str, int]) -> list[dict]:
    from tools.mission_codec import fit_sections, packet
    from tools.pak_append import read_packets
    jobs, seen = [], set()
    for profile, si in sorted(used.items()):
        pool = si.get("pool")
        key = pool_key(si)
        if pool in STOCK_POOLS or key in seen or key in pool_map:
            continue
        seen.add(key)
        if pool not in roots:
            raise SystemExit(f"{profile}: stand-in pool {pool!r} has no --pool {pool}=<root>")
        pak = _find(roots[pool], "data/objects/object2.pak")
        if pak is None:
            raise SystemExit(f"pool {pool}: no data/objects/object2.pak under {roots[pool]}")
        packets = read_packets(pak)
        raw = pak.read_bytes()
        fit = packet(raw, si["object_number"])
        app = str(fit_sections(fit).get("objecttype", {}).get("appearancename", si["csv"])).strip().lower()
        csv = _find(roots[pool], f"data/objects/{si['csv']}.csv")
        if csv is None and not profile.startswith("PV"):   # a vehicle is described by its packet alone
            raise SystemExit(f"{profile}: {si['csv']}.csv not found in pool {pool}")
        files = ([PoolFile(f"data/objects/{csv.name}", csv)] if csv else []) + _chain(roots[pool], app)
        if profile.startswith("PM") and not any(f.rel.lower() == f"data/tgl/{app}.tgl" for f in files):
            raise SystemExit(f"{profile}: data/tgl/{app}.tgl not in pool {pool} (loose or .fst)")
        jobs.append({"key": key, "profile": profile, "csv": si["csv"], "appearance": app,
                     "record": packets[si["object_number"]], "files": files})
    return jobs


def apply(jobs: list[dict], install: Path, pool_map: dict[str, int], dry_run: bool = False,
          allow_overwrite: bool = False) -> dict[str, int]:
    from tools.pak_append import PacketRecord, read_packets, write_pak
    pak = install / "data" / "objects" / "object2.pak"
    if not pak.is_file():
        raise SystemExit(f"{pak}: the install has no loose object2.pak")
    from tools.mission_codec import Install
    inst = Install(install)
    conflicts = []
    for j in jobs:   # a pool file must never shadow a different stock file (stock firestarter.csv/.tgl exist)
        for f in j["files"]:
            if inst.has(f.rel) and inst.read(f.rel)[0] != f.read():
                conflicts.append(f"{j['profile']}: {f.rel} differs from the install's copy")
    if conflicts and not allow_overwrite:
        raise SystemExit("refusing to shadow stock files (pass --allow-overwrite only if every stock mission using "
                         "them may change):\n  " + "\n  ".join(conflicts))
    packets = read_packets(pak)
    out_map = dict(pool_map)
    for j in jobs:
        new_id = len(packets)
        packets.append(PacketRecord(new_id, j["record"].storage_type, j["record"].payload))
        out_map[j["key"]] = new_id
        for f in j["files"]:
            dest = install / f.rel
            if inst.has(f.rel) and inst.read(f.rel)[0] == f.read():
                continue
            print(f"{'would copy' if dry_run else 'copy'} {f} -> {dest}")
            if not dry_run:
                dest.parent.mkdir(parents=True, exist_ok=True)
                if f.member:
                    dest.write_bytes(f.read())
                else:
                    shutil.copy2(f.src, dest)
        print(f"{j['profile']}: {j['key']} -> object2.pak #{new_id} ({j['csv']}, tgl {j['appearance']})")
    if not dry_run and jobs:
        backup = pak.with_name("object2.pak.pre-mc1")
        if not backup.exists():
            shutil.copy2(pak, backup)
        write_pak(packets, pak)
        (install / POOL_MAP).write_text(json.dumps(out_map, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    return out_map


def set_object_values(pak: Path, stand_ins: dict, pool_map: dict[str, int]) -> dict[str, list]:
    """Write MC1's values into this object2.pak: "damage_levels" (building strength) and "object_values" (tank speed; the
    ordnance truck has no resource points, or a click captures what the mission wants destroyed). Keys: a type number or a pool key."""
    import re
    import zlib

    from tools.pak_append import ST_RAW, ST_ZLIB, make_zlib_payload, read_packets, write_pak
    packets, done = read_packets(pak), {}
    want = {k: {"DmgLevel": v} for k, v in stand_ins.get("damage_levels", {}).items()} | stand_ins.get("object_values", {})
    for k, fields in want.items():
        p = packets[pool_map[k] if ":" in k else int(k)]
        if p.storage_type not in (ST_RAW, ST_ZLIB):
            raise SystemExit(f"object type {k}: storage type {p.storage_type}")
        raw = p.payload if p.storage_type == ST_RAW else zlib.decompress(p.payload[4:])
        for name, new in fields.items():
            raw, n = re.subn(rb"(?m)^(\w+\s+%s\s*=\s*)[\d.]+" % name.encode(),
                             lambda m, new=new: m[1] + (b"%d.000000" % new if m[1][:1] == b"f" else b"%d" % new), raw)
            if n != 1:
                raise SystemExit(f"object type {k}: {n} {name} lines")
            done.setdefault(k, []).append((name, new))
        p.payload = raw if p.storage_type == ST_RAW else make_zlib_payload(raw)
    write_pak(packets, pak)
    return done


def vehicle_fit(stand_in: str, mc1: str) -> str:
    """The stand-in's object fit with MC1's own armor (each side) and weapons with their ammunition."""
    import re

    from .content import MC2_PART
    side = {s: dict(re.findall(r"(?m)^uc (MaxArmorPoints|CurArmorPoints)\s*=\s*(\d+)", body))
            for s, body in re.findall(r"(?m)^\[(Front|Left|Right|Rear|Turret)\]([^\[]*)", mc1)}
    items = [int(i) for i in re.findall(r"(?m)^\[Item:\d+\][^\[]*?MasterID\s*=\s*(\d+)", mc1)]
    parts = [[MC2_PART.get(i, i) for i in items if lo <= i < lo + 100] for lo in (98, 198)]
    out = re.sub(r"(?m)^(\[(Front|Left|Right|Rear|Turret)\])([^\[]*)", lambda m: m[1] + re.sub(
        r"(?m)^(uc (MaxArmorPoints|CurArmorPoints)\s*=\s*)\d+", lambda a: a[1] + side[m[2]][a[2]], m[3]), stand_in)
    for name, n in zip(("NumWeapons", "NumAmmo"), map(len, parts)):
        out = re.sub(rf"(?m)^(uc {name}\s*=\s*)\d+", rf"\g<1>{n}", out)
    others = int(re.search(r"(?m)^uc NumOther\s*=\s*(\d+)", out)[1])
    if len(side) != 5 or not parts[0] or f"[Item:{others}]" not in out:
        raise SystemExit("vehicle_fit: a side, the weapons or the items are missing")
    eol = "\r\n" if "\r\n" in out else "\n"
    rows = [f"[Item:{others + k}]{eol}uc MasterID = {i}{eol}" for k, i in enumerate(parts[0] + parts[1])]
    return out[:out.index(f"[Item:{others}]")] + "".join(rows) + "FITend" + eol


def set_vehicle_loadouts(pak: Path, profiles: dict[str, str], stand_ins: dict, pool_map: dict[str, int]) -> list[str]:
    """Give the pool vehicles (types only this campaign has) the armor and weapons of the one MC1 vehicle each stands for."""
    import zlib

    from tools.pak_append import ST_RAW, make_zlib_payload, read_packets, write_pak
    packets, done = read_packets(pak), {}
    for profile, text in sorted(profiles.items()):
        si = stand_ins["profiles"].get(profile)
        if not profile.startswith("PV") or not si or pool_key(si) not in pool_map:
            continue
        key = pool_key(si)
        if key in done:
            raise SystemExit(f"{key} stands for {done[key]} and {profile}")
        done[key] = profile
        p = packets[pool_map[key]]
        raw = p.payload if p.storage_type == ST_RAW else zlib.decompress(p.payload[4:])
        raw = vehicle_fit(raw.decode("latin-1"), text.replace("\r\n", "\n")).encode("latin-1")
        p.payload = raw if p.storage_type == ST_RAW else make_zlib_payload(raw)
    write_pak(packets, pak)
    return sorted(done.values())


# Buildings, trees-as-buildings, turrets and gates. A type the engine knows by its number (walls, bridge, HQ, resource building) cannot be a copy.
STRENGTH_CLASSES = (1, 18, 21, 22)
FIXED_TYPES = {26, 125, 152, 154, 156, 158, 160, 161, 162, 202, 204, 206, 231, 232, 233, 286, 287, 288, 357, 607, 636, 637}


def add_strengths(pak: Path, mc1_pak: Path, stand_ins: dict) -> dict[str, int]:
    """Many MC1 buildings share a stand-in, but each has its own strength: append one copy of the stand-in per strength it lacks.
    Returns {"strength:<MC1 object id>": the copy's id}, which goes into the pool map. Run after set_object_values."""
    import re
    import zlib

    from tools.pak_append import ST_RAW, PacketRecord, make_zlib_payload, read_packets, write_pak
    line = rb"(?m)^(\s*\w+\s+DmgLevel\s*=\s*)([\d.]+)"
    packets, mc1 = read_packets(pak), read_packets(mc1_pak)
    copies: dict[tuple[int, float], int] = {}
    out: dict[str, int] = {}
    for key, ours in sorted(stand_ins["objects"].items(), key=lambda kv: int(kv[0]) if kv[0].isdigit() else -1):
        if not key.isdigit() or int(key) >= len(mc1) or ours in FIXED_TYPES or stand_ins["object_names"].get(key, ["", -1])[1] not in STRENGTH_CLASSES:
            continue
        p = packets[ours]
        raw = p.payload if p.storage_type == ST_RAW else zlib.decompress(p.payload[4:])
        theirs, have = re.search(line, mc1[int(key)].payload), re.search(line, raw)
        if not theirs or not have or float(theirs[2]) in (0.0, float(have[2])):
            continue
        pair = (ours, float(theirs[2]))
        if pair not in copies:
            copies[pair] = len(packets)
            text = re.sub(line, lambda m, v=pair[1]: m[1] + b"%f" % v, raw, count=1)
            packets.append(PacketRecord(len(packets), p.storage_type, text if p.storage_type == ST_RAW else make_zlib_payload(text)))
        out[f"strength:{key}"] = copies[pair]
    write_pak(packets, pak)
    return out


def add_trees(pak: Path) -> dict[str, int]:
    """MC1's small trees: append one object per smaller tree (sizes.TREES), a copy of the stock tree's. Same map keys as add_strengths."""
    import re
    import zlib

    from tools.pak_append import ST_RAW, PacketRecord, make_zlib_payload, read_packets, write_pak

    from .sizes import TREES
    packets, out = read_packets(pak), {}
    raw = [p.payload if p.storage_type == ST_RAW else zlib.decompress(p.payload[4:]) if len(p.payload) > 4 else b"" for p in packets]
    for name, (source, _factor, ids) in TREES.items():
        line = re.compile(rb'(?mi)^(st\s+(?:Appearance)?Name\s*=\s*)"%s"' % source.encode())
        theirs = next(i for i, r in enumerate(raw) if len(line.findall(r)) == 2)
        text = line.sub(lambda m, n=name: m[1] + b'"%s"' % n.encode(), raw[theirs])
        kind = packets[theirs].storage_type
        out |= {f"strength:{i}": len(packets) for i in ids}
        packets.append(PacketRecord(len(packets), kind, text if kind == ST_RAW else make_zlib_payload(text)))
    write_pak(packets, pak)
    return out


def set_rounds(objects: Path, mc1_root: Path, stock_root: Path) -> dict[int, float]:
    """MC1's rounds as "id,4,rounds" lines of the mod's compbas_changes.csv; lines for other columns stay. The mod ships no compbas.csv: that would
    hide the table of the player's weapon packs. In both games a weapon brings its own rounds, there is no ammunition to buy or place.
    MC1: column 34 = the weapon's ammunition, whose column 23 holds the rounds. MC2: column 22, and column 4."""
    import csv
    import io

    from tools.mission_codec import Install

    from .between import CLAN_PARTS, PARTS
    from .fst import Mc1Fst
    mine, name = objects / "compbas_changes.csv", "data/objects/compbas.csv"
    table = Install(Path(stock_root)).read(name)[0]
    lines = table.decode("latin-1").splitlines()
    text = Mc1Fst.open(Path(mc1_root) / "MISC.FST").read(name).decode("latin-1")
    mc1 = {int(c[0]): c for c in csv.reader(io.StringIO(text)) if len(c) > 23 and c[0].isdigit()}
    row = {int(line.split(",")[0]): k for k, line in enumerate(lines) if line.split(",")[0].isdigit()}
    done = {}
    for theirs, ours in (PARTS | CLAN_PARTS).items():
        a, b = mc1.get(theirs, ()), lines[row[ours]].split(",") if ours in row else ()
        ammo = int(b[22]) if len(b) > 22 and b[22].isdigit() else 0
        shots = mc1.get(int(float(a[34] or 0))) if len(a) > 34 else None
        if not shots or ammo not in row or lines[row[ammo]].split(",")[1] != "Ammo":
            continue
        done[ammo] = float(shots[23])
    keep = [x for x in mine.read_text("latin-1").splitlines() if x.split(",")[1:2] not in ([], ["4"])] if mine.is_file() else ["id,column,value"]
    mine.write_bytes(("\r\n".join(keep + [f"{i},4,{n:.2f}" for i, n in sorted(done.items())]) + "\r\n").encode("latin-1"))
    return done


def set_strike_values(pak: Path, mc1_pak: Path) -> None:
    """The large and the small strike (packets 248, 249 in both games) hit as hard and arrive as late as in MC1."""
    import re
    import zlib

    from tools.pak_append import ST_RAW, make_zlib_payload, read_packets, write_pak
    packets, mc1 = read_packets(pak), read_packets(mc1_pak)
    for i in (248, 249):
        p = packets[i]
        text = (p.payload if p.storage_type == ST_RAW else zlib.decompress(p.payload[4:])).decode("latin-1")
        for key in ("NominalTimeToImpact", "NominalDamage", "NominalMajorRange", "NominalMajorHits", "NominalMinorRange", "NominalMinorHits"):
            value = re.search(rf"(?i)\b{key}\s*=\s*([\d.]+)", mc1[i].payload.decode("latin-1"))[1]
            text, n = re.subn(rf"(?i)(\b{key}\s*=\s*)[\d.]+", lambda m, v=value: m[1] + v, text)
            if n != 1:
                raise SystemExit(f"strike packet {i}: {n} times {key}")
        raw = text.encode("latin-1")
        p.payload = raw if p.storage_type == ST_RAW else make_zlib_payload(raw)
    write_pak(packets, pak)


def write_manifest(install: Path, jobs: list[dict]) -> list[str]:
    """Merge into POOL_FILES the install-relative files these jobs need (object2.pak, the map, csvs, tgl chains) that the
    install holds; returns the sorted list. Plan the jobs with an empty pool map so stand-ins added earlier are listed too."""
    path = install / POOL_FILES
    have = set(json.loads(path.read_text(encoding="utf-8"))["files"]) if path.is_file() else set()
    want = {"data/objects/object2.pak", POOL_MAP} | {f.rel for j in jobs for f in j["files"]}
    files = sorted(r for r in have | want if (install / r).is_file())
    path.write_text(json.dumps({"files": files}, indent=1) + "\n", encoding="utf-8")
    return files


def all_scenarios(mc1: Path) -> list[str]:
    """Every MC1 scenario the base and DM campaign conversions emit."""
    from .campaign_emit import campaign_entries
    return list(dict.fromkeys(e.scenario for k in ("base", "dm") for e in campaign_entries(mc1, k)))


def main(argv=None) -> None:
    from .emit import load_stand_ins
    from .fit import parse_fit
    from .fst import Mc1Fst
    from .mission_src import read_mission
    from .content import load_pool_map
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--install", type=Path, required=True)
    ap.add_argument("--mc1", type=Path, required=True)
    ap.add_argument("--scenario", action="append", required=True)
    ap.add_argument("--pool", action="append", default=[], help="NAME=ROOT (repeatable; first root wins per file)")
    ap.add_argument("--variant-base", type=Path, help="the pack loaded under the campaign (mc2x-compat): its csv rows stay in front of MC1's variants")
    ap.add_argument("--stock", type=Path, help="stock install (read only): also give each MC1 mech its own variant with MC1's weapons")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--allow-overwrite", action="store_true", help="let pool files replace differing stock files")
    a = ap.parse_args(argv)
    if any(f in a.install.as_posix().lower() for f in FORBIDDEN):
        raise SystemExit(f"refusing {a.install}: port install only")
    stand_ins = load_stand_ins(a.mc1)
    fst = Mc1Fst.open(a.mc1 / "MISSION.FST")
    used = {}
    for sc in (all_scenarios(a.mc1) if "all" in a.scenario else a.scenario):
        m = read_mission(parse_fit(fst.read(f"data/missions/{sc.lower()}.fit").decode("latin-1")))
        used.update(used_profiles(m, stand_ins))
    pool_map = load_pool_map(a.install)
    roots = _pool_roots(a.pool)
    jobs = plan(used, roots, pool_map)
    apply(jobs, a.install, pool_map, a.dry_run, a.allow_overwrite)
    print(f"{len(jobs)} stand-ins added; {len(pool_map)} were already present")
    if not a.dry_run:
        print("values", set_object_values(a.install / "data/objects/object2.pak", stand_ins, load_pool_map(a.install)))
        have = load_pool_map(a.install)
        if not any(k.startswith("strength:") for k in have):
            have |= add_strengths(a.install / "data/objects/object2.pak", a.mc1 / "DATA/OBJECTS/OBJECT2.PAK", stand_ins)
            (a.install / POOL_MAP).write_text(json.dumps(have, indent=1, sort_keys=True) + "\n", encoding="utf-8")
        if "strength:216" not in have:   # an install filled before the small trees gets them too
            have |= add_trees(a.install / "data/objects/object2.pak")
            (a.install / POOL_MAP).write_text(json.dumps(have, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    if not a.dry_run:
        every = plan(used, roots, {})
        for j in every:   # stand-ins mapped by an earlier run: copy chain files that run missed (never replace one)
            for f in j["files"]:
                if not (a.install / f.rel).is_file():
                    print(f"copy {f} -> {a.install / f.rel}")
                    (a.install / f.rel).parent.mkdir(parents=True, exist_ok=True)
                    (a.install / f.rel).write_bytes(f.read())
        write_manifest(a.install, every)
        if a.stock:
            texts = {p: fst.read(f"data/missions/profiles/{p.lower()}.fit").decode("latin-1") for p in used if p.startswith("PM")}
            done = write_variants(texts, stand_ins, a.install, a.stock, a.variant_base)
            print(f"{len(done)} MC1 mech variants in {len({v['csv'] for v in done.values()})} csv files")
            listed = json.loads((a.install / POOL_FILES).read_text(encoding="utf-8"))
            listed["files"] = sorted({*listed["files"], VARIANT_MAP, *(f"data/objects/{v['csv']}.csv" for v in done.values())})
            (a.install / POOL_FILES).write_text(json.dumps(listed, indent=1), encoding="utf-8")
        print(f"{POOL_FILES}: {len(json.loads((a.install / POOL_FILES).read_text(encoding='utf-8'))['files'])} files")


if __name__ == "__main__":
    main()
