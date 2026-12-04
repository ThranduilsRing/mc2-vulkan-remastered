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
    assert merge_gate.gate_env("mission-load")["MC2_VK_DEVICE"] == "2070"


def test_gate_final_line_includes_first_error():
    error = merge_gate.first_row_error("EXPECTED-ABORT fatal: child\nerror: missing GPU\nerror: second")
    assert error == "error: missing GPU"
    assert merge_gate.gate_verdict_line("FAIL", [("mission-load", error)], 1) == (
        "[merge_gate] FAIL wall=1.0s | mission-load: error: missing GPU")
