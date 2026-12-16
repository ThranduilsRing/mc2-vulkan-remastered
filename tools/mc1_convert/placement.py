"""MC1 object records -> MC2 object placements plus the anchor manifest (T17)."""

from __future__ import annotations

from collections.abc import Mapping, Sequence
from dataclasses import dataclass, replace

from .errors import ConvertError
from .geom import anchor_cell, cell_center_world, terrain_part_id, vertex_of
from .obj import ObjRecord
from .manifest import CompatibilityIssue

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
                    warnings.append(f"tile {key}: no free cell for object {r.obj_id}; dropped")
                    continue
                used.add(free)
                cell, anchored = (ar - 1 + free[0], ac - 1 + free[1]), False
            x, y = cell_center_world(cell[0], cell[1], side)
            pid = terrain_part_id(cell[0], cell[1], cell_width)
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


def validate_required_anchors(
    anchors: Mapping[tuple[int, int], Anchor],
    placements: Sequence[Placement],
    required: Mapping[tuple[int, int], frozenset[str]],
    capabilities: Mapping[int, frozenset[str]],
    *,
    empty_exceptions: Mapping[tuple[int, int], str],
) -> list[CompatibilityIssue]:
    """Reserve anchor validation against target-type capabilities.

    Required capabilities include capture/destruction semantics. Empty-anchor
    exceptions map source coordinates to reviewed reasons, never blanket skips.
    """
    # TODO(MC1-12): Reject missing or unsuitable anchors except reviewed emptiness.
    raise NotImplementedError("MC1-12")
