"""Every walking unit's data has a positive speed and a name that is not a placeholder.

WHY: the Omega's MaxRunSpeed (17) was off the stock speed ladder and showed -1 in the mech bay; mod rows
also point name cells at string slots the stock table left as "undefined". The data roots scanned are the
repo's own plus MC2_UNIT_DATA_ROOTS (os.pathsep separated); the owner install's mods are read when present.
"""
import csv
import glob
import os

import pytest

_PLACEHOLDERS = ("undefined", "<missing-string", "null for id")
_INSTALL = "A:/Games/mc2-opengl/mc2-win64-v0.4"


def _roots():
    roots = [os.path.join(os.path.dirname(__file__), "..", "..", "data")]
    roots += [r for r in os.environ.get("MC2_UNIT_DATA_ROOTS", "").split(os.pathsep) if r]
    roots += glob.glob(_INSTALL + "/mods/*/data") + [_INSTALL + "/data"]
    return [r for r in roots if os.path.isdir(os.path.join(r, "objects"))]


def _cell(rows, label):
    for row in rows:
        for i, c in enumerate(row[:-1]):
            if c.strip().lower() == label:
                return row[i + 1].strip()
    return None


def _units():
    for root in _roots():
        for path in glob.glob(os.path.join(root, "objects", "*.csv")):
            with open(path, newline="", encoding="latin-1") as f:
                rows = list(csv.reader(f))
            anim = _cell(rows, "animation") or ""
            speed = _cell(rows, "maxrunspeed")
            if anim.lower().endswith("walk") and speed is not None and _cell(rows, "nobuy") == "0":   # purchasable: dropships and emplacements carry no NoBuy=0 row
                yield path, rows, speed


UNITS = list(_units())


@pytest.mark.skipif(not UNITS, reason="no unit data roots on this machine")
def test_every_walking_unit_has_positive_speed():
    bad = [(p, s) for p, _, s in UNITS if not s.replace(".", "", 1).isdigit() or float(s) <= 0]
    assert not bad, bad


@pytest.mark.skipif(not UNITS, reason="no unit data roots on this machine")
def test_every_walking_unit_has_a_free_text_name_to_fall_back_on():
    bad = []
    for path, rows, _ in UNITS:
        name = (_cell(rows, "mechname") or "").lower()
        if not name or name.startswith(_PLACEHOLDERS):
            bad.append(path)
    assert not bad, bad
