"""GUARD batch-yield 12-21: the merge has first call on the game lease, and a lane's batch yields between two of its runs.
GUARD row-clock 12-21: time a row spends queued for that lease counts against neither its row limit nor its silence limit; a merge_gate stage can
have a limit of its own (merge-1221-223438: 17 of 17 contracts passed, then the contracts cap killed the harness build that shares the row).
Private lease file, no engine."""
import functools
import json
import os
import re
import subprocess
import sys
import threading
import time
import types
from pathlib import Path

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "scripts"))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import merge_gate  # noqa: E402
import pc_run  # noqa: E402
import row_watchdog  # noqa: E402
from scripts import console_child  # noqa: E402
from scripts.smoke_lib import bounded_wait, host_lease  # noqa: E402

pytestmark = pytest.mark.timeout(900)   # the tests with real processes: seconds on a quiet PC, and a bound on a hang only

GATE_ROW = ("import os, sys, time; sys.path.insert(0, r'%s'); from scripts.smoke_lib import host_lease as h\n"
            "h.acquire('merge row', timeout_s=300, log=lambda m: None)\n"
            "open(sys.argv[1], 'w').write('held'); time.sleep(float(os.environ.get('HOLD_S', '1.5'))); open(sys.argv[1], 'w').write('done'); h.release()\n") % ROOT


