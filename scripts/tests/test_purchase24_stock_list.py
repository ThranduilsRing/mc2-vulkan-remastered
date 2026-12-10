"""Mission 24's stock purchase list needs the bonus tech of the missions before it (offline check on the stock purchase/chassis data)."""
import csv
import os
import re
from pathlib import Path

import pytest

SRC = Path(os.environ.get("MC2_SRCDATA", "mc2-srcdata-not-set"))   # no hard-coded stock-data path (check-stock-mission-data.py)
pytestmark = pytest.mark.skipif(not (SRC / "missions/purchase24.fit").is_file(), reason="stock MC2 data (MC2_SRCDATA) not present")


def fit_values(path, key):
    lines = path.read_text("latin-1").splitlines()
    return [m.group(1) for line in lines if (m := re.match(rf'\s*(?:l|st) {key}\d+ = "?([^"/\s]+)', line))]


def weapons(stem):
    """CompBas ids a chassis' variant mounts; the fixed engine/actuator rows, ammo and sensors are not purchase-gated."""
    rows = csv.reader((SRC / "objects" / f"{stem}.csv").open(encoding="latin-1"))
    return {int(r[4]) for r in rows if re.match(r"Item\d+MasterId", r[0] if r else "") and r[4] != "255"
            and not (r[13:14] or [""])[0].startswith("ALWAYS") and not re.search("ammo|sensors", r[5], re.I)}


def purchasable(files):
    components = {int(c) for f in files for c in fit_values(f, "Component")}
    return sorted(stem for stem in fit_values(files[0], "Mech") if weapons(stem) <= components)


def test_stock_mission_24_needs_the_bonus_tech_of_earlier_missions():
    p24 = SRC / "missions/purchase24.fit"
    assert purchasable([p24]) == ["bloodasp", "enfield", "jaegermech", "wolfhound"]   # what the owner's old save listed
    bonus = [SRC / f"missions/purbonus{n}.fit" for n in ("08", "11", "13", "19", "20", "21")]
    assert len(purchasable([p24, *bonus])) == 8   # purbonus11 adds the Clan lasers 150-154 the other four chassis mount
