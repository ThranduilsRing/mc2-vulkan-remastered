"""TERRAIN-06 pilot: whole-map fit math (elevation included) and input validation."""
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import run_visual_capture as rvc  # noqa: E402

MAP = (7680.0, 7680.0, 20.0, 900.0)


@pytest.mark.parametrize("pitch", rvc.WM_PITCHES)
def test_fit_fills_frame_and_contains_all_corners(pitch):
    ty, dist = rvc.fit_whole_map(*MAP, pitch)
    frac, worst = rvc.whole_map_frame_stats(
        rvc.whole_map_project(rvc.whole_map_corners(*MAP), ty, 460.0, dist, pitch))
    assert 0.90 <= frac <= 0.98 and worst <= 0.98


def test_elevation_changes_the_fit():
    flat = rvc.fit_whole_map(7680, 7680, 0, 0, 30)
    tall = rvc.fit_whole_map(7680, 7680, 0, 1500, 30)
    assert tall != flat


def test_fit_refits_for_the_actual_aim_height():
    ty, dist = rvc.fit_whole_map(*MAP, 60, tz=200.0)
    frac, worst = rvc.whole_map_frame_stats(
        rvc.whole_map_project(rvc.whole_map_corners(*MAP), ty, 200.0, dist, 60))
    assert 0.94 <= frac <= 0.96 and worst <= 0.98


@pytest.mark.parametrize("bad", [(0, 1, 0, 1, 30), (1, 1, 5, 1, 30), (1, 1, 0, 1, 0), (1, 1, 0, 1, 90)])
def test_fit_rejects_bad_inputs(bad):
    with pytest.raises(ValueError):
        rvc.fit_whole_map(*bad)


def test_behind_camera_is_an_error():
    with pytest.raises(ValueError):
        rvc.whole_map_project([(0, 0, 0)], 0, 0, -100, 30)


def test_check_tolerances():
    want = {"alt": 20000.0, "proj": 30.0}
    assert rvc.whole_map_check({"cap_alt": 20150.0, "cap_proj": 30.4}, want)[0]
    assert not rvc.whole_map_check({"cap_alt": 20300.0, "cap_proj": 30.0}, want)[0]
    assert not rvc.whole_map_check({"cap_alt": 20000.0, "cap_proj": 30.6}, want)[0]


def test_pilot_refuses_a_non_stock_mission(tmp_path):
    with pytest.raises(ValueError):
        rvc.whole_map_pilot(tmp_path / "mc2.exe", "not_a_stock_map", tmp_path / "out")


def test_whole_frame_view_file_carries_noclamp_token():
    text = rvc.whole_map_view_text(120.5, 27000.0, 30)
    assert text.endswith(" NOCLAMP=1")
    assert text.startswith("X=0 Y=120.5 Z=0 ROT=0 ANGLE=30 ALT=27000.0")
