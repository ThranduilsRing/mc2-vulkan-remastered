#!/usr/bin/env python3
"""Toy-vs-game effect parity numbers and pick sheets (docs/toy-fx-loop.md, "Parity").

An effect picture is isolated from the scene by subtracting the same view without the effect: delta = fire - no-fire, per pixel.
The toy and the game share the camera, the effect and its age, not the terrain, so only the deltas are compared:

  mask      = pixels whose delta exceeds --thr in any channel (minus pixels that already change between two no-fire frames: HUD, idle animation)
  px_diff   = 1 - sum(min(|dg|,|dt|)) / sum(max(|dg|,|dt|)) over the union of both masks, on the luma of the delta  (0 = identical effect pixels)
  iou       = |game mask & toy mask| / |game mask | toy mask|
  length    = the longest distance between two mask pixels (the bolt's visible length, px), per image

  fx_parity.py compare --game FIRE.png --game-bg BG.png [BG2.png ...] --toy FIRE.png --toy-bg BG.png --out DIR --name NAME [--thr 12]
Writes DIR/NAME_pick.png (toy | game | toy mask | game mask | difference) and prints one JSON line of the numbers.
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image


def load(path: str) -> np.ndarray:
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.int16)


def dilate(mask: np.ndarray, n: int = 2) -> np.ndarray:
    out = mask.copy()
    for _ in range(n):
        p = np.pad(out, 1)
        out = p[:-2, :-2] | p[:-2, 1:-1] | p[:-2, 2:] | p[1:-1, :-2] | p[1:-1, 1:-1] | p[1:-1, 2:] | p[2:, :-2] | p[2:, 1:-1] | p[2:, 2:]
    return out


def luma(delta: np.ndarray) -> np.ndarray:
    return np.abs(delta[..., 0] * 0.2126 + delta[..., 1] * 0.7152 + delta[..., 2] * 0.0722)


def extent(mask: np.ndarray) -> float:
    ys, xs = np.nonzero(mask)
    if len(xs) < 2:
        return 0.0
    pts = np.stack([xs, ys], 1).astype(np.float64)
    # the farthest pair is within a couple of pixels of the farthest pair of the hull corners: use the principal axis extent
    c = pts - pts.mean(0)
    _, _, vt = np.linalg.svd(c, full_matrices=False)
    t = c @ vt[0]
    return float(t.max() - t.min())


def effect(fire: np.ndarray, bgs: "list[np.ndarray]", thr: int):
    bg = np.median(np.stack(bgs), axis=0).astype(np.int16) if len(bgs) > 1 else bgs[0]
    noise = np.zeros(fire.shape[:2], bool)
    for b in bgs:
        noise |= (np.abs(b - bg).max(axis=2) > thr)
    delta = fire - bg
    mask = (np.abs(delta).max(axis=2) > thr) & ~dilate(noise, 2)
    return delta, mask


def compare(game: str, game_bg: "list[str]", toy: str, toy_bg: "list[str]", thr: int) -> dict:
    dg, mg = effect(load(game), [load(p) for p in game_bg], thr)
    dt, mt = effect(load(toy), [load(p) for p in toy_bg], thr)
    union = mg | mt
    lg, lt = luma(dg), luma(dt)
    den = float(np.maximum(lg, lt)[union].sum())
    num = float(np.minimum(lg, lt)[union].sum())
    return {
        "game_px": int(mg.sum()), "toy_px": int(mt.sum()), "iou": round(float((mg & mt).sum() / max(union.sum(), 1)), 4),
        "px_diff_pct": round(100.0 * (1.0 - num / den), 2) if den > 0 else None,
        "game_len_px": round(extent(mg), 1), "toy_len_px": round(extent(mt), 1),
        "_dg": dg, "_dt": dt, "_mg": mg, "_mt": mt,
    }


def sheet(game: str, toy: str, r: dict, out: Path) -> None:
    def tile(a): return Image.fromarray(a.astype(np.uint8))
    def gain(d): return np.clip(np.abs(d) * 3, 0, 255)
    mg, mt = r["_mg"], r["_mt"]
    diff = np.zeros(mg.shape + (3,), np.uint8)
    diff[mt & ~mg] = (60, 120, 255)      # toy only: blue
    diff[mg & ~mt] = (255, 90, 60)       # game only: red
    diff[mt & mg] = (230, 230, 230)      # both: white
    tiles = [Image.open(toy).convert("RGB"), Image.open(game).convert("RGB"), tile(gain(r["_dt"])), tile(gain(r["_dg"])), Image.fromarray(diff)]
    w, h = tiles[0].size
    s = 0.5
    sheet_im = Image.new("RGB", (int(w * s) * 3, int(h * s) * 2))
    for i, t in enumerate(tiles):
        sheet_im.paste(t.resize((int(w * s), int(h * s))), ((i % 3) * int(w * s), (i // 3) * int(h * s)))
    sheet_im.save(out)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["compare"])
    ap.add_argument("--game", required=True)
    ap.add_argument("--game-bg", nargs="+", required=True)
    ap.add_argument("--toy", required=True)
    ap.add_argument("--toy-bg", nargs="+", required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--name", required=True)
    ap.add_argument("--thr", type=int, default=12)
    a = ap.parse_args(argv)
    a.out.mkdir(parents=True, exist_ok=True)
    r = compare(a.game, a.game_bg, a.toy, a.toy_bg, a.thr)
    sheet(a.game, a.toy, r, a.out / f"{a.name}_pick.png")
    print(json.dumps({"name": a.name, **{k: v for k, v in r.items() if not k.startswith("_")}}))
    return 0


if __name__ == "__main__":
    sys.exit(main())
