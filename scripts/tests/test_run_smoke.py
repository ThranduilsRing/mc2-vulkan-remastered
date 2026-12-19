"""run_smoke: lane lock fails closed, one verdict for report and exit, --require-gate needs a fresh dump per mission."""
import ast
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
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
