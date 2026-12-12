"""A contracts stage that checked zero rows must read INFRA (NOT RUN), never PASS (laptop nightly 2026-12-11: box unreachable,
PC fallback on the laptop printed '0 passed, 0 failed' and the stage was PASS)."""
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import merge_gate as mg

ZERO = "  CONTRACT CHECK RESULTS\n  0 passed, 0 failed, 0 known-correct-failure\n  summed row time 0.00s across 0 rows\n"
SOME = "  CONTRACT CHECK RESULTS\n  12 passed, 0 failed, 0 known-correct-failure\n"


def test_zero_rows_in_nightly_is_infra_not_pass():
    status = mg.zero_rows_status(ZERO, "PASS", nightly=True)
    assert status.startswith("INFRA") and "NOT RUN" in status
    assert not mg.stage_passed(status)


def test_zero_rows_with_expected_scope_is_infra():
    out = ZERO + "\n[CONTRACTS_EXPECTED_ROWS] 7\n"
    status = mg.zero_rows_status(out, "PASS")
    assert status.startswith("INFRA") and "expected 7" in status
    assert not mg.stage_passed(status)


def test_real_rows_and_unexpected_scope_keep_their_status():
    assert mg.zero_rows_status(SOME, "PASS", nightly=True) == "PASS"
    assert mg.zero_rows_status(ZERO, "PASS") == "PASS"   # nothing was expected (empty diff scope)
    assert mg.zero_rows_status(ZERO, "FAIL (1)", nightly=True) == "FAIL (1)"
    assert mg.zero_rows_status("no table at all", "PASS", nightly=True) == "PASS"   # not a board output: leave to the other checks
    assert mg.zero_rows_status(ZERO + "[HOST_INFRA_ROWS] 3: a b c\n", "PASS", nightly=True) == "PASS"


def test_run_contracts_pc_fallback_tags_expected_rows(tmp_path, monkeypatch):
    import contracts_cache as cc
    (tmp_path / "scripts").mkdir()
    (tmp_path / "tools").mkdir()
    (tmp_path / "scripts/check-contracts.sh").write_text('run_nightly "row_a" "true"\nrun_nightly "row_b" "true"\n', encoding="utf-8")
    (tmp_path / "scripts/box_contracts_pc_only.txt").write_text("", encoding="utf-8")
    monkeypatch.setattr(cc, "clean_tip", lambda repo: "h")
    monkeypatch.setattr(mg, "box_available", lambda *a, **k: False)

    def runner(command, cwd=None, env=None):
        return subprocess.CompletedProcess(command, 0, ZERO)

    def git(*args):
        return "b"
    monkeypatch.setattr(mg.console_child, "run_console", lambda fn, argv, **k: "b")
    result = mg.run_contracts(["bash", "scripts/check-contracts.sh", "--nightly", "--no-cache"], tmp_path,
                              {"MC2_GATE_BASE": "b", "CONTRACTS_NO_CACHE": "1"}, runner)
    assert "[CONTRACTS_EXPECTED_ROWS] 2" in result.stdout
    assert mg.zero_rows_status(result.stdout, "PASS", nightly=True).startswith("INFRA")


def test_empty_diff_scope_expects_no_rows(tmp_path, monkeypatch):
    import contracts_cache as cc
    (tmp_path / "scripts").mkdir()
    (tmp_path / "tools").mkdir()
    (tmp_path / "scripts/check-contracts.sh").write_text('run_check "row_a" "true"\n', encoding="utf-8")
    (tmp_path / "scripts/box_contracts_pc_only.txt").write_text("", encoding="utf-8")
    seen = []
    monkeypatch.setattr(cc, "clean_tip", lambda repo: "h")
    monkeypatch.setattr(cc, "affected_rows", lambda repo, paths: (seen.append(list(paths)) or {"row_a"}) if paths else set())
    monkeypatch.setattr(mg.console_child, "run_console", lambda fn, argv, **k: "" if "diff" in argv else "b")
    result = mg.run_contracts(["bash", "scripts/check-contracts.sh"], tmp_path, {"MC2_GATE_BASE": "b"},
                              lambda command, cwd=None, env=None: subprocess.CompletedProcess(command, 0, ZERO))
    assert "[CONTRACTS_EXPECTED_ROWS]" not in result.stdout and seen == []
