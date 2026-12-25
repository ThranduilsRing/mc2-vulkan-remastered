"""The ground a stand-in building covers, the way the game's own editor works it out (BldgAppearance::calcCellsCovered).

Every vertex of the standing model that is 1 unit or more above the ground, apart from nodes named _PAB..., is turned by the object's
rotation and put on the cell grid; the cells between those vertices belong to the building too. A mission file closes these cells in
its movement map; the game does not work it out again for a plain building (only walls, gates and bridges keep a list).
"""

from __future__ import annotations

import math
import struct
from functools import lru_cache

from .geom import CELL_WU, world_to_cell

NODE_ID = 25
HIGH = 1.0


def vertices(raw: bytes) -> list[tuple[float, float, float]]:
    """Every counted vertex of a compiled shape as (x, y, height) in the game's world axes, before the object's rotation."""
    magic, nodes, textures = struct.unpack_from("<III", raw)
    pos = 12 + textures * 268
    parsed = []
    for _ in range(nodes):
        kind, pos = struct.unpack_from("<I", raw, pos)[0], pos + 4
        verts = []
        if kind == 1:
            for size in (28, 56, 12):
                count, pos = struct.unpack_from("<I", raw, pos)[0], pos + 4
                if size == 28:
                    verts = [struct.unpack_from("<3f", raw, pos + i * 28) for i in range(count)]
                pos += count * size
        centre = struct.unpack_from("<3f", raw, pos)
        rel = struct.unpack_from("<3f", raw, pos + 12)
        ident = raw[pos + 24:pos + 24 + NODE_ID].split(b"\0")[0].decode("latin-1")
        parent = raw[pos + 24 + NODE_ID:pos + 24 + 2 * NODE_ID].split(b"\0")[0]
        pos += 24 + 2 * NODE_ID
        parsed.append((verts, centre, rel, ident, parent))
    root = (0.0, 0.0, 0.0)
    for _v, c, _r, _i, p in parsed:
        if not p:
            root = c
    out = []
    for verts, _c, rel, ident, _p in parsed:
        if ident[:4].lower() == "_pab":
            continue
        for x, y, z in verts:
            out.append((-(x + rel[0] + root[0]), z + rel[2] + root[2], y + rel[1] + root[1]))
    return out


def _hull(points: list[tuple[float, float]]) -> list[tuple[float, float]]:
    pts = sorted(set(points))
    if len(pts) < 3:
        return pts

    def chain(seq):
        h = []
        for p in seq:
            while len(h) >= 2 and (h[-1][0] - h[-2][0]) * (p[1] - h[-2][1]) - (h[-1][1] - h[-2][1]) * (p[0] - h[-2][0]) <= 0:
                h.pop()
            h.append(p)
        return h
    lo, up = chain(pts), chain(reversed(pts))
    return lo[:-1] + up[:-1]


def cells_of(verts: list[tuple[float, float, float]], x: float, y: float, rotation: float, side: int) -> set[tuple[int, int]]:
    """The cells under a model placed at world (x, y) and turned ``rotation`` degrees: the cells of its high vertices and every cell
    whose centre lies inside the hull of those vertices."""
    a = math.radians(-rotation)
    s, c = math.sin(a), math.cos(a)
    world = []
    for vx, vy, vh in verts:
        if vh >= HIGH:
            world.append((x + vx * c + vy * s, y + vy * c - vx * s))
    if not world:
        return set()
    out = {world_to_cell(px, py, side) for px, py in world}
    hull = _hull(world)
    if len(hull) >= 3:
        rows = [world_to_cell(px, py, side)[0] for px, py in hull]
        cols = [world_to_cell(px, py, side)[1] for px, py in hull]
        for r in range(min(rows), max(rows) + 1):
            for col in range(min(cols), max(cols) + 1):
                cx = -64 * side + (col + 0.5) * CELL_WU
                cy = 64 * side - (r + 0.5) * CELL_WU
                if all((hull[(i + 1) % len(hull)][0] - hull[i][0]) * (cy - hull[i][1])
                       - (hull[(i + 1) % len(hull)][1] - hull[i][1]) * (cx - hull[i][0]) >= 0 for i in range(len(hull))):
                    out.add((r, col))
    return out


class Footprints:
    """Footprint of each MC2 object type id from a game install (object2.pak, the appearance's ini and compiled .tgl)."""

    def __init__(self, install) -> None:
        self.install = install
        self._raw, _ = install.read("data/objects/object2.pak")

    @lru_cache(maxsize=None)
    def model(self, mc2_type: int) -> list[tuple[float, float, float]] | None:
        from tools.mission_codec import fit_sections, packet
        sec = fit_sections(packet(self._raw, mc2_type))
        app = str(sec.get("objecttype", {}).get("appearancename", "")).strip().lower()
        if not app:
            return None
        ini = f"data/tgl/{app}.ini"
        named = fit_sections(self.install.read(ini)[0]).get("tgldata", {}).get("filename0") if self.install.has(ini) else None
        app = str(named or app).strip().lower()
        name = f"data/tgl/{app}.tgl"
        return vertices(self.install.read(name)[0]) if self.install.has(name) else None

    def cells(self, mc2_type: int, x: float, y: float, rotation: float, side: int) -> set[tuple[int, int]]:
        verts = self.model(mc2_type)
        return cells_of(verts, x, y, rotation, side) if verts else set()
