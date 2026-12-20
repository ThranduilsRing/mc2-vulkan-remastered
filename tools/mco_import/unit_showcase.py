#!/usr/bin/env python3
"""unit_showcase.py -- put a compat pack's non-mech units (VTOL, dropship, copter) on screen and make them move.

MODDING-07.1 (owner 11-16: "pull in the vtol and dropship models, same with helicopters"). The MCO/MC2X VTOL2,
Karnov2, Leopard and Union2 units, like the stock copters, are MECH rows with SPECIAL TYPE HELICOPTER in the pack's
data/art/Buildings.csv; their FitID is the object number a mission part (or the `spawn` fixture verb) names. This
tool reads those rows from a built pack (compat-core, mco-compat or mc2x-compat inside a lane install), checks the
appearance ini is in the pack, and writes a UI-command script for scripts/run_frame_sequence.py --commands:

    at +30 spawn <objNum>/<stem> <x> <y>       one per unit, home team, side by side at the camera's anchor
    at +40 ground <x> <y>               terrain readback under each spawn point (on land? elevation?)
    at +60 list player                  the spawned part ids and positions (the .ack)
    at +200 select all / order move     every player unit, spawned ones included, runs one leg
    at +260 list player                 positions after the move (proof they moved)

    py -3 tools/mco_import/unit_showcase.py --pack <install>/mods/compat-core \\
        --bookmarks tests/visual/bookmarks/mc2_01_ab_obl.json --units VTOL2,Leopard --out <dir>/showcase.txt

Reads only; never writes into the pack. Owner content stays in the lane install the compat builders made.
"""
from __future__ import annotations

import argparse
import csv
import json
import sys
from dataclasses import dataclass
from pathlib import Path

MOVER_TYPES = {"MECH", "VEHICLE"}


class ShowcaseError(Exception):
    pass


@dataclass(frozen=True)
class Unit:
    name: str            # File Name column as the pack spells it
    object_number: int   # FitID column: the object type number
    type: str            # MECH / VEHICLE
    special: str         # SPECIAL TYPE (HELICOPTER for VTOLs, dropships, copters)
    appearance: bool     # data/tgl/<name>.ini present in the pack


def find_ci(root: Path, rel: str) -> Path | None:
    """Case-insensitive lookup of root/rel (packs mix Buildings.csv / buildings.csv, VTOL2.ini / vtol2.ini)."""
    cur = root
    for part in rel.split("/"):
        if not cur.is_dir():
            return None
        hit = next((p for p in cur.iterdir() if p.name.lower() == part.lower()), None)
        if hit is None:
            return None
        cur = hit
    return cur


def read_rows(pack: Path) -> dict[str, list[str]]:
    table = find_ci(pack, "data/art/buildings.csv")
    if table is None:
        raise ShowcaseError(f"no data/art/Buildings.csv in {pack}")
    rows: dict[str, list[str]] = {}
    with open(table, encoding="latin-1", newline="") as f:
        reader = csv.reader(f)
        next(reader, None)
        for row in reader:
            if len(row) > 4 and row[0].strip():
                rows.setdefault(row[0].strip().lower(), row)
    return rows


def resolve(pack: Path, names: list[str]) -> list[Unit]:
    pack = Path(pack)
    rows = read_rows(pack)
    missing = [n.lower() for n in names if n.lower() not in rows]
    if missing:
        raise ShowcaseError(f"not in {pack.name}/data/art/Buildings.csv: {', '.join(missing)}")
    units = []
    for n in names:
        row = rows[n.lower()]
        kind = row[3].strip().upper()
        if kind not in MOVER_TYPES:
            raise ShowcaseError(f"{row[0].strip()} is a {kind} row, not a unit that can move")
        try:
            number = int(row[4].strip())
        except ValueError as e:
            raise ShowcaseError(f"{row[0].strip()} has no numeric FitID ({row[4]!r})") from e
        special = row[5].strip().upper() if len(row) > 5 else ""
        ini = find_ci(pack, f"data/tgl/{row[0].strip()}.ini")
        units.append(Unit(row[0].strip(), number, kind, special, ini is not None))
    return units


