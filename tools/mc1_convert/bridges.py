"""MC1's bridges as MC2 bridge objects: one per tile, as in the stock missions. The ground under a standing one is open and closes when it falls."""

from __future__ import annotations

from dataclasses import dataclass

from .move import OPEN
from .placement import Placement, _piece

BRIDGE = 607                                    # MC2's destroyable bridge (code/bldng.cpp BRIDGE_OBJECT_TYPE_ID)
NS, EW, NS_BROKEN, EW_BROKEN = 644, 645, 709, 710      # MC2 overlay handles: Bridge and BridgeDAM, straight pieces
# MC1 overlay type -> (runs north-south, still standing). Rail bridges carry the same deck.
KINDS = {37: (True, True), 38: (True, False), 39: (False, True), 40: (False, False), 55: (True, True), 57: (False, True)}


@dataclass(frozen=True)
class Span:
    row: int
    col: int
    along_rows: bool
    standing: bool

    @property
    def cell(self) -> tuple[int, int]:
        return 3 * self.row + 1, 3 * self.col + 1

    @property
    def handle(self) -> int:
        return (NS if self.along_rows else EW) if self.standing else (NS_BROKEN if self.along_rows else EW_BROKEN)


def find(dat) -> list[Span]:
    out = []
    for i, v in enumerate(dat.vertices):
        kind = KINDS.get(v.overlay_type & 0x3FFF) if v.cls else None
        if kind:
            out.append(Span(*divmod(i, dat.width), *kind))
    return out


def level(heights: list[float], side: int, spans: list[Span], plane: float | None) -> None:
    """Carry each deck straight from bank to bank: MC1 draws it over the gorge, here it lies on the ground as in MC2's missions.
    A bank under water (the open end of a broken bridge) counts as high as the other one."""
    for along in (True, False):
        tiles = {(s.row, s.col) if along else (s.col, s.row) for s in spans if s.along_rows == along}   # (along, across)
        at = lambda a, x: a * side + x if along else x * side + a
        new: dict[int, list[float]] = {}
        for a, x in sorted(tiles):
            if (a - 1, x) in tiles:
                continue
            end = a
            while (end, x) in tiles:
                end += 1
            if end >= side or x + 1 >= side:
                continue
            for line in (x, x + 1):
                h0, h1 = heights[at(a, line)], heights[at(end, line)]
                if plane is not None and (h0 < plane) != (h1 < plane):
                    h0 = h1 = max(h0, h1)
                for k in range(a + 1, end):
                    new.setdefault(at(k, line), []).append(h0 + (h1 - h0) * (k - a) / (end - a))
        for i, h in new.items():
            heights[i] = max(heights[i], sum(h) / len(h))


def carve(heights: list[float], ground: list[float], water: list[bool]) -> int:
    """Undo level() under the decks over MC1's water: a vertex the levelling lifted that MC1 has under water goes back to the ground it had,
    below the surface. The deck keeps its height (deck_height is read before) and the movement map does not look at heights."""
    n = 0
    for i, (h, g) in enumerate(zip(heights, ground)):
        if h != g and water[i]:
            heights[i] = g
            n += 1
    return n


def deck_height(heights: list[float], side: int, s: Span) -> float:
    r, c = min(s.row, side - 2), min(s.col, side - 2)
    return sum(heights[(r + dr) * side + c + dc] for dr in (0, 1) for dc in (0, 1)) / 4


def place(spans: list[Span], side: int, taken: set[tuple[int, int]]) -> dict[Span, Placement]:
    """The bridge objects, on tiles whose middle nothing else stands on. Damage 1 = the engine puts it there destroyed."""
    out = {}
    for s in spans:
        if s.cell not in taken:
            taken.add(s.cell)
            p = _piece(-BRIDGE, BRIDGE, s.cell, side, 90.0 if s.along_rows else 0.0)
            out[s] = p if s.standing else Placement(p.mc1_id, p.mc2_type, p.cell, p.x, p.y, p.rotation, 1, 0, p.part_id, False)
    return out


def special_areas(flags, spans) -> list[tuple[tuple[int, int], list[tuple[int, int]]]]:
    """[(the object's cell, the open cells it carries)] of the standing bridges."""
    out = []
    for s in spans:
        cells = [(3 * s.row + a, 3 * s.col + b) for a in range(3) for b in range(3) if flags[3 * s.row + a, 3 * s.col + b] & OPEN]
        if s.standing and cells:
            out.append((s.cell, cells))
    return out
