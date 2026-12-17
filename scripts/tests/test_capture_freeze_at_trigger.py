"""Capture freeze at the trigger (day-render nondeterminism review 12-16 H1): the old default froze the sim at render frame 400, before the
sim-tick 431 trigger, so the sweep stalled and runs captured at different ticks. Now the engine freezes movers at the trigger, the CLI sends
no freeze command by default, and a fixed-clock sweep whose sidecar says deterministic=false fails. No game; fakes only."""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tools" / "visual_verify"))
import capture  # noqa: E402

CAPTURE_CPP = ROOT / "GameOS" / "gameos" / "gos_visual_capture.cpp"


def _manifest(det_clock: bool, dets: "list[bool | None]") -> dict:
    return {"deterministic_clock": det_clock,
            "poses": [{"bookmark": f"pose{i}", "engine_deterministic": d} for i, d in enumerate(dets)]}


def test_stalled_pose_fails_a_fixed_clock_sweep():
    assert capture.nondeterministic_poses(_manifest(True, [True, False, None])) == ["pose1"]


def test_all_deterministic_or_clock_off_passes():
    assert capture.nondeterministic_poses(_manifest(True, [True, True])) == []
    assert capture.nondeterministic_poses(_manifest(False, [False])) == []   # --no-fixed-clock sweeps are nondeterministic by design


def test_cli_sends_no_render_frame_freeze_by_default(monkeypatch):
    seen = {}

    class Stop(Exception):
        pass

    def fake_parse(self, argv=None, namespace=None):
        ns = real_parse(self, argv, namespace)
        seen["freeze"] = ns.freeze_movers_at
        raise Stop

    import argparse
    real_parse = argparse.ArgumentParser.parse_args
    monkeypatch.setattr(argparse.ArgumentParser, "parse_args", fake_parse)
    try:
        capture.main(["--install", "X", "--out", "o"])
    except (Stop, SystemExit):
        pass
    assert seen.get("freeze") == -1


def test_engine_freezes_movers_at_the_trigger_and_marks_stalls_nondeterministic():
    src = CAPTURE_CPP.read_text(encoding="utf-8")
    trig = src.index("g_replay.triggered = true;")
    assert "mc2FreezeMoversSet(1, -1)" in src[trig:trig + 800], "the sweep must engage the movers freeze at the trigger"
    assert "!g_replay.stalled" in src, "a stall capture must stamp deterministic=false in its sidecar"
