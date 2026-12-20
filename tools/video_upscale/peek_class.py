#!/usr/bin/env python3
"""Per size class listing of inventory.json, plus a labelled contact sheet of frame 8 for one width class.
usage: peek_class.py inventory.json movies_dir out_sheet.png [width]"""
import json, subprocess, sys, os, collections, tempfile
from PIL import Image, ImageDraw


def extract_frame(movie, p, W, H):
    """Decode frame 8 of movie to p; True only if ffmpeg succeeded and wrote an image."""
    if os.path.exists(p): os.remove(p)
    # background-launch: allow rented Linux GPU upscale host only (ffmpeg/SeedVR2); never run on the PC, never the game
    r = subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", movie, "-vf", "select=eq(n\\,8),scale=%d:%d" % (W, H), "-frames:v", "1", p], creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    return r.returncode == 0 and os.path.exists(p) and os.path.getsize(p) > 0


def main(argv):
    inv = json.load(open(argv[1])); movies = argv[2]; out = argv[3]
    width = int(argv[4]) if len(argv) > 4 else 128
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
    failed = []
    for i, s in enumerate(sel):
        p = os.path.join(tmp, "f.png")
        ok = extract_frame(os.path.join(movies, s), p, W, H)
        x, y = (i % C) * W, (i // C) * (H + 12)
        if ok:
            with Image.open(p) as f: im.paste(f, (x, y + 12))
            os.remove(p)
        else:
            failed.append(s)
            print("FAILED to extract frame 8 (missing, corrupt, or shorter than nine frames):", s, file=sys.stderr)
        dr.text((x + 2, y), s.rsplit(".", 1)[0], fill=(255, 255, 0))
    if failed:
        print("peek_class: %d of %d clips failed; no sheet written" % (len(failed), len(sel)), file=sys.stderr)
        return 1
    im.save(out)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
