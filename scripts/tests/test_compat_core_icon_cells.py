"""Every compat-core chassis names a populated cell of the pack's MC2X icon sheet.

The purchase list, bay and force bar slice that sheet in 25x30 cells (20 columns); a chassis whose
MechParts index lands in an empty cell draws nothing, and the resolver's "no art" check never sees it.
Runs against a built pack: MC2_COMPAT_CORE_DIR, else the maintainer's v0.4 install; skipped without one.
"""
import csv
import glob
import os

import pytest

PACK = os.environ.get("MC2_COMPAT_CORE_DIR", "A:/Games/mc2-opengl/mc2-win64-v0.4/mods/compat-core")
SHEET = os.path.join(PACK, "data", "art", "mc2x_mechicons.tga")
pytestmark = pytest.mark.skipif(not os.path.exists(SHEET), reason="compat-core pack not built here")


def _populated(image, index, cw=25, ch=30):
    from PIL import ImageStat
    cols = image.size[0] // cw
    x, y = (index % cols) * cw, (index // cols) * ch
    if y + ch > image.size[1]:
        return False
    return max(ImageStat.Stat(image.crop((x, y, x + cw, y + ch))).stddev) >= 6


def test_every_compat_core_chassis_resolves_to_a_non_blank_cell():
    from PIL import Image
    image = Image.open(SHEET).convert("RGB")
    blank = []
    files = sorted(glob.glob(os.path.join(PACK, "data", "objects", "*.csv")))
    assert files
    for path in files:
        rows = list(csv.reader(open(path, encoding="latin1")))
        index = int(rows[11][1])   # MechParts: the engine reads it as iconPictureIndex (row 12, 1-based)
        if not _populated(image, index):
            blank.append((os.path.basename(path), index))
    assert not blank, blank


def _fit_rows(text, block):
    """[block] of unlocks.fit as {Unit<n>: stem} and {Icon<n>: value}."""
    units, icons, on = {}, {}, False
    for line in text.splitlines():
        line = line.strip()
        if line.startswith("["):
            on = line == f"[{block}]"
        elif on and "=" in line:
            key, value = (part.strip() for part in line.split("=", 1))
            key = key.split()[-1]
            if key.startswith("Unit"):
                units[key[4:]] = value.strip('"').lower()
            elif key.startswith("Icon"):
                icons[key[4:]] = int(value)
    return units, icons


def test_every_purchasable_pack_chassis_resolves_to_a_non_empty_cell():
    """A chassis the purchase list sells (unlocks.fit, not NotForSale) that the pack defines names a populated cell:
    the CSV's MechParts index, or the [Vehicles] icon the table overrides it with."""
    from PIL import Image
    fit = open(os.path.join(os.path.dirname(__file__), "..", "..", "data", "defs", "purchase", "unlocks.fit"), encoding="utf-8-sig").read()
    image = Image.open(SHEET).convert("RGB")
    sold = set(_fit_rows(fit, "Unlocks")[0].values())
    vehicle_units, vehicle_icons = _fit_rows(fit, "Vehicles")
    vehicle_icon = {stem: vehicle_icons[k] for k, stem in vehicle_units.items()}
    sold |= set(vehicle_units.values())
    sold -= set(_fit_rows(fit, "NotForSale")[0].values())
    checked, blank = 0, []
    for stem in sorted(sold):
        path = os.path.join(PACK, "data", "objects", stem + ".csv")
        if not os.path.exists(path):
            continue   # a stock or other pack's chassis: not this pack's cell
        rows = list(csv.reader(open(path, encoding="latin1")))
        index = vehicle_icon.get(stem, int(rows[11][1]))
        checked += 1
        if not _populated(image, index):
            blank.append((stem, index))
    print(f"purchasable pack chassis with a populated cell: {checked}")
    assert checked >= 100, checked
    assert not blank, f"{len(blank)} of {checked} purchasable chassis resolve to an empty cell: {blank}"
