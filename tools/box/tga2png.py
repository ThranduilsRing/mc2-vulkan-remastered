#!/usr/bin/env python3
"""Convert uncompressed or RLE 24/32-bit TGA files to PNG with the standard library only.

box_run copies back png/jpg/json/tsv only, so a `gpu:` row that takes TGA screenshots ends with this to bring them home.
Use: tga2png.py <dir-or-file> [...]   (writes <name>.png beside each .tga)
"""
import struct
import sys
import zlib
from pathlib import Path


def read_tga(path):
    d = Path(path).read_bytes()
    idlen, cmap, itype = d[0], d[1], d[2]
    w, h = struct.unpack("<HH", d[12:16])
    bpp, desc = d[16], d[17]
    if cmap or itype not in (2, 10) or bpp not in (24, 32):
        raise ValueError(f"{path}: unsupported TGA type={itype} bpp={bpp}")
    n = bpp // 8
    p = 18 + idlen
    px = bytearray()
    if itype == 2:
        px = d[p:p + w * h * n]
    else:
        while len(px) < w * h * n:
            c = d[p]; p += 1
            if c & 0x80:
                px += d[p:p + n] * ((c & 0x7F) + 1); p += n
            else:
                k = (c & 0x7F) + 1
                px += d[p:p + k * n]; p += k * n
    rows = [bytes(px[y * w * n:(y + 1) * w * n]) for y in range(h)]
    if not desc & 0x20:
        rows.reverse()
    out = bytearray()
    for r in rows:
        out.append(0)
        for x in range(w):
            b, g, rr = r[x * n], r[x * n + 1], r[x * n + 2]
            out += bytes((rr, g, b))
    return w, h, bytes(out)


def write_png(path, w, h, raw):
    def chunk(t, b):
        c = struct.pack(">I", len(b)) + t + b
        return c + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    Path(path).write_bytes(png)


def main(args):
    files = []
    for a in args:
        p = Path(a)
        files += sorted(p.rglob("*.tga")) if p.is_dir() else [p]
    for f in files:
        w, h, raw = read_tga(f)
        write_png(f.with_suffix(".png"), w, h, raw)
        print(f"tga2png: {f} -> {f.with_suffix('.png').name} {w}x{h}")
    return 0 if files else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
