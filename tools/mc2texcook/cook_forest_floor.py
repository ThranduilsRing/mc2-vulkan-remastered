#!/usr/bin/env python3
"""cook_forest_floor.py -- cook the forest-floor detail normal (detail-normal array layer 6, the under-forest ground).

Owner 2026-11-24: "I don't think we have the under forest ground in yet." Source: Poly Haven forest_ground_04 4k nor_gl (CC0),
extracted from the owner's GameAsset download to E:/mc2-ref/terrain-normals-2026-11-24 (SOURCES.txt there holds pack and licence).
The array needs one layer size, so the 4096 source is box-reduced to 2048 (one forest tile is 384 wu at the shipped tiling).
Output data/terrain_layers/forest_floor_normal.ktx2: 2048x2048 R8G8B8A8_UNORM + mip chain, RGB = GL tangent normal, A = 128.
Usage: py -3 tools/mc2texcook/cook_forest_floor.py --out data/terrain_layers [--src DIR]

--litter DIR cooks the forest-floor litter instead (GroundRockLook bit 32768): DIR holds Poly Haven forest_leaves_04
(needles and twigs, 1.5 m) and forest_leaves_03 (leaves, 2.3 m), both CC0, 2k png: diff, nor_gl, disp, ao.
Output litter_{needles,leaves}.ktx2 (RGB colour without its low frequencies, A height) and litter_*_normal.ktx2
(R = .5 + nx/nz/4, G = .5 + ny/nz/4), 2048, BC7 with mips; each layer composed from its scan by hex tiling (tile 83 / 107 wu).
"""
import argparse
import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
import cook_terrain_layers as ctl  # noqa: E402

SIZE = 2048
OUT_NAME = "forest_floor_normal.ktx2"
SOURCE_DIR = "E:/mc2-ref/terrain-normals-2026-11-24"  # drive-path: ok PC-only cook source
SOURCE = "forest_ground_04_4k.png"


def forest_texels(rgb):
    img = Image.fromarray(rgb).resize((SIZE, SIZE), Image.BOX) if rgb.shape[0] != SIZE else Image.fromarray(rgb)
    n = np.asarray(img).astype(np.float64) / 127.5 - 1.0
    n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-6)
    out = np.empty((SIZE, SIZE, 4), np.uint8)
    out[..., :3] = np.clip(np.rint((n + 1.0) * 127.5), 0, 255)
    out[..., 3] = 128
    return out


LITTER_SIZE = 1024   # one scan as read
LITTER_TILE = 2048   # one cooked layer
# name, asset, mean colour, world units of one scan repeat, world units of the tile (FF_TILE_* in terrain_forest_floor.slang)
LITTER = (("needles", "forest_leaves_04", (0.315, 0.215, 0.140), 10.0, 83.0), ("leaves", "forest_leaves_03", (0.285, 0.232, 0.145), 15.0, 107.0))


def hex_compose(src, repeats, slopes=False, seed=1):
    """src: one wrapping scan (HxWxC). Returns a wrapping LITTER_TILE square that holds `repeats` scan lengths per side, each hexagon cell with its own
    random shift and turn (after Mikkelsen, "Practical Real-Time Hex-Tiling", JCGT 2022, MIT reference code). Contrast-preserving blend about the
    mean; with slopes=True channels 0, 1 are x, y slopes (y up, image rows down) and are turned with their cell."""
    import cv2
    from bake_terrain_detail import Lattice, hash_u32, unit

    lat = Lattice(repeats, max(2, int(round(repeats / 1.2))))
    px = max(int(round(LITTER_TILE / repeats)), 16)   # output texels per scan length
    mean = src.reshape(-1, src.shape[-1]).mean(axis=0)
    img = cv2.resize(src, (px, px), interpolation=cv2.INTER_AREA).astype(np.float32)
    g = (np.arange(LITTER_TILE, dtype=np.float32) + 0.5) / LITTER_TILE
    ux, uy = np.meshgrid(g, g)
    verts, weights = lat.weights_vertices(ux, uy)
    acc = np.zeros((LITTER_TILE, LITTER_TILE, src.shape[-1]), np.float32)
    for (vx, vy), w in zip(verts, weights):
        vx, vy = vx.astype(np.int64), vy.astype(np.int64)
        cx, cy = lat.cen(vx.astype(np.float32), vy.astype(np.float32))   # unwrapped: the offset from the centre is continuous across the tile edge
        ix, iy = lat.canon(vx, vy)
        a = unit(hash_u32(ix, iy, seed)) * np.float32(2 * np.pi)
        c, s = np.cos(a), np.sin(a)
        rx, ry = ux * repeats - cx, uy * repeats - cy
        sx = c * rx - s * ry + unit(hash_u32(ix, iy, seed + 1))
        sy = s * rx + c * ry + unit(hash_u32(ix, iy, seed + 2))
        tap = cv2.remap(img, (np.mod(sx, 1.0) * px - 0.5).astype(np.float32), (np.mod(sy, 1.0) * px - 0.5).astype(np.float32),
                        cv2.INTER_LINEAR, borderMode=cv2.BORDER_WRAP).reshape(acc.shape)
        if slopes:
            gx, gy = tap[..., 0].copy(), -tap[..., 1]          # to image axes
            tap[..., 0] = c * gx + s * gy                      # turned back (transpose of the turn above)
            tap[..., 1] = -(-s * gx + c * gy)
        acc += w[..., None] * (tap - mean)
    norm = np.sqrt(sum(w * w for w in weights))[..., None]
    return mean + acc / norm


