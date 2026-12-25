"""Pictures, letters and unit texts of MC1's own screens, for shell.py. Everything is read from the player's MC1 files."""

from __future__ import annotations

import io
import re
import struct
from pathlib import Path

SCALE = 3          # each MC1 pixel becomes 3 x 3: still sharp pixels, not a blur, when a 4K window enlarges them
CELL = 16          # one letter's square in a letter sheet
FONTS = ("white", "white10", "white12")
BULLET = 0x95      # MC1's letters have no picture here; the dot in front of a part goes there


def enlarge(im):
    from PIL import Image
    return im.resize((im.width * SCALE, im.height * SCALE), Image.NEAREST)


def picture(raw: bytes):
    """An MC1 TGA with its colour key (magenta) made see-through."""
    from PIL import Image, ImageChops
    im = Image.open(io.BytesIO(raw)).convert("RGBA")
    r, g, b, _ = im.split()
    key = ImageChops.multiply(ImageChops.multiply(r.point(lambda v: 255 * (v > 240)), b.point(lambda v: 255 * (v > 240))), g.point(lambda v: 255 * (v < 20)))
    im.paste((0, 0, 0, 0), (0, 0), key)  # black below the see-through pixels: a scaled picture mixes them into its edges
    return im


def shape_dots(raw: bytes, order):
    """({(x, y): palette index}, {(x, y): shape number}) of the parts `order` of an MC1 shape table laid over each other."""
    if raw[:4] != b"1.10":
        raw = raw[6:]
    count, dots, owner = struct.unpack_from("<I", raw, 4)[0], {}, {}
    for i in order:
        at = struct.unpack_from("<I", raw, 8 + 8 * i)[0] if i < count else 0
        if not at:
            continue
        x0, y0, x1, y1 = struct.unpack_from("<4i", raw, at + 8)
        if x1 < x0 or x1 > 400 or y1 > 400:
            continue
        p = at + 24
        for y in range(y0, y1 + 1):
            x = x0
            while (code := raw[p]) != 0:
                p += 1
                if code == 1:       # skip
                    x += raw[p]
                    p += 1
                elif code & 1:      # as they are
                    for k in range(code >> 1):
                        dots[x + k, y], owner[x + k, y] = raw[p + k], i
                    p, x = p + (code >> 1), x + (code >> 1)
                else:               # one colour repeated
                    for k in range(code >> 1):
                        dots[x + k, y], owner[x + k, y] = raw[p], i
                    p, x = p + 1, x + (code >> 1)
            p += 1
    return dots, owner


def shape(raw: bytes, palette, order, size):
    """The parts `order` of an MC1 shape table laid over each other in the middle of a picture of `size`, feet at the bottom."""
    from PIL import Image
    dots, _ = shape_dots(raw, order)
    out = Image.new("RGBA", size)
    if dots:
        dx, dy = (size[0] - 1 - max(x for x, _ in dots)) // 2, size[1] - 1 - max(y for _, y in dots)
        for (x, y), c in dots.items():
            if 0 <= x + dx < size[0] and 0 <= y + dy < size[1]:
                out.putpixel((x + dx, y + dy), (*palette[3 * c:3 * c + 3], 255))
    return out


