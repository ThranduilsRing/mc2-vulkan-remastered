"""End-to-end MIS0101 conversion (T21/T23); skipped without the MC1 install."""

import os
from pathlib import Path

import pytest

from tools.mc1_convert.emit import convert_mission
from tools.mc1_convert.fit import parse_fit

INSTALL = Path(os.environ.get("MC1_INSTALL", "A:/Games/MechCommander"))
TEMPLATE = Path(os.environ.get("MC2_TEMPLATE", "A:/Games/mc2-srcdata"))


@pytest.fixture(scope="module")
def converted(tmp_path_factory):
    if not (INSTALL / "MISSION.FST").exists() or not (TEMPLATE / "missions" / "mc2_01.pak").exists():
        pytest.skip("MC1 install or MC2 template missing")
    out = tmp_path_factory.mktemp("mc1") / "data" / "missions"
    return out, convert_mission(INSTALL, "mis0101", TEMPLATE, out)


def test_report(converted):
    _, rep = converted
    assert rep["stem"] == "mc1_0101" and rep["side"] == 120
    assert rep["anchors_rewritten"] >= 13 + 6
    assert rep["player_flags"] == 0x402
    assert "mc1_m0101uller.abl" in rep["files"] and "mc1_attackbrain.abl" in rep["files"]


def test_fit_parses_and_counts(converted):
    out, _ = converted
    doc = parse_fit((out / "mc1_0101.fit").read_text(encoding="latin-1"))
    assert doc.get("Parts", "NumParts") == 20 and doc.get("Team0Objectives", "NumObjectives") == 4  # 3 MC1 + the reference marker (lane 163)
    assert doc.get("Script", "ScenarioScript") == "mc1_0101"
    assert doc.get("Terrain", "TerrainMinX") == -7680
    assert doc.get("TacMap", "Rotate45") == 1
    assert doc.get("Cameras", "StartRotation") == -135
