#!/usr/bin/env python3
"""cook_cliff_rock.py -- cook the CC0 cliff ROCK material for steep VK terrain faces (TERRAIN-CLIFF-ROCK).

Per set two BC7 linear KTX2 layers, 1024x1024, full mip chain (they join the concrete detail array, binding 18, as layers 2 and 3):
  cliff_rock_<set>_ah.ktx2   RGB = albedo RATIO to the set's mean (linear light, half chroma, 0.5 = mean, encoded x0.5), A = height
  cliff_rock_<set>_nra.ktx2  RGBA = (normal.x, normal.y, roughness, ao), GL-convention normal
The albedo is a ratio, never a colour: the shader multiplies it onto a tone taken from MC2's own colormap, so the palette stays.
With --select <set> the chosen set is also written as cliff_rock_ah.ktx2 / cliff_rock_nra.ktx2, the names the engine loads.

Sets (all CC0, sources and licences in tools/mc2texcook/cliff_rock_provenance.json):
  marble    Poly Haven marble_cliff_01 (2k glTF: diff, nor_gl, arm) + marble_cliff_01_disp_4k.png
  riverbed  Poly Haven dry_riverbed_rock (2k: diff, nor_gl exr, rough exr, disp)
  rocks05   Poly Haven rocks_ground_05 (4k: diff, nor_gl exr, rough, disp)
  moon      Poly Haven rocks_ground_06 (2k: diff, nor_gl exr, rough, disp), cooked at 2048 (SET_SIZE): the moon biome's crater rock
  sandstone procedural layered strata (no source files, nothing to license): the desert biome's cliff face
  nav_*     TERRAIN-02.1 navigable-rock candidates (rocky_trail, rocks_ground_02, rocks_ground_03, dry_riverbed_rock), option-only,
            written as nav_rock_<trail|rg02|rg03|riverbed>_ah/nra.ktx2: --sets nav_trail,nav_rg02,nav_rg03,nav_riverbed

Usage: py -3 tools/mc2texcook/cook_cliff_rock.py --src C:/Users/user/Downloads/GameAsset/Terrain --out data/terrain_layers --select marble
"""
import argparse
import os
import sys
import tempfile
import zipfile

os.environ.setdefault("OPENCV_IO_ENABLE_OPENEXR", "1")
import cv2  # noqa: E402
import numpy as np  # noqa: E402
from PIL import Image  # noqa: E402

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cook_pbr_maps as pbr  # noqa: E402

SIZE = 1024
KTX = "A:/Games/mc2-tools/ktx/ktx.exe"

