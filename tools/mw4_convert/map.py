"""The MW4 height lattice as an MC2 map: axes, movement cells and how much of it a mech can reach (S3).

Contract: MW4-PORT-PLAN-1221 section 5.1 (heights.py writes the lattice). MW4 is right-handed with
X right, Y up, Z towards the viewer; MC2 has x east, y north, z up and vertex row 0 in the north.
So x = X and y = -Z: lattice [iz, ix] is MC2 vertex [row, col] with no flip, vertex (row, col)
sits at x = (col - N/2) * 128, y = (N/2 - row) * 128 world units.

The only slope limit on movement is the one written here into the MOVE cells: the stock editor's
cliff rule (editor/EditorData_save.cpp:181, CliffTerrainAngle 45 degrees). The engine reads the
cells and does not test the slope again while a mech walks.
"""
from collections import deque

import numpy as np

from . import heights as hts

CELLS = 3  # MC2 movement cells per vertex step
CELL_WU = hts.SPACING / CELLS
CLIFF_DEG = 45.0
CLIFF_RISE = hts.SPACING * float(np.sin(np.radians(CLIFF_DEG)))  # editor/EditorData_save.cpp:181
BLOCKED, OPEN, BORDER = 2, 0x402, 0x200
PASSABLE = 0x400  # the bit of OPEN the game reads (tools/mission_codec PASSABLE)
SLOPE_LIMIT = ("editor cliff rule: a quad is blocked when a step the editor tests rises more than %.1f wu "
               "(%.1f m, 128 wu * sin %g deg; editor/EditorData_save.cpp:172-207)" % (
                   CLIFF_RISE, CLIFF_RISE / hts.UNITS_PER_M, CLIFF_DEG))


def mw4_to_mc2(x_m, z_m):
    """MC2 world units (x, y) of an MW4 ground point in metres."""
    return x_m * hts.UNITS_PER_M, -z_m * hts.UNITS_PER_M


def vertex_world(row, col, n):
    """MC2 world units (x, y) of lattice vertex [row, col]."""
    return (col - n // 2) * hts.SPACING, (n // 2 - row) * hts.SPACING


def cell_world(r, c, n):
    return (c + 0.5 - n * CELLS / 2) * CELL_WU, (n * CELLS / 2 - r - 0.5) * CELL_WU


def _quad_rise(heights):
    """The steepest step the editor tests in each quad (editor/EditorData_save.cpp:172-207, i = row, j = col).
    With row + col even it tests the three steps from the top-left vertex; else the two edges from the top-left
    and the two steps from the bottom-left vertex. Other steps of the quad are tested by its neighbours or not at all."""
    h = heights.astype(np.float64)
    a, b, c, d = h[:-1, :-1], h[:-1, 1:], h[1:, 1:], h[1:, :-1]  # elv0, elv3, elv2, elv1
    from_a = np.max(np.abs([a - c, a - d, a - b]), axis=0)
    from_d = np.max(np.abs([a - d, a - b, d - c, d - b]), axis=0)
    r, k = np.indices(a.shape)
    return np.where((r & 1) == (k & 1), from_a, from_d)


def _inside_quads(inside):
    return inside[:-1, :-1] & inside[:-1, 1:] & inside[1:, 1:] & inside[1:, :-1]


def _cells(quads):
    """bool [n, n] per vertex quad (last row and column unused) -> [3n, 3n] per cell."""
    return np.kron(quads, np.ones((CELLS, CELLS), bool))


def cell_flags(heights, inside):
    """uint32 [3n, 3n] MC2 movement flags. A quad is blocked when a step the stock editor tests is steeper
    than its cliff rule (_quad_rise), or when it is not fully inside the MW4 map."""
    n = heights.shape[0]
    ok = np.zeros((n, n), bool)
    ok[:-1, :-1] = _inside_quads(inside) & (_quad_rise(heights) <= CLIFF_RISE)
    flags = np.where(_cells(ok), OPEN, BLOCKED).astype("<u4")
    flags[[0, -1], :] = BLOCKED | BORDER
    flags[:, [0, -1]] = BLOCKED | BORDER
    return flags


def regions(open_cells):
    """(labels int32 with 0 = blocked, sizes list) of 4-connected open regions."""
    lab = np.zeros(open_cells.shape, np.int32)
    sizes = [0]
    h, w = open_cells.shape
    for r0, c0 in zip(*np.nonzero(open_cells)):
        if lab[r0, c0]:
            continue
        k = len(sizes)
        lab[r0, c0] = k
        q, size = deque([(r0, c0)]), 0
        while q:
            r, c = q.popleft()
            size += 1
            for rr, cc in ((r - 1, c), (r + 1, c), (r, c - 1), (r, c + 1)):
                if 0 <= rr < h and 0 <= cc < w and open_cells[rr, cc] and not lab[rr, cc]:
                    lab[rr, cc] = k
                    q.append((rr, cc))
        sizes.append(size)
    return lab, sizes


def level_cells(heights, rise=8.0):
    """bool [3n, 3n]: cells whose quad and all quads around it stay within `rise` world units."""
    n = heights.shape[0]
    ok = np.zeros((n, n), bool)
    w = np.lib.stride_tricks.sliding_window_view(heights, (4, 4))
    ok[1:n - 2, 1:n - 2] = np.ptp(w, axis=(2, 3)) <= rise
    return _cells(ok)


def passability(heights, inside, flags):
    """Shares of the cells inside the MW4 map: passable, largest connected area, blocked by slope,
    and passable but cut off from the largest area (what steep stands would trap)."""
    n = heights.shape[0]
    quads = np.zeros((n, n), bool)
    quads[:-1, :-1] = _inside_quads(inside)
    inner_cells = _cells(quads)
    inner = int(inner_cells.sum())
    if not inner:
        raise ValueError("no cell inside the map")
    open_cells = (flags & PASSABLE) != 0
    _, sizes = regions(open_cells)
    steep = np.zeros((n, n), bool)
    steep[:-1, :-1] = quads[:-1, :-1] & (_quad_rise(heights) > CLIFF_RISE)
    largest = max(sizes)
    cut_off = int(open_cells.sum()) - largest
    share = lambda k: round(k / inner, 4)  # noqa: E731
    return {"inside_cells": inner, "passable_share": share(int(open_cells.sum())),
            "largest_region_share": share(largest), "regions": len(sizes) - 1,
            "slope_blocked_share": share(int(_cells(steep).sum())), "cut_off_share": share(cut_off),
            "slope_limit": SLOPE_LIMIT,
            "trapped_by": SLOPE_LIMIT if cut_off else "nothing: every passable cell joins the largest area"}


def landmark(raster):
    """The highest vertex inside the map, in MW4 metres and in MC2 world units: one point that is not
    symmetric, to find in a picture of the converted map."""
    h = np.where(raster.inside, raster.heights, -np.inf)
    row, col = (int(i) for i in np.unravel_index(np.argmax(h), h.shape))
    step_m = hts.SPACING / hts.UNITS_PER_M
    x_m, z_m = (col - raster.n // 2) * step_m, (row - raster.n // 2) * step_m
    return {"vertex": [row, col], "mw4_xz_m": [x_m, z_m], "height_m": float(h[row, col]) / hts.UNITS_PER_M,
            "mc2_xy_wu": list(vertex_world(row, col, raster.n))}
