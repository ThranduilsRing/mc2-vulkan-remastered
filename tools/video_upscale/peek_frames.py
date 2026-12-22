#!/usr/bin/env python3
"""Contact strip of N evenly spaced decoded frames of one clip (optionally within frames a0..a1). usage: peek_frames.py clip out.png [n=8] [scale_w=256] [a0] [a1]"""
import subprocess, sys, tempfile, os, json
from PIL import Image


def frame_files(names):
    """PNG names in numeric frame order (%05d widens past 99999, so lexical order breaks)."""
    return sorted(names, key=lambda f: int(os.path.splitext(f)[0]))


def main():
    clip, out = sys.argv[1], sys.argv[2]
    n = int(sys.argv[3]) if len(sys.argv) > 3 else 8
    W = int(sys.argv[4]) if len(sys.argv) > 4 else 256
    t = tempfile.mkdtemp()
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", clip, "-fps_mode", "passthrough", os.path.join(t, "%05d.png")], check=True, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    fs = frame_files(os.listdir(t))
    a0 = int(sys.argv[5]) if len(sys.argv) > 5 else 1; a1 = int(sys.argv[6]) if len(sys.argv) > 6 else len(fs)
    pick = [fs[a0 - 1 + int(i * (a1 - a0) / max(n - 1, 1))] for i in range(n)]
    ims = [Image.open(os.path.join(t, f)).convert("RGB") for f in pick]
    h = int(ims[0].height * W / ims[0].width)
    cols = min(n, 4)
    sheet = Image.new("RGB", (cols * W, ((n + cols - 1) // cols) * h))
    for i, im in enumerate(ims):
        sheet.paste(im.resize((W, h), Image.NEAREST), ((i % cols) * W, (i // cols) * h))
    sheet.save(out)
    print(len(fs), "frames", pick)


if __name__ == "__main__":
    main()
