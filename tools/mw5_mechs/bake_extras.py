#!/usr/bin/env python3
"""Bake MW5 weathering that the cooked material graph hides: grime/rust streaks along world-down, curvature edge wear,
macro colour variation and projected decals from the shared mech decal atlas. Works in the pack GLB's UV space
(rest pose, Y up, +X forward) on the images bake_material.py wrote.

  edge_wear(img, cov)       -> float [0,1] convex-edge mask in UV space (feeds the bake's scratch channel)
  weather(glb, alb, orm)    -> streaks (dark grime + rust) and macro variation applied to uint8 alb/orm arrays
  decals(glb, alb, orm, d)  -> projected decals from an atlas, d = list of placements (see DECALS)
"""
import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
import console_child  # noqa: E402
from build_glb import read_accessor  # noqa: E402
from sockets import load_glb  # noqa: E402

SIZE = 2048


def body_triangles(glb, weapons=False):
    """(pos, normal, uv, tris) of every hull part that samples the atlas 1:1 (not weapons, not the glass tile)."""
    doc, buf = load_glb(glb)
    out = []
    for m in doc["meshes"]:
        if m["name"].startswith("wp") != weapons or m["name"] == "cockpit_glass":
            continue
        for pr in m["primitives"]:
            a = pr["attributes"]
            out.append(tuple(read_accessor(doc, buf, a[k]).astype(np.float64) for k in ("POSITION", "NORMAL", "TEXCOORD_0"))
                       + (read_accessor(doc, buf, pr["indices"]).astype(np.int64).reshape(-1, 3),))
    return out


def _texels(parts, size):
    """Blocks of the texel centres the triangles cover, in triangle order: part index, the block's triangles and their UV edges,
    then per texel its row among those triangles, its flat index and its barycentrics b1, b2."""
    for part, (_, _, uv, tris) in enumerate(parts):
        q = uv[tris] * size
        lo = np.maximum(np.floor(q.min(1)).astype(np.int64), 0)
        hi = np.minimum(np.ceil(q.max(1)).astype(np.int64) + 1, size)
        box = hi - lo
        e1, e2 = q[:, 1] - q[:, 0], q[:, 2] - q[:, 0]
        den = e1[:, 0] * e2[:, 1] - e1[:, 1] * e2[:, 0]
        use = np.flatnonzero((box > 0).all(1) & (box <= 600).all(1) & ~(np.abs(den) < 1e-9))
        count = box[use, 0] * box[use, 1]
        ends = np.cumsum(count)
        start = 0
        while start < len(use):   # blocks of about 200,000 candidate texels
            stop = max(start + 1, int(np.searchsorted(ends, ends[start] - count[start] + 200_000, "right")))
            u, n = use[start:stop], count[start:stop]
            k = np.arange(n.sum()) - np.repeat(np.cumsum(n) - n, n)
            row = np.repeat(np.arange(len(u)), n)
            t = u[row]
            wide = box[t, 0]
            px, py = lo[t, 0] + k % wide, lo[t, 1] + k // wide
            d0, d1 = px + .5 - q[t, 0, 0], py + .5 - q[t, 0, 1]
            b1 = (d0 * e2[t, 1] - d1 * e2[t, 0]) / den[t]
            b2 = (e1[t, 0] * d1 - e1[t, 1] * d0) / den[t]
            ins = np.flatnonzero((b1 >= -.02) & (b2 >= -.02) & (b1 + b2 <= 1.02))
            yield part, tris[u], e1[u], e2[u], row[ins], py[ins] * size + px[ins], b1[ins], b2[ins]
            start = stop


def coverage(parts, size=SIZE):
    """The coverage mask of rasterize() alone."""
    cov = np.zeros(size * size, bool)
    for *_, at, _, _ in _texels(parts, size):
        cov[at] = True
    return cov.reshape(size, size)


