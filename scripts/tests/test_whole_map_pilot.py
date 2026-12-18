"""TERRAIN-06 pilot: whole-map fit math (elevation included) and input validation."""
import json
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
    assert rvc.WM_FILL - 0.01 <= frac <= rvc.WM_FILL + 0.01 and worst <= 0.98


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


# --- TERRAIN-06 lens + sweep (draft 1217c): the S2 pilot fitted 40 deg while the install rendered its preset's 65 deg ---

def test_preset_lenses_mirror_the_engine_table():
    import re
    src = (ROOT / "mclib" / "camera.cpp").read_text(encoding="utf-8", errors="replace")
    table = src[src.index("kCameraPresets[Camera::kPresetCount]"):]
    fovs = tuple(float(m) for m in re.findall(r"\{\s*([\d.]+)f\s*,", table[:table.index("};")]))
    assert fovs == rvc.WM_PRESET_FOV


@pytest.mark.parametrize("options,lens", [
    ({}, 65.0),                                        # RenderOptions default: CameraView 2 (BT-like), CameraFov 0
    ({"CameraView": 0, "CameraFov": 0.0}, 40.0),
    ({"CameraView": 1}, 55.0),
    ({"CameraView": 2, "CameraFov": 40.0}, 40.0),      # the option wins over the preset
    ({"CameraFov": 120.0}, 90.0), ({"CameraFov": 10.0}, 30.0),
    ({"CameraView": 7}, 65.0),
])
def test_lens_follows_camera_effective_fov(options, lens):
    assert rvc.whole_map_lens(options) == lens


def test_the_s2_symptom_is_the_lens():
    # fitted for 40 deg, rendered at 65 deg: the map spans ~54 % of the frame instead of 95 %
    ty, dist = rvc.fit_whole_map(*MAP, 30)
    corners = rvc.whole_map_corners(*MAP)
    wide = rvc.whole_map_frame_stats(rvc.whole_map_project(corners, ty, 460.0, dist, 30, hfov=65.0))[0]
    assert 0.50 <= wide <= 0.60
    ty, dist = rvc.fit_whole_map(*MAP, 30, hfov=65.0)
    frac, worst = rvc.whole_map_frame_stats(rvc.whole_map_project(corners, ty, 460.0, dist, 30, hfov=65.0))
    assert 0.90 <= frac <= 0.98 and worst <= 0.98


def test_env_pins_the_lens_after_any_declared_override():
    assert rvc.whole_map_env({})["MC2_OPTIONS_OVERRIDE"] == "CameraFov=40"
    env = rvc.whole_map_env({"MC2_OPTIONS_OVERRIDE": "Shadows=0", "MC2_VK_DEVICE": "xtx"})
    assert env["MC2_OPTIONS_OVERRIDE"] == "Shadows=0,CameraFov=40" and env["MC2_VK_DEVICE"] == "xtx"


def test_pinned_lens_is_what_the_options_record_predicts(tmp_path):
    from smoke_lib import render_options_pin
    (tmp_path / "options.cfg").write_text("l CameraView = 2\n", encoding="latin-1")
    rec = render_options_pin.record(tmp_path, rvc.whole_map_env({}))
    assert rvc.whole_map_lens(render_options_pin.values_of(rec)) == 40.0


def test_check_flags_a_lens_mismatch():
    want = {"alt": 20000.0, "proj": 30}
    side = {"cap_alt": 20000.0, "cap_proj": 30.0, "render_options": {"CameraView": 2, "CameraFov": 0.0}}
    ok, why = rvc.whole_map_check(side, want, hfov=40.0)
    assert not ok and why == ["lens 65 deg vs fitted 40 deg"]
    assert rvc.whole_map_check(dict(side, render_options={"CameraFov": 40.0}), want, hfov=40.0) == (True, [])
    assert rvc.whole_map_check(side, want) == (True, [])     # normal-distance frames do not check the lens


def test_sweep_missions_refuses_non_stock_and_sorts():
    stems = rvc.whole_map_sweep_missions()
    assert "mc2_01" in stems and stems == sorted(stems)
    assert rvc.whole_map_sweep_missions(["mc2_02", "mc2_01"]) == ["mc2_01", "mc2_02"]
    with pytest.raises(ValueError):
        rvc.whole_map_sweep_missions(["not_a_mission"])


def test_sheet_captions_and_flags_failures(tmp_path):
    from PIL import Image
    rows = []
    for i, ok in enumerate((True, False)):
        png = tmp_path / f"m{i}.png"
        Image.new("RGB", (64, 36), (40 * i, 90, 30)).save(png)
        rows.append({"kind": "whole", "png": str(png), "pitch": 30, "mission": f"m{i}", "present": True, "fail": [], "check_ok": ok})
    rows.append({"kind": "normal", "png": str(tmp_path / "m0.png"), "pitch": 30})
    sheet = rvc.whole_map_sheet(rows, tmp_path / "sheet.png", thumb=64, columns=6)
    with Image.open(sheet) as im:
        assert im.size == (128, 36 + 20)
        assert im.getpixel((64 + 1, 1)) == (220, 40, 40)       # the failed frame is outlined red
    assert rvc.whole_map_sheet([], tmp_path / "none.png") is None


def test_sweep_records_stock_data_error(tmp_path, monkeypatch):
    import run_visual_capture as rvc

    def boom(*a, **k):
        raise RuntimeError("manifest mismatch")
    monkeypatch.setattr(rvc, "whole_map_pilot", boom)
    monkeypatch.setattr(rvc, "whole_map_sheet", lambda rows, path, **k: path)
    assert rvc.whole_map_sweep("x.exe", ["mc2_01", "mc2_02"], tmp_path) == 1
    d = json.loads((tmp_path / "sweep.json").read_text(encoding="utf-8"))
    assert set(d["failed"]) == {"mc2_01", "mc2_02"} and "manifest mismatch" in d["failed"]["mc2_01"]


# 233 pilot (mc2_01, lens 40, tz 350, engine Y/alt from the sidecars): measured PNG far-edge row as a fraction of frame height
S233 = [(30, -1350.353, 23062.445, 0.2787), (60, -608.4546, 28939.2086, 0.1236)]


def _far_row(ty, dist, pitch):
    proj = rvc.whole_map_project([(x, y, 350.0) for x in (-6400, 6400) for y in (-6400, 6400)], ty, 350.0, dist, pitch)
    return (1 - max(p[1] for p in proj)) / 2


@pytest.mark.parametrize("pitch,engine_y,dist,measured", S233)
def test_old_model_misses_the_233_far_edge(pitch, engine_y, dist, measured):
    assert abs(_far_row(engine_y, dist, pitch) - measured) > 0.05      # RED: engine Y read as the model's y


@pytest.mark.parametrize("pitch,engine_y,dist,measured", S233)
def test_engine_y_sign_reproduces_the_233_far_edge(pitch, engine_y, dist, measured):
    assert abs(_far_row(-engine_y, dist, pitch) - measured) < 0.02     # GREEN (rest is terrain height at the far edge)


def test_engine_y_is_the_mirror_of_the_model_y():
    assert rvc.whole_map_engine_y(-608.0) == 608.0
