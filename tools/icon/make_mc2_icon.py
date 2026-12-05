#!/usr/bin/env python3
"""Build res/icons/mc2.ico (+ source PNGs) from the game's own MechCommander 2 "V" emblem.

Source: <srcdata>/art_4x_gpu/mcl_splashscreenintro_1.tga (4x of the stock art/mcl_splashscreenintro_1.tga,
the cracked blue V of the MECH-V-COMMANDER logo). Output sizes 16..256; 256 is PNG-compressed.
Usage: make_mc2_icon.py [srcdata_dir] (default A:/Games/mc2-srcdata)
"""
import io
import struct
import sys
from pathlib import Path

from PIL import Image, ImageFilter

SIZES = (16, 20, 24, 32, 40, 48, 64, 128, 256)
OUT = Path(__file__).resolve().parents[2] / "res" / "icons"


def emblem(src_dir: Path) -> Image.Image:
    p = src_dir / "art_4x_gpu" / "mcl_splashscreenintro_1.tga"
    if not p.exists():
        p = src_dir / "art" / "mcl_splashscreenintro_1.tga"
    im = Image.open(p).convert("RGBA")
    return im.crop(im.getchannel("A").point(lambda v: 255 if v > 8 else 0).getbbox())


def render(em: Image.Image, n: int) -> Image.Image:
    margin = 0.02 if n <= 32 else 0.06
    s = n * (1 - 2 * margin) / max(em.size)
    w, h = max(1, round(em.width * s)), max(1, round(em.height * s))
    # premultiply so transparent-edge colour does not bleed into the downscale
    r, g, b, a = em.split()
    pm = Image.merge("RGBA", (Image.composite(r, Image.new("L", r.size), a),
                              Image.composite(g, Image.new("L", g.size), a),
                              Image.composite(b, Image.new("L", b.size), a), a))
    small = pm.resize((w, h), Image.LANCZOS)
    if n <= 32:
        small = small.filter(ImageFilter.UnsharpMask(radius=0.6, percent=60, threshold=0))
    sr, sg, sb, sa = small.split()
    out = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    out.alpha_composite(small, ((n - w) // 2, (n - h) // 2))
    return out


def write_ico(path: Path, imgs):
    entries = []
    for im in imgs:
        n = im.width
        if n >= 256:  # PNG-compressed 256
            b = io.BytesIO()
            im.save(b, "PNG")
            data = b.getvalue()
        else:  # BMP-in-ICO: 32bpp bottom-up + AND mask
            px = im.tobytes("raw", "BGRA")
            rows = [px[y * n * 4:(y + 1) * n * 4] for y in range(n)][::-1]
            androw = ((n + 31) // 32) * 4
            data = (struct.pack("<IiiHHIIiiII", 40, n, n * 2, 1, 32, 0, 0, 0, 0, 0, 0)
                    + b"".join(rows) + b"\0" * (androw * n))
        entries.append((n, data))
    hdr = struct.pack("<HHH", 0, 1, len(entries))
    off = 6 + 16 * len(entries)
    body = b""
    for n, data in entries:
        hdr += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(data), off + len(body))
        body += data
    path.write_bytes(hdr + body)


def main():
    if len(sys.argv) < 2:
        sys.exit("usage: make_mc2_icon.py <stock art source dir>")
    src = Path(sys.argv[1])
    em = emblem(src)
    OUT.mkdir(parents=True, exist_ok=True)
    imgs = [render(em, n) for n in SIZES]
    for n, im in zip(SIZES, imgs):
        if n in (16, 32, 48, 256):
            im.save(OUT / f"mc2_{n}.png")
    imgs[-1].save(OUT / "mc2.png")  # Linux window/desktop icon
    write_ico(OUT / "mc2.ico", imgs)
    print("wrote", OUT / "mc2.ico")


if __name__ == "__main__":
    main()
