"""box A/B capture: the engine budget derives from the trigger frame at a pessimistic fps (the box runs 1080p at ~9 fps, not 15), and a pose
that was never captured is reported with the engine's real end-of-run state, not as a backend "no sidecar" verdict. No game; fakes only."""
from __future__ import annotations

import json
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tools" / "visual_verify"))
import capture  # noqa: E402
import run_visual_capture as rvc  # noqa: E402

SUMMARY_352 = "[SMOKE v1] event=summary result=pass duration_actual_ms=38048.3 frames=352\n"   # the real shader-trim-2 box line


@pytest.fixture(autouse=True)
def _no_env_fps(monkeypatch):
    monkeypatch.delenv("MC2_CAPTURE_MIN_FPS", raising=False)


def test_budget_covers_trigger_frame_at_box_fps():
    # shader-trim-2: 2 poses, trigger 431, settle 30 -> the old 15 fps budget was 38 s; the box ran 9 fps and exited at frame 352.
    old_budget = 38
    need_frames = 431 + 30 * 2
    assert rvc.default_duration(2, 431, 30) > need_frames / 9.0
    assert rvc.default_duration(2, 431, 30) > old_budget
    # water-far-2: 4 poses at 1080p was a 42 s budget.
    assert rvc.default_duration(4, 431, 30) > (431 + 120) / 9.0


def test_budget_scales_with_trigger_frame_and_pose_count():
    assert rvc.default_duration(1, 700, 30) == 5 + 730 // 5
    assert rvc.default_duration(8, 431, 30) > rvc.default_duration(2, 431, 30) > rvc.default_duration(2, 120, 30)
    assert rvc.default_duration(1, 1, 1) == rvc.DEFAULT_DURATION_S   # floor


def test_min_fps_env_override(monkeypatch):
    base = rvc.default_duration(2, 431, 30)
    monkeypatch.setenv("MC2_CAPTURE_MIN_FPS", "2")
    assert rvc.default_duration(2, 431, 30) > base
    monkeypatch.setenv("MC2_CAPTURE_MIN_FPS", "junk")
    assert rvc.default_duration(2, 431, 30) == base
    assert rvc.default_duration(2, 431, 30, min_fps=10) == 5 + -(-(431 + 60) // 10)


def test_engine_progress_reads_last_summary():
    assert rvc.engine_progress("nothing") == (None, None)
    assert rvc.engine_progress("a\n" + SUMMARY_352 + "b\n") == (352, pytest.approx(38.0483))


def test_incomplete_reason_names_early_engine_exit():
    r = rvc.incomplete_reasons(SUMMARY_352, ["a", "b"], 431, 30, 2, 38, None)
    assert len(r) == 1 and "ended at frame 352" in r[0] and "frame 491" in r[0] and "--duration 38s" in r[0]
    assert "~9.3 fps" in r[0]


def test_incomplete_reason_silent_engine_and_never_fired():
    assert "no end-of-run summary" in rvc.incomplete_reasons("", ["a"], 431, 30, 1, 60, None)[0]
    r = rvc.incomplete_reasons("[SMOKE v1] event=summary duration_actual_ms=60000.0 frames=900\n", ["a"], 431, 30, 1, 60, None)
    assert "never fired" in r[0]


def test_incomplete_reason_empty_when_nothing_missing_or_crash_explains():
    assert rvc.incomplete_reasons(SUMMARY_352, [], 431, 30, 2, 38, None) == []
    assert rvc.incomplete_reasons(SUMMARY_352, ["a"], 431, 30, 2, 38, ("device lost", None)) == []


def test_fail_reasons_and_capture_manifest_carry_incomplete():
    result = {"all_present": False, "engine_capture_fired": True, "incomplete": ["a: the engine ended at frame 352"]}
    reasons = rvc.fail_reasons(result)
    assert any(r.startswith("capture incomplete: a:") for r in reasons)
    manifest = {"poses": [{"incomplete": ["x"]}, {"incomplete": ["x", "y"]}, {}]}
    assert capture.incomplete_failures(manifest) == ["x", "y"]


class _Proc:
    """A child that exits at once; run_visual_capture reads the log the 'engine' wrote."""
    def poll(self):
        return 0

    def wait(self, timeout=None):
        return 0

    def terminate(self):
        pass

    kill = terminate


def _run_fake_engine(tmp_path, monkeypatch, marks, log_text, write_pngs):
    bookmark = tmp_path / "multi.json"
    bookmark.write_text(json.dumps({"mission": "mc2_01", "bookmarks": [{"name": n, "pos": [1, 2, 3]} for n in marks]}))
    exe = tmp_path / "inst" / "mc2"
    exe.parent.mkdir()
    exe.write_bytes(b"x")
    seen = {}

    def spawn(args, stdout=None, **kw):
        seen["args"] = args
        stdout.write(log_text)
        stdout.flush()
        if write_pngs:
            out = Path(kw["env"]["MC2_VISUAL_CAPTURE_DIR"])
            for n in marks:
                (out / f"mc2_01_{rvc._safe_name(n)}.png").write_bytes(b"png")
                (out / f"mc2_01_{rvc._safe_name(n)}.json").write_text(json.dumps({"backend": "vulkan", "readback_source": "vk_present"}))
        return _Proc()

    monkeypatch.setattr(rvc, "payload_identity", lambda p: {})
    monkeypatch.setattr(rvc, "guard_exe", lambda p: True)
    monkeypatch.setattr(rvc.nofocus, "spawn", spawn)
    monkeypatch.setattr(rvc, "FirewallGuard", lambda e: type("G", (), {"poll": lambda self, final=False: None})())
    monkeypatch.setattr(rvc, "_kill_existing_mc2", lambda: None)
    monkeypatch.setattr(rvc, "_disk_guard_advisory", lambda *a, **k: None)
    result = rvc.run_one(exe, "mc2_01", bookmark, tmp_path / "out", 431, 30, None, True)
    return result, seen["args"]


def test_early_engine_exit_reports_the_real_reason_not_no_sidecar(tmp_path, monkeypatch, capsys):
    result, args = _run_fake_engine(tmp_path, monkeypatch, ["a", "b", "c", "d"], SUMMARY_352, write_pngs=False)
    err = capsys.readouterr().err
    assert args[args.index("--duration") + 1] == str(rvc.default_duration(4, 431, 30))   # 4-pose file: budget scales with poses
    assert "capture incomplete" in err and "ended at frame 352" in err
    assert "no sidecar" not in err
    assert result["backend"]["disagree"] == [] and len(result["incomplete"]) == 1
    assert any("capture incomplete" in r for r in rvc.fail_reasons(result))


def test_complete_multi_pose_capture_passes_backend_check(tmp_path, monkeypatch, capsys):
    result, _ = _run_fake_engine(tmp_path, monkeypatch, ["a", "b", "c", "d"], SUMMARY_352, write_pngs=True)
    assert result["all_present"] and result["incomplete"] == [] and result["backend"]["disagree"] == []


def test_backend_check_still_fails_a_sidecar_that_exists_without_backend():
    # a pose that WAS captured but whose sidecar names no backend stays a backend failure
    problems = rvc.capture_backend.check("vulkan", [("a", {"deterministic": True})])
    assert problems and "no sidecar or no backend/readback_source" in problems[0]
