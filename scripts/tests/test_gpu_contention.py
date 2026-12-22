"""GPU contention evidence (owner 12-17 11:49: a timing check taken while the XTX was contended is a WARN, not a FAIL)."""
import json
import os
import sys
import time
from types import SimpleNamespace

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
from smoke_lib import gpu_contention  # noqa: E402
import profile_4k  # noqa: E402


def fake_lease(holders=(), engines=(), unleased=(), reservation=None):
    return SimpleNamespace(busy_holders=lambda: list(holders), foreign_engines=lambda: list(engines),
                           unleased_lane_engines=lambda h: list(unleased), reserved_by_other=lambda: reservation)


def test_quiet_host_has_no_evidence():
    assert gpu_contention.contended(lease=fake_lease(), own=lambda pid: False) == []


def test_every_other_gpu_user_is_named():
    now = time.time()
    lease = fake_lease(holders=[dict(label="batch merge-gate-1", batch="merge-gate-1", pid=11, since=now - 30, heartbeat=now)],
                       engines=[(22, "mc2.exe")], unleased=[(33, "mc2.exe")], reservation=dict(label="profile-4k", pid=44))
    got = gpu_contention.contended(lease=lease, own=lambda pid: False)
    assert any("merge-gate-1" in e and "pid 11" in e for e in got)
    assert any("pid 22" in e for e in got) and any("pid 33" in e for e in got) and any("pid 44" in e for e in got)


def test_our_own_game_and_holders_outside_the_window_are_not_contention():
    now = time.time()
    lease = fake_lease(holders=[dict(label="late", pid=11, since=now + 100, heartbeat=now + 100),
                                dict(label="gone", pid=12, since=now - 900, heartbeat=now - 600)], engines=[(22, "mc2.exe")])
    assert gpu_contention.contended(lease=lease, started=now - 60, ended=now, own=lambda pid: pid == 22) == []


def test_watch_collects_evidence_seen_at_any_sample():
    seen = iter([[], ["lease holder x pid 1"], []])
    with gpu_contention.Watch(probe=lambda: next(seen, []), interval_s=0) as w:
        w.sample()
    assert w.evidence == ["lease holder x pid 1"] and "GPU contended" in w.warn_line()
    with gpu_contention.Watch(probe=lambda: []) as quiet:
        pass
    assert quiet.evidence == [] and quiet.warn_line() == ""


def write_pair(root, k, label, gpu_ms, contention=None):
    d = root / "mc2_01" / f"pair{k}" / label
    d.mkdir(parents=True)
    (d / "machine-load.json").write_text(json.dumps({"quiet_gate_passed": True, "gpu_contention": contention or []}), encoding="utf-8")
    (d / "frames.jsonl").write_text("", encoding="utf-8")
    return d


def test_paired_report_drops_contended_pairs_with_a_warning(tmp_path, monkeypatch):
    for k in range(3):
        write_pair(tmp_path, k, "A", 3.0)
        write_pair(tmp_path, k, "B", 3.1, ["lease holder merge-gate-9 pid 7"] if k == 1 else None)
    monkeypatch.setattr(profile_4k, "analyze_scene", lambda scene, d, meta: {
        "gpu_frame": {"p50_ms": 3.0}, "cpu_busy": {"p50_ms": 1.0}, "cpu_frame": {"p50_ms": 2.0}})
    rep = profile_4k.paired_report(tmp_path, "mc2_01", ["A", "B"], 3)
    assert rep["complete_pairs"] == 2 and rep["incomplete_or_noisy_pairs"] == [1]
    assert rep["gpu_contention"] == {"1": ["lease holder merge-gate-9 pid 7"]}
    assert "WARN: GPU contended" in (tmp_path / "paired-mc2_01.md").read_text(encoding="utf-8")


def test_a_run_failure_under_recorded_contention_is_not_run_warn():
    err = RuntimeError("mc2_01 run failed: exit=3 VK present init failed")
    assert isinstance(profile_4k.contended_failure(err, ["lease holder profile-4k pid 9"]), profile_4k.ContendedNotRun)
    assert profile_4k.contended_failure(err, []) is err      # no evidence: the failure stands
