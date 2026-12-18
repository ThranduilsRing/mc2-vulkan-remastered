"""MC1 object records -> MC2 object placements plus the anchor manifest (T17)."""

from __future__ import annotations

from dataclasses import dataclass, replace

from .errors import ConvertError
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
        recs = sorted(by_vertex[key], key=lambda r: class_rank.get(_class_of(stand_ins, r.obj_id), 99))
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
            # <hhhHBBB has no identified rotation field; do not reinterpret the
            # unknown byte as an angle. Pixel scale remains uncalibrated.
            placements.append(Placement(r.obj_id, objects[r.obj_id], cell, x, y, 0.0, r.damage, 0, pid, anchored))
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
