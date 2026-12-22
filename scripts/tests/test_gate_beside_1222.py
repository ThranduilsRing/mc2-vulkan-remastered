"""MERGE-PATH 12-22: the merge's contracts gate runs beside the build. It held the journal of the full gate, which waited up to 465 s for it with the
card idle. Now it has a journal of its own and the full gate takes its rows; a row that did not pass, or passed for other inputs, runs again."""
import json
import subprocess
import sys
import threading
import time
import types
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import console_child  # noqa: E402
import merge_gate as gate  # noqa: E402

STEPS = [("contracts", ["contracts"], {}), ("harnesses", ["harnesses"], {})]


class Beside:
    def __init__(self, running=True):
        self.running = running

    def is_running(self):
        return self.running


@pytest.fixture
def tree(tmp_path, monkeypatch, local_gate_host):
    (tmp_path / "mc2.exe").write_bytes(b"exe")
    monkeypatch.setattr(gate, "git", lambda *a: "head")
    monkeypatch.setattr(gate, "log_lease_holders", lambda: None)
    monkeypatch.setattr(gate, "BESIDE", None)
    gate.FAILED_STAGES.clear()
    gate.STOP_REQUESTED.clear()
    return tmp_path


def run(tree, monkeypatch, journal, steps, rc=0, head="head", seen=None):
    def runner(cmd, **kw):
        (seen if seen is not None else []).append(cmd[0])
        return types.SimpleNamespace(returncode=rc, stdout="")
    with gate.GateState(tree / journal, head, tree / "mc2.exe", tree / "proof", steps, True) as state:
        monkeypatch.setattr(gate, "ACTIVE_STATE", state)
        monkeypatch.setattr(gate, "run_contracts", lambda command, root, env, run: runner(command), raising=False)
        got = gate.execute(steps, head, runner=runner)
    monkeypatch.setattr(gate, "ACTIVE_STATE", None)
    return got, state


def test_the_full_gate_takes_the_passed_rows_and_runs_nothing(tree, monkeypatch, capsys):
    assert run(tree, monkeypatch, gate.BESIDE_JOURNAL, STEPS)[0] == 0
    monkeypatch.setattr(gate, "BESIDE", Beside(False))
    seen = []
    got, state = run(tree, monkeypatch, "gate-state.json", STEPS, seen=seen)
    assert got == 0 and seen == [] and state.reused == ["contracts", "harnesses"]
    assert set(json.loads((tree / "gate-state.json").read_text())["stages"]) == {"contracts", "harnesses"}


def test_both_gates_hold_their_journals_at_the_same_time(tree, monkeypatch):
    with gate.GateState(tree / gate.BESIDE_JOURNAL, "head", tree / "mc2.exe", tree / "proof", STEPS, True):
        with gate.GateState(tree / "gate-state.json", "head", tree / "mc2.exe", tree / "proof", STEPS, True):
            with pytest.raises(RuntimeError, match="held by a live PID"):
                gate.GateState(tree / "gate-state.json", "head", tree / "mc2.exe", tree / "proof", STEPS, True).__enter__()


def test_the_full_gate_waits_for_a_row_that_is_still_running(tree, monkeypatch, capsys):
    beside = Beside()
    state = gate.GateState(tree / "gate-state.json", "head", tree / "mc2.exe", tree / "proof", STEPS, True)
    done = []
    with state:
        waiter = threading.Thread(target=lambda: done.append(gate.adopt_beside(state, "contracts", beside, poll_s=0.02, say_s=0.05)))
        waiter.start()
        time.sleep(0.3)
        assert waiter.is_alive() and not done
        run(tree, monkeypatch, gate.BESIDE_JOURNAL, STEPS[:1])
        waiter.join(10)
        beside.running = False
    assert done == [True] and state.data["stages"]["contracts"]["status"] == "PASS"
    assert "still running in the gate beside the build" in capsys.readouterr().out   # or the row would be ended as hung


@pytest.mark.parametrize("why", ["it failed", "it ended first", "another head"])
def test_a_row_the_other_gate_did_not_pass_runs_here(tree, monkeypatch, why):
    if why == "it failed":
        assert run(tree, monkeypatch, gate.BESIDE_JOURNAL, STEPS, rc=1)[0] == 1
        gate.FAILED_STAGES.clear()
    elif why == "another head":
        monkeypatch.setattr(gate, "git", lambda *a: "older")
        assert run(tree, monkeypatch, gate.BESIDE_JOURNAL, STEPS, head="older")[0] == 0
        monkeypatch.setattr(gate, "git", lambda *a: "head")
    monkeypatch.setattr(gate, "BESIDE", Beside(False))
    seen = []
    assert run(tree, monkeypatch, "gate-state.json", STEPS, seen=seen)[0] == 0
    assert seen == ["contracts", "harnesses"]


def test_a_row_passed_with_other_inputs_runs_here(tree, monkeypatch, capsys):
    """The row is offered, not believed: its command, environment and input files must be the ones of this gate."""
    assert run(tree, monkeypatch, gate.BESIDE_JOURNAL, [("contracts", ["contracts", "--fewer"], {}), STEPS[1]])[0] == 0
    monkeypatch.setattr(gate, "BESIDE", Beside(False))
    seen = []
    assert run(tree, monkeypatch, "gate-state.json", STEPS, seen=seen)[0] == 0
    assert seen == ["contracts"] and "signature changed" in capsys.readouterr().out


def test_no_other_stage_is_taken_from_the_journal_beside(tree, monkeypatch):
    out = tree / "row"
    out.mkdir()
    (out / "run.log").write_text("proof")
    steps = [("tier1", ["tier1", "--out", str(out)], {})]
    assert run(tree, monkeypatch, gate.BESIDE_JOURNAL, steps)[0] == 0
    monkeypatch.setattr(gate, "BESIDE", Beside(False))
    seen = []
    run(tree, monkeypatch, "gate-state.json", steps, seen=seen)
    assert seen == ["tier1"]


def test_only_a_live_gate_beside_the_build_is_waited_for():
    """A pid is given to another program soon after its owner ends."""
    code = "import sys; sys.stdin.read()"
    def start(*args):
        return console_child.run_console(subprocess.Popen, [sys.executable, "-c", code, *args], stdin=subprocess.PIPE)
    stranger, partial = start(), start("--beside-build")
    try:
        assert not gate.beside_process(stranger.pid).is_running()
        found = gate.beside_process(partial.pid)
        assert found.is_running()
    finally:
        for p in (stranger, partial):
            p.stdin.close()
            p.wait(30)
    assert not found.is_running() and not gate.beside_process(partial.pid).is_running()   # its handle is still open here


@pytest.mark.parametrize("argv", [["--beside-build"], ["--beside-build", "--stages", "contracts,tier1"], ["--beside-build", "--await-beside", "4", "--stages", "contracts"]])
def test_a_gate_beside_the_build_runs_no_game(argv, capsys):
    with pytest.raises(SystemExit):
        gate.main([*argv, "--dry-run"])
    assert "--beside-build" in capsys.readouterr().err
