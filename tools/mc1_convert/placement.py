"""MC1 object records -> MC2 object placements plus the anchor manifest (T17)."""

from __future__ import annotations

from dataclasses import dataclass, replace

from .errors import ConvertError
from . import tiles
from .geom import anchor_cell, cell_center_world, terrain_part_id, vertex_of
from .obj import ObjRecord

ANCHOR_CLASSES = frozenset({1, 18, 21, 22})
# free-cell order within a 3x3 tile, relative to the tile origin (the centre is the anchor cell)
_FREE_ORDER = ((0, 0), (0, 1), (0, 2), (1, 0), (1, 2), (2, 0), (2, 1), (2, 2))


@dataclass(frozen=True)
class Placement:
    mc1_id: int; mc2_type: int; cell: tuple[int, int]; x: float; y: float; rotation: float
    damage: int; team: int; part_id: int; anchored: bool


@dataclass(frozen=True)
class Anchor:
    block: int; vertex: int; cell: tuple[int, int]; part_id: int; mc1_id: int; x: float; y: float


def _class_of(stand_ins: dict, obj_id: int) -> int:
    name = stand_ins.get("object_names", {}).get(str(obj_id))
    return int(name[1]) if name else -1


def place(records: list[ObjRecord], side: int, stand_ins: dict, referenced: set[tuple[int, int]],
          class_rank: dict[int, int]) -> tuple[list[Placement], dict[tuple[int, int], Anchor], list[str]]:
    """side = vertices per side. Returns (placements, anchors by (block, vertex), warnings)."""
    objects = {int(k): v for k, v in stand_ins["objects"].items()}
    bps = side // 20
    cell_width = 3 * side
    warnings: list[str] = []
    by_vertex: dict[tuple[int, int], list[ObjRecord]] = {}
    for r in records:
        by_vertex.setdefault((r.block, r.vertex), []).append(r)

    placements: list[Placement] = []
    anchors: dict[tuple[int, int], Anchor] = {}
    # Reserve occupied source tiles before spilling: later anchors must never
    # collide with an earlier tile's overflow (part IDs identify one cell).
    reserved = set()
    for block, vertex in by_vertex:
        vr, vc = vertex_of(block, vertex, bps)
        reserved.update((3 * vr + dr, 3 * vc + dc) for dr in range(3) for dc in range(3))
    for block, vertex in referenced:
        reserved.add(anchor_cell(*vertex_of(block, vertex, bps)))
    overflow = set()
    for key in sorted(by_vertex):
        block, vertex = key
        row, col = vertex_of(block, vertex, bps)
        ar, ac = anchor_cell(row, col)
        # best rank first; file order breaks ties (sorted is stable)
        # a null stand-in = leave it out (MC1's craters, gas vents and debris: MC2 has no such object)
        recs = sorted((r for r in by_vertex[key] if objects.get(r.obj_id, 0) is not None), key=lambda r: class_rank.get(_class_of(stand_ins, r.obj_id), 99))
        used = {(1, 1)}
        for i, r in enumerate(recs):
            if r.obj_id not in objects:
                warnings.append(f"object {r.obj_id} at {key} has no stand-in; dropped")
                continue
            if i == 0:
                cell, anchored = (ar, ac), True
            else:
                free = next((o for o in _FREE_ORDER if o not in used), None)
                if free is None:
                    candidates = sorted(
                        ((ar + dr, ac + dc) for dr in range(-6, 7) for dc in range(-6, 7)
                         if dr * dr + dc * dc <= 36),
                        key=lambda c: ((c[0] - ar) ** 2 + (c[1] - ac) ** 2, c))
                    cell = next((c for c in candidates if 0 <= c[0] < cell_width
                                 and 0 <= c[1] < cell_width
                                 and c not in reserved and c not in overflow), None)
                    if cell is None:
                        warnings.append(f"tile {key}: no free cell within six cells for object {r.obj_id}; dropped")
                        continue
                    overflow.add(cell)
                    anchored = False
                else:
                    used.add(free)
                    cell, anchored = (ar - 1 + free[0], ac - 1 + free[1]), False
            x, y = cell_center_world(cell[0], cell[1], side)
            pid = terrain_part_id(cell[0], cell[1], cell_width)
            # The record has no rotation field: MC1 has one object id per direction of a gate or a blast wall.
            turn = float(stand_ins.get("object_rotation", {}).get(str(r.obj_id), 0))
            placements.append(Placement(r.obj_id, objects[r.obj_id], cell, x, y, turn, r.damage, 0, pid, anchored))
            if anchored:
                anchors[key] = Anchor(block, vertex, cell, pid, r.obj_id, x, y)

    fallback = stand_ins.get("anchor_fallback_type")
    for key in sorted(referenced):
        a = anchors.get(key)
        if a is None:
            # No object at the tile: the script asks about an empty cell. Keep the cell's part id (the engine
            # finds no object there, as MC1 did) so the module still compiles, and report it.
            block, vertex = key
            ar, ac = anchor_cell(*vertex_of(block, vertex, bps))
            x, y = cell_center_world(ar, ac, side)
            anchors[key] = Anchor(block, vertex, (ar, ac), terrain_part_id(ar, ac, cell_width), -1, x, y)
            warnings.append(f"dangling anchor {key}: no object at the tile")
            continue
        if _class_of(stand_ins, a.mc1_id) not in ANCHOR_CLASSES:
            if fallback is None:
                raise ConvertError(
                    f"anchor {key}: winner object {a.mc1_id} has class {_class_of(stand_ins, a.mc1_id)}, "
                    f"not a building or turret")
            # an objective on a prop (lamp post): make it a destructible building so it can be met
            warnings.append(f"anchor {key}: prop {a.mc1_id} replaced by building type {fallback}")
            for i, p in enumerate(placements):
                if p.mc1_id == a.mc1_id and p.cell == a.cell:
                    placements[i] = replace(p, mc2_type=fallback)
    return placements, anchors, warnings


