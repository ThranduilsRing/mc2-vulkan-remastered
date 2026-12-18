#!/usr/bin/env python3
"""Per size class listing of inventory.json, plus a labelled contact sheet of frame 8 for one width class.
usage: peek_class.py inventory.json movies_dir out_sheet.png [width]"""
import json, subprocess, sys, os, collections, tempfile
from PIL import Image, ImageDraw

inv = json.load(open(sys.argv[1])); movies = sys.argv[2]; out = sys.argv[3]
width = int(sys.argv[4]) if len(sys.argv) > 4 else 128
g = collections.defaultdict(list)
for x in inv:
    g[(x["w"], x["h"])].append(x)
for k, v in g.items():
    print(k, "clips", len(v), "frames", sum(a["frames"] for a in v), "audio", sum(bool(a["audio"]) for a in v))
    print("  ", [a["name"].rsplit(".", 1)[0] for a in v][:80])
sel = [x["name"] for x in inv if x["w"] == width]
tmp = tempfile.mkdtemp(); C, W, H = 8, 256, 144
im = Image.new("RGB", (C * W, ((len(sel) + C - 1) // C) * (H + 12)))
dr = ImageDraw.Draw(im)
for i, s in enumerate(sel):
    p = os.path.join(tmp, "f.png")
    # background-launch: allow rented Linux GPU upscale host only (ffmpeg/SeedVR2); never run on the PC, never the game
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", os.path.join(movies, s), "-vf", "select=eq(n\\,8),scale=%d:%d" % (W, H), "-frames:v", "1", p], creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    x, y = (i % C) * W, (i // C) * (H + 12)
    if os.path.exists(p):
        im.paste(Image.open(p), (x, y + 12)); os.remove(p)
    dr.text((x + 2, y), s.rsplit(".", 1)[0], fill=(255, 255, 0))
im.save(out)