def cook_litter(out_dir, src_dir):
    import cv2
    from tools.content_pipeline import texcook

    def read(asset, kind):
        img = cv2.imread(os.path.join(src_dir, f"{asset}_{kind}_2k.png"), cv2.IMREAD_UNCHANGED)
        if img is None:
            raise SystemExit(f"missing {asset}_{kind}_2k.png in {src_dir}")
        img = img.astype(np.float32) / (65535.0 if img.dtype == np.uint16 else 255.0)
        img = cv2.resize(img, (LITTER_SIZE, LITTER_SIZE), interpolation=cv2.INTER_AREA)
        return img[..., 2::-1] if img.ndim == 3 else img

    def flat(a):   # minus everything wider than about a sixth of the tile, wrapped, so no tile pattern is left
        pad = LITTER_SIZE // 4
        big = np.pad(a, ((pad, pad), (pad, pad)) + (((0, 0),) if a.ndim == 3 else ()), mode="wrap")
        low = cv2.GaussianBlur(big, (0, 0), LITTER_SIZE / 24)[pad:-pad, pad:-pad]
        return a - low + a.mean(axis=(0, 1))

    os.makedirs(out_dir, exist_ok=True)
    done = []

    def write(name, rgba):
        dst = os.path.join(out_dir, name + ".ktx2")
        levels = texcook.mip_chain(np.clip(np.rint(rgba * 255.0), 0, 255).astype(np.uint8), "orm")
        data = texcook.cook_ktx2_levels(levels, texcook.VK_BC7_UNORM, "BC7_UNORM", cache_dir=None, quick=True)
        with open(dst, "wb") as f:
            f.write(data)
        done.append(dst)

    for name, asset, target, scan_wu, tile_wu in LITTER:
        repeats = tile_wu / scan_wu
        color = read(asset, "diff") * (read(asset, "ao").reshape(LITTER_SIZE, LITTER_SIZE, -1)[..., :1] ** 0.6)
        color = flat(color)
        mean = color.mean(axis=(0, 1))
        color = color * (np.array(target, np.float32) / mean)
        height = read(asset, "disp").reshape(LITTER_SIZE, LITTER_SIZE, -1)[..., 0]
        height = flat(height)
        height = 0.5 + (height - height.mean()) * (0.22 / max(float(height.std()), 1e-4))
        write(f"litter_{name}", np.clip(hex_compose(np.dstack([color, height]).astype(np.float32), repeats), 0.0, 1.0))
        n = read(asset, "nor_gl") * 2.0 - 1.0
        slope = hex_compose((n[..., :2] / np.maximum(n[..., 2:3], 0.25)).astype(np.float32), repeats, slopes=True)
        flat_b = np.full(slope.shape[:2], 0.5)
        write(f"litter_{name}_normal", np.dstack([np.clip(0.5 + slope / 4.0, 0.0, 1.0), flat_b, np.ones(flat_b.shape)]))
    return done


def cook(out_dir, src_dir=SOURCE_DIR):
    # deploy_payload passes the shared ground-pack dir to every cooker; the forest source lives in SOURCE_DIR instead.
    path = os.path.join(src_dir, SOURCE)
    if not os.path.isfile(path):
        path = os.path.join(SOURCE_DIR, SOURCE)
    rgb = np.asarray(Image.open(path).convert("RGB"))
    os.makedirs(out_dir, exist_ok=True)
    dst = os.path.join(out_dir, OUT_NAME)
    ctl.write_rgba8_ktx2(dst + ".tmp", ctl.box_mips(forest_texels(rgb)))
    os.replace(dst + ".tmp", dst)
    return dst


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", required=True)
    ap.add_argument("--src", default=SOURCE_DIR)
    ap.add_argument("--litter", help="cook the forest-floor litter from this source dir instead")
    a = ap.parse_args()
    if a.litter:
        print(*cook_litter(a.out, a.litter), sep="\n")
    else:
        print(cook(a.out, a.src))


if __name__ == "__main__":
    main()
