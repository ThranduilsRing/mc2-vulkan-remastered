"""Astra HIGH 12-19 (#58, #59): stability needs two retained runs; whole-map acceptance checks the captured pivot and yaw."""
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import run_visual_capture as rvc  # noqa: E402


def test_one_retained_run_is_not_a_stability_claim(tmp_path, monkeypatch, capsys):
    exe = tmp_path / "mc2.exe"
    exe.write_bytes(b"x")
    bookmarks = tmp_path / "b.json"
    bookmarks.write_text("{}", encoding="utf-8")
    monkeypatch.setattr(rvc, "guard_exe", lambda _exe: True)
    monkeypatch.setattr(rvc.asset_parity, "capture_drift", lambda _d: None)
    monkeypatch.setattr(rvc, "resolve_bookmarks", lambda *a, **k: (bookmarks, []))
    monkeypatch.setattr(rvc, "run_one", lambda *a, **k: pytest.fail("captured although only one run would be compared"))
    monkeypatch.setattr(rvc, "materialize_candidate", lambda *a, **k: pytest.fail("candidate from a single retained run"))
    monkeypatch.setattr("sys.argv", ["run_visual_capture.py", "--exe", str(exe), "--mission", "mc2_01", "--out-dir", str(tmp_path / "o"),
                                     "--runs", "2", "--warmup", "1", "--candidate-set", "example", "--allow-asset-drift"])
    assert rvc.main() == 4
    assert "retained" in capsys.readouterr().err


GOOD = {"cap_alt": 20000.0, "cap_proj": 30.0, "cap_pos": [0.0, 1500.0, 80.0], "cap_rot": 0.0}
WANT = {"alt": 20000.0, "proj": 30, "pos": [0, 1500.0, 0], "rot": 0}


def test_whole_map_check_accepts_the_requested_pose():
    assert rvc.whole_map_check(GOOD, WANT) == (True, [])


@pytest.mark.parametrize("change,match", [({"cap_pos": [0.0, -1500.0, 80.0]}, "pivot Y"), ({"cap_pos": [900.0, 1500.0, 80.0]}, "pivot X"),
                                          ({"cap_rot": 12.0}, "rotation"), ({"cap_rot": 359.9}, None)])
def test_whole_map_check_rejects_wrong_pivot_or_yaw(change, match):
    ok, why = rvc.whole_map_check(GOOD | change, WANT)
    if match is None:
        assert ok     # yaw wraps: 359.9 deg is within 0.5 of 0
    else:
        assert not ok and any(match in w for w in why)


def test_whole_map_check_requires_pose_evidence_in_the_sidecar():
    ok, why = rvc.whole_map_check({"cap_alt": 20000.0, "cap_proj": 30.0}, WANT)
    assert not ok and "sidecar has no cap_pos" in why and "sidecar has no cap_rot" in why
