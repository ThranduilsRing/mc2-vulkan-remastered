"""Rasterise MW4 terrain tiles onto the plan's lattice (MW4-PORT-PLAN-1221 section 5.1).

Lattice: vertices 128 world units apart, 5.01 world units per metre, N = smallest multiple
of 20 with (N-1)*128 >= side_m*5.01. Vertex i sits at (i - N/2)*128 world units from the
map centre. Heights are world units (MW4 metres * 5.01), top surface wins, the border
outside the map repeats the nearest inside height. Axes stay MW4's: array [iz, ix],
x = MW4 X, z = MW4 Z, Y up. The MW4-to-MC2 swizzle is S3's job.
"""
import math
import re
from dataclasses import dataclass

import numpy as np

from .erf import parse_terrain_tile
from .vbd import Encrypted

UNITS_PER_M = 5.01
SPACING = 128.0
AXES = "heights[iz, ix]; x = MW4 X, z = MW4 Z, Y up; world units = metres * 5.01"


class HeightsError(ValueError):
    pass


def lattice_n(side_m):
    n = 20
    while (n - 1) * SPACING < side_m * UNITS_PER_M:
        n += 20
    return n


@dataclass
class Raster:
    n: int
    side_m: float
    origin: float  # world units of vertex 0 on both axes
    spacing: float
    units_per_m: float
    heights: np.ndarray  # float32 [n, n], world units
    inside: np.ndarray  # bool [n, n]
    holes: int
    area_ratio: float
    err_median_m: float
    err_p95_m: float
    err_max_m: float
    triangles: int


def collect_triangles(tiles):
    """tiles: list of Terrain. Returns float64 [T,3,3] triangles (x, y, z in metres)."""
    out = []
    for t in tiles:
        for p in t.shapes:
            v = np.asarray(p.verts, np.float64).reshape(-1, 3)
            idx = np.frombuffer(p.indices, np.uint8).reshape(-1, 3)
            out.append(v[idx])
    if not out:
        raise HeightsError("no triangles")
    return np.concatenate(out)


def rasterise(tris):
    allv = tris.reshape(-1, 3)
    lo, hi = allv.min(0), allv.max(0)
    side = float(max(hi[0] - lo[0], hi[2] - lo[2]))
    if abs((hi[0] + lo[0]) / 2) > 1 or abs((hi[2] + lo[2]) / 2) > 1 or abs((hi[0] - lo[0]) - (hi[2] - lo[2])) > 1:
        raise HeightsError("map is not a centred square: x %r z %r" % ((lo[0], hi[0]), (lo[2], hi[2])))
    n = lattice_n(side)
    origin = -(n // 2) * SPACING
    step_m = SPACING / UNITS_PER_M
    coords = (np.arange(n) - n // 2) * step_m  # metres
    half = side / 2
    eps = 1e-9
    inside_1d = (coords >= -half - 1e-6) & (coords <= half + 1e-6)
    inside = inside_1d[:, None] & inside_1d[None, :]
    best = np.full((n, n), -np.inf)
    for t in tris:
        x0, x1, x2 = t[:, 0]
        z0, z1, z2 = t[:, 2]
        den = (z1 - z2) * (x0 - x2) + (x2 - x1) * (z0 - z2)
        if abs(den) < 1e-12:
            continue
        i0 = max(int(math.floor(min(x0, x1, x2) / step_m)) + n // 2, 0)
        i1 = min(int(math.ceil(max(x0, x1, x2) / step_m)) + n // 2, n - 1)
        j0 = max(int(math.floor(min(z0, z1, z2) / step_m)) + n // 2, 0)
        j1 = min(int(math.ceil(max(z0, z1, z2) / step_m)) + n // 2, n - 1)
        if i1 < i0 or j1 < j0:
            continue
        xs = coords[i0:i1 + 1][None, :]
        zs = coords[j0:j1 + 1][:, None]
        a = ((z1 - z2) * (xs - x2) + (x2 - x1) * (zs - z2)) / den
        b = ((z2 - z0) * (xs - x2) + (x0 - x2) * (zs - z2)) / den
        c = 1.0 - a - b
        ok = (a >= -eps) & (b >= -eps) & (c >= -eps)
        if not ok.any():
            continue
        y = a * t[0, 1] + b * t[1, 1] + c * t[2, 1]
        sub = best[j0:j1 + 1, i0:i1 + 1]
        np.maximum(sub, np.where(ok, y, -np.inf), out=sub)
    holes = int(((best == -np.inf) & inside).sum())
    lo_i = int(np.argmax(inside_1d))
    hi_i = n - 1 - int(np.argmax(inside_1d[::-1]))
    heights = np.where(best == -np.inf, 0.0, best * UNITS_PER_M)
    # border repeats the nearest inside height; an inside hole stays 0 and is counted
    ci = np.clip(np.arange(n), lo_i, hi_i)
    heights = heights[np.ix_(ci, ci)]
    # area ratio (projected XZ area of all triangles over the map area)
    e1 = tris[:, 1, [0, 2]] - tris[:, 0, [0, 2]]
    e2 = tris[:, 2, [0, 2]] - tris[:, 0, [0, 2]]
    area = 0.5 * np.abs(e1[:, 0] * e2[:, 1] - e1[:, 1] * e2[:, 0]).sum()
    ratio = float(area / (side * side))
    # height error: bilinear lattice sample (metres) vs mesh vertex y, vertices inside the map
    vx = (allv[:, 0] / step_m) + n // 2
    vz = (allv[:, 2] / step_m) + n // 2
    ix = np.clip(np.floor(vx).astype(int), 0, n - 2)
    iz = np.clip(np.floor(vz).astype(int), 0, n - 2)
    fx = np.clip(vx - ix, 0, 1)
    fz = np.clip(vz - iz, 0, 1)
    h = heights / UNITS_PER_M
    s = (h[iz, ix] * (1 - fx) * (1 - fz) + h[iz, ix + 1] * fx * (1 - fz)
         + h[iz + 1, ix] * (1 - fx) * fz + h[iz + 1, ix + 1] * fx * fz)
    err = np.abs(s - allv[:, 1])
    return Raster(n, side, origin, SPACING, UNITS_PER_M, heights.astype(np.float32), inside, holes, ratio,
                  float(np.median(err)), float(np.percentile(err, 95)), float(err.max()), len(tris))


def read_map_tiles(vbd, mapname):
    """Terrain tiles of one map archive (every `<A-D><A-D>.erf` under maps/<map>/).
    An Encrypted entry raises (no map has one)."""
    sep = re.escape(chr(92))
    pat = re.compile("maps" + sep + re.escape(mapname.lower()) + sep + "[a-d][a-d][.]erf")
    names = sorted(e.name for e in vbd.entries if pat.fullmatch(e.name.lower()))
    if not names:
        raise HeightsError("no terrain tiles")
    tiles = []
    for key in names:
        data = vbd.read(key)
        if isinstance(data, Encrypted):
            raise HeightsError("encrypted tile")
        tiles.append(parse_terrain_tile(data))
    return tiles


def save(path, r):
    np.savez_compressed(
        path, heights=r.heights, inside=r.inside, n=r.n, side_m=r.side_m, origin=r.origin,
        spacing=r.spacing, units_per_m=r.units_per_m, axes=np.array(AXES),
        holes=r.holes, area_ratio=r.area_ratio, err_median_m=r.err_median_m)


def load(path):
    z = np.load(path, allow_pickle=False)
    return {k: z[k] for k in z.files}


def vertex_world(i, meta):
    """World-unit coordinate of lattice index i (same on both axes)."""
    return float(meta["origin"]) + i * float(meta["spacing"])