# Pieces of the MC2 catalog (object2.pak ids). A wall piece spans three cells: at rotation 0 from its own cell's centre one cell
# north and two cells south, at 90 one cell west and two cells east. A fence piece spans only the one cell north or west.
WALL_TYPES = ((tiles.TALL_WALL, 26), (tiles.LOW_WALL, 154), (tiles.FENCE, 442))   # heavy, medium, razor wire
TENT = 228
FOREST_TYPES = (302, 303, 311, 302, 313, 303)      # oaks and maples
BURNT_TYPES = (305, 306, 307)
MAX_FOREST_TREES = 6000                            # per map; the largest stock map has 4700 objects in all
_TREE_ORDER = ((0, 1), (2, 0), (1, 2), (2, 2), (0, 0), (1, 1), (0, 2), (1, 0), (2, 1))


def _piece(mc1_id: int, mc2_type: int, cell: tuple[int, int], side: int, rotation: float) -> Placement:
    x, y = cell_center_world(*cell, side)
    return Placement(mc1_id, mc2_type, cell, x, y, rotation, 0, 0, terrain_part_id(*cell, 3 * side), False)


def walls(elv, dat, art, taken: set[tuple[int, int]]) -> list[Placement]:
    """MC1's wall and fence overlays: one MC2 wall piece (three fence pieces) between the centres of two joined tiles."""
    side, out = dat.width, []
    kind = [next((t for ids, t in WALL_TYPES if v.overlay in ids), None) if d.cls else None
            for v, d in zip(elv.vertices, dat.vertices)]
    arms = {v.overlay: art.arms(v.overlay) for v, k in zip(elv.vertices, kind) if k}
    for i, k in enumerate(kind):
        for dr, dc in ((0, 1), (1, 0)):
            r, c = i // side, i % side
            j = i + dr * side + dc
            if not k or r + dr >= side or c + dc >= side or not kind[j]:
                continue
            if not (arms[elv.vertices[i].overlay][(dr, dc)] and arms[elv.vertices[j].overlay][(-dr, -dc)]):
                continue
            t = k if k == kind[j] or k != 26 else kind[j]
            for step in ((2,) if t != 442 else (2, 3, 4)):
                cell = (3 * r + 1 + dr * (step - 1), 3 * c + 1 + dc * (step - 1))
                if cell not in taken:
                    taken.add(cell)
                    out.append(_piece(elv.vertices[i].overlay, t, cell, side, 90.0 if dc else 0.0))
    return out


def off_the_walls(placements: list[Placement], pieces: list[Placement], taken: set[tuple[int, int]],
                  keep: set[tuple[int, int]], side: int) -> list[Placement]:
    """MC1's tents and huts are smaller than MC2's: move those that touch a wall to the nearest cell one clear of it.
    ``keep``: cells the scripts name."""
    line, out = {p.cell for p in pieces}, []
    taken |= {p.cell for p in placements}
    near = [(dr, dc) for dr in (-1, 0, 1) for dc in (-1, 0, 1)]
    steps = sorted(((dr, dc) for dr in range(-3, 4) for dc in range(-3, 4)), key=lambda s: (s[0] ** 2 + s[1] ** 2, s))
    for p in placements:
        r, c = p.cell
        if p.mc2_type == TENT and p.cell not in keep and any((r + a, c + b) in line for a, b in near):
            cell = next(((r + dr, c + dc) for dr, dc in steps
                         if 0 <= r + dr < 3 * side and 0 <= c + dc < 3 * side and (r + dr, c + dc) not in taken
                         and not any((r + dr + a, c + dc + b) in line for a, b in near)), None)
            if cell:
                taken.add(cell)
                x, y = cell_center_world(*cell, side)
                p = replace(p, cell=cell, x=x, y=y, part_id=terrain_part_id(*cell, 3 * side), anchored=False)
        out.append(p)
    return out


def forest(elv, dat, art, taken: set[tuple[int, int]], keep_clear: list[tuple[int, int]]) -> list[Placement]:
    """Trees on MC1's forest overlay (dead trees on the burnt one), only on cells the sprite covers and nothing else stands on.
    ``keep_clear``: cells of the units' starts."""
    side, out = dat.width, []
    clear = {(r + dr, c + dc) for r, c in keep_clear for dr in (-1, 0, 1) for dc in (-1, 0, 1)}
    wood = [(i, v.overlay) for i, (v, d) in enumerate(zip(elv.vertices, dat.vertices))
            if d.cls and v.overlay in tiles.FOREST | tiles.BURNT]
    per_tile = min(3.0, MAX_FOREST_TREES / max(len(wood), 1))
    cover = {o: art.canopy(o if o in tiles.FOREST else o - 4 if o < 3400 else o - 8) for _i, o in wood}
    for i, o in wood:
        r, c = i // side, i % side
        dice = (r * 73856093 ^ c * 19349663) & 0xFFFF
        want = int(per_tile * (1 if o in tiles.FOREST else 0.5) * sum(cover[o]) / 9 + (dice % 997) / 997)
        types = FOREST_TYPES if o in tiles.FOREST else BURNT_TYPES
        for k in range(9):
            if want <= 0:
                break
            dr, dc = _TREE_ORDER[(k + dice) % 9]
            cell = (3 * r + dr, 3 * c + dc)
            if not cover[o][dr * 3 + dc] or cell in taken or cell in clear:
                continue
            taken.add(cell)
            want -= 1
            out.append(_piece(o, types[(dice // 7 + k) % len(types)], cell, side, float((dice // 11 + 5 * k) % 8 * 45 - 180)))
    return out