def rasterize(parts, size=SIZE, values=None):
    """Per-texel world position, normal, coverage and the UV-space downhill direction (+ steepness).
    values: one number per vertex for each part (curvature()); its per-texel image is then returned as a fifth field."""
    pos = np.zeros((size * size, 3), np.float32)
    nrm = np.zeros((size * size, 3), np.float32)
    cov = np.zeros(size * size, bool)
    down = np.zeros((size * size, 3), np.float32)   # (du, dv) unit, steepness
    img = None if values is None else np.zeros(size * size, np.float32)
    for part, tris, e1, e2, row, at, b1, b2 in _texels(parts, size):   # a texel listed twice keeps the later triangle
        p, n = parts[part][:2]
        w = np.stack((1 - b1 - b2, b1, b2), -1)
        # The corners are weighed by one matrix product per triangle (other sums of the same numbers round pos differently);
        # triangles with the same texel count go into one stacked product.
        count = np.bincount(row, minlength=len(tris))
        first = np.cumsum(count) - count
        outp, outn = np.empty((len(at), 3)), np.empty((len(at), 3))
        outv = None if img is None else np.empty(len(at))
        for k in np.unique(count[count > 0]):
            t = np.flatnonzero(count == k)
            texel = first[t][:, None] + np.arange(k)
            wk, corner = w[texel], tris[t]
            outp[texel] = wk @ p[corner]
            outn[texel] = wk @ n[corner]
            if outv is not None:
                outv[texel] = (wk @ values[part][corner][..., None])[..., 0]
        pos[at] = outp
        nrm[at] = outn / np.maximum(np.linalg.norm(outn, axis=-1, keepdims=True), 1e-8)
        cov[at] = True
        if img is not None:
            img[at] = outv
        # d(height)/d(texel) from the vertex heights; downhill is the negative gradient
        hit = np.flatnonzero(np.bincount(row, minlength=len(tris)))
        if not len(hit):
            continue
        height = p[tris[hit], 1]
        g = np.linalg.solve(np.stack((e1[hit], e2[hit]), 1), (height[:, 1:] - height[:, :1])[..., None])[..., 0]
        mag = np.sqrt(np.vecdot(g, g))
        steep = np.zeros(len(tris), bool)
        steep[hit] = mag > 1e-12
        way = np.zeros((len(tris), 3))
        way[hit[steep[hit]]] = np.column_stack((-g[steep[hit]] / mag[steep[hit], None], np.ones(steep.sum())))
        on = steep[row]
        down[at[on]] = way[row[on]]
    square = lambda a: a.reshape(size, size, *a.shape[1:])
    fields = (square(pos), square(nrm), square(cov), square(down))
    return fields if img is None else (*fields, square(img))


def _noise(seed, size=SIZE, sigma=1.0):
    return ndimage.gaussian_filter(np.random.default_rng(seed).random((size, size)).astype(np.float32), sigma, mode="wrap")


STREAK = {"steps": 200, "step_px": 1.6, "decay": .99}


def _streak_seeds(nrm, cov, seed, density):
    rng = np.random.default_rng(seed)
    ledge = np.clip((nrm[..., 1] - .25) * 2, 0, 1) * cov
    seeds = (rng.random(cov.shape) < density) * (ledge + .12 * cov) * (.5 + .5 * rng.random(cov.shape))
    return seeds.astype(np.float32)


def _flow(seeds, nrm, cov, down, steps, step_px, decay):
    """Carry one seed image down the islands. compiled_flow() gives the same bits faster; this one needs no extractor."""
    dx, dy = down[..., 0] * step_px, down[..., 1] * step_px
    gy, gx = np.mgrid[0:cov.shape[0], 0:cov.shape[1]].astype(np.float32)
    flowing = (down[..., 2] > 0) & (nrm[..., 1] < .85)
    cur = seeds
    for _ in range(steps):
        prev = ndimage.map_coordinates(cur, [gy - dy, gx - dx], order=1, mode="nearest")
        cur = np.where(flowing, np.maximum(seeds, prev * decay), seeds) * cov
    return cur


