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
