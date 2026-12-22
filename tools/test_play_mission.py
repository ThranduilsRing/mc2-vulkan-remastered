import play_mission
import pytest
from contextlib import nullcontext
from types import SimpleNamespace


def test_seed_reaches_runner(monkeypatch):
    calls = []
    monkeypatch.setattr(play_mission, "run_mission", lambda *a, **kw: calls.append(kw) or True)
    assert play_mission.main(["--mission", "mc2_10", "--seed", "73"]) == 0
    assert calls[0]["seed"] == 73


@pytest.mark.parametrize("ai", ["stock", "smarter"])
def test_seed_reaches_runner_under_ai_lock(monkeypatch, ai):
    calls = []
    lock = object()

    def run(*args):
        calls.append(args)
        return True

    def file_lock(handle):
        assert handle is lock
        return nullcontext()

    monkeypatch.setattr(play_mission, "open", lambda *a: nullcontext(lock), raising=False)
    monkeypatch.setattr(play_mission, "file_lock", file_lock)
    monkeypatch.setattr(play_mission, "_run_mission", run)
    assert play_mission.run_mission("mc2_10", "unused-install", 60, ai=ai, seed=73)
    assert len(calls) == 1
    assert calls[0][8] == ai
    assert calls[0][-1] == 73


@pytest.mark.parametrize("seed", [1, 17, 42, 73, 101])
def test_seed_reaches_launch_environment(monkeypatch, seed):
    calls = []

    def run(cmd, **kwargs):
        calls.append(kwargs["env"])
        return SimpleNamespace(returncode=0, stdout="[MISSION_VERDICT v1] verdict=PASS time=1.0\n")

    monkeypatch.setenv("MC2_RNG_SEED", "999")
    monkeypatch.setenv("MC2_SMOKE_SEED", "998")
    monkeypatch.setattr(play_mission.subprocess, "run", run)
    # Actual CLI -> run_mission -> _run_mission, only the process is doubled.
    assert play_mission.main(["--batch", "mc2_24", "mc2_10", "--seed", str(seed)]) == 0
    assert len(calls) == 2
    for env in calls:
        assert env["MC2_RNG_SEED"] == str(seed)
        assert env["MC2_SMOKE_SEED"] == str(seed)
        assert env["MC2_DETERMINISTIC_RNG"] == "1"


def test_default_seed_remains_42(monkeypatch):
    calls = []

    def run(cmd, **kwargs):
        calls.append(kwargs["env"])
        return SimpleNamespace(returncode=0, stdout="[MISSION_VERDICT v1] verdict=PASS time=1.0\n")

    monkeypatch.setattr(play_mission.subprocess, "run", run)
    assert play_mission.main(["--mission", "mc2_10"]) == 0
    assert calls[0]["MC2_RNG_SEED"] == calls[0]["MC2_SMOKE_SEED"] == "42"
