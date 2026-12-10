#!/usr/bin/env python3
"""cook_rock_aerial.py -- cook Poly Haven (CC0) aerial_grass_rock as the terrain rock layer (detail-normal array layer 0, MAT_LAYER_ROCK).

Owner 2026-12-09: the bare-rock ground in the mc2_10 night tree view reads blotchy and low-res; replace it with aerial_grass_rock.
Same 2048 RGBA8 layout as the matN_normal.ktx2 sidecars (every array layer must match): RGB = GL tangent normal, A = height
(the 2K displacement map, stretched to its 1..99 percentile so POM and the albedo relief use the full range). Full mip chain.

Usage: py -3 tools/mc2texcook/cook_rock_aerial.py --src G:/mc2-assets/pbr/polyhaven/aerial_grass_rock_2k --out data/terrain_layers
"""
import argparse
import os
import sys

os.environ.setdefault("OPENCV_IO_ENABLE_OPENEXR", "1")
import cv2  # noqa: E402
import numpy as np  # noqa: E402

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cook_terrain_layers as ctl  # noqa: E402

SIZE = 2048
OUT_NAME = "rock_aerial_grass_rock_normal.ktx2"


def rock_texels(src):
    nor = cv2.imread(os.path.join(src, "textures/aerial_grass_rock_nor_gl_2k.exr"), cv2.IMREAD_UNCHANGED)[..., :3][..., ::-1]   # BGR -> RGB
    disp = cv2.imread(os.path.join(src, "textures/aerial_grass_rock_disp_2k.png"), cv2.IMREAD_UNCHANGED)
    h = (disp[..., 0] if disp.ndim == 3 else disp).astype(np.float64)
    lo, hi = np.percentile(h, (1, 99))
    h = np.clip((h - lo) / max(hi - lo, 1e-9), 0.0, 1.0)
    out = np.empty((SIZE, SIZE, 4), np.uint8)
    out[..., :3] = np.clip(np.rint(np.clip(nor, 0.0, 1.0) * 255.0), 0, 255)
    out[..., 3] = np.clip(np.rint(h * 255.0), 0, 255)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--src", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    dst = os.path.join(a.out, OUT_NAME)
    ctl.write_rgba8_ktx2(dst + ".tmp", ctl.box_mips(rock_texels(a.src)))
    os.replace(dst + ".tmp", dst)
    print(dst)


if __name__ == "__main__":
    main()
