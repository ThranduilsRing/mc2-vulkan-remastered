"""XTX timing reservation (owner 12-12): new leases wait while a timing run drains the host; timed gate rows reserve + freeze (offline, fakes)."""
import json
import os
import sys
import time
import types
from contextlib import contextmanager
from types import SimpleNamespace

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
from smoke_lib import host_lease, timed_row  # noqa: E402
import profile_4k  # noqa: E402


@pytest.fixture()
def lease(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_CORES_PER_SLOT", "1")
    monkeypatch.setenv("MC2_HOST_GAME_SLOTS", "1")
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    monkeypatch.setattr(host_lease, "_registered", False)
    yield tmp_path / "lease.json"
    host_lease.release()
    host_lease.release_timing_reservation()


def other_reservation(pid=None, expires=None):
    """A reservation owned by another live process (default: the parent of this pytest process, which is not an ancestor we may confuse)."""
    pid = pid or os.getppid()
    rec = {"pid": pid, "created": host_lease.child_registry.process_create_time(pid), "label": "timing", "since": time.time(),
           "expires": expires if expires is not None else time.time() + 300}
    host_lease.reserve_path().write_text(json.dumps(rec), encoding="utf-8")
    return rec


def no_ancestors(monkeypatch):
    monkeypatch.setattr(host_lease, "_ancestor_pids", lambda: set())


def test_a_lanes_reservation_shuts_nobody_out_and_a_merges_does(lease, monkeypatch):
    """12-23: a lane's reservation kept a 12 s smoke out for 748 s while merge games went through."""
    no_ancestors(monkeypatch)
    rec = other_reservation()
    host_lease.acquire("lane run", wait=False, scan=lambda: [])
    host_lease.release()
    host_lease.reserve_path().write_text(json.dumps(dict(rec, merge=True)), encoding="utf-8")
    with pytest.raises(host_lease.HostLeaseBusy, match="timing reservation"):
        host_lease.acquire("lane run", wait=False, scan=lambda: [])
    assert not host_lease.holds()


def test_new_lease_proceeds_when_reservation_is_gone_dead_or_expired(lease, monkeypatch):
    no_ancestors(monkeypatch)
    other_reservation(expires=time.time() - 1)                    # expired
    host_lease.acquire("lane run", wait=False, scan=lambda: [])
    host_lease.release()
    rec = other_reservation()
    rec["created"] = "1"                                          # pid reused: not the same process any more
    host_lease.reserve_path().write_text(json.dumps(rec), encoding="utf-8")
    assert host_lease.timing_reservation() is None
    host_lease.acquire("lane run", wait=False, scan=lambda: [])


def test_the_reserving_process_and_its_descendants_are_not_blocked(lease, monkeypatch):
    assert host_lease.reserve_timing("me")
    host_lease.acquire("my own run", wait=False, scan=lambda: [])      # same pid
    host_lease.release()
    host_lease.release_timing_reservation()
    other_reservation()
    monkeypatch.setattr(host_lease, "_ancestor_pids", lambda: {os.getppid()})   # a timed gate row's game launcher
    host_lease.acquire("child launch", wait=False, scan=lambda: [])


def test_only_one_reservation_at_a_time(lease, monkeypatch):
    no_ancestors(monkeypatch)
    other_reservation()
    assert not host_lease.reserve_timing("second")
    assert host_lease.timing_reservation()["pid"] == os.getppid()


def test_existing_holder_is_untouched_by_a_reservation(lease, monkeypatch):
    holder = host_lease.slot_path(0)
    host_lease.acquire("holder", wait=False, scan=lambda: [])
    assert host_lease.reserve_timing("timing")
    assert host_lease.holds()                                      # the reservation never takes a running holder's slot
    host_lease.release()
    host_lease.acquire("timing", exclusive=True, wait=False, scan=lambda: [])
    assert host_lease.holds() and holder.exists()


def test_reservation_is_released_by_its_owner_only(lease, monkeypatch):
    no_ancestors(monkeypatch)
    other_reservation()
    host_lease.release_timing_reservation()
    assert host_lease.timing_reservation() is not None
    host_lease.reserve_path().unlink()
    assert host_lease.reserve_timing("mine")
    host_lease.release_timing_reservation()
    assert host_lease.timing_reservation() is None


def test_exclusive_window_waits_for_a_lane_engine_without_a_lease_record(lease, monkeypatch):
    monkeypatch.setattr(host_lease, "unleased_lane_engines", lambda holders: [(65744, "mc2.exe")])
    with pytest.raises(host_lease.HostLeaseBusy, match="no lease record"):
        host_lease.acquire("timing", exclusive=True, wait=False, scan=lambda: [])
    with pytest.raises(host_lease.HostLeaseBusy, match="no lease record"):     # since launch queue slice 4 a normal launch waits too, with a bound
        host_lease.acquire("normal run", wait=False, scan=lambda: [])
    monkeypatch.setattr(host_lease, "unleased_lane_engines", lambda holders: [])
    host_lease.acquire("timing", exclusive=True, wait=False, scan=lambda: [])


def test_unleased_lane_engines_is_empty_under_a_private_lease_file(lease):
    assert host_lease.unleased_lane_engines([]) == []


# ---- profile_4k: drain and self-recognition ----

def test_own_exclusive_holds_are_never_foreign():
    own = os.getpid()
    holds = [{"pid": own, "label": "profile-4k XTX timing", "gpu": "ALL GPUs (exclusive hold)"}] * 2   # one record per GPU, all ours
    assert profile_4k.timing_window_problem({"processes": [], "lease_holds": holds}, own, True) is None


def test_window_problem_names_the_cause():
    own = os.getpid()
    proc = {"pid": 65744, "image": "mc2.exe", "exe": "g:/mc2-installs/pc-lane-06/mc2.exe", "gpu": "unknown (no lease record)"}
    assert "no lease record" in profile_4k.timing_window_problem({"processes": [proc], "lease_holds": []}, own, True)
    other = {"pid": own + 1, "label": "run_smoke"}
    assert "held by others" in profile_4k.timing_window_problem({"processes": [], "lease_holds": [other]}, own, True)
    assert "holds no lease" in profile_4k.timing_window_problem({"processes": [], "lease_holds": []}, own, False)


class FakeLease:
    """Records the calls drain_host_lease makes; `busy_for` acquire attempts fail first."""
    RESERVE_TTL_S = 300.0
    HostLeaseBusy = host_lease.HostLeaseBusy

    def __init__(self, busy_for=0, other_reservation_polls=0, advance=None, headless_polls=0):
        self.headless = headless_polls
        self.busy_for, self.other, self.calls, self.reserved, self.advance = busy_for, other_reservation_polls, [], False, advance

    def release(self):
        self.calls.append("release")

    def headless_lane_engines(self):
        self.headless -= 1
        return [(77, "mc2.exe")] if self.headless >= 0 else []

    def reserve_timing(self, label, ttl_s=None):
        if self.other:
            self.other -= 1
            return False
        self.reserved = True
        self.calls.append(("reserve", ttl_s))
        return True

    def release_timing_reservation(self):
        self.reserved = False
        self.calls.append("unreserve")

    def acquire(self, label, exclusive, timeout_s):
        assert exclusive and not self.reserved        # it reserves nothing before it has the card
        self.calls.append(("acquire", round(timeout_s)))
        if self.busy_for:
            self.busy_for -= 1
            self.advance and self.advance(timeout_s)          # the whole chunk was spent waiting
            raise host_lease.HostLeaseBusy("held by merge gate")


def fake_clock():
    t = [0.0]
    return (lambda: t[0]), (lambda s: t.__setitem__(0, t[0] + s))


def test_a_timing_run_asks_once_for_its_whole_wait_and_reserves_only_with_the_card():
    clock, sleep = fake_clock()
    fake = FakeLease()
    profile_4k.drain_host_lease("t", 1500, fake, sleep=sleep, clock=clock)
    assert fake.calls == ["release", ("acquire", 1500), ("reserve", 300.0)]


def test_drain_gives_up_only_after_drain_wait_and_leaves_no_reservation():
    clock, sleep = fake_clock()
    fake = FakeLease(busy_for=99, advance=sleep)
    with pytest.raises(host_lease.HostLeaseBusy, match="did not come"):
        profile_4k.drain_host_lease("t", 700, fake, sleep=sleep, clock=clock)
    assert not fake.reserved


def test_nothing_is_reserved_while_a_headless_lane_game_runs(capsys):
    """12-23: a timing run beside a 15 min headless run stopped the line five times and gave the card back after 0.3 to 1.2 s each time."""
    clock, sleep = fake_clock()
    fake = FakeLease(headless_polls=4)
    profile_4k.drain_host_lease("t", 1500, fake, sleep=sleep, clock=clock)
    assert clock() == 20 and fake.calls == ["release", ("acquire", 1480), ("reserve", 300.0)]
    assert capsys.readouterr().out.count("not in the line yet") == 1
    clock, sleep = fake_clock()
    fake = FakeLease(headless_polls=9999)
    with pytest.raises(host_lease.HostLeaseBusy, match="mc2.exe pid 77"):
        profile_4k.drain_host_lease("t", 700, fake, sleep=sleep, clock=clock)
    assert fake.calls == ["release"] and clock() == 700


def test_only_a_headless_lane_game_is_waited_for_again(monkeypatch):
    lane, foreign = {"pid": 77, "image": "mc2.exe"}, {"pid": 8, "image": "mc2.exe"}
    held = types.SimpleNamespace(headless_lane_engines=lambda: [(77, "mc2.exe")], holds=lambda: True)
    assert profile_4k.only_headless({"processes": [lane], "lease_holds": []}, held)
    assert not profile_4k.only_headless({"processes": [lane, foreign], "lease_holds": []}, held)
    assert not profile_4k.only_headless({"processes": [lane], "lease_holds": [{"pid": 8, "label": "x"}]}, held)
    held.holds = lambda: False
    assert not profile_4k.only_headless({"processes": [lane], "lease_holds": []}, held)


def test_while_no_timing_exists_profile_4k_is_refused_before_it_waits_for_headless_games(tmp_path, monkeypatch):
    """Owner 12-23 15:20: no more 4K speed numbers. Refused at once (not after --drain-wait-s), with the line to write; no card, no reservation."""
    monkeypatch.setenv("MC2_OPS_DIR", str(tmp_path))
    monkeypatch.setenv("MC2_GAME_CLASS", "timing")
    (tmp_path / "NO_TIMING").write_text("", encoding="utf-8")
    clock, sleep = fake_clock()
    fake = FakeLease(headless_polls=9999)
    with pytest.raises(host_lease.HostLeaseBusy, match="timing: not run, owner 12-23 15:20"):
        profile_4k.drain_host_lease("t", 700, fake, sleep=sleep, clock=clock)
    assert fake.calls == ["release"] and clock() == 0 and fake.headless == 9999
    (tmp_path / "NO_TIMING").unlink()
    fake = FakeLease()
    profile_4k.drain_host_lease("t", 1500, fake, sleep=sleep, clock=clock)
    assert fake.calls == ["release", ("acquire", 1500), ("reserve", 300.0)]


def test_the_reservation_of_an_older_checkout_does_not_stop_a_timing_run():
    clock, sleep = fake_clock()
    fake = FakeLease(other_reservation_polls=3)
    profile_4k.drain_host_lease("t", 1500, fake, sleep=sleep, clock=clock)
    assert clock() == 0 and ("acquire", 1500) in fake.calls


def test_the_line_is_by_first_request_also_for_a_run_that_reserved(lease):
    """A timing run of an older checkout writes itself first (0.5); here it stands where its request puts it."""
    now = 1000.0
    t = [dict(id="old", priority=0.5, queued=300, polled=now), dict(id="b", priority=1, queued=200, polled=now), dict(id="a", priority=1, queued=100, polled=now),
         dict(id="m", priority=0.25, gate=True, queued=900, polled=now), dict(id="turn", priority=host_lease.TURN, queued=950, polled=now)]
    assert [x["id"] for x in host_lease._in_order(t, now)] == ["turn", "m", "a", "b", "old"]


def test_captures_share_one_turn_until_the_cap_and_a_failure_gives_the_card_back(monkeypatch):
    seen, left, now = [], [180.0], [0.0]

    @contextmanager
    def one_lease(tag, wait, **kw):
        seen.append("card")
        left[0] = 180.0
        yield
        seen.append("back")
    monkeypatch.setattr(profile_4k, "capture_lease", one_lease)
    monkeypatch.setattr(profile_4k.quiet_lease, "remaining_s", lambda: left[0])
    monkeypatch.setattr(profile_4k, "time", SimpleNamespace(monotonic=lambda: now[0]))
    turn = profile_4k.Turn()
    for k in range(8):                                       # the eight captures of 12-23 08:17: eight turns then
        with turn.capture(f"c{k}", 1500):
            seen.append(k)
            now[0] += 25
            left[0] -= 25
    assert seen == ["card", 0, 1, 2, 3, 4, 5, "back", "card", 6, 7]
    with pytest.raises(profile_4k.QuietLost):
        with turn.capture("c8", 1500):
            raise profile_4k.QuietLost("noise")
    assert seen[-1] == "back" and not turn.held
    turn.end()
    assert seen.count("back") == 2


def test_the_wait_in_the_line_is_not_charged_to_the_quiet_budget(monkeypatch):
    clock, sleep = fake_clock()
    waited = []
    fake = FakeLease()
    monkeypatch.setattr(profile_4k, "drain_host_lease", lambda *a, **k: sleep(900))
    monkeypatch.setattr(profile_4k.quiet_lease, "acquire", lambda *a, **k: None)
    monkeypatch.setattr(profile_4k.quiet_lease, "release", lambda: None)
    monkeypatch.setattr(profile_4k.build_freeze, "build_freeze", lambda *a, **k: contextmanager(lambda: (yield SimpleNamespace(frozen=[])))())
    with profile_4k.capture_lease("t", 1500, lease=fake, clock=clock, sleep=sleep, in_line=waited.append):
        pass
    assert waited == [900]


def test_capture_lease_takes_host_then_quiet_then_freezes_and_releases_all(monkeypatch):
    order = []
    fake = FakeLease()
    fake.release = lambda: order.append("host-release")
    monkeypatch.setattr(profile_4k, "drain_host_lease", lambda *a, **k: order.append("drain"))
    monkeypatch.setattr(profile_4k.quiet_lease, "acquire", lambda *a, **k: order.append("quiet"))
    monkeypatch.setattr(profile_4k.quiet_lease, "release", lambda: order.append("quiet-release"))
    monkeypatch.setattr(profile_4k.quiet_lease, "remaining_s", lambda: 170.0)

    @contextmanager
    def freeze(*a, **k):
        order.append("freeze")
        yield SimpleNamespace(frozen=[1])
        order.append("thaw")
    monkeypatch.setattr(profile_4k.build_freeze, "build_freeze", freeze)
    with profile_4k.capture_lease("t", 1500, lease=fake):
        order.append("body")
    assert order[:4] == ["drain", "quiet", "freeze", "body"] and order[-3:] == ["thaw", "quiet-release", "host-release"]


# ---- timed gate rows ----

class RowLease:
    RESERVE_TTL_S = 300.0

    def __init__(self, busy_polls):
        self.busy, self.log, self.reserved = busy_polls, [], False

    def reserve_timing(self, label, ttl_s=None):
        self.reserved = True
        self.log.append(("reserve", ttl_s))
        return True

    def busy_holders(self):
        if self.busy:
            self.busy -= 1
            return [{"label": "run_smoke", "pid": 7}]
        return []

    def release_timing_reservation(self):
        self.reserved = False
        self.log.append("unreserve")


def run_row(name, lease, **kw):
    seen = []
    clock, sleep = fake_clock()

    @contextmanager
    def freezer(tag, cap_s, wait_s):
        seen.append(("freeze", tag, cap_s, lease.reserved))
        yield SimpleNamespace(frozen=[1, 2])
        seen.append("thaw")
    with timed_row.timed_row(name, lease=lease, freezer=freezer, sleep=sleep, clock=clock, log=lambda m: seen.append(m), **kw):
        seen.append("row")
    return seen, clock()


def test_playpath_and_player_path_are_the_timed_rows():
    assert timed_row.TIMED_ROWS == ("playpath", "player-path")
    assert not timed_row.is_timed("tier1") and not timed_row.is_timed("capture-before")


def test_timed_row_reserves_drains_freezes_runs_then_releases(monkeypatch):
    monkeypatch.setenv("MC2_GATE_TIMED_ROW", "1")
    lease = RowLease(busy_polls=3)
    seen, waited = run_row("playpath", lease)
    assert [s for s in seen if isinstance(s, tuple)][0] == ("freeze", "merge-gate playpath", timed_row.HOLD_S, True)
    assert seen.index("row") < seen.index("thaw") and seen[-1] == "thaw"
    assert waited == 6 and not lease.reserved and lease.log[-1] == "unreserve"


def test_timed_row_runs_anyway_when_the_host_does_not_drain(monkeypatch):
    monkeypatch.setenv("MC2_GATE_TIMED_ROW", "1")
    lease = RowLease(busy_polls=10 ** 6)
    seen, waited = run_row("playpath", lease, drain_wait_s=20)
    assert "row" in seen and any("did not drain" in str(s) for s in seen) and waited >= 20 and not lease.reserved


def test_other_rows_are_untouched():
    lease = RowLease(busy_polls=5)
    seen, _ = run_row("tier1", lease)
    assert seen == ["row"] and lease.log == []


def test_timed_row_off_switch(monkeypatch):
    monkeypatch.delenv("MC2_GATE_TIMED_ROW", raising=False)   # off by default (owner 12-17)
    lease = RowLease(busy_polls=5)
    seen, _ = run_row("playpath", lease)
    assert seen == ["row"] and lease.log == []
    monkeypatch.setenv("MC2_GATE_TIMED_ROW", "0")
    lease = RowLease(busy_polls=5)
    seen, _ = run_row("playpath", lease)
    assert seen == ["row"] and lease.log == []


def test_merge_gate_wraps_the_timed_rows():
    src = open(os.path.join(os.path.dirname(__file__), "..", "merge_gate.py"), encoding="utf-8").read()
    assert "with timed_row.timed_row(name), game_row(name, command):" in src


def test_child_of_the_reserver_goes_ahead_of_a_waiting_lane_ticket(lease, monkeypatch):
    """12-17 merge-1217-101620: the gate posted the reservation, its batch holder CHILD queued at priority 0 behind a lane ticket that
    itself waited on that reservation (deadlock until the lane's 600 s timeout). The reserver's descendants inherit its priority -1."""
    ppid = os.getppid()
    other_reservation(pid=ppid)
    monkeypatch.setattr(host_lease, "_ancestor_pids", lambda: {ppid})
    lane = {"pid": ppid, "created": host_lease.child_registry.process_create_time(ppid), "exclusive": True, "priority": 0,
            "label": "run_smoke lane", "argv": ["scripts/run_smoke.py"], "cwd": "x"}
    host_lease.lease_path().with_suffix(".queue.json").write_text(json.dumps({"tickets": [lane]}), encoding="utf-8")
    host_lease.acquire("batch merge-gate", exclusive=True, wait=False, scan=lambda: [])
    assert host_lease.holds()
