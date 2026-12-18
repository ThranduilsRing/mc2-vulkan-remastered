"""GUARD lease-hog (merge-1218-140120): a lane's nofocus run_visual_capture.py held a plain host game lease 616 s (no heartbeat); the merge
gate's tier1 waited its 600 s bound, FAILED and the stack SHRANK. Merges have priority: the gate breaks a plain lane lease older than HOG_S
with no heartbeat and raises guard alarm lease_hog; a lane that holds yields at its next launch while a gate waits; a row that never got
the lease is INFRA (a load condition: merge_run reruns it, never a shrink or handback)."""
import json
import os
import sys
import time

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from scripts.smoke_lib import host_lease  # noqa: E402


@pytest.fixture()
def lease(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_CORES_PER_SLOT", "1")
    monkeypatch.setenv("MC2_HOST_GAME_SLOTS", "1")
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    monkeypatch.setenv("MC2_LEASE_HOG_OPS", str(tmp_path / "ops"))
    monkeypatch.delenv("MC2_IN_GATE", raising=False)
    monkeypatch.setattr(host_lease, "_registered", False)
    monkeypatch.setattr(host_lease, "_off_logged", False)
    yield tmp_path / "lease.json"
    host_lease.release()


def _lane_holder(path, age_s, **extra):
    rec = {"pid": os.getppid(), "created": None, "label": "nofocus run_visual_capture.py", "argv": ["run_visual_capture.py"],
           "cwd": "A:\\Games\\mc2-slot07", "since": time.time() - age_s, "slot": 0}
    rec.update(extra)
    path.write_text(json.dumps(rec), encoding="utf-8")


def _engine_running(monkeypatch):
    # the hog's engine is still running (so the idle reclaim keeps it): only the hog rule may break it
    monkeypatch.setattr(host_lease, "_managed_engine", lambda pid, holders: True)
    return lambda: [(99644, "mc2.exe")]


def test_the_merge_gate_breaks_a_lane_hog_and_raises_lease_hog(lease, tmp_path, monkeypatch):
    _lane_holder(lease, host_lease.HOG_S + 436)            # the incident: age 616 s, heartbeat_age unknown
    monkeypatch.setenv("MC2_IN_GATE", "1")
    logs = []
    host_lease.acquire("tier1", wait=False, scan=_engine_running(monkeypatch), log=logs.append)
    assert host_lease._read(lease)["pid"] == os.getpid()
    assert any("LEASE_HOG" in m and "run_visual_capture.py" in m for m in logs)
    alarm = json.loads((tmp_path / "ops" / "state" / "guard-alarms" / "lease_hog.json").read_text(encoding="utf-8"))
    assert alarm["name"] == "lease_hog" and "run_visual_capture.py" in alarm["detail"] and "mc2-slot07" in alarm["detail"]
    assert "GUARD LEASE_HOG" in (tmp_path / "ops" / "W135-queue.txt").read_text(encoding="utf-8")


@pytest.mark.parametrize("extra,age,gate", [
    ({}, host_lease.HOG_S - 30, "1"),                                          # young lease: wait
    ({}, host_lease.HOG_S + 400, "0"),                                         # a lane never breaks another lane
    ({"heartbeat": time.time()}, host_lease.HOG_S + 400, "1"),                 # it heartbeats: alive
    ({"exclusive": True}, host_lease.HOG_S + 400, "1"),                        # timing hold: own bounds
    ({"label": "batch merge-gate-9", "batch": "merge-gate-9"}, host_lease.HOG_S + 400, "1"),
    ({"label": "merge-gate-123"}, host_lease.HOG_S + 400, "1"),
])
def test_only_a_gate_breaks_only_an_old_plain_lane_lease(lease, tmp_path, monkeypatch, extra, age, gate):
    _lane_holder(lease, age, **extra)
    monkeypatch.setenv("MC2_IN_GATE", gate)
    monkeypatch.setattr(host_lease, "_holder_alive", lambda r: bool(r))
    with pytest.raises(host_lease.HostLeaseBusy):
        host_lease.acquire("row", wait=False, scan=_engine_running(monkeypatch), log=lambda m: None)
    assert host_lease._read(lease)["pid"] == os.getppid()
    assert not (tmp_path / "ops" / "state" / "guard-alarms" / "lease_hog.json").exists()


def test_a_holding_lane_yields_at_its_next_launch_while_a_gate_waits(lease, monkeypatch):
    host_lease.acquire("nofocus run_visual_capture.py", scan=lambda: [], log=lambda m: None)
    queue = lease.with_suffix(".queue.json")
    queue.write_text(json.dumps({"tickets": [{"pid": os.getppid(), "created": None, "gate": True, "priority": 0,
                                              "label": "tier1"}]}), encoding="utf-8")
    logs, held_at_requeue = [], []
    monkeypatch.setattr(host_lease, "acquire", lambda label, log=None: held_at_requeue.append(host_lease.holds()))
    host_lease.ensure_held("nofocus run_visual_capture.py", log=logs.append)
    assert held_at_requeue == [False]                      # gave the slot back before queueing again (behind the gate)
    assert any("yielding the lease to the waiting merge gate" in m for m in logs)


def test_no_gate_waiting_keeps_the_reentrant_hold(lease):
    host_lease.acquire("nofocus run_visual_capture.py", scan=lambda: [], log=lambda m: None)
    host_lease.ensure_held("again", log=lambda m: pytest.fail(m))
    assert host_lease.holds()


def test_a_row_that_never_got_the_lease_is_infra_not_a_failure():
    import merge_gate
    out = ("[runner] ERROR: gave up after 600 s: the host game lease is held by nofocus run_visual_capture.py pid=99644 age=616s "
           "heartbeat_age=unknown cwd='A:\\\\Games\\\\mc2-slot07'\n"
           "[SMOKE_STALL] map=mc2_01,mc2_10 last_stage=lease_wait secs=600 lease_holders=99644/nofocus_run_visual_capture.py\n")
    assert merge_gate.infra_status(4, out).startswith("INFRA (4):")
    assert merge_gate.infra_status(4, "[runner] ERROR: mission mc2_01 FAILED: crash bundle") is None
