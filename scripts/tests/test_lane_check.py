"""lane_check.plan: scoping picks the checks a diff can affect and --final never scopes."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import lane_check


def runs(changed, final=False, box=False):
    return {r["name"]: r["run"] for r in lane_check.plan(changed, final, box)}


def test_docs_only_skips_contracts_and_box():
    r = runs(["docs/x.md"], box=True)
    assert r["lint"] and not r["contracts"] and not r["box:none"]


def test_cpp_change_runs_contracts_unit_and_smoke():
    plan = {r["name"]: r for r in lane_check.plan(["mclib/camera.cpp"], False, True)}
    assert plan["contracts"]["run"] and plan["box:unit+smoke-lite"]["run"]


def test_final_never_scopes_and_runs_full_suite():
    r = runs(["docs/x.md"], final=True)
    assert r["lint"] and r["contracts"] and r["pytest-full"] and not r["pytest-scoped"]


def test_no_diff_runs_nothing():
    assert not any(runs([]).values())


def test_script_maps_to_its_tests():
    assert "scripts/tests/test_lane_check.py" in lane_check._tests_for("scripts/tests/test_lane_check.py")
    assert lane_check._tests_for("tools/box_run.py")   # the test_box_run*.py files


def test_final_on_an_empty_diff_does_not_fail(monkeypatch, tmp_path, capsys):
    monkeypatch.setattr(lane_check, "changed_files", lambda base: ([], "abcdef0123"))
    monkeypatch.setattr(lane_check, "git_out", lambda *a: "main")
    monkeypatch.setenv("MC2_LANE_CHECK_OUT", str(tmp_path))
    assert lane_check.main(["--final"]) == 0
    assert "PASS" in capsys.readouterr().out
