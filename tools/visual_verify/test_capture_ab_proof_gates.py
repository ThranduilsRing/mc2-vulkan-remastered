"""What: 806 (Astra HIGH 12-19) proof-gate regressions in capture.py (A/A second manifest, incomplete exit code, sim_frame sidecars) and
ab.py (FLIP gate on missing metrics/floors, size mismatch, sim_frame sidecars). Fakes only: no engine is run."""
import json
import os
import sys
from pathlib import Path

import pytest
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ab  # noqa: E402
import capture  # noqa: E402


def _manifest(**pose):
    p = {"bookmark": "bm", "all_present": True, "incomplete": [], "sim_stalled": [], "backend_disagree": [],
         "render_options_disagree": [], "crash": None, **pose}
    return {"poses": [p], "n_captured": 1, "n_requested": 1}


def _png(d, rel, color=(9, 9, 9), size=(8, 8), sim_frame=431):
    png = Path(d) / rel
    png.parent.mkdir(parents=True, exist_ok=True)
    Image.new("RGB", size, color).save(png)
    if sim_frame is not ...:
        png.with_suffix(".json").write_text(json.dumps({"sim_frame": sim_frame}), encoding="utf-8")
    return png


# --- capture.py #185: the second sweep's manifest is validated ---
def test_sweep_failures_flags_crash_backend_stall_and_missing_pose():
    assert capture.sweep_failures(_manifest()) == []
    assert capture.sweep_failures(_manifest(crash=["device lost", "b1"]))
    assert capture.sweep_failures(_manifest(backend_disagree=["vulkan requested, gl drew"]))
    assert capture.sweep_failures(_manifest(sim_stalled=["stalled at 10"]))
    assert capture.sweep_failures(_manifest(all_present=False))
    assert capture.sweep_failures(_manifest(incomplete=["no summary"]))


def _run_aa(tmp_path, monkeypatch, second_manifest):
    out = tmp_path / "out"
    _png(out, "bm/bm.png")
    def fake_sweep(install, files, aa_dir, **kw):
        _png(aa_dir, "bm/bm.png")
        return second_manifest
    monkeypatch.setattr(capture, "capture_sweep", fake_sweep)
    args = type("A", (), dict(frame=1, settle=1, duration=1, no_fixed_clock=False, show_window=False, freeze_movers_at=-1))()
    return capture.aa_check(_manifest(), tmp_path, [], out, args, {})


def test_aa_check_fails_when_second_sweep_crashed_after_matching_pngs(tmp_path, monkeypatch):
    assert _run_aa(tmp_path, monkeypatch, _manifest(crash=["device lost", "b1"])) == 1
    assert (tmp_path / "out_aa").exists()   # evidence kept


def test_aa_check_passes_with_a_clean_second_sweep(tmp_path, monkeypatch):
    assert _run_aa(tmp_path, monkeypatch, _manifest()) == 0


# --- capture.py #186: incomplete captures fail the run ---
def _main_with(monkeypatch, tmp_path, manifest):
    install = tmp_path / "inst"
    (install / "saved_bookmarks").mkdir(parents=True)
    (install / "mc2.exe").write_bytes(b"x")
    (install / "saved_bookmarks" / "bm.json").write_text("{}")
    monkeypatch.setattr(capture, "capture_sweep", lambda *a, **k: manifest)
    for name in ("env_registration_problems",):
        monkeypatch.setattr(capture, name, lambda *a, **k: ([], []))
    monkeypatch.setattr(capture.rvc, "guard_exe", lambda exe: True)
    monkeypatch.setattr(capture.asset_parity, "capture_drift", lambda install: None)
    monkeypatch.setattr(capture.rvc, "_save_cursor", lambda: None)
    monkeypatch.setattr(capture.rvc, "_restore_cursor", lambda: None)
    monkeypatch.setattr(capture.rvc, "_reap_active", lambda: None)
    return capture.main(["--install", str(install), "--out", str(tmp_path / "o"), "--allow-running"])


