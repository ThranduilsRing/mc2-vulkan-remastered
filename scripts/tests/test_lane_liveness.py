"""lane_liveness: a claimed slot with no commit, scratch, build-log or heartbeat activity is reported dead."""
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import lane_liveness  # noqa: E402

NOW = 1_000_000_000.0
H = 3600


def _slot(tmp_path):
    slot = tmp_path / "mc2-slot04"
    (slot / "build64-ninja").mkdir(parents=True)
    scratch = tmp_path / "scratch"
    scratch.mkdir()
    return str(slot), str(scratch)


def _touch(path, age_hours):
    open(path, "a").close()
    os.utime(path, (NOW - age_hours * H, NOW - age_hours * H))


def _dead(slot, scratch, claim_age_h, commit_age_h, hours=3):
    return lane_liveness.dead_lanes({slot: ("lane-x", int(claim_age_h * H))}, hours, NOW, scratch, lambda _s: NOW - commit_age_h * H)


def test_silent_old_claim_is_dead(tmp_path):
    slot, scratch = _slot(tmp_path)
    out = _dead(slot, scratch, claim_age_h=8, commit_age_h=6)
    assert len(out) == 1 and out[0].startswith("DEAD lane-x") and "commit" in out[0]


def test_young_claim_is_never_flagged(tmp_path):
    slot, scratch = _slot(tmp_path)
    assert _dead(slot, scratch, claim_age_h=1, commit_age_h=50) == []


def test_any_fresh_signal_keeps_the_lane_alive(tmp_path):
    slot, scratch = _slot(tmp_path)
    _touch(os.path.join(slot, "build64-ninja", ".ninja_log"), 0.5)
    assert _dead(slot, scratch, 8, 6) == []
    os.utime(os.path.join(slot, "build64-ninja", ".ninja_log"), (NOW - 9 * H, NOW - 9 * H))
    _touch(os.path.join(slot, lane_liveness.HEARTBEAT), 1)
    assert _dead(slot, scratch, 8, 6) == []
    os.utime(os.path.join(slot, lane_liveness.HEARTBEAT), (NOW - 9 * H, NOW - 9 * H))
    (tmp_path / "scratch" / "mc2-slot04-lane-x").mkdir()
    os.utime(tmp_path / "scratch" / "mc2-slot04-lane-x", (NOW - 0.2 * H, NOW - 0.2 * H))
    assert _dead(slot, scratch, 8, 6) == []


def test_no_signal_at_all_says_so(tmp_path):
    slot, scratch = _slot(tmp_path)
    out = lane_liveness.dead_lanes({slot: ("lane-x", 9 * H)}, 3, NOW, scratch, lambda _s: 0.0)
    assert "no sign of life at all" in out[0]
