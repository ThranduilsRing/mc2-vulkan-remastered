"""run_smoke: lane lock fails closed, one verdict for report and exit, --require-gate needs a fresh dump per mission."""
import ast
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import pytest  # noqa: E402
import run_smoke  # noqa: E402

SOURCE = Path(run_smoke.__file__).read_text(encoding="utf-8")


def _main_node():
    return next(n for n in ast.parse(SOURCE).body if isinstance(n, ast.FunctionDef) and n.name == "main")


def test_main_never_shadows_the_proc_module():
    """#54: an assignment to `proc` anywhere in main() makes proc.pid_alive an UnboundLocalError at the lock check."""
    assigned = [n.lineno for n in ast.walk(_main_node()) for t in getattr(n, "targets", [])
                if isinstance(t, ast.Name) and t.id == "proc"]
    assert assigned == []


def test_live_lock_holder_is_refused_and_stale_one_is_replaced(tmp_path):
    lock = tmp_path / "smoke.x.lock"
    lock.write_text("4242")
    assert run_smoke._acquire_lane_lock(lock, lambda pid: pid == 4242) == "4242"
    assert lock.read_text() == "4242"
    assert run_smoke._acquire_lane_lock(lock, lambda pid: False) is None
    assert lock.read_text() != "4242"
    lock.unlink()


def test_unknown_liveness_fails_closed_and_keeps_the_lock(tmp_path):
    lock = tmp_path / "smoke.y.lock"
    lock.write_text("4242")
    def broken(pid):
        raise RuntimeError("cannot tell")
    assert run_smoke._acquire_lane_lock(lock, broken) is not None
    assert lock.read_text() == "4242"
    lock.write_text("")
    assert run_smoke._acquire_lane_lock(lock, lambda pid: False) is not None
    assert lock.exists()


def test_late_checks_run_before_either_report_is_rendered():
    """#55: veg, order-liveness, require-gate and required-diag failures must be in run_failures before render_json."""
    calls = {}
    for n in ast.walk(_main_node()):
        if isinstance(n, ast.Call):
            name = n.func.attr if isinstance(n.func, ast.Attribute) else getattr(n.func, "id", "")
            calls.setdefault(name, []).append(n.lineno)
    assert "render_json" in calls and "_late_run_failures" in calls
    assert max(calls["_late_run_failures"]) < min(calls["render_markdown"]) < min(calls["render_json"])


def test_late_run_failures_cover_veg_order_gate_and_diag():
    out = run_smoke._late_run_failures(veg_active=True, veg_failures=["v"], order_active=True,
                                       order_failures=["o"], gate_failures=["g"], diag_failure="d")
    assert [s.split(":")[0] for s in out] == ["VEG-SMOKE-FLOOR", "ORDER-LIVENESS", "REQUIRE_GATE", "DIAG_STATE"]
    assert run_smoke._late_run_failures(veg_active=False, veg_failures=["v"], order_active=False,
                                        order_failures=["o"], gate_failures=[], diag_failure="") == []


def _dump(state_dir, frames, written_at, session="s1"):
    state_dir.mkdir(parents=True, exist_ok=True)
    (state_dir / "latest_render_state.json").write_text(json.dumps(
        {"session_id": session, "written_at_epoch": written_at, "frame_graph": {"frame_graph_dryrun": {"frames": frames}}}))


def test_require_gate_accepts_only_a_fresh_dump_with_a_counter(tmp_path):
    gate = ["MC2_FRAMEGRAPH_DRYRUN"]
    assert run_smoke._require_gate_failures(gate, tmp_path, 100.0)  # no dump at all
    _dump(tmp_path, 5, 50.0)  # previous run's positive counter
    assert any("stale" in f for f in run_smoke._require_gate_failures(gate, tmp_path, 100.0))
    _dump(tmp_path, 0, 150.0)
    assert any("counter" in f for f in run_smoke._require_gate_failures(gate, tmp_path, 100.0))
    _dump(tmp_path, 5, 150.0, session="")
    assert any("session_id" in f for f in run_smoke._require_gate_failures(gate, tmp_path, 100.0))
    _dump(tmp_path, 5, 150.0)
    assert run_smoke._require_gate_failures(gate, tmp_path, 100.0) == []


