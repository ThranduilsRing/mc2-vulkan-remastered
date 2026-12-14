"""Geometry helpers for converting MC1 maps to MC2.

An MC1 map is ``side`` vertices square, organised as blocks of
20x20 vertices.  MC2 has 3x3 cells per tile (vertex), so the MC2
cell grid is ``3 * side`` cells square.  World coordinates run from
``-64 * side`` to ``+64 * side`` in both axes, with ``x`` increasing
eastwards and ``y`` increasing northwards.
"""

from __future__ import annotations

import math

from .errors import ConvertError

CELL_WU = 128.0 / 3.0
TILE_WU = 128.0
PART_ID_BASE = 4096

__all__ = [
    "CELL_WU",
    "TILE_WU",
    "PART_ID_BASE",
    "ConvertError",
    "part_stride",
    "vertex_of",
    "anchor_cell",
    "terrain_part_id",
    "cell_center_world",
    "world_to_cell",
    "world_to_vertex",
]


def _require_non_negative(name: str, value: int) -> None:
    if value < 0:
        raise ConvertError(f"{name} must be non-negative, got {value!r}")


def _require_positive(name: str, value: int) -> None:
    if value <= 0:
        raise ConvertError(f"{name} must be positive, got {value!r}")


def part_stride(map_cell_width: int) -> int:
    """Return the row stride used by MC2 terrain part ids."""
    _require_non_negative("map_cell_width", map_cell_width)
    return max(map_cell_width, 720)


def vertex_of(block: int, vertex: int, blocks_per_side: int) -> tuple[int, int]:
    """Return ``(row, col)`` for an MC1 ``(block, vertex)`` pair.

    Blocks are 20x20 vertices and are arranged row-major, with
    ``blocks_per_side`` blocks along each edge of the map.
    """
    _require_non_negative("block", block)
    _require_non_negative("vertex", vertex)
    _require_positive("blocks_per_side", blocks_per_side)
    if vertex >= 400:
        raise ConvertError(f"vertex must be < 400, got {vertex!r}")
    if block >= blocks_per_side * blocks_per_side:
        raise ConvertError(
            f"block must be < {blocks_per_side * blocks_per_side}, got {block!r}"
        )
    row = 20 * (block // blocks_per_side) + vertex // 20
    col = 20 * (block % blocks_per_side) + vertex % 20
    return (row, col)


def anchor_cell(row: int, col: int) -> tuple[int, int]:
    """Return the MC2 anchor cell ``(cell_row, cell_col)`` of a vertex.

    With 3x3 cells per tile, the centre cell of vertex ``(row, col)``
    is ``(3 * row + 1, 3 * col + 1)``.
    """
    _require_non_negative("row", row)
    _require_non_negative("col", col)
    return (3 * row + 1, 3 * col + 1)


def terrain_part_id(cell_row: int, cell_col: int, map_cell_width: int) -> int:
    """Return the MC2 terrain part id for ``(cell_row, cell_col)``."""
    _require_non_negative("cell_row", cell_row)
    _require_non_negative("cell_col", cell_col)
    _require_non_negative("map_cell_width", map_cell_width)
    return PART_ID_BASE + cell_row * part_stride(map_cell_width) + cell_col


def cell_center_world(
    cell_row: int, cell_col: int, side_vertices: int
) -> tuple[float, float]:
    """Return the world-space centre ``(x, y)`` of an MC2 cell."""
    _require_non_negative("cell_row", cell_row)
    _require_non_negative("cell_col", cell_col)
    _require_positive("side_vertices", side_vertices)
    x = -64 * side_vertices + (cell_col + 0.5) * CELL_WU
    y = 64 * side_vertices - (cell_row + 0.5) * CELL_WU
    return (x, y)


def world_to_cell(x: float, y: float, side_vertices: int) -> tuple[int, int]:
    """Return ``(row, col)`` of the MC2 cell containing ``(x, y)``."""
    _require_positive("side_vertices", side_vertices)
    col = math.floor((x + 64 * side_vertices) * 3 / 128)
    row = math.floor((64 * side_vertices - y) * 3 / 128)
    return (row, col)


def world_to_vertex(x: float, y: float, side_vertices: int) -> tuple[int, int]:
    """Return ``(row, col)`` of the MC1 vertex containing ``(x, y)``."""
    _require_positive("side_vertices", side_vertices)
    col = math.floor((x + 64 * side_vertices) / TILE_WU)
    row = math.floor((64 * side_vertices - y) / TILE_WU)
    return (row, col)
