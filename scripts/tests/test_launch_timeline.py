"""RELEASE-10 launch timeline: phase parsing, frame classification, clock alignment and the verdict (no launch)."""
import sys
from pathlib import Path

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import launch_timeline as lt  # noqa: E402

LOG = """[TIME] t=  0.00s  phase=process_start
[TIME] t=  0.31s  phase=window_created
[TIME] t=  0.92s  phase=native_device_ready
[TIME] t=  1.40s  phase=gui_init_done
[TIME] t=  1.48s  phase=splash_presented
[VIDEO] init: opened data/movies/msft.bik (640x480, fps=15.00, audio=1)
[TIME] t=  3.90s  phase=first_movie_frame_uploaded
[TIME] t=  3.95s  phase=first_frame_presented
[TIME] t=  9.00s  phase=splash_presented
"""


def test_phases_parse_and_the_first_occurrence_wins():
    phases = lt.parse_phases(LOG)
    assert phases["native_device_ready"] == 0.92 and phases["splash_presented"] == 1.48
    assert list(phases)[:2] == ["process_start", "window_created"]


@pytest.mark.parametrize("luma,std,diff,kind", [
    (120.0, 40.0, 2.0, "desktop"), (2.0, 0.5, 80.0, "black"), (2.0, 0.5, None, "black"),
    (60.0, 30.0, 50.0, "image"), (7.0, 12.0, 70.0, "image"),   # a dark splash with text is an image, not black
])
def test_classify(luma, std, diff, kind):
    assert lt.classify(luma, std, diff) == kind


def test_frame_stats_against_a_baseline():
    desktop = np.full((4, 4, 3), 100, np.uint8)
    base = lt.frame_stats(desktop)[3]
    luma, std, diff, _ = lt.frame_stats(np.zeros((4, 4, 3), np.uint8), base)
    assert luma == 0 and std == 0 and diff == pytest.approx(100.0, abs=0.1)
    assert lt.frame_stats(desktop, base)[2] == 0


def _frames(*rows):
    return [{"t": t, "kind": k} for t, k in rows]


def test_verdict_counts_consoles_first_image_and_black_before_the_movie():
    frames = _frames((0.0, "desktop"), (0.5, "black"), (1.0, "black"), (1.6, "image"), (3.0, "black"), (4.5, "black"), (5.0, "image"))
    v = lt.verdict(frames, [{"t": 0.1, "class": "ConsoleWindowClass"}], 1.55, lt.parse_phases(LOG))
    assert v["console_windows"] == 1 and v["first_image_s"] == 1.6 and not v["first_image_ok"] and not v["pass"]
    assert v["engine_offset_s"] == pytest.approx(0.07)
    assert v["movie_first_frame_s"] == pytest.approx(3.97)
    assert v["black_s_before_movie"] == pytest.approx(1.1 + 0.97)   # clip the crossing interval at the upload marker
    assert v["frame_interval_ms_p50"] == 550.0


def test_verdict_passes_a_clean_fast_launch():
    v = lt.verdict(_frames((0.0, "desktop"), (0.4, "image"), (0.8, "image")), [], 0.35,
                   {"splash_presented": 0.3, "first_movie_frame_uploaded": 3.0})
    assert v["pass"] and v["first_image_ok"] and v["valid_capture"]


def test_desktop_change_before_reveal_or_missing_marks_is_not_a_pass():
    frames = _frames((0.0, "desktop"), (0.2, "image"), (0.4, "image"))
    v = lt.verdict(frames, [], 0.35, {"splash_presented": 0.3})          # no movie mark
    assert v["first_image_s"] == 0.4 and not v["pass"] and not v["valid_capture"]
    v = lt.verdict(frames, [], None, {"splash_presented": 0.3, "first_movie_frame_uploaded": 3.0})   # no reveal
    assert v["first_image_s"] is None and not v["pass"]


def test_verdict_without_alignment_or_frames():
    v = lt.verdict([], [], None, {})
    assert v["first_image_s"] is None and not v["pass"] and v["engine_offset_s"] is None and v["frame_interval_ms_p50"] is None


def test_sheet_and_webp_from_saved_frames(tmp_path):
    from PIL import Image
    (tmp_path / "frames").mkdir()
    frames = []
    for i, (t, kind) in enumerate(((0.0, "desktop"), (0.05, "black"), (0.11, "image"))):
        name = f"frames/{i:04d}.jpg"
        Image.new("RGB", lt.THUMB, (i * 80, 20, 20)).save(tmp_path / name)
        frames.append({"t": t, "kind": kind, "file": name})
    assert lt.write_sheet(tmp_path, frames, sheet_seconds=0.1).is_file()
    with Image.open(tmp_path / "sheet.png") as im:
        assert im.size == (8 * 320, 180 + 18)                # the frame after sheet_seconds is left out; one row
    webp = lt.write_webp(tmp_path, frames)
    with Image.open(webp) as im:
        assert getattr(im, "n_frames", 1) == 3


@pytest.mark.parametrize("status,blocked", [(0, False), (3, True), (4, True), (5, True), (1, True)])
def test_owner_probe_requires_explicit_free_status(monkeypatch, status, blocked):
    monkeypatch.setattr(lt.subprocess, "run", lambda *a, **kw:
                        lt.subprocess.CompletedProcess(a, status, stdout="probe", stderr=""))
    assert lt._owner_game_running() is blocked


def test_owner_probe_error_blocks_launch(monkeypatch):
    def fail(*a, **kw):
        raise OSError("probe unavailable")
    monkeypatch.setattr(lt.subprocess, "run", fail)
    assert lt._owner_game_running()


def test_t0_is_taken_after_the_spawn_returns():
    import time

    def slow_spawn(*args, **kw):
        time.sleep(0.2)   # vetting + host lease wait inside nofocus.spawn
        return "proc"

    before = time.perf_counter()
    proc, t0 = lt.spawn_anchored(slow_spawn, ["x"])
    assert proc == "proc"
    assert t0 - before >= 0.2
