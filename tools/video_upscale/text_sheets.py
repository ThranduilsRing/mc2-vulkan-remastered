#!/usr/bin/env python3
"""Labelled contact sheets of source frames per size class, for a baked-in-text inventory.
usage: text_sheets.py inventory.json movies_dir out_dir   (writes <class>.png; N frames per clip, tile width by class)"""
import json, os, subprocess, sys, tempfile
from PIL import Image, ImageDraw

CLASSES = {  # name -> (predicate, frames per clip, tile width, columns)
    "c256": (lambda x: (x["w"], x["h"]) == (256, 256), 3, 192, 9),
    "c128": (lambda x: (x["w"], x["h"]) == (128, 72), 3, 170, 10),
    "c320_240": (lambda x: (x["w"], x["h"]) == (320, 240), 6, 320, 6),
    "cinema": (lambda x: x["name"].upper().startswith("CINEMA"), 16, 320, 6),
    "c640": (lambda x: x["w"] == 640 or x["name"].startswith(("PLANET", "tangoend")), 6, 320, 6),
}


def main(argv):
    inv = json.load(open(argv[1])); movies = argv[2]; out = argv[3]; os.makedirs(out, exist_ok=True)
    for cname, (pred, n, tw, cols) in CLASSES.items():
        clips = [x for x in inv if pred(x)]
        tiles = []
        for x in clips:
            t = tempfile.mkdtemp()
            # background-launch: allow rented Linux GPU upscale host only (ffmpeg/SeedVR2); never run on the PC, never the game
            subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", os.path.join(movies, x["name"]), "-fps_mode", "passthrough", os.path.join(t, "%06d.png")], creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            fs = sorted(os.listdir(t), key=lambda f: int(os.path.splitext(f)[0]))
            for i in range(n):
                f = fs[int((i + 0.5) * len(fs) / n)]
                im = Image.open(os.path.join(t, f)).convert("RGB"); th = int(im.height * tw / im.width)
                tile = Image.new("RGB", (tw, th + 11)); tile.paste(im.resize((tw, th), Image.LANCZOS), (0, 11))
                ImageDraw.Draw(tile).text((2, 0), x["name"].rsplit(".", 1)[0] + " %d" % (int((i + 0.5) * len(fs) / n) + 1), fill=(255, 255, 0))
                tiles.append(tile)
            for f in fs: os.remove(os.path.join(t, f))
            os.rmdir(t)
        if not tiles:
            print(cname, 0, "skipped (no clips)"); continue
        H = max(tl.height for tl in tiles); rows = (len(tiles) + cols - 1) // cols
        sheet = Image.new("RGB", (cols * tw, rows * H))
        for i, tl in enumerate(tiles): sheet.paste(tl, ((i % cols) * tw, (i // cols) * H))
        sheet.save(os.path.join(out, cname + ".png")); print(cname, len(clips), sheet.size)


if __name__ == "__main__":
    main(sys.argv)
