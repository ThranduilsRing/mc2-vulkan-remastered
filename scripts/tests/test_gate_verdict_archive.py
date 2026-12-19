import json
import os
import sys
import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import merge_gate  # noqa: E402


def test_resume_archives_each_prior_verdict(tmp_path):
    assert merge_gate.archive_prior_verdict(tmp_path) is None
    for run in (1, 2, 3):
        (tmp_path / "gate-verdict.json").write_text(json.dumps({"run": run}))
        merge_gate.archive_prior_verdict(tmp_path)
    assert not (tmp_path / "gate-verdict.json").exists()
    assert [json.loads((tmp_path / f"gate-verdict-{n}.json").read_text())["run"] for n in (1, 2, 3)] == [1, 2, 3]


def test_gate_deploy_step_uses_incremental_verification():
    deploy = next(command for name, command, _ in merge_gate.plan(1) if name == "deploy")
    assert "--require-clean" in deploy and "--full-verify" not in deploy


def test_stale_box_exe_refuses_before_a_row(monkeypatch, tmp_path, capsys):
    from argparse import Namespace

    monkeypatch.setattr(merge_gate, "git", lambda *args: "b" * 40)
    monkeypatch.setattr(merge_gate, "run_child", lambda *a, **kw: pytest.fail("stale exe launched"))
    args = Namespace(install=tmp_path, expect_head=None)
    assert merge_gate.run_box_gate(args, 0) == 1
    assert "FAIL | preflight:" in capsys.readouterr().out


def test_box_smoke_and_explicit_host_gpu():
    step = next(s for s in merge_gate.plan(1) if s[0] == "mission-load")
    assert merge_gate.box_smoke_row(*step[1:]).endswith(' --exe "$I/mc2"')
    assert merge_gate.gate_env("mission-load")["MC2_VK_DEVICE"] == "AMD"


def test_gate_final_line_includes_first_error():
    error = merge_gate.first_row_error("EXPECTED-ABORT fatal: child\nerror: missing GPU\nerror: second")
    assert error == "error: missing GPU"
    assert merge_gate.gate_verdict_line("FAIL", [("mission-load", error)], 1) == (
        "[merge_gate] FAIL wall=1.0s | mission-load: error: missing GPU")


def test_not_applicable_harness_row_is_na_not_partial(monkeypatch):
    monkeypatch.setattr(merge_gate, "ROW_RESULTS", {})
    na = ("harnesses", ["x"], {"MC2_GATE_SKIP_REASON": "diff has no C++ harness inputs", "MC2_GATE_NA": "1"})
    ok = ("contracts", ["x"], {})
    assert merge_gate.verdict_of(0, [ok, na], failed=[]) == ("PASS", [])
    # a row skipped for any other reason stays PARTIAL
    other = ("determinism-x", ["x"], {"MC2_GATE_SKIP_REASON": "host down"})
    assert merge_gate.verdict_of(0, [ok, na, other], failed=[]) == ("PARTIAL", ["determinism-x"])


def test_affected_plan_marks_harness_na_for_docs_diff():
    steps = [(n, ["x"], {}) for n in ("contracts", "pytest", "harnesses")]
    out = merge_gate.affected_plan(steps, ["docs/a.md"])
    env = dict((n, e) for n, _, e in out)["harnesses"]
    assert env.get("MC2_GATE_NA") == "1" and env.get("MC2_GATE_SKIP_REASON")


def test_test_only_cpp_tip_runs_harnesses_and_passes(monkeypatch):
    # merge-1218-183746: a tests/unit-only tip (issue #60 regression test) SKIPped harnesses and its game rows ended PARTIAL.
    monkeypatch.setattr(merge_gate, "ROW_RESULTS", {})
    out = merge_gate.affected_plan(merge_gate.plan(6), ["tests/unit/test_mech_loadout_stock.cpp"])
    env = {n: e for n, _, e in out}
    assert not env["harnesses"].get("MC2_GATE_SKIP_REASON") and not env["contracts"].get("MC2_GATE_SKIP_REASON")
    skipped = [n for n, e in env.items() if e.get("MC2_GATE_SKIP_REASON")]
    assert skipped and all(env[n].get("MC2_GATE_NA") == "1" for n in skipped)
    assert merge_gate.verdict_of(0, out, failed=[]) == ("PASS", [])


def test_runtime_diff_skipped_rows_stay_partial(monkeypatch):
    monkeypatch.setattr(merge_gate, "ROW_RESULTS", {})
    out = merge_gate.affected_plan(merge_gate.plan(6), ["shaders/terrain.frag"])
    assert not any(e.get("MC2_GATE_NA") for n, _, e in out if n != "harnesses")
    assert merge_gate.verdict_of(0, out, failed=[])[0] == "PARTIAL"