def letters(misc, out: Path) -> None:
    """letters.fit and one sheet per size: white letters, the page gives the colour."""
    from PIL import Image
    text = ["FITini", ""]
    for n, font in enumerate(FONTS):
        raw = misc.read(f"data/fonts/{font}.fnt")
        count, height = struct.unpack_from("<II", raw, 4)
        sheet, widths = Image.new("RGBA", (16 * CELL, 16 * CELL), (255, 255, 255, 0)), [0] * 256
        for c in range(32, min(256, count)):
            at = struct.unpack_from("<I", raw, 16 + 4 * c)[0]
            wide = struct.unpack_from("<I", raw, at)[0]
            dots = [(i % wide, i // wide) for i in range(wide * height) if raw[at + 4 + i] != 255] if 0 < wide <= CELL else []
            if c == BULLET:
                wide, dots = 7, [(x, y + height // 2 - 2) for y in range(4) for x in range(1, 5) if (x, y) not in ((1, 0), (4, 0), (1, 3), (4, 3))]
            widths[c] = min(wide, CELL)
            for x, y in dots:
                sheet.putpixel((c % 16 * CELL + x, c // 16 * CELL + y), (255, 255, 255, 255))
        enlarge(sheet).save(out / f"letters{n}.png")
        text += [f"[Letters{n}]", f"l Height = {height}", f"l Cell = {CELL}", f'st Art = "letters{n}.png"',
                 *[f'st Widths{q} = "{bytes(widths[64 * q:64 * q + 64]).hex()}"' for q in range(4)], ""]
    (out / "letters.fit").write_bytes(("\r\n".join(text) + "FITend\r\n").encode("latin-1"))


def number(text: str, key: str) -> int:
    found = re.search(rf"(?m)^\s*\w+\s+{key}\s*=\s*(-?\d+)", text)
    return int(found[1]) if found else 0


def units(read_art, art, misc, missions, variants: dict, describe, out: Path) -> int:
    """Per variant of this mod (<file>_<number>): MC1's small picture, line drawing, name plates, letter tabs, height strip and description."""
    from PIL import Image
    descriptions = dict(re.findall(r'\[Desc(\d+)\][^\[]*?DescString\s*=\s*"([^"]*)"', misc.read("data/objects/desc.fit").decode("latin-1")))
    palette = Image.open(io.BytesIO(read_art("lsrupm05"))).getpalette()
    done, missing, picked = {}, 0, {}
    for profile, own in variants.items():
        name = f"data/missions/profiles/{profile.lower()}.fit"
        if not missions.has(name):
            missing += 1
            continue
        text, key = missions.read(name).decode("latin-1"), f"{own['csv'].lower()}_{own['variant']}"
        n, kind = number(text, "NameIndex"), min(2, number(text, "NameVariant"))
        car = own.get("car", False)
        if (car, n) not in done:
            small, drawing, parts = (f"vi1{n:02d}", f"vr1{n:02d}", [5, 6, *range(5)]) if car else (f"mi{n:02d}", f"mechrep{n:02d}", [20, 19, *range(11, 19), *range(11)])
            done[car, n] = (enlarge(shape(art.read(f"data/art/{small}.shp"), palette, range(8), (25, 30))), enlarge(shape(art.read(f"data/art/{drawing}.shp"), palette, parts, (76, 101))))
        picked[own['csv'].lower()] = min(picked.get(own['csv'].lower(), (profile, car, n)), (profile, car, n))
        done[car, n][0].save(out / f"unit_{key}.png")
        done[car, n][1].save(out / f"rep_{key}.png")
        family = "v" if car else "m" + "awj"[kind]
        for ours, theirs, width in (("plate", f"lscfl{family}{n:02d}", 106), ("shop", f"lspfl{family}{n:02d}", 200), *(() if car else (("tall", f"lscdsm{n:02d}", 14),))):
            if raw := read_art(theirs):
                plate = Image.new("RGBA", (width, picture(raw).height))   # a vehicle's name is longer than a 'Mech's
                plate.paste(picture(raw), (0, 0))
                enlarge(plate).save(out / f"{ours}_{key}.png")
            else:
                missing += 1
        (out / f"info_{key}.txt").write_bytes(describe(descriptions.get(str(number(text, "DescIndex")), "")).encode("latin-1", "replace"))
        if car:
            (out / f"name_{key}.txt").write_text(re.search(r'(?m)^st Name\s*=\s*"([^"]*)"', text)[1])
            continue
        tabs = Image.new("RGBA", (57, 18))
        for i in range(3):
            tabs.paste(picture(read_art(f"lspbim0{(4 if i == kind else 7) + i}")), (19 * i, 0))
        enlarge(tabs).save(out / f"tabs_{key}.png")
        (out / f"name_{key}.txt").write_text(re.search(r'(?m)^st MechType\s*=\s*"([^"]*)"', text)[1])
    from . import hudstrip   # the mission bar's own pictures, one set per chassis file (the lowest profile's picture)
    hudstrip.write({stem: (*shape_dots(art.read(f"data/art/{'vi1' if car else 'mi'}{n:02d}.shp"), range(8)), car) for stem, (_, car, n) in picked.items()},
                   out.parents[1] / "art")
    return missing


# A row of MC1's panels that says what our units do not have (structure): the panel's own stone over them,
# (picture, box to cover, corner of a clean piece in the picture named last).
COVER = (("lspbim00", (128, 43, 168, 52), (128, 62), "lspbim00"),
         ("lsciim", (128, 17, 168, 26), (128, 50), "lsciim"))


def covered(stem: str, im, read_art):
    for name, (x0, y0, x1, y1), (sx, sy), source in COVER:
        if name == stem and (raw := read_art(source)):
            im.paste(picture(raw).crop((sx, sy, sx + x1 - x0, sy + y1 - y0)), (x0, y0))
    return im


def track(read_art, height: int):
    """A scroll bar of any height, cut from MC1's longest one."""
    from PIL import Image
    im, out = picture(read_art("lscsb00")), Image.new("RGBA", (13, height))
    out.paste(im.crop((0, 0, 13, height - 14)), (0, 0))
    out.paste(im.crop((0, im.height - 14, 13, im.height)), (0, height - 14))
    return out
