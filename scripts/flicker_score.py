#!/usr/bin/env python3
"""Temporal flicker score for a still-camera burst (seq_*.png from run_frame_sequence.py --drot 0 --dpos 0,0).

WHAT: per-pixel luminance standard deviation over the N consecutive frames, reported per mask: all pixels, the shadow mask (pixels darker
than the burst's own median luminance by --shadow-drop, a proxy for shadow and decal darkening), the water mask (--water-box x0,y0,x1,y1 as
fractions of the frame, repeatable via --box name=x0,y0,x1,y1), and any --mask-png (white = in mask). Moving units raise the number, so score a
sim-frozen burst or a box that holds no mover. A static scene scores ~0 (the test pins it).
  py -3 scripts/flicker_score.py <dir with seq_*.png> [--box water=0.0,0.5,1.0,1.0] [--json out.json]
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path


def luma(img):
    import numpy as np
    a = np.asarray(img.convert("RGB"), dtype=np.float32)
    return 0.2126 * a[..., 0] + 0.7152 * a[..., 1] + 0.0722 * a[..., 2]


def mask_stats(std, mask) -> dict:
    n = int(mask.sum())
    if n == 0:
        return {"pixels": 0, "mean_std": None, "p99_std": None, "flicker_pct": None}
    v = std[mask]
    import numpy as np
    return {"pixels": n, "mean_std": round(float(v.mean()), 4), "p99_std": round(float(np.percentile(v, 99)), 4),
            "flicker_pct": round(float((v > 2.0).mean() * 100), 3)}


def hf_stats(hf, mask) -> dict:
    """Second-difference score: smooth motion (a wave, a walking mech) cancels, a frame-to-frame toggle does not."""
    if int(mask.sum()) == 0:
        return {"hf_mean": None, "hf_pct": None}
    v = hf[mask]
    return {"hf_mean": round(float(v.mean()), 4), "hf_pct": round(float((v > 6.0).mean() * 100), 3)}


def score(stack, masks: "dict") -> dict:
    """stack: (N,H,W) luminance. masks: name -> (H,W) bool. Adds the shadow proxy mask from the median frame."""
    import numpy as np
    std = stack.std(axis=0)
    med = np.median(stack, axis=0)
    hf = np.abs(stack[1:-1] - 0.5 * (stack[:-2] + stack[2:])).mean(axis=0) if stack.shape[0] >= 3 else np.zeros(std.shape, np.float32)
    out = {"frames": int(stack.shape[0]), "all": {**mask_stats(std, np.ones(std.shape, bool)), **hf_stats(hf, np.ones(std.shape, bool))}}
    for name, m in masks.items():
        out[name] = {**mask_stats(std, m), **hf_stats(hf, m)}
    return out


def shadow_mask(stack, drop: float):
    """Pixels darker than their 15x15 neighbourhood mean (of the median frame) by `drop` luma levels."""
    import numpy as np
    med = np.median(stack, axis=0)
    k = 15
    pad = np.pad(med, k // 2, mode="edge")
    c = np.cumsum(np.cumsum(pad, 0), 1)
    c = np.pad(c, ((1, 0), (1, 0)))
    h, w = med.shape
    s = c[k:k + h, k:k + w] - c[:h, k:k + w] - c[k:k + h, :w] + c[:h, :w]
    return (s / (k * k) - med) > drop


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dir", type=Path)
    ap.add_argument("--box", action="append", default=[], metavar="NAME=x0,y0,x1,y1", help="fractional box mask (repeatable)")
    ap.add_argument("--mask-png", action="append", default=[], metavar="NAME=path", help="white = in mask (repeatable)")
    ap.add_argument("--shadow-drop", type=float, default=12.0)
    ap.add_argument("--json", type=Path)
    a = ap.parse_args()
    import numpy as np
    from PIL import Image
    pngs = sorted(a.dir.glob("seq_*.png"))
    if len(pngs) < 2:
        print(f"[flicker] need >=2 seq_*.png in {a.dir}", file=sys.stderr)
        return 2
    stack = np.stack([luma(Image.open(p)) for p in pngs])
    h, w = stack.shape[1:]
    masks = {"shadow": shadow_mask(stack, a.shadow_drop)}
    for b in a.box:
        name, _, v = b.partition("=")
        x0, y0, x1, y1 = (float(t) for t in v.split(","))
        m = np.zeros((h, w), bool)
        m[int(y0 * h):int(y1 * h), int(x0 * w):int(x1 * w)] = True
        masks[name] = m
    for b in a.mask_png:
        name, _, path = b.partition("=")
        masks[name] = np.asarray(Image.open(path).convert("L").resize((w, h))) > 127
    res = score(stack, masks)
    for k, v in res.items():
        print(f"{k}: {v}")
    if a.json:
        a.json.write_text(json.dumps(res, indent=1), encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