def _two_mission_run(tmp_path, monkeypatch, on_launch):
    """run_smoke.main() for two missions with a fake game; every lease is real but private. -> the SystemExit code."""
    import asset_parity
    from scripts.smoke_lib import deploy_lease, host_lease, preflight_cache
    from scripts.smoke_lib.gates import Verdict
    from scripts.smoke_lib.logparse import LogSummary
    from scripts.smoke_lib.runner import RunResult
    install = tmp_path / "seed" / "install"
    install.mkdir(parents=True)
    exe = install / "mc2.exe"
    exe.write_bytes(b"stub")
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "card.json"))
    monkeypatch.setenv("MC2_QUIET_LEASE_PATH", str(tmp_path / "quiet.json"))
    monkeypatch.setenv("MC2_SMOKE_REQUIRE_FINGERPRINT", "0")
    monkeypatch.setattr(deploy_lease, "LEASE_REGISTRY_PATH", tmp_path / "folders.json")
    monkeypatch.setattr(run_smoke, "ARTIFACT_ROOT", tmp_path / "artifacts")
    monkeypatch.setattr(run_smoke, "_cockpit", None)
    monkeypatch.setattr(run_smoke, "_enum_mc2_processes", lambda: [])
    monkeypatch.setattr(run_smoke._exe_guard, "check_exe", lambda *a, **k: type("Ok", (), {"ok": True, "banner": lambda self: "stub exe"})())
    monkeypatch.setattr(asset_parity, "capture_drift", lambda install: None)
    monkeypatch.setattr(preflight_cache, "check_cache_hit", lambda *a: {})      # the two advisory scripts did run before
    monkeypatch.setattr(run_smoke, "gpu_routing_failure", lambda *a: None)

    def fake_game(cfg):
        on_launch(cfg, install)
        return RunResult(summary=LogSummary(), verdict=Verdict(passed=True), stdout_text="", exit_code=0, walltime_s=0.0)
    monkeypatch.setattr(run_smoke, "run_one", fake_game)
    monkeypatch.setattr(sys, "argv", ["run_smoke", "--exe", str(exe), "--mission", "mc2_01", "--mission", "mc2_10", "--duration", "1"])
    try:
        with pytest.raises(SystemExit) as ended:
            run_smoke.main()
        return ended.value.code
    finally:
        host_lease.release()


def test_every_mission_runs_with_its_own_install_locked(tmp_path, monkeypatch):
    """12-21: mission 2 and later locked the PARENT of the install (A:/mc2-seed) and left the install open to a redeploy (merge-1221-042754)."""
    from scripts.smoke_lib import deploy_lease
    locked = []
    _two_mission_run(tmp_path, monkeypatch, lambda cfg, install: locked.append((cfg.stem, deploy_lease.held_by_pid(run_smoke.os.getpid()))))
    install = str((tmp_path / "seed" / "install").resolve()).replace("\\", "/")
    assert locked == [("mc2_01", [install]), ("mc2_10", [install])]
    assert deploy_lease._read_registry() == {}                                  # and nothing stays locked


def test_auto_acquire_refuses_a_folder_instead_of_locking_its_parent(tmp_path, monkeypatch):
    from scripts.smoke_lib import deploy_lease
    monkeypatch.setattr(deploy_lease, "LEASE_REGISTRY_PATH", tmp_path / "folders.json")
    (tmp_path / "seed" / "install").mkdir(parents=True)
    with pytest.raises(deploy_lease.LeaseError, match="needs the exe path"):
        deploy_lease.auto_acquire(explicit_folder=str(tmp_path / "seed" / "install"))
    assert deploy_lease._read_registry() == {}
