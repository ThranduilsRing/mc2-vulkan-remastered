#!/usr/bin/env python3
"""cook_beach_sand.py -- cook the beach SAND detail layer for the terrain shoreline (SHORELINE-SAND-1).

Owner 2026-12-06 (mc2_01 airfield beach): "the shoreline being white needs the beach sandy texture blended in not the same as the dirt."
The ground set had rock, forest floor, grass, dirt, concrete and snow, so the shore band was the dirt detail recoloured pale. This cooks
a seventh optional layer (detail-normal array layer 7, MAT_LAYER_SAND) with the same 2048 RGBA8 layout as the other ground sidecars:

  RGB  GL tangent normal: Poly Haven (CC0) sand_01 grain at 4 repeats per tile (fine granular sand) plus soft, long wind ripples
  A    sand grain luma: the high-passed luma of Poly Haven sand_01 diffuse (mean 128), the shader's grain modulation of the
       colormap-derived sand colour (no baked colour: the hue comes from the map's own ground and the sand tone constant)

Deterministic (fixed seed). Usage:
  py -3 tools/mc2texcook/cook_beach_sand.py --src G:/mc2-assets/pbr/dl-2026-10-23/ground --out data/terrain_layers
"""
import argparse
import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cook_grass_turf as turf  # noqa: E402  (tileable noise and slope helpers)
import cook_terrain_layers as ctl  # noqa: E402

SIZE = 2048
OUT_NAME = "beach_sand_normal.ktx2"
SRC_NOR = "sand_01/textures/sand_01_nor_gl_2k.jpg"
SRC_DIFF = "sand_01/textures/sand_01_diff_2k.jpg"
SEED = 20261206
GRAIN_REPEATS = 4        # sand_01 tiles per cooked tile: fine grain, ~0.2 wu per texel at the shipped tiling
GRAIN_GAIN = 0.9
RIPPLE_BAND = (260.0, 700.0)   # wavelengths in texels: 50..130 wu soft undulation
RIPPLE_SLOPE = 3.0
GRAIN_LUMA_STD = 0.16    # of full scale in the alpha channel


def beach_texels(nor_rgb, diff_rgb, seed=SEED, size=SIZE):
    rng = np.random.default_rng(seed)
    vx, vy = turf._normal_slopes(nor_rgb, size // GRAIN_REPEATS)
    vx, vy = np.tile(vx, (GRAIN_REPEATS, GRAIN_REPEATS)), np.tile(vy, (GRAIN_REPEATS, GRAIN_REPEATS))
    ripple = turf._band_noise(rng, size, *RIPPLE_BAND) * 0.5
    # Wind ripples run mostly one way: stretch by differencing along x only so the crests read as long lines.
    rx, ry = turf._slopes(ripple, RIPPLE_SLOPE)
    nx = vx * GRAIN_GAIN + rx
    ny = vy * GRAIN_GAIN + ry * 0.35
    inv = 1.0 / np.sqrt(nx * nx + ny * ny + 1.0)
    n = np.stack([nx * inv, ny * inv, inv], -1)
    out = np.empty((size, size, 4), np.uint8)
    out[..., :3] = np.clip(np.rint((n + 1.0) * 127.5), 0, 255)
    d = np.asarray(Image.fromarray(diff_rgb).resize((size // GRAIN_REPEATS,) * 2, Image.LANCZOS)).astype(np.float64) / 255.0
    luma = d @ np.array([0.299, 0.587, 0.114])
    luma = np.tile(luma, (GRAIN_REPEATS, GRAIN_REPEATS))
    # High-pass (a wide circular box blur removed) so only grain survives, the sand's own broad tone is the shader's constant.
    f = np.fft.fft2(luma)
    fx = np.fft.fftfreq(size)
    r = np.sqrt(fx[:, None] ** 2 + fx[None, :] ** 2)
    hp = np.real(np.fft.ifft2(f * (r > 1.0 / 90.0)))
    hp = hp / max(hp.std(), 1e-9) * GRAIN_LUMA_STD
    out[..., 3] = np.clip(np.rint(128.0 + hp * 255.0), 0, 255)
    return out


def cook(src_dir, out_dir, preview=None):
    nor = np.asarray(Image.open(os.path.join(src_dir, SRC_NOR)).convert("RGB"))
    diff = np.asarray(Image.open(os.path.join(src_dir, SRC_DIFF)).convert("RGB"))
    texels = beach_texels(nor, diff)
    os.makedirs(out_dir, exist_ok=True)
    dst = os.path.join(out_dir, OUT_NAME)
    ctl.write_rgba8_ktx2(dst + ".tmp", ctl.box_mips(texels))
    os.replace(dst + ".tmp", dst)
    if preview:
        Image.fromarray(texels[..., :3]).save(preview)
    return dst


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--src", required=True, help="dir holding sand_01/ (Poly Haven download)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--preview", help="optional PNG of the cooked normal (RGB)")
    a = ap.parse_args()
    print(cook(a.src, a.out, a.preview))


if __name__ == "__main__":
    main()
