"""Bake procedural UV-space materials and a complete inspectable PNG mip chain."""
import math
import random

import numpy as np
from PIL import Image, ImageDraw


def bark_maps(config, size):
    material = config["bark_material"]
    rng = np.random.default_rng(config["seed"])
    y, x = np.mgrid[:size, :size].astype(np.float32) * (2 * np.pi / size)
    phase = rng.uniform(0, 2 * np.pi, 7)
    warp = 1.4 * np.sin(y + phase[0]) + .8 * np.sin(3*y + 2*x + phase[1])
    if config["form"] == "palm":
        ridges = np.cos(12*y + .9*np.sin(2*x) + .32*np.sin(7*x + phase[2]))
        ridges = np.exp(-5 * (1 - ridges)) + .13 * np.sin(61*x + warp)
    else:
        ridges = np.cos(13*x + warp + .55*np.sin(5*x + 2*y + phase[2]))
        ridges = np.exp(-3.6*(1-ridges)) + .27*np.cos(31*x + 2*warp)
    relief = (.62 - .4*ridges + .08*np.sin(43*x + 9*y + phase[3])
              + .08*np.sin(7*x + 3*y + phase[4]))
    color = np.array(material["color"], dtype=np.float32)
    rgb = np.clip(color * (.45 + .84*relief[..., None]), 0, 255).astype("uint8")
    dx = (np.roll(relief, -1, 1) - np.roll(relief, 1, 1))*size/100
    dy = (np.roll(relief, -1, 0) - np.roll(relief, 1, 0))*size/100
    n = np.stack((-dx, dy, np.ones_like(dx)), -1)
    n /= np.linalg.norm(n, axis=2, keepdims=True)
    return Image.fromarray(rgb), Image.fromarray(((n+1)*127.5).astype("uint8")), Image.new("L", (size, size), 255)


def leaf_maps(config, size):
    # Four isolated atlas cells. Draw at double size to retain thin silhouette edges.
    rng = random.Random(config["seed"])
    canvas = size*2
    base = config["leaf_card_set"]["color"]
    fill = Image.new("RGBA", (canvas, canvas), (*base, 0))
    normal = Image.new("RGB", fill.size, (128, 128, 255))
    paint, relief = ImageDraw.Draw(fill), ImageDraw.Draw(normal)
    cell = canvas/2
    form = config["form"]
    for tile in range(4):
        def point(x, y):
            return ((tile % 2 + x)*cell, (tile//2 + 1-y)*cell)

        tone = rng.uniform(.85, 1.13)

        def color(k):
            return tuple(min(255, int(c*k*tone)) for c in base) + (255,)

        def blade(start, end, width, tint):
            ax, ay = start
            bx, by = end
            length = math.hypot(bx-ax, by-ay)
            nx, ny = -(by-ay)/length*width, (bx-ax)/length*width
            midx, midy = ax*.43 + bx*.57, ay*.43 + by*.57
            root, tip = point(ax, ay), point(bx, by)
            for side in [-1, 1]:
                poly = [root, point(ax*.75+bx*.25+side*nx*.72, ay*.75+by*.25+side*ny*.72),
                        point(midx+side*nx, midy+side*ny),
                        point(ax*.2+bx*.8+side*nx*.55, ay*.2+by*.8+side*ny*.55), tip]
                paint.polygon(poly, fill=color(tint*(1+.10*side)))
                relief.polygon(poly, fill=(int(128+33*side*nx/width), int(128+33*side*ny/width), 250))
            paint.line([root, tip], fill=color(tint*1.30), width=max(1, int(cell*.004)))

        if form == "palm":
            blade((.49, .035), (.54, .965), .24, 1.)
        else:
            count = 7 if form == "broadleaf" else 34
            width = .077 if form == "broadleaf" else .012
            stem = [point(.49+.065*math.sin(t*2+tile), .055+t*.84) for t in np.linspace(0, 1, 32)]
            paint.line(stem, fill=color(.69), width=max(2, int(cell*.019)))
            for i in range(count):
                t = (i+.25)/count
                for side in [-1, 1]:
                    y = .045+.78*t+(side+1)*.006
                    x = .49+.065*math.sin(t*2+tile)
                    span = (.29+.075*math.sin(math.pi*t))*(1-.65*t**3)
                    end = (x+side*span*rng.uniform(.85, 1.04), min(.964, y+rng.uniform(.09, .20)))
                    blade((x, y), end, width*rng.uniform(.83, 1.1), rng.uniform(.84, 1.15))
            blade((.49+.065*math.sin(2+tile), .81), (.52, .967), width*.76, 1.14)
    fill = fill.resize((size, size), Image.Resampling.LANCZOS)
    normal = normal.resize(fill.size, Image.Resampling.LANCZOS)
    return fill, normal, fill.getchannel("A")


def bake(config, root):
    for group, maker in [("bark", bark_maps), ("leaf", leaf_maps)]:
        size = config["texture_sizes"][group]
        color, normal, opacity = maker(config, size)
        write_chain(root, group, color, normal, opacity)


def write_chain(root, group, color, normal, opacity):
    size = color.width
    while size:
        for channel, img in [("albedo", color), ("normal", normal), ("opacity", opacity)]:
            target = root / "textures" / f"{group}_{channel}_{size}.png"
            target.parent.mkdir(parents=True, exist_ok=True)
            img.save(target, compress_level=7)
        size //= 2
        if size:
            color = color.resize((size, size), Image.Resampling.BOX)
            opacity = opacity.resize((size, size), Image.Resampling.BOX)
            vectors = np.asarray(normal.resize((size, size), Image.Resampling.BOX)).astype(float)/127.5-1
            vectors /= np.maximum(1e-9, np.linalg.norm(vectors, axis=2, keepdims=True))
            normal = Image.fromarray(np.rint((vectors+1)*127.5).astype("uint8"))


def far_mips(root):
    for i in range(2):
        with Image.open(root / "textures" / f"far_view{i}.png") as source:
            color = source.convert("RGBA")
        while True:
            size = color.width
            color.getchannel("A").save(root / "textures" / f"far_view{i}_opacity_{size}.png")
            if size == 1:
                break
            color = color.resize((size//2, size//2), Image.Resampling.BOX)
            color.save(root / "textures" / f"far_view{i}_{color.width}.png")
