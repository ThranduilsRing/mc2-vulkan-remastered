"""GUARD owner-game-at-launch 12-21: a gate row never starts a game beside the owner's.

merge-1220-202332 g2 and merge-1220-150808: pc_run probed once, refused its save row at once and shrank a green stack, while merge_gate beside
it used the host lease's scan. That scan ran only when the slot was GRANTED: a game the owner started in the 20-60 s of asset and deploy checks
before the engine launch, or during a batch hold, was never seen. Now every engine launch looks again (host_lease.ensure_held) and pc_run waits
for the same game with the same bound."""
import json
import os
import re
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tools"))
from smoke_lib import host_lease, nofocus  # noqa: E402
import pc_run  # noqa: E402

OWNER = (135464, "mc2.exe")
#: merge_run's INFRA_SIGNS (orch repo) and merge_gate's: a red with this text is the environment, never a shrink or a handback.
ENV_RED = re.compile(r"gave up after \d+ s:[^\n]*host game lease")


@pytest.fixture()
def lease(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_CORES_PER_SLOT", "1")
    monkeypatch.setenv("MC2_HOST_GAME_SLOTS", "1")
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    monkeypatch.setenv("MC2_LEASE_HOG_OPS", str(tmp_path / "ops"))
    monkeypatch.setenv("MC2_HOST_LEASE_TIMEOUT", "1")
    monkeypatch.delenv("MC2_IN_GATE", raising=False)
    monkeypatch.setattr(host_lease, "_registered", False)
    monkeypatch.setattr(host_lease, "POLL_S", 0.01)
    yield tmp_path / "lease.json"
    host_lease.release()


def _host(monkeypatch, looks):
    """foreign_engines answers from `looks`, its last entry forever; -> the list of looks taken."""
    taken = []

    def scan():
        taken.append(1)
        return looks[min(len(taken), len(looks)) - 1]
    monkeypatch.setattr(host_lease, "foreign_engines", scan)
    return taken


def test_an_owner_game_started_after_the_grant_holds_the_launch(lease, monkeypatch):
    monkeypatch.setattr(host_lease, "foreign_engines", lambda: [])
    host_lease.acquire("run_smoke tier1", wait=False)              # the grant: nobody plays
    taken = _host(monkeypatch, [[OWNER], [OWNER], []])             # the owner starts during the asset checks, then quits
    logs = []
    host_lease.ensure_held("nofocus run_smoke.py", log=logs.append)
    assert len(taken) == 3
    assert any("[wait] host game lease: a game this process did not start is running: mc2.exe pid 135464" in m for m in logs)
    assert host_lease.holds()


def test_the_engine_is_never_launched_beside_an_owner_game_that_stays(lease, tmp_path, monkeypatch):
    monkeypatch.setattr(host_lease, "foreign_engines", lambda: [])
    host_lease.acquire("run_smoke tier1", wait=False)
    _host(monkeypatch, [[OWNER]])
    monkeypatch.setattr(nofocus, "_vet_engine_exe", lambda argv: None)
    monkeypatch.setattr(nofocus.subprocess, "Popen", lambda *a, **k: pytest.fail("the engine was launched beside the owner's game"))
    with pytest.raises(host_lease.HostLeaseBusy) as red:
        nofocus.spawn([str(tmp_path / "mc2.exe")], env={"MC2_SAVE_DIR": str(tmp_path / "save")})
    assert ENV_RED.search(str(red.value)) and "pid 135464" in str(red.value)


def test_a_batch_member_looks_too(lease, monkeypatch):
    """acquire() returns at once inside a batch: the gate's exclusive hold never looked for the owner's game after its own grant."""
    monkeypatch.setattr(host_lease, "_batch_member", lambda rec: True)
    lease.write_text(json.dumps({"pid": os.getppid(), "created": None, "label": "batch merge-gate-1", "slot": 0}), encoding="utf-8")
    _host(monkeypatch, [[OWNER]])
    with pytest.raises(host_lease.HostLeaseBusy):
        host_lease.ensure_held("nofocus run_smoke.py", log=lambda m: None)


def test_a_fresh_grant_does_not_look_twice(lease, monkeypatch):
    taken = _host(monkeypatch, [[]])
    host_lease.ensure_held("nofocus x", log=lambda m: None)
    assert len(taken) == 1


def test_a_game_a_live_lease_launched_is_not_the_owners(lease, monkeypatch):
    monkeypatch.setattr(host_lease, "foreign_engines", lambda: [OWNER, (7, "mc2.exe")])
    monkeypatch.setattr(host_lease, "_managed_engine", lambda pid, holders: pid == 7)
    assert host_lease.owner_engines() == [OWNER]


def _probe(monkeypatch, codes):
    looks = []

    def whose():
        looks.append(1)
        return codes[min(len(looks), len(codes)) - 1]
    monkeypatch.setattr(pc_run, "whose_mc2", whose)
    monkeypatch.setattr(pc_run, "OWNER_POLL_S", 0.01)
    monkeypatch.setattr(host_lease, "foreign_engines", lambda: [])
    return looks


def test_pc_run_waits_for_the_owners_game_to_end(monkeypatch, capsys):
    looks = _probe(monkeypatch, [3, 3, 0])
    assert pc_run.OwnerGameWait(600).clear("saveload:mc2_10") == ""
    assert len(looks) == 3 and "[wait] host game lease: owner game running" in capsys.readouterr().out


def test_pc_run_gives_up_as_an_environment_red_and_the_next_row_looks_once(monkeypatch):
    looks = _probe(monkeypatch, [3])
    wait = pc_run.OwnerGameWait(0.05)
    why = wait.clear("saveload:mc2_10")
    assert ENV_RED.search(why) and "saveload:mc2_10 not run" in why
    n = len(looks)
    assert wait.clear("smoke-lite") and len(looks) == n + 1        # the budget is one per run, not one per row


def test_pc_run_looks_before_every_game_row_and_sees_what_the_gate_sees(monkeypatch):
    _probe(monkeypatch, [0])
    wait = pc_run.OwnerGameWait(0)
    assert wait.clear("smoke-lite") == ""
    monkeypatch.setattr(host_lease, "foreign_engines", lambda: [OWNER])   # started between two rows; whose_mc2 misses it, the gate's scan does not
    assert "pid 135464" in wait.clear("saveload:mc2_10")
