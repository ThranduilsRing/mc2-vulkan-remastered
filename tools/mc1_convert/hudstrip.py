"""The mission bar's own pictures for MC1's 'Mechs and vehicles: <chassis stem>_hud_<W>x<H>.tga in data/art (row 0 front, row 1 back).

MC1's small unit pictures (mi<nn>.shp, vi1<nn>.shp) are shape tables whose parts ARE the body regions, so every pixel knows its part and
no region has to be guessed: the part-by-part damage colouring the bar paints keeps working. Pixels get the stock palette's exact shade
values (code/mechicon.cpp damageColors[0], the region number added to the red channel), as tools/bt2018_mechs/render_icons.py writes them.
The bigger cells scale the 25x30 picture with the same factor in both directions, nearest, so the exact values survive.
"""

from __future__ import annotations

from pathlib import Path

SIZES = ((25, 30), (32, 38), (40, 48))
SHADES = ((194, 229, 255), (92, 150, 194), (0, 83, 146))     # damageColors[0][0..2]
SHADE_OF = {234: 0, 232: 1, 231: 2}                          # MC1's three greens, light to dark
# MC2 body regions: 0 LeftLeg 1 RightLeg 2 LeftArm 3 RightArm 4 RightTorso 5 LeftTorso 6 CenterTorso 7 Head. MC1's shape numbers 0 head, 1 centre
# torso, 2/3 side torsos, 4/5 arms, 6/7 legs; of a pair the part drawn further left is the 'Mech's right (the front view faces us).
MECH_PAIRS = ((2, (4, 5)), (4, (3, 2)), (6, (1, 0)))
# MC2 ground vehicle regions: 0 front 1 rear 2 left 3 right 4 turret. MC1's vi shape numbers: 0 top (front), 1 left, 2 right, 3 bottom (rear), 4 turret.
CAR_REGION = {0: 0, 1: 2, 2: 3, 3: 1, 4: 4}


def regions(owner: dict, car: bool) -> dict:
    """{shape number: MC2 region} for one picture."""
    if car:
        return dict(CAR_REGION)
    out = {0: 7, 1: 6}
    for first, (low, high) in MECH_PAIRS:
        mean = [(lambda xs: sum(xs) / len(xs) if xs else 0)([x for (x, _), q in owner.items() if q == p]) for p in (first, first + 1)]
        a, b = (first, first + 1) if mean[0] <= mean[1] else (first + 1, first)
        out[a], out[b] = low, high
    return out


def cell(dots: dict, owner: dict, car: bool) -> dict:
    """{(x, y): (region, shade)} of the 25x30 picture, placed as shell_art.shape places it (centred, feet at the bottom)."""
    reg = regions(owner, car)
    dx, dy = (25 - 1 - max(x for x, _ in dots)) // 2, 30 - 1 - max(y for _, y in dots)
    return {(x + dx, y + dy): (reg[owner[x, y]], SHADE_OF[c]) for (x, y), c in dots.items()
            if 0 <= x + dx < 25 and 0 <= y + dy < 30 and c in SHADE_OF and owner[x, y] in reg}


def strip(pixels: dict, car: bool, width: int, height: int):
    """RGBA (height x 2 rows) of one cell size: the front view, then the back view (a 'Mech's torsos and head, mirrored; a vehicle's own again)."""
    from PIL import Image
    scale = min(width / 25, height / 30)
    left = (width - 25 * scale) / 2
    out = Image.new("RGBA", (width, 2 * height), (0, 0, 0, 255))
    for row in (0, 1):
        for y in range(height):
            for x in range(width):
                sx, sy = int((x + 0.5 - left) / scale), int((y + 0.5) / scale)
                if row and not car:
                    sx = 24 - sx
                got = pixels.get((sx, sy)) if 0 <= sx < 25 and (x + 0.5 - left) >= 0 else None
                if got and (not row or car or got[0] >= 4):
                    r, g, b = SHADES[got[1]]
                    out.putpixel((x, y + row * height), (r + got[0], g, b, 255))
    return out


def write(pictures: dict, art: Path) -> list[str]:
    """pictures: {stem: (dots, owner, car)}; writes the three strips of every stem into `art` (data/art)."""
    art.mkdir(parents=True, exist_ok=True)
    done = []
    for stem, (dots, owner, car) in sorted(pictures.items()):
        pixels = cell(dots, owner, car)
        for w, h in SIZES:
            strip(pixels, car, w, h).save(art / f"{stem.lower()}_hud_{w}x{h}.tga")
        done.append(stem.lower())
    return done
