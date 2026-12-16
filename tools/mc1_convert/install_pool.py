"""Bring the non-stock stand-ins one MC1 mission uses into an MC2 install (queue lane 161).

py -3 -m tools.mc1_convert.install_pool --install <port install> --scenario mis0101 \
    --pool mco=E:/mc2-ref/campaign-mods/mco-compat --pool mco=E:/mc2-ref/campaign-mods/MechCommanderOmnitech [--dry-run]

For each stand-in row whose pool is not stock: append the pool's object2.pak packet to the install's loose
data/objects/object2.pak at the next free id (the pool catalog is not a superset of the stock one, so the
pool's object2.pak can never replace it), copy data/objects/<csv>.csv and the tgl chain data/tgl/<appearance>*
(+ data/tgl/512/<appearance>*.tga), and record "<pool>:<pool id>" -> new id in data/objects/mc1_pool_map.json.
Idempotent: a key already in the map is skipped. The install's object2.pak is backed up once to object2.pak.pre-mc1.
Never point --install at v0.4, the owner's installs or a mod install: the port install only.
"""

from __future__ import annotations

import argparse
import json
import shutil
from pathlib import Path

from .content import POOL_MAP, STOCK_POOLS, pool_key, used_profiles

FORBIDDEN = ("a:/games/mc2-opengl", "owner-test", "v0.4")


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
        files = [_find(roots[pool], f"data/objects/{si['csv']}.csv")]
        for r in roots[pool]:
            for sub in ("data/tgl", "data/tgl/512"):
                d = r / sub
                if d.is_dir():
                    files += [p for p in d.iterdir() if p.is_file() and p.name.lower().startswith(app)]
        if files[0] is None:
            raise SystemExit(f"{profile}: {si['csv']}.csv not found in pool {pool}")
        jobs.append({"key": key, "profile": profile, "csv": si["csv"], "appearance": app,
                     "record": packets[si["object_number"]], "files": files, "roots": roots[pool]})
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
            rel = next(f.relative_to(r) for r in j["roots"] if f.is_relative_to(r)).as_posix()
            if inst.has(rel) and inst.read(rel)[0] != f.read_bytes():
                conflicts.append(f"{j['profile']}: {rel} differs from the install's copy")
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
            rel = next(f.relative_to(r) for r in j["roots"] if f.is_relative_to(r))
            dest = install / rel
            if inst.has(rel.as_posix()) and inst.read(rel.as_posix())[0] == f.read_bytes():
                continue
            print(f"{'would copy' if dry_run else 'copy'} {f} -> {dest}")
            if not dry_run:
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(f, dest)
        print(f"{j['profile']}: {j['key']} -> object2.pak #{new_id} ({j['csv']}, tgl {j['appearance']})")
    if not dry_run and jobs:
        backup = pak.with_name("object2.pak.pre-mc1")
        if not backup.exists():
            shutil.copy2(pak, backup)
        write_pak(packets, pak)
        (install / POOL_MAP).write_text(json.dumps(out_map, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    return out_map


def main() -> None:
    from .emit import STAND_INS_PATH
    from .fit import parse_fit
    from .fst import Mc1Fst
    from .mission_src import read_mission
    from .content import load_pool_map
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--install", type=Path, required=True)
    ap.add_argument("--mc1", type=Path, default=Path("A:/Games/MechCommander"))  # drive-path: ok owner's read-only MC1 install, PC-only tool
    ap.add_argument("--scenario", action="append", required=True)
    ap.add_argument("--pool", action="append", default=[], help="NAME=ROOT (repeatable; first root wins per file)")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--allow-overwrite", action="store_true", help="let pool files replace differing stock files")
    a = ap.parse_args()
    if any(f in a.install.as_posix().lower() for f in FORBIDDEN):
        raise SystemExit(f"refusing {a.install}: port install only")
    stand_ins = json.loads(STAND_INS_PATH.read_text(encoding="utf-8"))
    fst = Mc1Fst.open(a.mc1 / "MISSION.FST")
    used = {}
    for sc in a.scenario:
        m = read_mission(parse_fit(fst.read(f"data/missions/{sc.lower()}.fit").decode("latin-1")))
        used.update(used_profiles(m, stand_ins))
    pool_map = load_pool_map(a.install)
    jobs = plan(used, _pool_roots(a.pool), pool_map)
    apply(jobs, a.install, pool_map, a.dry_run, a.allow_overwrite)
    print(f"{len(jobs)} stand-ins added; {len(pool_map)} were already present")


if __name__ == "__main__":
    main()
