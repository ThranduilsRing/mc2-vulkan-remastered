#!/usr/bin/env python3
"""cook_concrete_detail.py -- cook the concrete/road PBR DETAIL maps (detail only, never colour).

Each output is a BC7 linear KTX2, RGBA = (normal.x, normal.y, roughness, ao), 1024x1024, full mip chain:
  concrete_detail_pad.ktx2   <- Poly Haven painted_concrete_02 (CC0): nor_gl + ARM (AO, rough)
  concrete_detail_road.ktx2  <- Poly Haven clean_asphalt (CC0): nor_gl + ARM (AO, rough)
Normal z is rebuilt in the shader. The albedo of these sets is never read: MC2 keeps its own colour.

Usage: py -3 tools/mc2texcook/cook_concrete_detail.py --src E:/mc2-assets/pbr/concrete-road --out data/terrain_layers
"""
import argparse
import os
import sys
import tempfile

os.environ.setdefault("OPENCV_IO_ENABLE_OPENEXR", "1")
import cv2  # noqa: E402
import numpy as np  # noqa: E402
from PIL import Image  # noqa: E402

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cook_pbr_maps as pbr  # noqa: E402

SIZE = 1024
KTX = "A:/Games/mc2-tools/ktx/ktx.exe"


def load(path):
    img = cv2.imread(path, cv2.IMREAD_UNCHANGED)
    if img is None:
        raise RuntimeError("cannot read " + path)
    if img.dtype == np.uint8:
        img = img.astype(np.float32) / 255.0
    elif img.dtype == np.uint16:
        img = img.astype(np.float32) / 65535.0
    else:
        img = img.astype(np.float32)
    if img.ndim == 3 and img.shape[2] >= 3:
        img = img[:, :, [2, 1, 0]]          # BGR -> RGB
    return np.clip(img, 0.0, 1.0)


def rs(a):
    return cv2.resize(a, (SIZE, SIZE), interpolation=cv2.INTER_AREA)


def gray(a):
    return a if a.ndim == 2 else a[:, :, 0]


def _blur_wrap(a, sigma):
    # tileable blur: pad with wrapped copies, blur, crop the centre
    n = a.shape[0]
    t = np.tile(a, (3, 3))
    return cv2.GaussianBlur(t, (0, 0), sigma)[n:2 * n, n:2 * n]


SIGMAS = (1.0, 2.0, 4.0, 8.0, 16.0, 32.0)   # the slower octaves are dropped: they read as terraces, not material


def equalize(chans, target):
    """Give every spatial octave of the detail the same contrast (shared across the channels), so the detail still reads after the
    mip chain has averaged the fine octaves away at RTS zoom. The cooked sets carry almost all their contrast in the finest octaves."""
    means = [c.mean() for c in chans]
    levels = [[_blur_wrap(c - m, s) for s in SIGMAS] for c, m in zip(chans, means)]
    out = [np.zeros_like(chans[0]) for _ in chans]
    prev = [c - m for c, m in zip(chans, means)]
    for k in range(len(SIGMAS)):
        bands = [prev[i] - levels[i][k] for i in range(len(chans))]
        sd = float(np.sqrt(np.mean([np.var(b) for b in bands]))) + 1e-6
        for i in range(len(chans)):
            out[i] += bands[i] * (target / np.sqrt(len(SIGMAS)) / sd)
        prev = [levels[i][k] for i in range(len(chans))]
    return [o + m for o, m in zip(out, means)]


def finish(nx, ny, rough, ao):
    nx, ny = equalize([nx, ny], 0.004)
    (rough,) = equalize([rough], 0.05)
    (ao,) = equalize([ao], 0.03)
    ao = np.clip(ao + (0.97 - ao.mean()), 0.0, 1.0)      # cavities darken, the mean stays near 1 so the colour keeps its tone
    return np.clip(nx, 0, 1), np.clip(ny, 0, 1), np.clip(rough, 0, 1), ao


def pad_maps(src):
    # painted_concrete_02: a smooth floor slab (normal std ~0.02, flat AO); its look is carried by roughness and AO, not relief
    d = os.path.join(src, "painted_concrete_02", "textures")
    n = rs(load(os.path.join(d, "painted_concrete_02_nor_gl_2k.jpg")))
    arm = rs(load(os.path.join(d, "painted_concrete_02_arm_2k.jpg")))
    return finish(n[:, :, 0], n[:, :, 1], arm[:, :, 1], arm[:, :, 0])


def road_maps(src):
    d = os.path.join(src, "clean_asphalt", "textures")
    n = rs(load(os.path.join(d, "clean_asphalt_nor_gl_2k.jpg")))
    arm = rs(load(os.path.join(d, "clean_asphalt_arm_2k.jpg")))
    ao = np.clip(arm[:, :, 0] / max(float(np.percentile(arm[:, :, 0], 90)), 1e-3), 0.0, 1.0)
    return finish(n[:, :, 0], n[:, :, 1], arm[:, :, 1], ao)


