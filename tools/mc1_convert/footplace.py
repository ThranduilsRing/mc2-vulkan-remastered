"""Stand-in buildings against MC1's roads and movement: where the road line runs, which buildings stand on it, and which cells they close.

MC1 draws a road as a tile overlay: from the tile's centre to the middle of each side the piece names (N, S, E, W; north = towards row 0).
A piece with one arm is a road's end, a driveway to the building on the tile. The stand-ins are MC2 models and cover more than the
anchor cell, so the converter works out the cells they cover (footprint.py) and, for a building on a road that runs on, moves it clear.
"""

from __future__ import annotations

from . import terrain_look as tl
from .placement import Placement
from .geom import cell_center_world, terrain_part_id

ARMS = {"N": (-1, 0), "S": (1, 0), "E": (0, 1), "W": (0, -1)}
GATE_KINDS = frozenset({"control", "gate_light", "gate_medium", "gate_heavy", "bunker", "turret_popup_cannon", "turret_popup_lrm",
                        "turret_popup_srm", "turret_cannon", "turret_missile", "turret_laser", "perimeter_alarm"})


def road_pieces(elv, dat) -> dict[tuple[int, int], str]:
    """Tile (row, col) -> its road piece (arm letters) for every road, rail and runway tile."""
    out, side = {}, dat.width
    for i, (v, d) in enumerate(zip(elv.vertices, dat.vertices)):
        t = d.overlay_type & 0x3FFF
        road = tl._ROADS.get(t) or ((tl._RUNWAY, "EW" if v.overlay < 3452 else "NS") if t == 66 else None)
        if road and d.cls:
            out[(i // side, i % side)] = road[1]
    return out


def line_cells(pieces: dict[tuple[int, int], str]) -> set[tuple[int, int]]:
    """The cells a road line covers: each tile's centre cell and the cell towards every arm."""
    out = set()
    for (r, c), arms in pieces.items():
        out.add((3 * r + 1, 3 * c + 1))
        for a in arms:
            dr, dc = ARMS[a]
            out.add((3 * r + 1 + dr, 3 * c + 1 + dc))
    return out


def stub_tiles(pieces: dict[tuple[int, int], str]) -> set[tuple[int, int]]:
    return {t for t, a in pieces.items() if len(a) == 1}


def off_the_road(placements: list[Placement], cells_of, road: set[tuple[int, int]], stubs: set[tuple[int, int]],
                 keep: set[tuple[int, int]], taken: set[tuple[int, int]], kinds: dict, side: int, anchored_classes, dry=lambda cell: True) -> tuple[list[Placement], dict]:
    """Buildings whose footprint lies on a road line that runs on are moved to the nearest cell within five where it does not;
    gates, control posts, bunkers and the buildings the scripts name stay. A building on a road's end stays, and the stub's tile is
    returned in ``report['dropped']`` so the road can end at its wall. ``cells_of(placement, cell)`` -> footprint at that cell."""
    report = {"on_road": 0, "moved": 0, "stub": 0, "stays_gate": 0, "stays_named": 0, "stays_nowhere": 0, "dropped": set(), "left": []}
    out = []
    steps = sorted(((dr, dc) for dr in range(-5, 6) for dc in range(-5, 6) if dr or dc), key=lambda s: (s[0] ** 2 + s[1] ** 2, s))
    for p in placements:
        if p.mc1_id is None or not anchored_classes(p):
            out.append(p)
            continue
        fp = cells_of(p, p.cell)
        hit = fp & road
        if not hit:
            out.append(p)
            continue
        report["on_road"] += 1
        if all((c[0] // 3, c[1] // 3) in stubs for c in hit):
            report["stub"] += 1
            report["dropped"] |= {(c[0] // 3, c[1] // 3) for c in hit}
            out.append(p)
            continue
        if kinds.get(str(p.mc1_id)) in GATE_KINDS:
            report["stays_gate"] += 1
            report["left"].append((p.mc1_id, p.cell, "gate or control post"))
            out.append(p)
            continue
        if p.cell in keep:
            report["stays_named"] += 1
            report["dropped"] |= {(c[0] // 3, c[1] // 3) for c in hit if (c[0] // 3, c[1] // 3) == (p.cell[0] // 3, p.cell[1] // 3)}
            report["left"].append((p.mc1_id, p.cell, "named by a script: the road piece under it is left out"))
            out.append(p)
            continue
        r0, c0 = p.cell
        dest = None
        for dr, dc in steps:
            cell = (r0 + dr, c0 + dc)
            if not (0 <= cell[0] < 3 * side and 0 <= cell[1] < 3 * side):
                continue
            f2 = cells_of(p, cell)
            if f2 and all(dry(c) for c in f2) and not (f2 & road) and not (f2 & (taken - fp)):
                dest = cell, f2
                break
        if dest is None:
            report["stays_nowhere"] += 1
            report["left"].append((p.mc1_id, p.cell, "no clear spot within five cells"))
            out.append(p)
            continue
        cell, f2 = dest
        taken -= fp
        taken |= f2
        x, y = cell_center_world(*cell, side)
        report["moved"] += 1
        from dataclasses import replace
        out.append(replace(p, cell=cell, x=x, y=y, part_id=terrain_part_id(*cell, 3 * side), anchored=False))
    return out, report
