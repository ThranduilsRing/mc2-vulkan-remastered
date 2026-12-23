"""Two small games share the card, a 4K or timing run has it alone (owner 12-23). Real processes on a private lease file."""
import os
import subprocess
import sys
import time
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import console_child  # noqa: E402
from smoke_lib import host_lease as hl  # noqa: E402

SCRIPT = """
import sys, time
from pathlib import Path
sys.path.insert(0, sys.argv[1])
from smoke_lib import host_lease as h
root, name, how = Path(sys.argv[2]), sys.argv[3], sys.argv[4]
quiet = lambda m: None
h.POLL_S = 0.05
if how == 'big':                      # it found out at the launch
    h.acquire(name, timeout_s=60, log=quiet)
    (root / (name + '.asked')).touch()
    h.ensure_held(name, log=quiet, alone=True)
else:
    h.acquire(name, timeout_s=60, log=quiet)
(root / (name + '.in')).touch()
while not (root / (name + '.stop')).exists():
    time.sleep(0.02)
h.release()
(root / (name + '.out')).touch()
"""


@pytest.fixture()
def line(tmp_path):
    env = dict(os.environ, MC2_HOST_LEASE_PATH=str(tmp_path / "lease.json"), MC2_HOST_GAME_SLOTS="2", MC2_HOST_CORES_PER_SLOT="1")
    for name in ("MC2_HOST_LEASE_BATCH", "MC2_HOST_LEASE_EXCLUSIVE", "MC2_IN_GATE", "MC2_BOX_MERGE", "MC2_CAPTURE_RES", "MC2_WIDTH", "MC2_HEIGHT"):
        env.pop(name, None)
    procs = []

    def start(name, how="small", tool="run_smoke.py"):
        script = tmp_path / tool
        script.write_text(SCRIPT, encoding="utf-8")
        procs.append(subprocess.Popen([sys.executable, str(script), str(Path(hl.__file__).resolve().parents[1]), str(tmp_path), name, how], env=env,
                                      **console_child.child_kwargs(redirected=True, stdin=subprocess.DEVNULL)))

    def there(name, limit=30.0):
        end = time.monotonic() + limit
        while time.monotonic() < end:
            if (tmp_path / name).exists():
                return True
            time.sleep(0.02)
        return False
    yield start, there, lambda name: (tmp_path / (name + ".stop")).touch()
    for name in "abcd":
        (tmp_path / (name + ".stop")).touch()
    for p in procs:
        try:
            p.wait(timeout=30)
        except subprocess.TimeoutExpired:
            p.kill()


def test_two_small_games_play_and_a_timing_run_waits_for_both(line):
    start, there, stop = line
    start("a")
    assert there("a.in")
    start("b")
    assert there("b.in")
    start("c", tool="run_player_path.py")          # no flag: its tool says that its result is a time
    assert not there("c.in", 1.5)
    stop("a")
    assert there("a.out") and not there("c.in", 1.0)
    start("d")
    assert not there("d.in", 1.5)                  # behind the timing run, though a place is free
    stop("b")
    assert there("c.in") and not there("d.in", 1.0)
    stop("c")
    assert there("d.in")


def test_a_game_that_turns_out_to_be_4k_waits_for_the_other_and_lets_nobody_in(line):
    start, there, stop = line
    start("a")
    assert there("a.in")
    start("b", "big")
    assert there("b.asked") and not there("b.in", 1.5)
    stop("a")
    assert there("b.in")
    start("c")
    assert not there("c.in", 1.5)
    stop("b")
    assert there("c.in")


def test_two_games_that_turn_out_to_be_4k_do_not_wait_for_each_other(line):
    start, there, stop = line
    start("b", "big")
    start("c", "big")
    end = time.monotonic() + 30
    while time.monotonic() < end and not (there("b.in", 0.05) or there("c.in", 0.05)):
        pass
    first, second = ("b", "c") if there("b.in", 0.05) else ("c", "b")
    assert there(first + ".in", 0.05) and not there(second + ".in", 1.0)
    stop(first)
    assert there(second + ".in")