def compiled_flow(pair, nrm, cov, down, steps, step_px, decay):
    """_flow() of two seed images at once in Mw5Extract --streaks (Native.cs); None when that program is missing, older or fails.
    MW5_BAKE_THREADS: cores it may use (default 2, the share of one import worker)."""
    dll = os.environ.get("MW5_EXTRACT_DLL")
    if not dll:
        return None
    h, w = cov.shape
    at = np.flatnonzero((down[..., 2] > 0) & (nrm[..., 1] < .85) & cov)
    y = (at // w).astype(np.float32) - down[..., 1].ravel()[at] * step_px
    x = (at % w).astype(np.float32) - down[..., 0].ravel()[at] * step_px
    data = b"".join((np.int32([h, w, steps, len(at)]).tobytes(), np.float32(decay).tobytes(), at.astype(np.int32).tobytes(),
                     y.tobytes(), x.tobytes(), np.stack(pair, -1).tobytes()))
    try:
        done = subprocess.run(([dll] if dll.lower().endswith(".exe") else ["dotnet", dll]) + ["--streaks", os.environ.get("MW5_BAKE_THREADS") or "2"], input=data, timeout=900,
                              capture_output=True, **console_child.child_kwargs(redirected=True))
        problem = done.stderr.decode("utf-8", "replace").strip()[:200] if done.returncode or len(done.stdout) != 8 * h * w else None
    except (OSError, subprocess.SubprocessError) as exc:
        problem = type(exc).__name__
    if problem is not None:
        print("streaks: the compiled loop did not run, using the slower Python one:", ascii(problem))   # a log's code page may not hold it
        return None
    out = np.frombuffer(done.stdout, np.float32).reshape(h, w, 2)
    return out[..., 0], out[..., 1]


def _streak_look(cur):
    return np.clip(ndimage.gaussian_filter(cur, .7) * 1.6, 0, 1)


def streaks(nrm, cov, down, seed, density=.035, **flow):
    """Thin runs that start on up-facing ledges and flow along world-down inside each UV island."""
    return _streak_look(_flow(_streak_seeds(nrm, cov, seed, density), nrm, cov, down, **{**STREAK, **flow}))


def grime_and_rust(nrm, cov, down):
    """streaks() of both layers."""
    pair = [_streak_seeds(nrm, cov, 11, .035), _streak_seeds(nrm, cov, 23, .015)]
    flowed = compiled_flow(pair, nrm, cov, down, **STREAK) or [_flow(seeds, nrm, cov, down, **STREAK) for seeds in pair]
    return [_streak_look(cur) for cur in flowed]


def curvature(parts):
    """Mean curvature of the welded vertices: one value per vertex, for each part."""
    allp = np.concatenate([p for p, _, _, _ in parts])
    alln = np.concatenate([n for _, n, _, _ in parts])
    key = np.round(allp * 400).astype(np.int64)
    _, inv = np.unique(key, axis=0, return_inverse=True)
    nw = np.zeros((inv.max() + 1, 3))
    np.add.at(nw, inv, alln)
    nw /= np.maximum(np.linalg.norm(nw, axis=1, keepdims=True), 1e-8)
    pw = np.zeros_like(nw)
    pw[inv] = allp
    curv = np.zeros(len(nw))
    cnt = np.zeros(len(nw))
    base = 0
    for p, _, _, tris in parts:
        ids = inv[base:base + len(p)][tris]
        base += len(p)
        for a, b in ((0, 1), (1, 2), (2, 0)):
            i, j = ids[:, a], ids[:, b]
            d = pw[j] - pw[i]
            L2 = np.maximum((d * d).sum(1), 1e-6)
            c = ((nw[j] - nw[i]) * d).sum(1) / L2
            for u, s in ((i, c), (j, c)):
                np.add.at(curv, u, s)
                np.add.at(cnt, u, 1)
    curv /= np.maximum(cnt, 1)
    return np.split(curv[inv], np.cumsum([len(p) for p, *_ in parts])[:-1])


def edge_wear(img, cov):
    """Convex-edge mask from rasterize()'s picture of curvature()."""
    edge = np.clip((img - 1.2) / 2.5, 0, 1) * cov          # convex only, above a ridge threshold
    chip = np.clip((_noise(7, len(img), 1.2) - .42) * 6, 0, 1)  # broken, not a ruler line
    return np.clip(ndimage.gaussian_filter(edge, .8) * 2, 0, 1) * chip


def weather(fields, alb, orm, rust_tex, macro_tex, streak_strength=1.0, macro_strength=.35):
    """Apply grime/rust streaks and macro variation. alb/orm are uint8 RGBA arrays; returns new copies."""
    pos, nrm, cov, down = fields
    alb, orm = alb.astype(np.float32) / 255, orm.astype(np.float32) / 255
    grime, rust = grime_and_rust(nrm, cov, down)
    low = np.clip((_noise(5, SIZE, 40) - .5) * 14 + .5, 0, 1)          # patchy: rust only in some bands
    rust = rust * low
    t = lambda im: np.asarray(Image.open(im).convert("RGB").resize((SIZE, SIZE)), np.float32) / 255  # noqa: E731
    rt = np.tile(t(rust_tex)[::2, ::2], (2, 2, 1))
    mt = np.tile(t(macro_tex)[::2, ::2], (2, 2, 1))
    lum = mt.mean(-1, keepdims=True)
    k = ((lum - lum.mean()) * macro_strength + 1)
    rgb = alb[..., :3] * np.where(cov[..., None], k, 1)
    g = (grime * streak_strength)[..., None]
    rgb = rgb * (1 - .55 * g)
    r = (rust * streak_strength)[..., None]
    rgb = rgb * (1 - .75 * r) + rt * rt * .55 * .75 * r   # rust texture is sRGB; squared to darken toward the paint
    alb[..., :3] = np.clip(rgb, 0, 1)
    orm[..., 1] = np.clip(orm[..., 1] + (grime * .3 + rust * .5) * streak_strength, 0, 1)
    orm[..., 2] = orm[..., 2] * (1 - np.clip(rust * streak_strength * 1.3, 0, 1))
    u8 = lambda a: np.uint8(np.clip(a, 0, 1) * 255 + .5)  # noqa: E731
    return u8(alb), u8(orm)


# Projected decals. axis = world direction the projector looks along (the surface normal must oppose it);
# at = world centre; size = metres (width along 'right', height along +Y); depth = accepted band along axis.
# cell = pixel rect (x0, y0, x1, y1) in the 2048 MechDecals_ACL atlas, trimmed to alpha when applied.
DECALS = [
    {"name": "fangs_front", "cell": (820, 1150, 1010, 1260), "axis": (-1, 0, 0), "at": (3.4, 13.3, 0), "size": (2.0, 1.0), "depth": 1.2},
    {"name": "chev_arm_l", "cell": (45, 1570, 470, 1650), "axis": (0, 0, 1), "at": (-1.5, 9.8, -5.8), "size": (1.5, .45), "depth": 1.0},
    {"name": "chev_arm_r", "cell": (45, 1570, 470, 1650), "axis": (0, 0, -1), "at": (-1.5, 9.8, 5.8), "size": (1.5, .45), "depth": 1.0},
    {"name": "warn_torso", "cell": (530, 1330, 720, 1410), "axis": (-1, 0, 0), "at": (3.4, 11.4, 0), "size": (1.6, .7), "depth": 1.2},
    {"name": "star_back", "cell": (1240, 450, 1400, 600), "axis": (1, 0, 0), "at": (-3.0, 12.2, 0), "size": (1.5, 1.5), "depth": 1.2},
    {"name": "nostep_calf_l", "cell": (1500, 1650, 1880, 1740), "axis": (0, 0, 1), "at": (-1.5, 4.0, -4.3), "size": (1.5, .45), "depth": 1.0},
    {"name": "nostep_calf_r", "cell": (1500, 1650, 1880, 1740), "axis": (0, 0, -1), "at": (-1.5, 4.0, 4.3), "size": (1.5, .45), "depth": 1.0},
    {"name": "caution_thigh_l", "cell": (1050, 1440, 1180, 1500), "axis": (0, 0, 1), "at": (-1.0, 7.5, -3.9), "size": (.9, .45), "depth": 1.0},
    {"name": "caution_thigh_r", "cell": (1050, 1440, 1180, 1500), "axis": (0, 0, -1), "at": (-1.0, 7.5, 3.9), "size": (.9, .45), "depth": 1.0},
]


def facing_texels(fields, axis):
    """(flat texel numbers, their positions) of the covered surface that faces a projector looking along `axis`."""
    pos, nrm, cov = fields[:3]
    used = np.flatnonzero(axis)   # the placements look along one world axis: one channel, not three
    at = np.flatnonzero(cov & ((nrm[..., used] * axis[used]).sum(-1) < -.55))
    return at, pos.reshape(-1, 3)[at]


def seat(points, d, min_hits=1500):
    """Re-seat a decal that bounding-box scaling left off the surface: centre it on the outermost matching surface near its place.
    points: the positions from facing_texels()."""
    axis = np.asarray(d["axis"], np.float32)
    right = np.cross([0, 1, 0], axis)
    right = right / np.linalg.norm(right)
    rel = points - np.asarray(d["at"], np.float32)
    across, up = (rel * right).sum(-1), rel[..., 1]
    if ((np.abs((rel * axis).sum(-1)) < d["depth"]) & (np.abs(across) < d["size"][0] / 2) & (np.abs(up) < d["size"][1] / 2)).sum() >= min_hits:
        return d
    near = (np.abs(across) < d["size"][0] * 1.6) & (np.abs(up) < d["size"][1] * 2.5)
    if not near.any():
        return d
    p = points[near]
    along = (p * axis).sum(-1)
    outer = p[along < along.min() + .35]
    if len(outer) < 40:
        return d
    at = np.asarray(d["at"], np.float32)
    c = np.median(outer, axis=0)
    at = at + axis * float(((c - at) * axis).sum()) + right * float(((c - at) * right).sum()) + np.array([0, 1, 0], np.float32) * float(c[1] - at[1])
    return {**d, "at": tuple(float(v) for v in at), "depth": max(d["depth"], .6)}


def decals(fields, alb, orm, atlas, placements=DECALS):
    atlas = np.asarray(Image.open(atlas).convert("RGBA"), np.float32) / 255
    alb, orm = alb.astype(np.float32) / 255, orm.astype(np.float32) / 255
    srgb_to_lin = lambda c: np.where(c <= .04045, c / 12.92, ((c + .055) / 1.055) ** 2.4)  # noqa: E731
    alb_rows, orm_rows, facing = alb.reshape(-1, 4), orm.reshape(-1, 4), {}   # views; the placements share four directions
    for d in placements:
        axis = np.asarray(d["axis"], np.float32)
        key = tuple(d["axis"])
        if key not in facing:
            facing[key] = facing_texels(fields, axis)
        texels, points = facing[key]
        d = seat(points, d)
        x0, y0, x1, y1 = d["cell"]
        cell = atlas[y0:y1, x0:x1]
        ys, xs = np.nonzero(cell[..., 3] > .05)
        if len(ys) == 0:
            continue
        cell = cell[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
        right = np.cross([0, 1, 0], axis)
        right = right / np.linalg.norm(right)
        rel = points - np.asarray(d["at"], np.float32)
        a = (rel * right).sum(-1) / d["size"][0] + .5
        b = .5 - rel[..., 1] / d["size"][1]
        depth = np.abs((rel * axis).sum(-1))
        hit = (depth < d["depth"]) & (a >= 0) & (a < 1) & (b >= 0) & (b < 1)
        if not hit.any():
            print("decal missed", d["name"])
            continue
        px = np.clip((a[hit] * cell.shape[1]).astype(int), 0, cell.shape[1] - 1)
        py = np.clip((b[hit] * cell.shape[0]).astype(int), 0, cell.shape[0] - 1)
        c = cell[py, px]
        al = c[:, 3:4] * .92
        on = texels[hit]
        alb_rows[on, :3] = alb_rows[on, :3] * (1 - al) + c[:, :3] * al
        orm_rows[on, 1] = orm_rows[on, 1] * (1 - al[:, 0]) + .62 * al[:, 0]
        orm_rows[on, 2] = orm_rows[on, 2] * (1 - al[:, 0])
        print("decal", d["name"], int(hit.sum()), "texels")
    u8 = lambda a_: np.uint8(np.clip(a_, 0, 1) * 255 + .5)  # noqa: E731
    return u8(alb), u8(orm)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--glb", required=True)
    ap.add_argument("--bake", required=True, help="dir with alb.png orm.png (bake_material.py output)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--rust", required=True)
    ap.add_argument("--macro", required=True)
    ap.add_argument("--atlas")
    a = ap.parse_args()
    f = rasterize(body_triangles(a.glb))
    alb = np.asarray(Image.open(Path(a.bake) / "alb.png").convert("RGBA"))
    orm = np.asarray(Image.open(Path(a.bake) / "orm.png").convert("RGBA"))
    alb, orm = weather(f, alb, orm, a.rust, a.macro)
    if a.atlas:
        alb, orm = decals(f, alb, orm, a.atlas)
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    Image.fromarray(alb).save(out / "alb.png")
    Image.fromarray(orm).save(out / "orm.png")
    Image.open(Path(a.bake) / "nrm.png").save(out / "nrm.png")
