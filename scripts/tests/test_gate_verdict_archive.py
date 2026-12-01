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


def test_third_window_launch_refused_but_row_rerun_allowed(tmp_path):
    for run in range(2):
        (tmp_path / "gate-verdict.json").write_text(json.dumps({"branch": "lane"}))
        if not run:
            merge_gate.archive_prior_verdict(tmp_path, "lane")
    with pytest.raises(ValueError, match="max 2 launches"):
        merge_gate.archive_prior_verdict(tmp_path, "lane")
    assert merge_gate.archive_prior_verdict(tmp_path, "lane", stages=True)
