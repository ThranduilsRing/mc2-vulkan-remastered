#!/usr/bin/env python3
"""Cut the 4x main-menu widget files out of the owner's 4x mcl_mm_* sheets (deterministic, no generative step).

The base menu does not load the mcl_mm_* TGAs: mclib/texture_assets.cpp re-packs each sheet from the per-widget PNGs under
data/art/ui/<sheet>/ (manifest.json). A sheet that lists "hires": 4 is re-packed from data/art/ui/<sheet>/x4/<widget>.png when
every one of those files exists, else from the 1x widgets. This tool produces the x4 files: for each manifest widget it takes the
same padded box as tools/ui_art_split.py, scaled by 4, from the 4x sheet, and composites it over black exactly as the 1x widgets
were made (the stock RGB is premultiplied by alpha; the engine re-derives the matte from the value in clearMenuMatte).
The 4x sheets also carry their own alpha (clean silhouettes, translucent plates), so the PNGs are RGBA: RGB as above, A = the source alpha.
clearMenuMatte treats texels with alpha >= 250 as solid chrome (black hazard stripes stay opaque) and keeps the value key for the translucent plates.

  py -3 tools/ui_menu_hires_cut.py --sheets <dir with mcl_mm_N.tga at 4x> --out <dir> [--check-against <stock sheet dir>]

--check-against box-downscales every cut back to 1x and reports its mean absolute difference from the existing 1x widget (alignment check).
"""
import argparse
import json
import os
import sys

import numpy as np
from PIL import Image

K = 4
REPO = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
UI = os.path.join(REPO, "data", "art", "ui")
SHEETS = ("mcl_mm_1", "mcl_mm_2", "mcl_mm_3", "mcl_mm_12")


def over_black(img: Image.Image) -> np.ndarray:
    """RGBA -> RGB composited over black, floored (matches the 1x widgets to within 1 level)."""
    a = np.asarray(img.convert("RGBA")).astype(np.uint32)
    rgb = (a[..., :3] * a[..., 3:4]) // 255
    return rgb.astype(np.uint8)


def padded(x, y, w, h, sw, sh, pad):
    return max(x - pad, 0), max(y - pad, 0), min(x + w + pad, sw), min(y + h + pad, sh)


def cut(sheets_dir: str, out_dir: str, manifest_path: str = os.path.join(UI, "manifest.json")):
    manifest = json.load(open(manifest_path, encoding="utf-8"))["sheets"]
    written = []
    for key in SHEETS:
        sh = manifest[key]
        sw, shh = sh["size"]
        pad = sh.get("pad", 0)
        big = Image.open(os.path.join(sheets_dir, key + ".tga"))
        if big.size != (sw * K, shh * K):
            raise SystemExit(f"{key}: sheet is {big.size}, want {(sw * K, shh * K)} (exact {K}x)")
        rgb = over_black(big)
        alpha = np.asarray(big.convert("RGBA"))[..., 3]
        for name, ent in sorted(sh["widgets"].items()):
            x, y, w, h = ent["rect"]
            x0, y0, x1, y1 = padded(x, y, w, h, sw, shh, pad)
            crop = np.dstack([rgb[y0 * K:y1 * K, x0 * K:x1 * K], alpha[y0 * K:y1 * K, x0 * K:x1 * K]])
            os.makedirs(out_dir, exist_ok=True)
            path = os.path.join(out_dir, name + ".png")
            Image.fromarray(crop, "RGBA").save(path, format="PNG", optimize=False, compress_level=9)
            written.append((key, name, path))
    return written


def check(written, stock_dir=None):
    for key, name, path in written:
        new = Image.open(path).convert("RGB")
        old = Image.open(os.path.join(UI, key, name + ".png")).convert("RGB")
        down = np.asarray(new.resize(old.size, Image.BOX)).astype(int)
        diff = np.abs(down - np.asarray(old).astype(int)).mean()
        print(f"{key}/{name}: {new.size} vs 1x {old.size}  mean|box-down - 1x| = {diff:.2f}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sheets", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--check-against", action="store_true")
    a = ap.parse_args()
    written = cut(a.sheets, a.out)
    print(f"{len(written)} widget files written to {a.out}")
    if a.check_against:
        check(written)


if __name__ == "__main__":
    sys.exit(main())
