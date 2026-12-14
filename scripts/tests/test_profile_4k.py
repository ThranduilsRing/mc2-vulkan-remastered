"""profile_4k hardening: nearest-rank percentiles, coverage, duplicate/stale input, receipt identity, missing scenes."""
import argparse
import json
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))

import run_battle_bench as bench  # noqa: E402
import profile_4k  # noqa: E402

EXE, SHA = "e" * 64, "a" * 40


def frames(n=2000, gpu_bad=(), dup=False):
    rows = [{"type": "clock", "frame": 0}]
    for f in range(n):
        rows.append({"type": "cpu", "frame": f, "ms": 10.0})
        rows.append({"type": "gpu", "frame": f, "ms": 2.0, "passes": {"P": 2.0}, "recorded": 3, "valid": 2 if f in gpu_bad else 3})
    if dup:
        rows.append({"type": "cpu", "frame": 900, "ms": 10.0})
    return rows


def scene_dir(tmp_path, name, rows, **receipt):
    d = tmp_path / name
    d.mkdir()
    (d / "frames.jsonl").write_text("\n".join(json.dumps(r) for r in rows) + "\n", encoding="utf-8")
    rec = {"quiet_gate_passed": True, "exe_sha256": EXE, "expected_sha": SHA, "size": [3840, 2160], "gpu": "xtx"} | receipt
    (d / "machine-load.json").write_text(json.dumps(rec), encoding="utf-8")
    return d


def test_nearest_rank_matches_hand_computation():
    v = [5, 1, 4, 2, 3, 9, 8, 7, 6, 10]
    assert profile_4k.nearest_rank(v, 50) == 5      # ceil(0.5*10)=5th smallest, not the interpolated 5.5
    assert profile_4k.nearest_rank(v, 99) == 10
    assert profile_4k.nearest_rank(v, 100) == 10
    assert profile_4k.dist(v)["p50_ms"] == 5 and profile_4k.dist(v)["median_ms"] == 5.5
    with pytest.raises(ValueError):
        profile_4k.nearest_rank([], 50)
    with pytest.raises(ValueError):
        profile_4k.nearest_rank(v, 0)


def test_incomplete_gpu_rows_are_counted_not_silent(monkeypatch, tmp_path):
    monkeypatch.setattr(bench, "read_frames", lambda _: frames(gpu_bad={700, 701, 702}))
    cpu, gpu, _, counts = profile_4k.load_scene_full(tmp_path)
    assert counts["gpu_rejected_incomplete"] == 3 and counts["cpu_frames_without_gpu"] == 3
    assert len(cpu) - len(gpu) == 3


def test_coverage_rejects_short_and_gappy_scenes(monkeypatch, tmp_path):
    ok = {"cpu_frames": 2000, "cpu_frames_without_gpu": 5}
    profile_4k.check_scene("s", [1.0] * 1500, [1.0] * 1500, ok)
    with pytest.raises(ValueError, match="need 1000"):
        profile_4k.check_scene("s", [1.0] * 999, [1.0] * 1500, ok)
    with pytest.raises(ValueError, match="lack a complete GPU row"):
        profile_4k.check_scene("s", [1.0] * 1500, [1.0] * 1500, ok | {"cpu_frames_without_gpu": 50})
    with pytest.raises(ValueError, match="nonfinite"):
        profile_4k.check_scene("s", [1.0] * 1499 + [float("nan")], [1.0] * 1500, ok)


def test_duplicate_cpu_frames_are_rejected(monkeypatch, tmp_path):
    monkeypatch.setattr(bench, "read_frames", lambda _: frames(dup=True))
    with pytest.raises(ValueError, match="duplicate cpu frame"):
        profile_4k.load_scene_full(tmp_path)


@pytest.mark.parametrize("change,match", [({"exe_sha256": "f" * 64}, "exe_sha256"), ({"expected_sha": "b" * 40}, "expected_sha"),
                                          ({"size": [1920, 1080]}, "size"), ({"quiet_gate_passed": False}, "quiet gate")])
def test_receipt_identity_rejects_stale_or_mixed(tmp_path, change, match):
    d = scene_dir(tmp_path, "s", frames(10), **change)
    with pytest.raises(ValueError, match=match):
        profile_4k.check_receipt(d, EXE, SHA, (3840, 2160))


def test_missing_receipt_is_rejected(tmp_path):
    (tmp_path / "s").mkdir()
    with pytest.raises(ValueError, match="no machine-load.json"):
        profile_4k.check_receipt(tmp_path / "s", EXE, SHA, (3840, 2160))


def args_for(out, scenes):
    return argparse.Namespace(out=out, sha=SHA, scenes=scenes, width=3840, height=2160, dwell=8.0, gpu="xtx", onscreen=False, min_samples=1000)


def test_analyze_reports_and_rejects_missing_scene(tmp_path, capsys):
    scene_dir(tmp_path, "mc2_01", frames())
    assert profile_4k.analyze(args_for(tmp_path, "mc2_01,mc2_10")) == 1
    assert "mc2_10 is missing" in capsys.readouterr().out
    assert not (tmp_path / "profile-4k.md").exists()
    assert profile_4k.analyze(args_for(tmp_path, "mc2_01")) == 0
    rep = json.loads((tmp_path / "profile-4k.json").read_text(encoding="utf-8"))["scenes"][0]
    assert rep["cpu_frame"]["p50_ms"] == 10.0 and rep["meta"]["gpu"] == "xtx" and rep["counts"]["cpu_frames"] == 1501
    assert "| mc2_01 | 1501 |" in (tmp_path / "profile-4k.md").read_text(encoding="utf-8")


def test_analyze_rejects_mixed_executables(tmp_path, capsys):
    scene_dir(tmp_path, "mc2_01", frames())
    scene_dir(tmp_path, "mc2_10", frames(), exe_sha256="f" * 64)
    assert profile_4k.analyze(args_for(tmp_path, "mc2_01,mc2_10")) == 1
    assert "mixed executables" in capsys.readouterr().out


def test_owner_scenes_use_the_owner_poses():
    mission, pose = profile_4k.owner_pose("owner_100933")
    assert mission == "mc2_01" and pose["alt"] == 1729.8385 and pose["park_frame"] == 30000
    assert profile_4k.owner_pose("owner_wolfman")[0] == "mc2_10"
    assert {"owner_100933", "owner_wolfman"} <= set(profile_4k.ALL_SCENES)