SETS = {
    "marble": ("marble_cliff_01_2k.gltf.zip", {"diff": "textures/marble_cliff_01_diff_2k.jpg", "nor": "textures/marble_cliff_01_nor_gl_2k.jpg",
                                                "arm": "textures/marble_cliff_01_arm_2k.jpg", "disp@": "marble_cliff_01_disp_4k.png"}),
    "riverbed": ("dry_riverbed_rock_2k.blend.zip", {"diff": "textures/dry_riverbed_rock_diff_2k.jpg", "nor": "textures/dry_riverbed_rock_nor_gl_2k.exr",
                                                    "rough": "textures/dry_riverbed_rock_rough_2k.exr", "disp": "textures/dry_riverbed_rock_disp_2k.png"}),
    "cliffside": ("loose:cliff_side", {"diff": "cliff_side_diff.jpg", "nor": "cliff_side_nor.jpg", "rough": "cliff_side_rough.jpg", "disp": "cliff_side_disp.png"}),
    "moon": ("rocks_ground_06_2k.blend.zip", {"diff": "textures/rocks_ground_06_diff_2k.jpg", "nor": "textures/rocks_ground_06_nor_gl_2k.exr",
                                              "rough": "textures/rocks_ground_06_rough_2k.jpg", "disp": "textures/rocks_ground_06_disp_2k.png"}),
    "rocks05": ("rocks_ground_05_4k.blend.zip", {"diff": "textures/rocks_ground_05_diff_4k.jpg", "nor": "textures/rocks_ground_05_nor_gl_4k.exr",
                                                 "rough": "textures/rocks_ground_05_rough_4k.jpg", "disp": "textures/rocks_ground_05_disp_4k.png"}),
    # TERRAIN-02.1 navigable-rock candidates (owner pick; written as nav_rock_<set>_ah/nra.ktx2, never under the cliff names). The owner
    # rejected the heavy cliff scan on walkable ground: these are flatter ground-rock scans, read at the navigable slopes only.
    "nav_trail": ("rocky_trail_2k.blend.zip", {"diff": "textures/rocky_trail_diff_2k.jpg", "nor": "textures/rocky_trail_nor_gl_2k.exr",
                                               "rough": "textures/rocky_trail_rough_2k.exr", "disp": "textures/rocky_trail_disp_2k.png"}),
    "nav_rg02": ("rocks_ground_02_4k.blend.zip", {"diff": "textures/rocks_ground_02_col_4k.jpg", "nor": "textures/rocks_ground_02_nor_gl_4k.exr",
                                                  "rough": "textures/rocks_ground_02_rough_4k.jpg", "disp": "textures/rocks_ground_02_height_4k.png"}),
    "nav_rg03": ("rocks_ground_03_2k.blend.zip", {"diff": "textures/rocks_ground_03_diff_2k.jpg", "nor": "textures/rocks_ground_03_nor_gl_2k.exr",
                                                  "rough": "textures/rocks_ground_03_rough_2k.jpg", "disp": "textures/rocks_ground_03_disp_2k.png"}),
    "nav_riverbed": ("dry_riverbed_rock_2k.blend.zip", {"diff": "textures/dry_riverbed_rock_diff_2k.jpg", "nor": "textures/dry_riverbed_rock_nor_gl_2k.exr",
                                                        "rough": "textures/dry_riverbed_rock_rough_2k.exr", "disp": "textures/dry_riverbed_rock_disp_2k.png"}),
}
NAV_SETS = ("nav_trail", "nav_rg02", "nav_rg03", "nav_riverbed")   # TERRAIN-02.1 sheet columns (MC2_NAV_ROCK_SET); cooked on request only


SET_SIZE = {"moon": 2048}   # per-set texel size; every other set stays 1024 (the concrete detail array stacks equal sizes)


def decode(data, name):
    img = cv2.imdecode(np.frombuffer(data, np.uint8), cv2.IMREAD_UNCHANGED)
    if img is None:
        raise RuntimeError("cannot decode " + name)
    if img.dtype == np.uint8:
        img = img.astype(np.float32) / 255.0
    elif img.dtype == np.uint16:
        img = img.astype(np.float32) / 65535.0
    else:
        img = img.astype(np.float32)
    if img.ndim == 3 and img.shape[2] >= 3:
        img = img[:, :, [2, 1, 0]]
    return cv2.resize(np.clip(img, 0.0, 1.0), (SIZE, SIZE), interpolation=cv2.INTER_AREA)


def gray(a):
    return a if a.ndim == 2 else a[:, :, 0]


def blur_wrap(a, sigma):
    n = a.shape[0]
    return cv2.GaussianBlur(np.tile(a, (3, 3)), (0, 0), sigma)[n:2 * n, n:2 * n]


def noise_wrap(rng, sigma, aspect=1.0):
    """Tileable value noise at one scale, 0..1; aspect > 1 stretches it vertically (joint lines)."""
    a = rng.random((SIZE, SIZE), dtype=np.float32)
    n = SIZE
    b = cv2.GaussianBlur(np.tile(a, (3, 3)), (0, 0), sigmaX=sigma, sigmaY=sigma * aspect)[n:2 * n, n:2 * n]
    return (b - b.min()) / max(float(b.max() - b.min()), 1e-6)


