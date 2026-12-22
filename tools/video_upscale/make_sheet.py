#!/usr/bin/env python3
"""Side-by-side sample sheets. usage: make_sheet.py <seg_dir> <out_root> <sheet_dir> [model ...]
Per clip: rows = frames 5/22/40, cols = original (bilinear x4) | each model; cells are a centre crop at 4x.
Plus a temporal strip: 5 consecutive frames (20..24) of each clip, rows = models."""
import sys
from pathlib import Path
from PIL import Image, ImageDraw
seg, root, sheets = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
models = sys.argv[4:]
sheets.mkdir(parents=True, exist_ok=True)
CW, CH = 480, 360

def get(clip, model, idx):
    if model == "orig":
        im = Image.open(seg / clip / f"{idx:04d}.png").convert("RGB")
        return im.resize((im.width * 4, im.height * 4), Image.BILINEAR)
    p = root / model / clip / f"{idx:04d}.png"
    if model == "seedvr2": p = root / model / clip / f"{clip}.in" / f"{clip}.in_{idx-1:06d}.png"
    if not p.exists():
        p = next(iter(sorted((root / model / clip).glob(f"*{idx:04d}*.png"))), None) if (root / model / clip).exists() else None
    return Image.open(p).convert("RGB") if p else None

def crop(im, cw, ch, cx=0.5, cy=0.5):
    if im is None: return Image.new("RGB", (cw, ch), (60, 0, 60))
    l = int(min(max(im.width * cx - cw / 2, 0), max(im.width - cw, 0))); t = int(min(max(im.height * cy - ch / 2, 0), max(im.height - ch, 0)))
    return im.crop((l, t, l + cw, t + ch))

def label(im, text):
    d = ImageDraw.Draw(im); d.rectangle((0, 0, 8 * len(text) + 6, 14), fill=(0, 0, 0)); d.text((3, 2), text, fill=(255, 255, 0)); return im

# optional per-clip crop centres (fractions)
CENTRE = {"NODE_13": (0.5, 0.35)}
for clip in sorted(p.name for p in seg.iterdir()):
    cols = ["orig"] + models
    cx, cy = CENTRE.get(clip, (0.5, 0.5))
    sheet = Image.new("RGB", (CW * len(cols), CH * 3))
    for r, idx in enumerate((5, 22, 40)):
        for c, m in enumerate(cols):
            sheet.paste(label(crop(get(clip, m, idx), CW, CH, cx, cy), f"{m} f{idx}"), (c * CW, r * CH))
    sheet.save(sheets / f"{clip}_sheet.png")
    SW = 256
    strip = Image.new("RGB", (SW * 5, SW * len(cols)))
    for r, m in enumerate(cols):
        for c, idx in enumerate(range(20, 25)):
            strip.paste(label(crop(get(clip, m, idx), SW, SW, cx, cy), f"{m} f{idx}"), (c * SW, r * SW))
    strip.save(sheets / f"{clip}_strip.png")
print("ok")