@pytest.mark.parametrize("pose", [{"incomplete": ["trigger frame never reached"]}, {"all_present": False}])
def test_incomplete_sweep_exits_nonzero_even_when_counts_match(monkeypatch, tmp_path, pose):
    assert _main_with(monkeypatch, tmp_path, _manifest(**pose)) == 1


def test_clean_sweep_exits_zero(monkeypatch, tmp_path):
    assert _main_with(monkeypatch, tmp_path, _manifest()) == 0


# --- capture.py #187: sim_frame sidecars are required ---
def test_aa_sim_frame_missing_or_invalid_is_a_failure(tmp_path):
    a, b = tmp_path / "a", tmp_path / "b"
    _png(a, "x/x.png", sim_frame=...)             # no sidecar on either side
    _png(b, "x/x.png", sim_frame=...)
    _png(a, "y/y.png", sim_frame="431")           # not an integer
    _png(b, "y/y.png", sim_frame=431)
    _png(a, "z/z.png", sim_frame=431)
    _png(b, "z/z.png", sim_frame=431)
    bad = capture.sim_frame_mismatches(capture._sidecar_sim_frames(a), capture._sidecar_sim_frames(b))
    assert len(bad) == 2 and bad[0].startswith("x/x.png") and bad[1].startswith("y/y.png")


# --- ab.py #181: FLIP gate must not skip missing metrics or floors ---
def test_gate_fails_on_missing_flip_metric_with_a_ceiling():
    rows = [{"bookmark": "bm", "pose": "bm", "flip_mean": None, "flip_p99": None}]
    assert ab.gate_failures(rows, ceiling={"flip_mean": 0.1, "flip_p99": None})
    assert ab.gate_failures([{"bookmark": "bm", "pose": "bm", "flip_mean": float("nan"), "flip_p99": 0.0}], ceiling={"flip_mean": 0.1})


def test_gate_fails_on_missing_floor_entry():
    rows = [{"bookmark": "bm", "pose": "bm", "flip_mean": 0.0, "flip_p99": 0.0}]
    assert ab.gate_failures(rows, floors={"other": {"flip_mean": 0.0, "flip_p99": 0.0}})
    assert ab.gate_failures(rows, floors={"bm": {"flip_mean": 0.0}})   # flip_p99 floor absent
    assert ab.gate_failures(rows, floors={"bm": {"flip_mean": 0.0, "flip_p99": 0.0}}) == []
    assert ab.gate_failures(rows) == []                                # no gate requested: nothing required


# --- ab.py #182: size mismatch is evidence failure ---
def test_size_mismatch_fails_even_for_identical_solid_colours(tmp_path):
    _png(tmp_path / "a", "bm/bm.png", (50, 50, 50), (16, 16))
    _png(tmp_path / "b", "bm/bm.png", (50, 50, 50), (32, 32))
    ab.compare.gate = {"ceiling": {"flip_mean": 0.0, "flip_p99": 0.0}, "floor": None}
    try:
        rows = ab.compare(tmp_path / "a", tmp_path / "b", tmp_path / "o", [], bookmarks=["bm"])
    finally:
        del ab.compare.gate
    assert any("size" in p for p in ab.compare.problems)
    assert rows[0]["size_mismatch"] == {"a": [16, 16], "b": [32, 32]}


# --- ab.py #183: sim_frame sidecars required on both sides ---
@pytest.mark.parametrize("sa,sb", [(..., 431), (431, ...), ("431", 431), (None, None), (..., ...)])
def test_ab_missing_or_invalid_sim_frame_is_a_problem(tmp_path, sa, sb):
    _png(tmp_path / "a", "bm/bm.png", sim_frame=sa)
    _png(tmp_path / "b", "bm/bm.png", sim_frame=sb)
    assert any("sim_frame" in p for p in ab.evidence_problems(tmp_path / "a", tmp_path / "b", ["bm"]))


def test_ab_valid_equal_sim_frames_have_no_problem(tmp_path):
    _png(tmp_path / "a", "bm/bm.png")
    _png(tmp_path / "b", "bm/bm.png")
    assert ab.evidence_problems(tmp_path / "a", tmp_path / "b", ["bm"]) == []
