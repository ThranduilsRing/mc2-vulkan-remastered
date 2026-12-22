"""What: CAPTURE-FREEZE-AT-TRIGGER harness guards (sim-stall FAIL, sim_frame A/A and A/B checks, no default render-frame freeze).
Why: `freeze_movers on 400` counted RENDER frames, stopped the sim clock before the sim-tick 431 trigger, and the engine's stall
fallback captured at tick ~404 minus load frames, different every run, while the sidecar said deterministic (fable review 12-16).
Fakes only: no engine is run."""
import json
import os
import sys
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ab  # noqa: E402
import capture  # noqa: E402

rvc = capture.rvc

STALL_LOG = ("[VISUAL_CAPTURE v1.5] bookmark-replay init path=x settle=30 triggerFrame=431 dir=y\n"
             "[VISUAL_CAPTURE v1.5] WARN sim stalled at tick 289 (< trigger 431) after 3431 render frames; capturing anyway, "
             "NOT deterministic\n")


def test_stall_warning_is_a_fail_reason():
    reasons = rvc.sim_stall_reasons(STALL_LOG)
    assert len(reasons) == 1 and "tick 289" in reasons[0] and "trigger 431" in reasons[0]
    assert rvc.sim_stall_reasons("[VISUAL_CAPTURE v1.5] sweep triggered frame=1121 (triggerFrame=431)\n") == []
    result = {"incomplete": [], "sim_stalled": reasons, "all_present": True, "engine_capture_fired": True}
    assert any(r.startswith("sim stalled: ") for r in rvc.fail_reasons(result))
    result["sim_stalled"] = []
    assert rvc.fail_reasons(result) == []


def test_sweep_manifest_with_a_stalled_pose_fails():
    manifest = {"poses": [{"bookmark": "mc2_01_camera", "sim_stalled": rvc.sim_stall_reasons(STALL_LOG)},
                          {"bookmark": "mc2_10_camera", "sim_stalled": []}]}
    out = capture.sim_stall_failures(manifest)
    assert len(out) == 1 and out[0].startswith("mc2_01_camera: ")


def _pose(d: Path, rel: str, sim_frame):
    png = d / rel
    png.parent.mkdir(parents=True, exist_ok=True)
    png.write_bytes(b"png")
    png.with_suffix(".json").write_text(json.dumps({"sim_frame": sim_frame, "deterministic": True}), encoding="utf-8")
    return png


def test_aa_sim_frame_mismatch_is_reported(tmp_path):
    a, b = tmp_path / "a", tmp_path / "b"
    _pose(a, "mc2_01_camera/mc2_01_camera.png", 289)
    _pose(b, "mc2_01_camera/mc2_01_camera.png", 431)
    _pose(a, "mc2_10_camera/mc2_10_camera.png", 431)
    _pose(b, "mc2_10_camera/mc2_10_camera.png", 431)
    bad = capture.sim_frame_mismatches(capture._sidecar_sim_frames(a), capture._sidecar_sim_frames(b))
    assert bad == ["mc2_01_camera/mc2_01_camera.png: sim_frame 289 vs 431"]


def test_ab_arms_at_different_sim_ticks_are_a_problem(tmp_path):
    a, b = tmp_path / "a", tmp_path / "b"
    pa = _pose(a, "mc2_01_camera/mc2_01_camera.png", 289)
    _pose(b, "mc2_01_camera/mc2_01_camera.png", 431)
    assert ab.sidecar_sim_frame(pa) == 289 and ab.sidecar_sim_frame(None) is None
    problems = [p for p in ab.evidence_problems(a, b, ["mc2_01_camera"]) if "sim_frame" in p]
    assert problems == ["mc2_01_camera: sim_frame A 289 != B 431 (the arms captured different sim ticks)"]
    _pose(b, "mc2_01_camera/mc2_01_camera.png", 289)
    assert [p for p in ab.evidence_problems(a, b, ["mc2_01_camera"]) if "sim_frame" in p] == []


def test_capture_no_longer_sends_a_render_frame_freeze_by_default():
    src = Path(capture.__file__).read_text(encoding="utf-8")
    assert '"--freeze-movers-at", type=int, default=-1' in src
    env, _ = rvc.build_capture_env(Path("bm.json"), Path(os.environ.get("TEMP", ".")), 431, 30, True, None, None)
    assert "MC2_UI_COMMAND_FILE" not in env


def test_engine_engages_the_freeze_at_the_trigger_and_marks_stalls_nondeterministic():
    root = Path(__file__).resolve().parents[2]
    src = (root / "GameOS/gameos/gos_visual_capture.cpp").read_text(encoding="utf-8")
    trig = src.index("g_replay.triggered = true;")
    assert src.index("mc2FreezeMoversSet(1, -1);", trig) < src.index("sweep triggered frame=", trig)
    assert "SmokeMode::fixedTimestepEnabled() && !g_replay.simStalled" in src