@pytest.fixture()
def lease(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_GAME_SLOTS", "1")
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    monkeypatch.delenv(host_lease.BATCH_ENV, raising=False)
    monkeypatch.setattr(host_lease, "_registered", False)
    monkeypatch.setenv("MC2_HOST_LEASE_FOLLOW_S", "0")   # else the holders ask the live PC, and every lane batch here waits 100 s while a real merge runs
    monkeypatch.setattr(host_lease, "FOLLOW_S", 0.0)
    yield tmp_path
    for _, rec in host_lease._records():
        if rec and rec.get("batch"):
            host_lease.release_batch(rec["batch"])
    host_lease.release()


def _merge_row(tmp_path, held_first=False, **env):
    """A merge row's process, returned once it is queued behind whoever holds the lease now (or, `held_first`, once it holds the free lease)."""
    out = tmp_path / "row.txt"
    e = {k: v for k, v in os.environ.items() if k != host_lease.BATCH_ENV}
    p = subprocess.Popen([sys.executable, "-c", GATE_ROW, str(out)], env=dict(e, **env), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         **console_child.child_kwargs(redirected=True))
    _until(out.exists if held_first else lambda: host_lease.waiting_ticket(p.pid), "the merge row never got to the lease")
    return p, out


@pytest.fixture()
def lane():
    """The lane that owns the batch: a process of its own (a merge row started under the batch's owner is refused as a self-deadlock)."""
    p = subprocess.Popen([sys.executable, "-c", "import sys; sys.stdin.read()"], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL, **console_child.child_kwargs(redirected=True))
    yield p.pid
    p.stdin.close()
    p.wait(timeout=100)


def _batch(monkeypatch, owner, tag="orig-gl-play"):
    host_lease.hold(tag, 900, timeout_s=300, owner_pid=owner)
    monkeypatch.setenv(host_lease.BATCH_ENV, tag)
    return next(r for _, r in host_lease._records() if r)


@pytest.mark.parametrize("env", [{"MC2_IN_GATE": "1"}, {"MC2_BOX_MERGE": "1"}])
def test_a_lane_batch_hands_the_lease_to_a_waiting_merge_row_between_two_runs(lease, lane, monkeypatch, env):
    before = _batch(monkeypatch, lane)
    host_lease.ensure_held("nofocus run 1", log=lambda m: None)
    assert host_lease._records()[0][1]["pid"] == before["pid"]     # nobody waits: the batch keeps its lease
    row, out = _merge_row(lease, **env)
    logs = []
    host_lease.ensure_held("nofocus run 2", log=logs.append)       # the next launch of the batch
    assert out.read_text() == "done"                               # the merge row had the lease first ...
    after = host_lease._records()[0][1]
    assert after["batch"] == "orig-gl-play" and after["pid"] != before["pid"]   # ... then the same batch holds it again
    assert after["owner_pid"] == before["owner_pid"] == lane
    assert after["expires"] <= time.time() + (before["expires"] - before["since"]) and any("yields the lease" in m for m in logs)
    assert row.wait(timeout=100) == 0


def test_a_run_still_going_in_the_batch_is_never_robbed_of_the_lease(lease, lane, monkeypatch):
    before = _batch(monkeypatch, lane)
    row, out = _merge_row(lease, MC2_IN_GATE="1")
    try:
        monkeypatch.setattr(host_lease, "engine_inventory", lambda: [(4321, "mc2.exe")])
        monkeypatch.setattr(host_lease, "_managed_engine", lambda pid, holders: holders[0]["pid"] == before["pid"])
        host_lease.ensure_held("nofocus run 2", log=lambda m: None)
        assert host_lease._records()[0][1]["pid"] == before["pid"] and not out.exists()
        monkeypatch.setattr(host_lease, "engine_inventory", lambda: [host_lease.ENUM_FAILED])   # a failed scan is not "nothing runs"
        host_lease.ensure_held("nofocus run 2", log=lambda m: None)
        assert host_lease._records()[0][1]["pid"] == before["pid"]
    finally:
        row.kill()
        row.wait(timeout=100)


def test_a_merge_rows_own_batch_never_yields(lease, lane, monkeypatch):
    before = _batch(monkeypatch, lane, tag="merge-gate-x")
    row, _ = _merge_row(lease, MC2_IN_GATE="1")
    try:
        monkeypatch.setenv("MC2_IN_GATE", "1")
        host_lease.ensure_held("nofocus tier1", log=lambda m: None)
        assert host_lease._records()[0][1]["pid"] == before["pid"]
    finally:
        row.kill()
        row.wait(timeout=100)


def _ticket(tmp_path, *pids):
    (tmp_path / "lease.queue.json").write_text(json.dumps({"tickets": [{"pid": p} for p in pids]}), encoding="utf-8")


class _Killed(BaseException):
    pass


class FakeRow:
    """A merge row without a process and without real seconds: what the watchdog decides must not depend on how fast this PC is (tooling push of
    5464d6ff76, 12-22 07:51: a wait of 5 real seconds ended just before the look at the silence limit = HANG). `body(row)` runs in step with watch():
    row.sleep(s) gives the turn back, and the watchdog's proc.wait(t) moves the one clock that both read. The row has this process's pid, so what a bounded wait
    leaves behind (its marker, a ticket) is read as the row's own. It uses no CPU. A real row, really killed: test_row_watchdog.py."""

    def __init__(self, tmp_path, monkeypatch, body):
        self.pid, self.now, self.wake, self.rc, self.killed, self.error = os.getpid(), 0.0, 0.0, None, False, None
        self.log, self.turn, self.back = (tmp_path / "row.log").open("wb"), threading.Semaphore(0), threading.Semaphore(0)
        monkeypatch.setattr(row_watchdog, "HANG_LOG", tmp_path / "gate-hang.jsonl")
        monkeypatch.setenv("MC2_BUILD_TOKEN_DIR", str(tmp_path))                         # row_watchdog.queued(): never the live tokens,
        monkeypatch.setenv("MC2_BUILD_FREEZE_PATH", str(tmp_path / "build-freeze.json"))   # pauses or freeze of this PC
        monkeypatch.setattr(row_watchdog, "Silence", functools.partial(SILENCE, clock=self.clock, sample=lambda pid: (frozenset({pid}), 0.0)))
        monkeypatch.setattr(row_watchdog, "_tree", lambda pid: [types.SimpleNamespace(pid=pid)])
        monkeypatch.setattr(row_watchdog, "WAIT_MARK_STALE_S", float("inf"))
        monkeypatch.setattr(row_watchdog, "kill_tree", self._kill)
        monkeypatch.setattr(row_watchdog, "hang_report", lambda *a: "HANG")
        threading.Thread(target=self._run, args=(body,), daemon=True).start()

    def clock(self):
        return self.now

    def say(self, line):
        self.log.write(line.encode() + b"\n")
        self.log.flush()

    def sleep(self, s):
        self.wake = self.now + s
        self.back.release()
        self.turn.acquire()
        if self.killed:
            raise _Killed

    def wait(self, timeout=None):
        end = self.now + (timeout or 0)
        while self.rc is None and (self.killed or self.wake <= end):
            self.now = max(self.now, min(self.wake, end))
            self.turn.release()
            self.back.acquire()
        if self.error:
            raise self.error
        if self.rc is None:
            self.now = end
            raise subprocess.TimeoutExpired("row", timeout)
        return self.rc

    def watch(self, limit, silent, stages=None):
        """-> what the watchdog says of the row, looking once a (fake) second."""
        self.row_clock = row_watchdog.RowClock(limit, stages, clock=self.clock)
        try:
            return row_watchdog.watch(self, self.log, "row", timeout=limit, limit=silent, poll_s=1, clock=self.row_clock)
        finally:
            self.log.close()

    def _run(self, body):
        self.turn.acquire()
        try:
            rc = body(self) or 0
        except _Killed:
            rc = 1
        except BaseException as ex:  # noqa: BLE001 - raised again in the test's own thread
            self.error, rc = ex, 1
        self.rc = rc
        self.back.release()

    def _kill(self, pid):
        assert pid == self.pid
        self.killed = True


SILENCE = row_watchdog.Silence


def _until(ready, what, limit_s=300):
    end = time.monotonic() + limit_s
    while not ready():
        assert time.monotonic() < end, what
        time.sleep(0.05)


def test_time_queued_for_the_lease_counts_against_neither_limit(tmp_path, monkeypatch):
    """The row is silent for 20 s against a row limit of 5 and a silence limit of 4. Queued for the lease it lives; the same row not queued dies."""
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    for ticket, limit, silent, want, at in ((os.getpid(), 5, 4, (0, "ok"), 20), (1, 5, 0, (124, "timeout"), 5), (1, 300, 4, (125, "hang"), 4)):
        _ticket(tmp_path, ticket)   # pid 1: somebody else waits, not this row
        row = FakeRow(tmp_path, monkeypatch, lambda row: row.sleep(20))
        assert (row.watch(limit, silent), row.now) == (want, at)


def _launch(wait_s):
    try:
        host_lease.ensure_held("row", log=lambda m: None)
    except host_lease.HostLeaseBusy as ex:
        return str(ex)


WAITS = {   # every bounded wait a merge row can meet -> why the row may not go on, or nothing
    "launch": _launch,
    "pc_run": lambda wait_s: pc_run.OwnerGameWait(wait_s).clear("saveload"),
    "folder": lambda wait_s: None if bounded_wait.wait_until(lambda: "leased" if host_lease.owner_engines() else "", "folder", wait_s) else "gave up"}


@pytest.mark.parametrize("ends, want", [(True, 0), (False, 4)])
@pytest.mark.parametrize("where", WAITS)
def test_a_row_that_waits_for_somebody_else_is_not_killed_by_its_limit(lease, monkeypatch, where, ends, want):
    """The owner starts a game while a row is under way, or another run has the row's folder: the wait outlasts the row's limit of 5 s and its
    silence limit of 4. The row goes on afterwards, or refuses as an environment red; a kill in between would have read as the tip's timeout."""
    wait_s = 900 if ends else 60
    monkeypatch.setenv(host_lease.TIMEOUT_ENV, str(wait_s))
    host_lease.acquire("row", scan=lambda: [], log=lambda m: None)

    def body(row):
        def plays():
            return [(4321, "mc2.exe")] if row.now < 40 or not ends else []
        monkeypatch.setattr(host_lease, "owner_engines", plays)
        monkeypatch.setattr(pc_run, "owner_game_reason", lambda: "owner game running" if plays() else "")
        for wait in {id(m): m for m in (bounded_wait, host_lease.bounded_wait, pc_run.bounded_wait)}.values():
            monkeypatch.setattr(wait, "time", types.SimpleNamespace(time=time.time, sleep=row.sleep, monotonic=row.clock))
        why = WAITS[where](wait_s)
        row.say(why or "launched")
        row.sleep(3)   # its own work, inside both limits: they start only now
        return 4 if why else 0
    row = FakeRow(lease, monkeypatch, body)
    assert row.watch(5, 4) == (want, "ok") and row.now >= (40 if ends else 60)
    text = (lease / "row.log").read_text(encoding="utf-8")
    assert ("gave up" if want else "launched") in text and not list(lease.glob("lease.row-wait-*"))
    assert want == 0 or where == "folder" or merge_gate.infra_status(want, text).startswith("INFRA (4):")


def test_a_wait_marker_left_by_a_kill_stops_no_clock_and_is_removed(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    left = tmp_path / f"lease.row-wait-{os.getpid()}-1"   # the worst case: this row's process has the dead one's pid
    left.write_text("x")
    assert row_watchdog.lease_waiting(os.getpid())
    os.utime(left, (time.time() - 200,) * 2)
    assert not row_watchdog.lease_waiting(os.getpid()) and bounded_wait.MARK_STALE_S == row_watchdog.WAIT_MARK_STALE_S
    assert bounded_wait.LEASE_FILE == host_lease.LEASE_PATH and (os.name != "nt" or host_lease.LEASE_PATH == Path(row_watchdog._LEASE_FILE))
    seen, looks = [], iter(["busy", ""])
    assert bounded_wait.wait_until(lambda: next(looks), "x", 60, sleep=lambda s: seen.append(row_watchdog.lease_waiting(os.getpid())), log=str)
    assert seen == [True] and not list(tmp_path.glob("lease.row-wait-*"))


def test_a_row_queued_for_build_tokens_is_not_hung_and_its_wait_does_not_count(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    monkeypatch.setenv("MC2_BUILD_TOKEN_DIR", str(tmp_path))
    monkeypatch.setenv("MC2_BUILD_FREEZE_PATH", str(tmp_path / "build-freeze.json"))
    ticket = tmp_path / "ticket-00000000000000000001.lock"
    for state, limit, want, at in (("waiter", 300, (0, "ok"), 20), ("demand", 300, (0, "ok"), 20), ("holder", 300, (125, "hang"), 4), ("waiter", 10, (0, "ok"), 20)):
        ticket.write_bytes(b"\0" + json.dumps({"pid": os.getpid(), "state": state}).encode())
        row = FakeRow(tmp_path, monkeypatch, lambda row: row.sleep(20))
        assert (row.watch(limit, 4), row.now) == (want, at)


def test_a_row_whose_long_silent_wait_has_just_ended_is_not_hung():
    """Asked for its turn only at the limit, a row that waited 19 s of a limit of 10 was killed one second after its wait."""
    now, waits = [0.0], [True]
    silence = row_watchdog.Silence(1, limit=10, clock=lambda: now[0], sample=lambda pid: (frozenset({1}), 0.0), waiting=lambda pid: waits[0])
    for now[0] in range(1, 20):
        assert silence.poll() is None
    waits[0] = False
    for now[0] in range(20, 25):
        assert silence.poll() is None
    for now[0] in range(25, 40):   # and a row that then stays silent still dies
        if silence.poll():
            break
    assert now[0] <= 30


def test_a_stage_with_its_own_limit_starts_its_own_clock(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))

    def gate(contracts, row):
        row.say("[merge_gate] contracts")
        row.sleep(contracts)
        row.say("[merge_gate] harnesses")
        row.sleep(20)
    row = FakeRow(tmp_path, monkeypatch, functools.partial(gate, 4))     # 24 s of work: over the row's 5 s, but each part is inside its own limit
    assert (row.watch(5, 0, {"harnesses": 30}), row.now, row.row_clock.stage) == ((0, "ok"), 24, "harnesses")
    row = FakeRow(tmp_path, monkeypatch, functools.partial(gate, 300))   # the first part keeps the row's own limit: a slow contracts run still dies
    assert (row.watch(5, 0, {"harnesses": 30}), row.now) == ((124, "timeout"), 5)
    assert (row.row_clock.stage, str(row.row_clock)) == ("", "5s")


def test_the_lease_pause_has_a_backstop():
    now = [0.0]
    clock = row_watchdog.RowClock(100, clock=lambda: now[0], waiting=lambda pid: True)
    for _ in range(100):
        now[0] += 60
        clock.tick(1)
    assert clock.paused == row_watchdog.LEASE_PAUSE_MAX_S and clock.left() < 0


def test_a_smoke_batch_yields_before_each_missions_folder_lease_never_under_it(lease, lane, monkeypatch):
    """run_smoke's real order, per mission: host slot, deploy folder, launch. A yield at the launch alone would never happen (tip review of 77c407b8)."""
    from scripts.smoke_lib import deploy_lease
    monkeypatch.setattr(deploy_lease, "LEASE_REGISTRY_PATH", lease / "folders.json")
    folder = lease / "install"
    folder.mkdir()
    (folder / "mc2.exe").write_bytes(b"x")
    before = _batch(monkeypatch, lane)
    host_lease.acquire("run_smoke m1", log=lambda m: None)
    deploy_lease.acquire_lease(str(folder))
    row, out = _merge_row(lease, MC2_BOX_MERGE="1")
    host_lease.ensure_held("nofocus run_smoke.py", log=lambda m: None)
    assert host_lease._records()[0][1]["pid"] == before["pid"] and not out.exists()   # LOCK ORDER: no re-queue under the folder
    deploy_lease.release_lease(str(folder))
    host_lease.release()
    host_lease.acquire("run_smoke m2", log=lambda m: None)                            # the next mission
    assert out.read_text() == "done" and host_lease._records()[0][1]["batch"] == "orig-gl-play" and row.wait(timeout=100) == 0


def _is_environment_red(exc):
    """As the gate reads it, and as merge_run does (orch tools/ops/merge_run.py INFRA signs): never a red of the tips under test."""
    text = f"[runner] ERROR: {exc}"
    return (merge_gate.infra_status(4, text) or "").startswith("INFRA (4):") and bool(re.search(r"gave up after \d+ s:[^\n]*host game lease", text))


def test_a_lane_that_never_gets_the_lease_back_reads_as_an_environment_red(lease, lane, monkeypatch):
    _batch(monkeypatch, lane)
    row, _ = _merge_row(lease, MC2_IN_GATE="1", HOLD_S="900")   # until it is killed below
    monkeypatch.setattr(host_lease, "YIELD_WAIT_S", 2)
    try:
        with pytest.raises(host_lease.HostLeaseBusy) as busy:
            host_lease.ensure_held("nofocus run", log=lambda m: None)
        assert _is_environment_red(busy.value) and "did not get it back" in str(busy.value)
    finally:
        row.kill()
        row.wait(timeout=100)


@pytest.mark.parametrize("folder", [False, True])
def test_a_lease_that_ends_while_the_owner_plays_never_lets_the_run_start_without_one(lease, lane, monkeypatch, folder):
    _batch(monkeypatch, lane)
    seen = []

    def owner_plays():   # the batch is reclaimed (idle, or its TTL) while the launch waits for the owner's game to end
        seen.append(1)
        if len(seen) == 1:
            host_lease.release_batch("orig-gl-play")
            return [(4321, "mc2.exe")]
        return []
    monkeypatch.setattr(host_lease, "owner_engines", owner_plays)
    monkeypatch.setattr(host_lease, "_folders_held_here", lambda: ["A:/x"] if folder else [])
    if folder:
        with pytest.raises(host_lease.HostLeaseBusy) as busy:
            host_lease.ensure_held("nofocus run", log=lambda m: None)
        assert not host_lease.holds() and _is_environment_red(busy.value)
    else:
        host_lease.ensure_held("nofocus run", log=lambda m: None)
        assert host_lease.holds() and host_lease._records()[0][1]["pid"] == os.getpid()


def test_a_batch_waits_as_long_as_its_caller_asked(lease, monkeypatch):
    """The holder child gave up after its own default (600 s) while merge rows may hold the lease for 1200 s."""
    row, out = _merge_row(lease, held_first=True, MC2_IN_GATE="1", HOLD_S="6")
    monkeypatch.setenv(host_lease.TIMEOUT_ENV, "2")
    host_lease.hold("orig-gl-play", 900, timeout_s=300)
    assert out.read_text() == "done" and row.wait(timeout=100) == 0


CAPTURE_STAGE = ("import sys; sys.path.insert(0, r'%s'); from scripts.smoke_lib import host_lease as h\n"
                 "h.acquire('tier1', timeout_s=300, log=lambda m: print(m, flush=True))\n"
                 "with h.gate_capture_lease('head', 'merge-x'): h.release(); print('QUIET', flush=True); sys.stdin.read()\n") % ROOT


@pytest.mark.parametrize("wait_s", [300, 2])
def test_a_batch_that_made_room_for_a_capture_stage_waits_for_its_end(lease, lane, monkeypatch, wait_s):
    """The stage's quiet marker refuses every lane launch at once; the lane that just gave its batch up must get it back, not die of that (tip review
    of db351df5). The stage frees the slot while its marker stands, and the marker stands before the lane's new holder starts: the worst case."""
    before = _batch(monkeypatch, lane)
    env = {k: v for k, v in os.environ.items() if k != host_lease.BATCH_ENV}
    stage = subprocess.Popen([sys.executable, "-c", CAPTURE_STAGE], env=dict(env, MC2_IN_GATE="1"), text=True, stdin=subprocess.PIPE,
                             stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, **console_child.child_kwargs(redirected=True))
    release, end = host_lease.release_batch, threading.Timer(4, stage.stdin.close)

    def released(tag):
        done = release(tag)
        assert any("QUIET" in ln for ln in iter(stage.stdout.readline, ""))
        if wait_s > 4:   # else the stage outlasts the batch's patience: it ends below, not after 4 s that a busy PC spends on starting the holder
            end.start()
        return done
    try:
        assert any("host game lease" in ln for ln in iter(stage.stdout.readline, ""))   # queued behind the lane's batch
        with monkeypatch.context() as m:
            m.setattr(host_lease, "release_batch", released)
            m.setattr(host_lease, "YIELD_WAIT_S", wait_s)
            if wait_s > 4:
                host_lease.ensure_held("nofocus run", log=lambda m: None)
                now = host_lease._records()[0][1]
                assert now["batch"] == "orig-gl-play" and now["pid"] != before["pid"] and not host_lease.gate_window_blocks()
            else:
                with pytest.raises(host_lease.HostLeaseBusy) as busy:
                    host_lease.ensure_held("nofocus run", log=lambda m: None)
                assert _is_environment_red(busy.value)
    finally:
        end.cancel()
        stage.stdin.close()
        stage.wait(timeout=100)


def test_only_the_launch_that_made_room_waits_out_the_quiet_marker_and_no_gap_refuses_it(lease, monkeypatch):
    """The marker is gone again at every look after the refusal (tip review of c39d7db4: read as "refused, and no stage runs" = give up)."""
    quiet = [False]

    def check(log):
        if quiet.pop(0):
            raise host_lease.GateQuiet("GATE QUIET")
    monkeypatch.setattr(host_lease, "check_gate_quiet", check)
    host_lease.acquire("nofocus lane", scan=lambda: [], log=lambda m: None)
    waiting = [{"label": "tier1", "pid": 1}]
    monkeypatch.setattr(host_lease, "gate_waiting", lambda: waiting.pop() if waiting else None)
    quiet[:] = [True, True, False]
    host_lease.ensure_held("nofocus lane", log=lambda m: None)      # gives its plain lease to tier1, meets two capture stages, runs
    assert host_lease.holds() and quiet == []
    host_lease.release()
    quiet[:] = [True]
    with pytest.raises(host_lease.GateQuiet):                       # a new launch made no room: refused at once, as before
        host_lease.acquire("nofocus lane", scan=lambda: [], log=lambda m: None)


def test_the_batchs_new_holder_is_told_that_it_made_room(lease, lane, monkeypatch):
    """The holder is a process of its own, so it does the waiting: its parent has no refusal to interpret."""
    _batch(monkeypatch, lane)
    monkeypatch.setattr(host_lease, "gate_waiting", lambda: {"label": "tier1", "pid": 1})
    seen = {}
    monkeypatch.setattr(host_lease, "hold", lambda tag, **kw: seen.update(kw, tag=tag) or 1)
    host_lease._yield_batch("nofocus lane", log=lambda m: None)
    assert seen["made_room"] and seen["tag"] == "orig-gl-play" and seen["timeout_s"] == host_lease.YIELD_WAIT_S