# AIRFIELD-WORN (mc2_01): role, Poly Haven CC0 scan, tiles per layer, keep of the wide blotches, extra large-shape scan
WORN = (("pad", "gravel_concrete_03", 4, 0.4, "asphalt_04"), ("road", "asphalt_02", 3, 0.4, "aerial_asphalt_01"),
        ("old", "Concrete044C", 4, 0.4, None), ("broken", "concrete_debris", 4, 0.4, None),   # "old" = flaked skin
        ("grass", "withered_grass", 4, 0.3, None), ("silt", "winter_leaves", 4, 0.3, None), ("stone", "concrete_floor_01", 4, 0.4, None))


def scan_file(src, scan, kind):
    for ext in ("jpg", "png", "exr"):
        p = os.path.join(src, scan, "%s_%s_2k.%s" % (scan, kind, ext))
        if os.path.exists(p):
            return rs(load(p))
    return None


def scan_ratio(src, scan, keep):
    col = scan_file(src, scan, "diff")
    lum = col[:, :, 0] * 0.299 + col[:, :, 1] * 0.587 + col[:, :, 2] * 0.114
    ratio = lum / max(float(lum.mean()), 1e-3)
    wide = _blur_wrap(ratio, 48.0)
    return 1.0 + (ratio - wide) * 1.15 + (wide - 1.0) * keep, lum