def require_appearances(units: list[Unit]) -> None:
    missing = [u.name for u in units if not u.appearance]
    if missing:
        raise ShowcaseError("no appearance ini in the pack: " + ", ".join(missing))


def anchor_from_bookmarks(path: Path) -> tuple[float, float]:
    marks = json.loads(Path(path).read_text(encoding="utf-8")).get("bookmarks") or []
    if not marks:
        raise ShowcaseError(f"no bookmarks in {path}")
    pos = marks[0]["pos"]
    return float(pos[0]), float(pos[1])


def script(units: list[Unit], anchor: tuple[float, float], spacing: float = 80.0, move: tuple[float, float] = (0.0, 400.0),
           spawn_at: int = 30, move_at: int = 200) -> list[str]:
    """UI-command lines (code/missiongui_uicmd.cpp verbs; `at +N` counts render frames from the poll that read the file)."""
    ax, ay = anchor
    spots = [(ax + i * spacing, ay) for i in range(len(units))]
    lines = [f"at +{spawn_at + i} spawn {u.object_number}/{u.name.lower()} {x:.1f} {y:.1f}" for i, (u, (x, y)) in enumerate(zip(units, spots))]
    lines += [f"at +{spawn_at + 10 + i} ground {x:.1f} {y:.1f}" for i, (x, y) in enumerate(spots)]
    lines.append(f"at +{spawn_at + 30} list player")
    cx = sum(x for x, _ in spots) / len(spots)
    lines += [f"at +{move_at} select all", f"at +{move_at + 1} order move {cx + move[0]:.1f} {ay + move[1]:.1f} run",
              f"at +{move_at + 60} list player"]
    return lines


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pack", required=True, type=Path, help="built compat pack dir inside the lane install (mods/<id>)")
    ap.add_argument("--units", default="VTOL2,Leopard", help="comma list of Buildings.csv File Names")
    where = ap.add_mutually_exclusive_group(required=True)
    where.add_argument("--bookmarks", type=Path, help="bookmark JSON; its first pose's x,y is the spawn anchor")
    where.add_argument("--anchor", help="x,y world position")
    ap.add_argument("--spacing", type=float, default=80.0)
    ap.add_argument("--move", default="0,400", help="dx,dy of the move order from the spawn row's centre")
    ap.add_argument("--out", required=True, type=Path)
    a = ap.parse_args(argv)
    try:
        units = resolve(a.pack, [n.strip() for n in a.units.split(",") if n.strip()])
        require_appearances(units)
        anchor = anchor_from_bookmarks(a.bookmarks) if a.bookmarks else tuple(float(v) for v in a.anchor.split(","))
    except (ShowcaseError, OSError, ValueError, KeyError) as e:
        print(f"[showcase] {e}", file=sys.stderr)
        return 2
    out = a.out.resolve()
    pack_dir = a.pack.resolve()
    if out == pack_dir or pack_dir in out.parents or (a.bookmarks and out == a.bookmarks.resolve()):
        print(f"[showcase] --out {a.out} is inside the pack or is an input file; refusing to overwrite", file=sys.stderr)
        return 2
    move = tuple(float(v) for v in a.move.split(","))
    lines = script(units, anchor, a.spacing, move)
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    for u in units:
        print(f"[showcase] {u.name}: object {u.object_number} {u.type}/{u.special or '-'}")
    print(f"[showcase] wrote {a.out} ({len(lines)} lines)")
    print("[showcase] capture: py -3 scripts/run_frame_sequence.py --mission mc2_01 --bookmarks <same json> --frames 20 "
          f"--size 3840x2160 --commands {a.out} --env-declare MC2_ACTIVE_MOD={Path(a.pack).name} --exe <install>/mc2.exe --out-dir <dir>")
    return 0


if __name__ == "__main__":
    sys.exit(main())
