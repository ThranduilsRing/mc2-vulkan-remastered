#!/usr/bin/env python3
"""bake_terrain_detail.py -- bake each ground material's hex + macro + fine detail-normal composition into non-repeating tiles.

WHAT: terrain_tier1.frag used to compose the ground relief per pixel from ~10 taps per material (hex-untiled base, a 0.29x
macro tap, a 4.3x fine tap, each with 3 hex vertices). The composition is a pure function of the source scan, so it is baked
once here into a small texture set the shader reads with 1-2 fetches per material.

  L (per material, 4096^2 BC7 + mips): hex-untiled base + 0.6 * hex-untiled macro tap, periodic over P_L = 8 material tiles.
     grass/dirt/rock/forest. Own periodic hex lattice (N x M cells over the period), so the wrap is seamless and the whole
     8x8-tile block never repeats inside it.
  H (grass, dirt; 4096^2 BC7 + mips): the fine tap (the shader samples it in its own rotated 4.3x domain), hex-untiled over
     P_H = 6 source tiles.

Channels (all layers): R,G = the composite slope in the shader's decoded space d = (2r-1, 1-2g), stored as 0.5 + d/(2*RANGE) with
the y sign flipped to match the source convention; B = source AO (grass turf only, else 255); A = blended height.
The shader multiplies by RANGE (see terrain_tier1.frag MATV_BAKE_RANGE) and keeps its own per-material boost, fades and weights.

Deterministic: the per-cell hash is an integer hash of the (wrapped) lattice id; no RNG state, no time.

Usage: py -3 tools/mc2texcook/bake_terrain_detail.py --data <data dir> --out <out dir> [--size 4096] [--only grass_L,...] [--preview]
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import struct
import sys
from pathlib import Path

import cv2
import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1]))

RANGE = 2.0            # stored slope range: +-RANGE (the shader multiplies the decoded value by this)
BLEND_POW = 3.0        # the shader's cube blend weight; kept for the same look
P_L = 8.0              # L period in material tiles
P_H = 6.0              # H period in source tiles

# (name, source relative to data dir, layer role, macro matrix numerators/8 or None, ao)
MATERIALS = {
    "grass":  dict(src="terrain_layers/grass_turf_normal.ktx2", macro=((2, -1), (1, 2)), ao=True,  fine=True),
    "dirt":   dict(src="terrain_layers/dirt_sand_normal.ktx2",  macro=((1, -2), (2, 1)), ao=False, fine=True),
    "rock":   dict(src="textures/mat0_normal.ktx2",             macro=None,              ao=False, fine=False),
    "forest": dict(src="terrain_layers/forest_floor_normal.ktx2", macro=None,            ao=False, fine=False),
}
LAYER_ORDER = ["grass_L", "dirt_L", "rock_L", "forest_L", "grass_H", "dirt_H"]


def read_ktx2_l0(path):
    b = Path(path).read_bytes()
    vk, = struct.unpack_from("<I", b, 12)
    w, h = struct.unpack_from("<II", b, 20)
    off, ln, ul = struct.unpack_from("<QQQ", b, 80)
    if vk != 37:
        raise ValueError(f"{path}: expected R8G8B8A8_UNORM, got vkFormat {vk}")
    return np.frombuffer(b, np.uint8, w * h * 4, off).reshape(h, w, 4)


def hash_u32(x, y, seed):
    """pcg-style integer hash of two lattice ints; returns uint32 arrays."""
    v = (x.astype(np.uint32) * np.uint32(747796405) + y.astype(np.uint32) * np.uint32(2891336453) + np.uint32(seed))
    v = v ^ (v >> np.uint32(16))
    v = v * np.uint32(2246822519)
    v = v ^ (v >> np.uint32(13))
    v = v * np.uint32(3266489917)
    v = v ^ (v >> np.uint32(16))
    return v


def unit(h):
    return (h >> np.uint32(8)).astype(np.float32) / np.float32(1 << 24)


class Lattice:
    """Triangular lattice over a P x P square with N x M cells and the shear that makes it a torus (r*N integer)."""

    def __init__(self, P, N):
        self.P, self.N = P, N
        self.M = max(1, int(round(N * 1.15470054)))
        self.rn = int(round(0.57735027 * N))
        self.r = self.rn / N

    def canon(self, vx, vy):
        k = np.floor_divide(vx, self.N)
        vx2 = vx - k * self.N
        vy2 = np.mod(vy + k * self.rn, self.M)
        return vx2, vy2

    def cen(self, vx, vy):
        ux = vx / self.N
        uy = (vy + self.r * vx) / self.M
        return ux * self.P, uy * self.P

    def weights_vertices(self, ux, uy):
        """ux,uy in [0,1): returns the 3 (vx,vy) vertex arrays and the cube-normalised weights."""
        skx = ux * self.N
        sky = uy * self.M - self.r * skx
        bx, by = np.floor(skx), np.floor(sky)
        tx, ty = skx - bx, sky - by
        tz = 1.0 - tx - ty
        s = (tz <= 0.0).astype(np.float32)   # step(0, -t.z)
        s2 = 2.0 * s - 1.0
        w = [-tz * s2, s - ty * s2, s - tx * s2]
        w = [np.maximum(c, 0.0) ** BLEND_POW for c in w]
        tot = w[0] + w[1] + w[2]
        w = [c / tot for c in w]
        v = [(bx + s, by + s), (bx + s, by + 1.0 - s), (bx + 1.0 - s, by + s)]
        return v, w


def source_pyramid(src):
    """float32 levels of the source: ch0,1 = d (decoded slope), ch2 = AO(b), ch3 = height."""
    d = np.empty(src.shape, np.float32)
    f = src.astype(np.float32) / 255.0
    d[..., 0] = f[..., 0] * 2.0 - 1.0
    d[..., 1] = 1.0 - f[..., 1] * 2.0
    d[..., 2] = f[..., 2]
    d[..., 3] = f[..., 3]
    levels = [d]
    while levels[-1].shape[0] > 128:
        levels.append(cv2.resize(levels[-1], (levels[-1].shape[1] // 2, levels[-1].shape[0] // 2), interpolation=cv2.INTER_AREA))
    return levels


def sample_taps(levels, argx, argy, footprint):
    """Bilinear wrap sample at tile coords (argx,argy); picks the pyramid level from texels-per-output-texel `footprint`."""
    lvl = int(np.clip(math.floor(math.log2(max(footprint, 1.0)) + 0.0), 0, len(levels) - 1))
    img = levels[lvl]
    size = img.shape[0]
    mx = (argx * size - 0.5).astype(np.float32)
    my = (argy * size - 0.5).astype(np.float32)
    return cv2.remap(img, mx, my, cv2.INTER_LINEAR, borderMode=cv2.BORDER_WRAP)


def bake_taps(levels, size, lattice, A, seed, texels_per_tile_src=2048.0, rot_strength=1.0, rows=256):
    """One hex-untiled tap over the lattice period; A = 2x2 arg matrix (source tiles per material tile), returns HxWx4 float32
    (d.x, d.y rotated back, ao, height)."""
    P = lattice.P
    out = np.empty((size, size, 4), np.float32)
    det = abs(A[0][0] * A[1][1] - A[0][1] * A[1][0])
    scale = math.sqrt(det)
    foot = texels_per_tile_src * scale * P / size       # source texels per output texel
    xs = (np.arange(size, dtype=np.float32) + 0.5) / size
    for r0 in range(0, size, rows):
        r1 = min(size, r0 + rows)
        ux = np.broadcast_to(xs[None, :], (r1 - r0, size))
        uy = np.broadcast_to(xs[r0:r1, None], (r1 - r0, size))
        verts, wts = lattice.weights_vertices(ux, uy)
        accd = np.zeros((r1 - r0, size, 2), np.float32)
        accx = np.zeros((r1 - r0, size, 2), np.float32)
        wsq = np.zeros((r1 - r0, size), np.float32)
        for (vx, vy), w in zip(verts, wts):
            cvx, cvy = lattice.canon(vx, vy)
            h1 = hash_u32(cvx, cvy, seed)
            h2 = hash_u32(cvx, cvy, seed ^ 0x9E3779B9)
            h3 = hash_u32(cvx, cvy, seed ^ 0x85EBCA6B)
            a = (unit(h1) * 2.0 - 1.0) * math.pi * rot_strength
            offx, offy = unit(h2), unit(h3)
            cx, cy = lattice.cen(vx, vy)
            ca, sa = np.cos(a).astype(np.float32), np.sin(a).astype(np.float32)
            px, py = ux * P - cx, uy * P - cy
            # R = mat2(cos, sin, -sin, cos): R*(p) = (cos px - sin py, sin px + cos py)
            rx, ry = ca * px - sa * py + cx, sa * px + ca * py + cy
            argx = A[0][0] * rx + A[0][1] * ry + offx
            argy = A[1][0] * rx + A[1][1] * ry + offy
            tex = sample_taps(levels, argx, argy, foot)
            # undo the hex rotation and the arg matrix rotation on the decoded slope: d' = (Rot*R)^T d
            ang = math.atan2(A[1][0], A[0][0])
            tot = a + ang
            ct, st = np.cos(tot).astype(np.float32), np.sin(tot).astype(np.float32)
            dx, dy = tex[..., 0], tex[..., 1]
            ox, oy = ct * dx + st * dy, -st * dx + ct * dy
            accd += w[..., None] * np.stack([ox, oy], -1)
            accx += w[..., None] * tex[..., 2:4]
            wsq += w * w
        # variance-preserving blend of the (zero-mean) slope; plain mean for AO/height
        out[r0:r1, :, 0:2] = accd / np.sqrt(wsq)[..., None]
        out[r0:r1, :, 2:4] = accx
    return out


def make_L(name, cfg, src, size, seed):
    levels = source_pyramid(src)
    lat = Lattice(P_L, 5)
    base = bake_taps(levels, size, lat, ((1.0, 0.0), (0.0, 1.0)), seed)
    comp = base.copy()
    if cfg["macro"] is not None:
        m = np.array(cfg["macro"], np.float32) / P_L
        lat2 = Lattice(P_L, 2)
        macro = bake_taps(levels, size, lat2, m.tolist(), seed + 7)
        comp[..., 0:2] += 0.6 * macro[..., 0:2]
    if not cfg["ao"]:
        comp[..., 2] = 1.0
    return comp


def make_H(name, cfg, src, size, seed):
    levels = source_pyramid(src)
    lat = Lattice(P_H, 4)
    h = bake_taps(levels, size, lat, ((1.0, 0.0), (0.0, 1.0)), seed + 31)
    # the fine tap of the shader carries no AO
    h[..., 2] = 1.0
    return h


def encode_rgba8(comp):
    """Stored texel: R = 0.5 + d.x/(2*RANGE); G = 0.5 - d.y/(2*RANGE); B = AO; A = height."""
    out = np.empty(comp.shape, np.uint8)
    r = np.clip(0.5 + comp[..., 0] / (2.0 * RANGE), 0.0, 1.0)
    g = np.clip(0.5 - comp[..., 1] / (2.0 * RANGE), 0.0, 1.0)
    out[..., 0] = np.round(r * 255.0)
    out[..., 1] = np.round(g * 255.0)
    out[..., 2] = np.round(np.clip(comp[..., 2], 0, 1) * 255.0)
    out[..., 3] = np.round(np.clip(comp[..., 3], 0, 1) * 255.0)
    return out


def write_ktx2_bc7(path, rgba8):
    from tools.content_pipeline import texcook
    data = texcook.cook_ktx2(rgba8, "orm", cache_dir=None)
    Path(path).write_bytes(data)
    return data


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data", required=True, help="data dir holding textures/ and terrain_layers/ (the source detail normals)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--size", type=int, default=4096)
    ap.add_argument("--only", default="")
    ap.add_argument("--preview", action="store_true", help="also write 1024 px PNG previews (normal view)")
    ap.add_argument("--raw", action="store_true", help="write RGBA8 PNG at full size instead of BC7 (inspection)")
    a = ap.parse_args()
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    only = set(filter(None, a.only.split(",")))
    manifest = {}
    for name, cfg in MATERIALS.items():
        src = read_ktx2_l0(Path(a.data) / cfg["src"])
        seed = int(hashlib.sha1(name.encode()).hexdigest()[:8], 16)
        jobs = [(f"{name}_L", make_L)] + ([(f"{name}_H", make_H)] if cfg["fine"] else [])
        for lname, fn in jobs:
            if only and lname not in only:
                continue
            comp = fn(name, cfg, src, a.size, seed)
            rgba8 = encode_rgba8(comp)
            stats = {"d_xy_p999": float(np.percentile(np.abs(comp[..., 0:2]), 99.9)), "d_xy_rms": float(np.sqrt((comp[..., 0:2] ** 2).mean()))}
            if a.preview:
                prev = cv2.resize(rgba8[..., :3], (1024, 1024), interpolation=cv2.INTER_AREA)
                nz = np.empty_like(prev)
                cv2.imwrite(str(out / f"{lname}_preview.png"), prev[..., ::-1])
            if a.raw:
                cv2.imwrite(str(out / f"{lname}.png"), rgba8[..., [2, 1, 0, 3]])
            else:
                data = write_ktx2_bc7(out / f"{lname}.ktx2", rgba8)
                stats["sha256"] = hashlib.sha256(data).hexdigest()
                stats["bytes"] = len(data)
            manifest[lname] = stats
            print(lname, stats, flush=True)
    (out / "bake_manifest.json").write_text(json.dumps(
        {"size": a.size, "range": RANGE, "P_L": P_L, "P_H": P_H, "layers": LAYER_ORDER, "stats": manifest}, indent=1))


if __name__ == "__main__":
    main()