def synth(channels, tiles):
    """A wrapping SIZE x SIZE tile of random soft-edged pieces (about 70 cm) of the scan at its size in a tiles x tiles layer;
    all channels from the same places, contrast kept in the overlaps."""
    small = [cv2.resize(c, (SIZE // tiles, SIZE // tiles), interpolation=cv2.INTER_AREA) for c in channels]
    side, patch, step = SIZE // tiles, SIZE * 7 // 96, SIZE * 5 // 128
    ramp = np.sin(np.pi * (np.arange(patch) + 0.5) / patch) ** 2
    weight = np.outer(ramp, ramp).astype(np.float32)
    rng = np.random.default_rng(1)
    means = [float(c.mean()) for c in small]
    total = [np.zeros((SIZE, SIZE), np.float32) for _ in small]
    square = np.zeros((SIZE, SIZE), np.float32)
    for gy in range(0, SIZE, step):
        for gx in range(0, SIZE, step):
            ys, xs = (gy + int(rng.integers(0, step // 2)) + np.arange(patch)) % SIZE, (gx + int(rng.integers(0, step // 2)) + np.arange(patch)) % SIZE
            sy, sx = (int(rng.integers(0, side)) + np.arange(patch)) % side, (int(rng.integers(0, side)) + np.arange(patch)) % side
            at, take = np.ix_(ys, xs), np.ix_(sy, sx)
            for t, c, m in zip(total, small, means):
                t[at] += weight * (c[take] - m)
            square[at] += weight * weight
    return tuple(m + t / np.sqrt(np.maximum(square, 1e-6)) for t, m in zip(total, means))


def worn_maps(src, scan, tiles, keep, large):
    """RGBA = (normal.x, normal.y, HEIGHT 0..1, brightness relative to the scan's mean times 0.5, occlusion folded in).
    <src>/<scan>/<scan>_{diff,nor_gl,disp,ao}_2k.* as Poly Haven serves them; a scan without disp takes its brightness as height."""
    n = scan_file(src, scan, "nor_gl")
    ratio, lum = scan_ratio(src, scan, keep)
    disp = scan_file(src, scan, "disp")
    h = gray(disp) if disp is not None else _blur_wrap(lum, 1.5)
    lo, hi = np.percentile(h, 3), np.percentile(h, 97)
    h = np.clip((h - lo) / max(float(hi - lo), 1e-4), 0.0, 1.0)
    ao = scan_file(src, scan, "ao")
    if ao is not None:
        ratio = ratio * np.clip(gray(ao) + (1.0 - gray(ao).mean()), 0.0, 1.0)

    # single striking marks (a long crack, a dark spot) would give the repeat away: heal them with a shifted copy
    nx0, ny0 = n[:, :, 0], n[:, :, 1]
    road = scan == "asphalt_02"   # the runway: its stone grain at full strength, its three big cracks healed
    flaked = scan == "Concrete044C"   # ambientCG Concrete044C, CC0: cast concrete with its skin flaked off (about 2 m)
    if road:
        ratio = 1.0 + (ratio - 1.0) * 1.35
    if scan != "cracked_concrete":   # that one's cracks are the point, in patches only
        soft = _blur_wrap(ratio, 3.0)
        shifts = ((SIZE * 7 // 19, SIZE * 5 // 13), (SIZE * 3 // 11, SIZE * 13 // 17), (SIZE * 11 // 13, SIZE * 2 // 7))
        mark = (np.abs(soft - 1.0) > 3.0 * float(soft.std())).astype(np.float32)
        if road:   # the cracks: thin dark things that run long (single stones stay)
            dark = cv2.morphologyEx(soft, cv2.MORPH_CLOSE, np.ones((17, 17), np.uint8)) - soft
            thin = cv2.dilate((dark > 2.2 * float(dark.std())).astype(np.uint8), np.ones((5, 5), np.uint8))
            count, labels, stats, _ = cv2.connectedComponentsWithStats(thin)
            long_ = np.maximum(stats[:, cv2.CC_STAT_WIDTH], stats[:, cv2.CC_STAT_HEIGHT]) > SIZE // 24
            long_[0] = False
            mark = np.maximum(mark, long_[labels].astype(np.float32))
        mark = np.clip(_blur_wrap(cv2.dilate(mark, np.ones((15, 15), np.uint8)), 5.0) * 1.5, 0.0, 1.0)

        def heal(a):
            # each marked pixel from the first shifted copy that is clean there
            fill, left = np.roll(a, shifts[0], (0, 1)), np.roll(mark, shifts[0], (0, 1))
            for shift in shifts[1:]:
                fill = fill * (1.0 - left) + np.roll(a, shift, (0, 1)) * left
                left = left * np.roll(mark, shift, (0, 1))
            return a * (1.0 - mark) + fill * mark

        nx0, ny0, ratio, h = heal(nx0), heal(ny0), heal(ratio), heal(h)
        if road or flaked:   # no stripes: wheel tracks, seams, board lines
            for axis in (0, 1):
                band = _blur_wrap(np.repeat(ratio.mean(axis=axis, keepdims=True), SIZE, axis=axis), 3.0)
                ratio = ratio * (float(ratio.mean()) / np.maximum(band, 1e-3))

    def tile(a):
        return rs(np.tile(a, (tiles, tiles)))

    if road or scan == "gravel_concrete_03":   # one tile of random pieces at true grain size, not the same scan 3 x 3 or 4 x 4
        ratio = np.clip(ratio, ratio.mean() - 2.2 * ratio.std(), ratio.mean() + 2.2 * ratio.std())   # no striking stones
        nx, ny, ratio, h = synth((nx0, ny0, ratio, h), tiles)
    else:
        nx, ny, ratio, h = (tile(a) for a in (nx0, ny0, ratio, h))
    if large:   # one copy over the whole layer: only its wide pale and dark shapes, weak (its arcs and cracks blurred away)
        ratio = ratio * (1.0 + (_blur_wrap(scan_ratio(src, large, 1.0)[0], 24.0) - 1.0) * (0.9 if large == "aerial_asphalt_01" else 0.45))
    if road:   # grain only: nothing wider than about 1.5 m in the layer (large tone comes from the world, never tiled)
        ratio = ratio / np.maximum(_blur_wrap(ratio, 36.0), 1e-3)
    if flaked:   # tone from the all-flaked sister 044D (shape, height and normal stay 044C's); nothing over about .7 m
        ratio = tile(scan_ratio(src, "Concrete044D", keep)[0])
        ratio = np.minimum(ratio / np.maximum(_blur_wrap(ratio, 16.0), 1e-3), 1.1)
    if scan == "gravel_concrete_03":   # the base concrete: grain only, the same everywhere
        ratio = ratio / np.maximum(_blur_wrap(ratio, 36.0), 1e-3)
    return np.clip(nx, 0, 1), np.clip(ny, 0, 1), h, np.clip(ratio / max(float(ratio.mean()), 1e-3), 0.1, 1.95) * 0.5


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--worn", action="store_true", help="write concrete_detail_<pad|road>_worn.ktx2 from cracked_concrete_02 and asphalt_02")
    ap.add_argument("--src", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--ktx-exe", default=KTX)
    ap.add_argument("--size", type=int, default=1024, help="2048 writes concrete_detail_<pad|road>_2k.ktx2 for biomes whose rock layers are 2K (the array stacks equal sizes)")
    a = ap.parse_args()
    global SIZE
    SIZE = a.size
    suffix = "_2k" if SIZE == 2048 else ""
    os.makedirs(a.out, exist_ok=True)
    worn = tuple((role, lambda s, c=cfg: worn_maps(s, *c)) for role, *cfg in WORN)
    suffix = "_worn" if a.worn else suffix
    for name, fn in worn if a.worn else (("pad", pad_maps), ("road", road_maps)):
        nx, ny, rough, ao = fn(a.src)
        rgba = (np.stack([nx, ny, rough, ao], axis=2) * 255.0 + 0.5).astype(np.uint8)
        with tempfile.TemporaryDirectory() as td:
            png = os.path.join(td, "concrete_detail_%s.png" % name)
            Image.fromarray(rgba, "RGBA").save(png)
            out = os.path.join(a.out, "concrete_detail_%s%s.ktx2" % (name, suffix))
            if not pbr.cook_png_to_bc7(a.ktx_exe, png, out, "R8G8B8A8_UNORM", "linear", td, mips=True):
                sys.exit("cook failed: " + name)
            print("wrote", out, os.path.getsize(out), "bytes")


if __name__ == "__main__":
    main()