def gen_sandstone(pit_mode="round"):
    """Tileable layered sandstone: hard bands stand proud, soft bands erode and pit, thin vertical joints, warm banded colour.
    Rows run top-down and the strata are horizontal (the shader maps image up = world up)."""
    rng = np.random.default_rng(11271)
    yy = (np.arange(SIZE, dtype=np.float32) + 0.5) / SIZE
    warp = (noise_wrap(rng, 60.0) - 0.5) * 0.05 + (noise_wrap(rng, 22.0) - 0.5) * 0.03 + (noise_wrap(rng, 5.0) - 0.5) * 0.012
    v = (yy[:, None] + warp) % 1.0
    k = 17                                    # irregular band boundaries around the circle, each with a hardness and a colour
    widths = rng.uniform(0.4, 1.6, k).astype(np.float32)
    edges = np.concatenate([[0.0], np.cumsum(widths) / widths.sum()])
    hard = rng.uniform(0.15, 1.0, k).astype(np.float32)
    colour = rng.integers(0, 5, k)
    idx = np.clip(np.searchsorted(edges, v, side="right") - 1, 0, k - 1)
    band_h = hard[idx]
    band_h = cv2.GaussianBlur(np.tile(band_h, (3, 1)), (0, 0), sigmaX=0.1, sigmaY=2.5)[SIZE:2 * SIZE]   # sloped lip, not a step
    grain = noise_wrap(rng, 1.2)
    pits = noise_wrap(rng, 5.0)                               # sigma-5 value noise = ROUND blobs: the owner's "circles" (mc2_24, 12-08)
    joint = cv2.GaussianBlur((np.abs(noise_wrap(rng, 3.0, aspect=30.0) - 0.5) < 0.004).astype(np.float32), (0, 0), 1.2) * 2.0
    joint = np.clip(joint, 0.0, 1.0)
    if pit_mode == "none":
        pits = np.full_like(pits, 0.5)                        # bands, grain and joints only
    elif pit_mode == "ledge":
        pits = noise_wrap(np.random.default_rng(5), 16.0, aspect=0.06)   # erosion runs ALONG the beds: wide thin ledges, no round blobs
    frac = (v - edges[idx]) / np.maximum(edges[idx + 1] - edges[idx], 1e-4)   # 0 at a band's top, 1 at its foot: weathered slope inside a band
    h = band_h * 0.55 + (1.0 - frac) * 0.22 * band_h + (pits - 0.5) * 0.6 * (1.1 - band_h) + (grain - 0.5) * 0.16 - joint * 0.2
    h = cv2.GaussianBlur(h.astype(np.float32), (0, 0), 0.8)
    h = np.clip((h - np.percentile(h, 1)) / max(float(np.percentile(h, 99) - np.percentile(h, 1)), 1e-4), 0.0, 1.0)
    pal = np.array([(0.80, 0.60, 0.40), (0.68, 0.45, 0.29), (0.86, 0.72, 0.52), (0.60, 0.38, 0.25), (0.75, 0.54, 0.36)], np.float32)
    col = pal[colour][idx] * (0.80 + 0.40 * grain)[:, :, None] * (0.85 + 0.30 * h)[:, :, None] * (1.0 - 0.35 * joint)[:, :, None]
    diff = np.clip(col, 0.0, 1.0) ** (1.0 / 2.2)                         # encoded sRGB like the scans
    gx = np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)
    gy = np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)                  # grows downwards (row order)
    n3 = np.dstack([-gx * 9.0, gy * 9.0, np.ones_like(h)])               # GL normal: +y = image up
    n3 /= np.linalg.norm(n3, axis=2, keepdims=True)
    rough = np.clip(0.80 + 0.15 * grain - 0.1 * band_h, 0.0, 1.0)
    return {"diff": diff.astype(np.float32), "disp": h, "nor": (n3 * 0.5 + 0.5).astype(np.float32), "rough": rough.astype(np.float32),
            "cavity": {"round": 1.0, "ledge": 0.5, "none": 0.0}[pit_mode]}


OPTION_SETS = ("sandstone_nopit", "sandstone_ledge", "cliffside") + NAV_SETS   # CLIFF-CIRCLES-1 owner-pick options (MC2_CLIFF_OPT); cooked on request only, not by the deploy default
PROCEDURAL = {"sandstone": gen_sandstone, "sandstone_nopit": lambda: gen_sandstone("none"), "sandstone_ledge": lambda: gen_sandstone("ledge")}   # no source files: nothing to license


