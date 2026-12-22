"""mac_perf: crashed runs and parked-pose runs that never settle must not become measured rows (Astra HIGH #98 #99)."""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "farm"))
import mac_perf  # noqa: E402

SHA = "a" * 40


def _line(frame):
    return f"[VK_GPU_PASSES v1] frame={frame} n=120 span_ms=5.0 sum_ms=4.0 unattributed_ms=1.0 | VKIsl.Foo=1.0(x1)"


def _out(rc, frames):
    return f"RC={rc}\n" + "\n".join(_line(f) for f in frames) + "\n"


def _stub_mac(monkeypatch, out):
    monkeypatch.setattr(mac_perf, "mac", lambda script, timeout=300: (0, out))


def test_crashed_run_is_not_a_measurement(monkeypatch):
    _stub_mac(monkeypatch, _out(139, [100, 220, 340, 460, 580]))
    res, err, _ = mac_perf.one_run(SHA, "mc2_01/run30")
    assert res is None and "rc=139" in err


def test_measure_set_with_failed_run_writes_nothing(monkeypatch, tmp_path):
    monkeypatch.setattr(mac_perf, "CSV", tmp_path / "perf.csv")
    monkeypatch.setattr(mac_perf, "mac", lambda script, timeout=300: (0, ""))
    good = ({"rc": 0, "scopes": {"Frame.span": [5.0] * 4}}, "", 1.0)
    results = {"mc2_01/p12": good, "mc2_01/p25": (None, "run failed: rc=139", 1.0)}
    monkeypatch.setattr(mac_perf, "one_run", lambda sha, key: results[key])
    rows, failed = mac_perf.measure_set([(SHA, "t")], 1, "t", poses=["mc2_01/p12", "mc2_01/p25"], warmup=False)
    assert failed and not (tmp_path / "perf.csv").exists()


def test_parked_slow_mission_before_park_settle_has_no_rows(monkeypatch):
    # shutdown at frame 100: never reached park+settle (260), so no parked-pose numbers
    _stub_mac(monkeypatch, _out(0, [10, 40, 70, 100]))
    res, err, _ = mac_perf.one_run(SHA, "mc2_10/p12")
    assert res is None or not res["scopes"]


def test_parked_slow_mission_keeps_settled_windows_only(monkeypatch):
    _stub_mac(monkeypatch, _out(0, [100, 250, 300, 420]))
    res, _, _ = mac_perf.one_run(SHA, "mc2_10/p12")
    assert len(res["scopes"]["Frame.span"]) == 2


def test_slow_parked_run_is_long_enough_to_settle():
    for key in ("mc2_10/p12", "mc2_10/p25"):
        assert mac_perf.POSES[key][2] > 130
