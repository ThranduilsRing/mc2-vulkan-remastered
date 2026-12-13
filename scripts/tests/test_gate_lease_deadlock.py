"""Gate self-deadlock (merge-gate-df78e32): the gate's exclusive batch lease starved its own playpath child. Fakes only, no game."""
import os
import sys
import threading
import time

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from scripts import merge_gate as gate  # noqa: E402
from scripts.smoke_lib import host_lease  # noqa: E402


def test_launches_game_classifies_rows():
    py = "python"
    assert gate.launches_game("playpath", [py, "scripts/run_player_path.py"])
    assert gate.launches_game("mission-load", [py, "scripts/run_smoke.py"])
    assert gate.launches_game("determinism-mc2_01", [py, "x.py"])
    assert not gate.launches_game("editor", [py, "scripts/merge_gate_editor.py"])
    assert not gate.launches_game("contracts", ["bash", "scripts/check-contracts.sh"])


def test_game_row_waits_for_the_exclusive_batch_then_runs():
    events = []
    batch_held = threading.Event()
    release_batch = threading.Event()

    def batch():
        with gate.BATCH_GATE.write():
            events.append("batch-start")
            batch_held.set()
            release_batch.wait(5)
            events.append("batch-end")

    def row():
        batch_held.wait(5)
        with gate.game_row("playpath", ["py", "scripts/run_player_path.py"]):
            events.append("playpath")

    t1, t2 = threading.Thread(target=batch), threading.Thread(target=row)
    t1.start(); t2.start()
    time.sleep(0.3)
    assert events == ["batch-start"]          # the row did not start while the batch was held
    release_batch.set()
    t1.join(5); t2.join(5)
    assert events == ["batch-start", "batch-end", "playpath"]


def test_batch_waits_for_running_rows_and_rows_overlap():
    inside = []
    gate_open = threading.Event()

    def row():
        with gate.game_row("playpath", ["py", "scripts/run_player_path.py"]):
            inside.append(1)
            gate_open.wait(5)

    rows = [threading.Thread(target=row) for _ in range(2)]
    [t.start() for t in rows]
    time.sleep(0.3)
    assert len(inside) == 2                   # readers overlap
    done = []
    w = threading.Thread(target=lambda: (gate.BATCH_GATE.write().__enter__(), done.append(1)))
    w.start()
    time.sleep(0.3)
    assert not done                           # the writer waits for the rows
    gate_open.set()
    [t.join(5) for t in rows]
    w.join(5)
    assert done


def test_non_game_row_never_blocks_on_the_batch():
    with gate.BATCH_GATE.write():
        with gate.game_row("editor", ["py", "scripts/merge_gate_editor.py"]):
            pass


def test_game_row_inside_inherited_batch_does_not_wait(monkeypatch):
    monkeypatch.setenv("MC2_HOST_LEASE_BATCH", "merge-gate-1")
    with gate.BATCH_GATE.write():
        with gate.game_row("playpath", ["py", "scripts/run_player_path.py"]):
            pass


def test_acquire_fails_fast_on_its_own_parents_batch(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_GAME_SLOTS", "1")
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    monkeypatch.delenv(host_lease.BATCH_ENV, raising=False)
    parent = {"pid": 999999, "created": 1,
              "label": "batch merge-gate-99", "batch": "merge-gate-99", "owner_pid": 4242, "heartbeat": time.time(),
              "slot": 0, "exclusive": True, "since": time.time(), "expires": time.time() + 600}
    host_lease._write_record(host_lease.slot_path(0), parent)
    monkeypatch.setattr(host_lease, "_ancestor_pids", lambda: {4242})
    monkeypatch.setattr(host_lease, "_holder_alive", lambda rec: bool(rec))
    monkeypatch.setattr(host_lease, "_reclaim_idle", lambda live, foreign, log: live)
    monkeypatch.setattr(host_lease, "_wait_quiet_lease", lambda *a, **k: None)
    monkeypatch.setattr(host_lease, "check_gate_quiet", lambda log: None)
    # Another process owns the record (the holder), so this one is a plain waiter.
    monkeypatch.setattr(host_lease, "_ours", lambda rec: False)
    slept = []
    with pytest.raises(host_lease.HostLeaseBusy, match="SELF-DEADLOCK"):
        host_lease.acquire("playpath", timeout_s=600, scan=lambda: [], sleep=slept.append, log=lambda m: None)
    assert not slept                          # failed on the first pass, no 600 s wait


def test_parent_batch_helper(monkeypatch):
    monkeypatch.delenv(host_lease.BATCH_ENV, raising=False)
    monkeypatch.setattr(host_lease, "_ancestor_pids", lambda: {7})
    assert host_lease._parent_batch({"batch": "t", "owner_pid": 7})
    assert not host_lease._parent_batch({"batch": "t", "owner_pid": 8})
    assert not host_lease._parent_batch({"owner_pid": 7})
    monkeypatch.setenv(host_lease.BATCH_ENV, "t")
    assert not host_lease._parent_batch({"batch": "t", "owner_pid": 7})   # a member runs inside it