def load_set(src, name):
    if name in PROCEDURAL:
        return PROCEDURAL[name]()
    pack, files = SETS[name]
    m = {}
    if pack.startswith("loose:"):   # Poly Haven 2k maps downloaded loose into <src>/<asset>/ (cliff_side, CC0)
        for k, f in files.items():
            with open(os.path.join(src, pack[6:], f), "rb") as fh:
                m[k] = decode(fh.read(), f)
        return m
    with zipfile.ZipFile(os.path.join(src, pack)) as z:
        for k, f in files.items():
            if k.endswith("@"):
                with open(os.path.join(src, f), "rb") as fh:
                    m[k[:-1]] = decode(fh.read(), f)
            else:
                m[k] = decode(z.read(f), f)
    return m


def cook_set(m):
    srgb = m["diff"][:, :, :3]
    lin = np.where(srgb <= 0.04045, srgb / 12.92, ((srgb + 0.055) / 1.055) ** 2.4)
    ratio = lin / np.maximum(lin.reshape(-1, 3).mean(axis=0), 1e-4)
    lum = (ratio * np.array([0.2126, 0.7152, 0.0722], np.float32)).sum(axis=2, keepdims=True)
    ratio = lum + (ratio - lum) * 0.5                       # half the scan's chroma: MC2's tone carries the hue
    h = gray(m["disp"])
    h = (h - np.percentile(h, 1)) / max(float(np.percentile(h, 99) - np.percentile(h, 1)), 1e-4)
    h = np.clip(h, 0.0, 1.0)
    nx, ny = m["nor"][:, :, 0], m["nor"][:, :, 1]
    if "arm" in m:
        ao, rough = m["arm"][:, :, 0], m["arm"][:, :, 1]
    else:
        rough = gray(m["rough"])
        cav = blur_wrap(h, 12.0) - h                          # cavity: below the local mean height
        ao = np.clip(1.0 - np.maximum(cav, 0.0) * 2.5 * m.get("cavity", 1.0), 0.35, 1.0)
    ah = np.dstack([np.clip(ratio * 0.5, 0.0, 1.0), h])
    nra = np.dstack([nx, ny, rough, ao])
    return ah, nra


def write_ktx(ktx_exe, rgba, out):
    px = (np.clip(rgba, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
    with tempfile.TemporaryDirectory(dir=os.environ.get("TMP")) as td:
        png = os.path.join(td, os.path.basename(out) + ".png")
        Image.fromarray(px, "RGBA").save(png)
        if not pbr.cook_png_to_bc7(ktx_exe, png, out, "R8G8B8A8_UNORM", "linear", td, mips=True):
            sys.exit("cook failed: " + out)
    print("wrote", out, os.path.getsize(out), "bytes")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default="", help="Poly Haven source folder (not needed for the procedural sets)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--sets", default=",".join(n for n in list(SETS) + list(PROCEDURAL) if n not in OPTION_SETS))
    ap.add_argument("--select", default="", help="also write this set under the engine's names")
    ap.add_argument("--ktx-exe", default=KTX)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    global SIZE
    for name in [s for s in a.sets.split(",") if s]:
        SIZE = SET_SIZE.get(name, 1024)
        ah, nra = cook_set(load_set(a.src, name))
        if name in NAV_SETS:   # TERRAIN-02.1: own names, never selectable as the cliff rock
            targets = [("nav_rock_%s_ah.ktx2" % name[4:], ah), ("nav_rock_%s_nra.ktx2" % name[4:], nra)]
        else:
            targets = [("cliff_rock_%s_ah.ktx2" % name, ah), ("cliff_rock_%s_nra.ktx2" % name, nra)]
        if name == a.select and name not in NAV_SETS:
            targets += [("cliff_rock_ah.ktx2", ah), ("cliff_rock_nra.ktx2", nra)]
        for fn, img in targets:
            write_ktx(a.ktx_exe, img, os.path.join(a.out, fn))


if __name__ == "__main__":
    main()
