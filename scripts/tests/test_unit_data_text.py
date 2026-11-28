"""Every walking unit's data has a positive speed and a name that is not a placeholder.

WHY: the Omega's MaxRunSpeed (17) was off the stock speed ladder and showed -1 in the mech bay; mod rows
also point name cells at string slots the stock table left as "undefined". Hermetic: the checks run on the
fixture rows under fixtures/unit_data and on generated bad rows; MC2_UNIT_DATA_ROOTS (os.pathsep separated)
adds real data roots on demand.
"""
import csv
import glob
import os

import pytest

_PLACEHOLDERS = ("undefined", "<missing-string", "null for id")
_FIXTURE = os.path.join(os.path.dirname(__file__), "fixtures", "unit_data")


def _cell(rows, label):
    for row in rows:
        for i, c in enumerate(row[:-1]):
            if c.strip().lower() == label:
                return row[i + 1].strip()
    return None


def _units(roots):
    for root in roots:
        for path in glob.glob(os.path.join(root, "objects", "*.csv")):
            with open(path, newline="", encoding="latin-1") as f:
                rows = list(csv.reader(f))
            anim = _cell(rows, "animation") or ""
            speed = _cell(rows, "maxrunspeed")
            if anim.lower().endswith("walk") and speed is not None and _cell(rows, "nobuy") == "0":   # purchasable: dropships and emplacements carry no NoBuy=0 row
                yield path, rows, speed


def _bad_speeds(units):
    return [(p, s) for p, _, s in units if not s.replace(".", "", 1).isdigit() or float(s) <= 0]


def _bad_names(units):
    bad = []
    for path, rows, _ in units:
        name = (_cell(rows, "mechname") or "").lower()
        if not name or name.startswith(_PLACEHOLDERS):
            bad.append(path)
    return bad


def _roots():
    extra = [r for r in os.environ.get("MC2_UNIT_DATA_ROOTS", "").split(os.pathsep) if r]
    return [_FIXTURE] + [r for r in extra if os.path.isdir(os.path.join(r, "objects"))]


def test_fixture_walkers_are_found():
    assert [os.path.basename(p) for p, _, _ in _units([_FIXTURE])] == ["omega.csv"]


def test_every_walking_unit_has_positive_speed():
    assert not _bad_speeds(list(_units(_roots())))


def test_every_walking_unit_has_a_free_text_name_to_fall_back_on():
    assert not _bad_names(list(_units(_roots())))


@pytest.mark.parametrize("speed,name", [("-1", "Monster"), ("16", "undefined"), ("0", "")])
def test_bad_rows_are_reported(tmp_path, speed, name):
    objects = tmp_path / "objects"
    objects.mkdir()
    (objects / "bad.csv").write_text(f"MechName,{name}\nAnimation,badwalk\nMaxRunSpeed,{speed}\nNoBuy,0\n", encoding="latin-1")
    units = list(_units([str(tmp_path)]))
    assert len(units) == 1
    assert _bad_speeds(units) or _bad_names(units)
