"""Nightly gate RETIRED (owner 12-17 21:03; incidents 12-17 13:03 + 20:56: a test leak on an old mc1-port tooling tree started a real farm
job that ran tools/laptop_gate.py nightly -> merge_gate --nightly on the PC). Every entry point refuses unconditionally, alarms, exits
nonzero and starts nothing (no detached job, no gate, no ssh). With no nightly, an UNMAPPED changed file forces the full contracts set."""
import json
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))

import laptop_gate  # noqa: E402
import merge_gate  # noqa: E402
import nightly_gate  # noqa: E402
import nightly_guard  # noqa: E402


def _boom(*a, **k):
    raise AssertionError("a refused nightly reached a gate, job, ssh or subprocess")


@pytest.fixture
def ops(monkeypatch, tmp_path):
    monkeypatch.setenv("MC2_NIGHTLY_GUARD_OPS", str(tmp_path))
    monkeypatch.setenv("MC2_ALLOW_NIGHTLY_GATE", "1")   # the old opt-in shape must not open it
    for name in ("pc_main", "detach_self", "laptop_probe", "laptop_reachable", "sim_main"):
        monkeypatch.setattr(laptop_gate, name, _boom)
    monkeypatch.setattr(laptop_gate.subprocess, "run", _boom)
    monkeypatch.setattr(laptop_gate.subprocess, "Popen", _boom)
    return tmp_path


def _alarmed(ops, n):
    w135 = (ops / "W135-queue.txt").read_text(encoding="utf-8")
    assert w135.count("ALARM NIGHTLY_GATE_REFUSED") == n and "RETIRED" in w135
    alarm = json.loads((ops / "state" / "guard-alarms" / "nightly_gate_refused.json").read_text(encoding="utf-8"))
    assert len(alarm["hits"]) == n


def test_guard_has_no_opt_in():
    src = (ROOT / "scripts" / "nightly_guard.py").read_text(encoding="utf-8")
    assert "MC2_ALLOW_NIGHTLY_GATE" not in src and "NIGHTLY-ENABLED" not in src


@pytest.mark.parametrize("argv", [["laptop_gate.py", "nightly"], ["laptop_gate.py", "nightly", "--dry-run"],
                                  ["laptop_gate.py", "W1", "--", "--nightly"], ["laptop_gate.py", "W1", "--", "--weekly"],
                                  ["laptop_gate.py", "nightly", "--attached"]])
def test_laptop_gate_main_refuses_before_any_job(ops, monkeypatch, capsys, argv):
    monkeypatch.setattr(sys, "argv", argv)
    assert laptop_gate.main() == nightly_guard.REFUSED_RC
    assert "nightly gate REFUSED" in capsys.readouterr().out
    _alarmed(ops, 1)


def test_laptop_gate_nightly_and_pc_nightly_refuse(ops, monkeypatch):
    monkeypatch.setattr(nightly_gate, "prepare_worktree", _boom)
    monkeypatch.setattr(nightly_gate, "nightly_base", _boom)
    assert laptop_gate.nightly(SimpleNamespace(window="nightly-x", gate_args=["--nightly"])) == nightly_guard.REFUSED_RC
    assert laptop_gate.pc_nightly("nightly-x", True) == nightly_guard.REFUSED_RC
    _alarmed(ops, 2)


@pytest.mark.parametrize("flag", ["--nightly", "--weekly"])
def test_merge_gate_refuses_nightly(ops, monkeypatch, capsys, flag):
    monkeypatch.setattr(merge_gate, "install_stage_watchdog", _boom)
    monkeypatch.setattr(merge_gate.subprocess, "run", _boom)
    import quiet_output
    monkeypatch.setattr(quiet_output, "wanted", _boom)
    assert merge_gate.main([flag]) == nightly_guard.REFUSED_RC   # a dry run is exempt (starts nothing); a real run refuses
    assert "nightly gate REFUSED" in capsys.readouterr().out
    _alarmed(ops, 1)


def test_unmapped_changed_file_forces_the_full_set_and_names_the_file(capsys):
    import run_tools_tests as rtt
    mods = ["tools/blender_pipeline/test_kit.py", "tools/content_pipeline/test_export.py"]
    assert rtt.scoped_modules(mods, ["tools/blender_pipeline/cook.py"]) == mods[:1]
    capsys.readouterr()
    assert rtt.scoped_modules(mods, ["tools/blender_pipeline/cook.py", "new_subsystem/input.xyz"]) == mods
    out = capsys.readouterr().out
    assert "UNMAPPED -> FULL" in out and "new_subsystem/input.xyz" in out


def test_scripts_runner_keeps_the_full_selection_on_unmapped(monkeypatch, capsys):
    import run_scripts_tests as rst
    import run_tools_tests as rtt
    mods = ["scripts/tests/test_a.py", "scripts/tests/test_b.py"]
    monkeypatch.setattr(rtt, "isolate_test_env", lambda: None)
    monkeypatch.setattr(rst, "discover", lambda: mods)
    monkeypatch.setattr(rst, "load_ownership", lambda: {})
    monkeypatch.setattr(rst, "ownership_problems", lambda m, o: [])
    # full selection = every module (active owners = the board's own rows); the diff-scoped owner selection would be empty
    monkeypatch.setattr(rst, "board_window_rows", lambda: {"window_row"})
    monkeypatch.setattr(rst, "select_modules", lambda m, o, requested=None, active_owners=None: list(m) if active_owners == {"window_row"} else [])
    monkeypatch.setattr(rst.console_child, "run_console", lambda *a, **k: "new_subsystem/input.xyz\0")
    monkeypatch.setattr(rtt, "scoped_modules", lambda m, p, index=None: list(m))   # what an unmapped file returns
    monkeypatch.setattr(sys, "argv", ["run_scripts_tests.py", "--base", "base", "--list"])
    assert rst.main() == 0
    out = capsys.readouterr().out
    assert all(m in out for m in mods), out