def test_two_shared_places_that_both_turn_out_to_be_4k(tmp_path, monkeypatch):
    """Both have a place when they find out: the first goes on when the other only waits; the other waits for the first."""
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    monkeypatch.setenv("MC2_HOST_GAME_SLOTS", "2")
    monkeypatch.setenv("MC2_HOST_LEASE_TIMEOUT", "1")
    parent = {"pid": os.getppid(), "slot": 1, "exclusive": True, "alone_waits": True, "label": "other", "affinity_mask": 0xC0,
              "created": hl.child_registry.process_create_time(os.getppid()), **hl._stamp("since")}
    hl.acquire("mine", scan=lambda: [], log=lambda m: None)
    try:
        hl._write_record(hl.slot_path(1), dict(parent, alone=hl._boot() + 100))
        hl._go_alone("mine", lambda m: None)
        mine = hl._read(hl.slot_path(0))
        assert mine["exclusive"] and not mine["alone_waits"]
        assert hl._hog(dict(mine, **{"heartbeat_boot": hl._boot() - hl.HOG_S - 1}), time.time())       # it is no timing run: a merge may still take it
        hl._write_record(hl.slot_path(1), dict(parent, alone=0.0))
        with pytest.raises(hl.HostLeaseBusy, match="4K game"):
            hl._go_alone("mine", lambda m: None)
    finally:
        hl.slot_path(1).unlink(missing_ok=True)
        hl.release()


def test_the_folder_of_an_install_makes_no_run_exclusive(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "own.json"))
    monkeypatch.setenv("MC2_HOST_GAME_SLOTS", "2")
    monkeypatch.setattr(sys, "argv", ["D:/mc2-seed/perf-rows/run_smoke.py"])
    for label, alone in (("run_smoke D:/mc2-seed/perf-rows-1222/mc2.exe", False), ("mission CPU perf mc2_01", True)):
        hl.acquire(label, scan=lambda: [], log=lambda m: None)
        try:
            assert hl._records()[0][1]["exclusive"] is alone
        finally:
            hl.release()


def test_every_game_launch_tells_the_lease_its_size(monkeypatch):
    from smoke_lib import nofocus
    seen = []
    monkeypatch.setattr(nofocus.sys.modules["smoke_lib.host_lease"], "ensure_held", lambda label, **kw: seen.append(kw["alone"]))
    for res in ("4096x2160", "1280x720"):
        nofocus._hold_host_lease(["mc2.exe"], nofocus.apply_env({"MC2_CAPTURE_RES": res}))
    assert seen == [True, False]


def test_a_lane_keeps_its_place_while_the_merge_can_take_the_other(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    ticket = {"pid": os.getppid(), "created": hl.child_registry.process_create_time(os.getppid()), "gate": True, "id": "1", "exclusive": False,
              "priority": 0.25, "label": "merge row", **hl._stamp("queued"), **hl._stamp("polled")}
    for slots, exclusive, yields in (("2", False, False), ("2", True, True), ("1", False, True)):
        monkeypatch.setenv("MC2_HOST_GAME_SLOTS", slots)
        hl.acquire("lane", scan=lambda: [], log=lambda m: None)
        try:
            hl._write_record(hl.queue_path(), {"tickets": [dict(ticket, exclusive=exclusive)]})
            assert bool(hl.gate_waiting()) is yields, (slots, exclusive)
        finally:
            hl.queue_path().unlink(missing_ok=True)
            hl.release()


def test_the_places_an_older_checkout_can_use_are_taken_last(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    for slots, place in (("3", 2), ("2", 0)):
        monkeypatch.setenv("MC2_HOST_GAME_SLOTS", slots)
        hl.acquire("lane", scan=lambda: [], log=lambda m: None)
        try:
            assert [r["slot"] for _, r in hl._records() if r] == [place], slots
        finally:
            hl.release()


def test_short_runs_go_past_a_timing_run_that_waits_for_a_long_game(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    monkeypatch.setenv("MC2_HOST_GAME_SLOTS", "3")
    now = hl.time.time()
    timing, old, small = {"exclusive": True, "queued": now - 20, "places": 3}, {"queued": now - 10}, {"queued": now - 5, "places": 3}
    line = [timing, old, small]
    hl.acquire("a proof", scan=lambda: [], log=lambda m: None)
    try:
        path, rec = next((p, r) for p, r in hl._records() if r)
        assert hl._first(line, True, now) is timing                       # a short game: the timing run is next
        hl._write_record(path, dict(rec, since_boot=rec["since_boot"] - hl.LONG_GAME_S - 1))
        assert hl._first(line, True, now) is small
        assert hl._first([timing, old], True, now) is timing              # an older checkout goes by its own order
        late = dict(timing, queued=now - hl.PAST_ALONE_S - 1)
        assert hl._first([late, small], True, now) is late                # not for ever
        hl._write_record(path, dict(rec, merge=True))
        assert hl._first([late, small], True, now) is small               # a merge's row plays, and the next one comes before the timing run
        merge = dict(timing, gate=True)
        assert hl._first([merge, small], True, now) is merge
    finally:
        hl.release()
