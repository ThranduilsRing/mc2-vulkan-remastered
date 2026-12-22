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
from pathlib import Path

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import merge_gate  # noqa: E402
import row_watchdog  # noqa: E402
from scripts import console_child  # noqa: E402
from scripts.smoke_lib import bounded_wait, host_lease  # noqa: E402

GATE_ROW = ("import os, sys, time; sys.path.insert(0, r'%s'); from scripts.smoke_lib import host_lease as h\n"
            "h.acquire('merge row', timeout_s=40, log=lambda m: None)\n"
            "open(sys.argv[1], 'w').write('held'); time.sleep(float(os.environ.get('HOLD_S', '1.5'))); h.release(); open(sys.argv[1], 'w').write('done')\n") % ROOT


@pytest.fixture()
def lease(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_GAME_SLOTS", "1")
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    monkeypatch.delenv(host_lease.BATCH_ENV, raising=False)
    monkeypatch.setattr(host_lease, "_registered", False)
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
    end = time.monotonic() + 30
    ready = out.exists if held_first else lambda: host_lease.waiting_ticket(p.pid)
    while time.monotonic() < end and not ready():
        time.sleep(0.05)
    assert ready()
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
    host_lease.hold(tag, 300, timeout_s=60, owner_pid=owner)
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


def _spawn(tmp_path, code):
    log = (tmp_path / "row.log").open("wb")
    return log, subprocess.Popen([sys.executable, "-u", "-c", code], stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                                 **console_child.child_kwargs(redirected=True))


class LookClock:
    """The watchdog's seconds in these tests: one per look, and only while `counts(pid)`. A busy PC needs 5 s to start a Python or to let one end,
    and with real seconds that alone broke a limit of 5 s (E:/mc2-live/proofs/load-tests-1222/stress1.txt)."""

    def __init__(self, monkeypatch, counts):
        self.now, self.counts = 0.0, counts
        monkeypatch.setattr(row_watchdog, "Silence", functools.partial(row_watchdog.Silence, clock=lambda: self.now))

    def row(self, limit, stages=None):
        return row_watchdog.RowClock(limit, stages, clock=lambda: self.now, waiting=self.look)

    def look(self, pid):
        self.now += bool(self.counts(pid))
        return row_watchdog.lease_waiting(pid)


def _until(ready, what, limit_s=150):
    end = time.monotonic() + limit_s
    while not ready():
        assert time.monotonic() < end, what
        time.sleep(0.05)


def test_time_queued_for_the_lease_counts_against_neither_limit(tmp_path, monkeypatch):
    """The row sleeps 5 s against a 2 s row limit and a 1 s silence limit. Queued for the lease it lives; the same row not queued dies."""
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    monkeypatch.setattr(row_watchdog, "HANG_LOG", tmp_path / "gate-hang.jsonl")
    log, p = _spawn(tmp_path, "import time; time.sleep(5)")
    _ticket(tmp_path, p.pid)
    assert row_watchdog.watch(p, log, "saveload:mc2_10", timeout=2, limit=1, poll_s=0.2) == (0, "ok")
    log.close()
    log, p = _spawn(tmp_path, "import time; time.sleep(60)")
    _ticket(tmp_path, os.getpid())   # somebody else waits, not this row
    assert row_watchdog.watch(p, log, "saveload:mc2_10", timeout=2, limit=0, poll_s=0.2) == (124, "timeout")
    log.close()


WAITS = {   # every bounded wait a merge row can meet; each is blocked while the `plays` file is there, or gives up after WAIT_S
    "launch": "h.acquire('row', log=lambda m: None); h.owner_engines = lambda: [(1, 'mc2.exe')] if busy() else []; held()\n"
              "try: h.ensure_held('row', log=lambda m: None); why = ''\n"
              "except h.HostLeaseBusy as e: why = str(e)\n",
    "pc_run": "import pc_run; pc_run.OWNER_POLL_S = 1; pc_run.owner_game_reason = lambda: 'owner game running' if busy() else ''; held()\n"
              "why = pc_run.OwnerGameWait(WAIT_S).clear('saveload')\n",
    "folder": "from scripts.smoke_lib import bounded_wait; held()\n"
              "why = '' if bounded_wait.wait_until(lambda: 'leased' if busy() else '', 'deploy folder', WAIT_S) else 'gave up'\n"}


@pytest.mark.parametrize("ends, want", [(True, 0), (False, 4)])
@pytest.mark.parametrize("where", WAITS)
def test_a_row_that_waits_for_somebody_else_is_not_killed_by_its_limit(tmp_path, monkeypatch, where, ends, want):
    """The owner starts a game while a row is under way, or another run has the row's folder: the wait outlasts the row's limit of 5 looks and its
    silence limit of 4. The row goes on afterwards, or refuses as an environment red; a kill in between would have read as the tip's timeout."""
    wait_s, plays = (300 if ends else 5), tmp_path / "plays"
    plays.write_text("x")
    for k, v in (("MC2_HOST_GAME_SLOTS", "1"), ("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json")), (host_lease.TIMEOUT_ENV, str(wait_s))):
        monkeypatch.setenv(k, v)
    monkeypatch.delenv(host_lease.BATCH_ENV, raising=False)
    monkeypatch.setattr(row_watchdog, "HANG_LOG", tmp_path / "gate-hang.jsonl")
    log, p = _spawn(tmp_path, f"import os, sys, time; sys.path[:0] = [r'{ROOT}', r'{ROOT}/tools']; from scripts.smoke_lib import host_lease as h\n"
                    f"WAIT_S = {wait_s}; busy = lambda: os.path.exists(r'{plays}')\n"
                    "def held(): print('held', flush=True)\n"
                    f"{WAITS[where]}print(why or 'launched'); sys.exit(4 if why else 0)\n")
    _until(lambda: row_watchdog.lease_waiting(p.pid), "the row never said that it waits")   # the interpreter's own start is not under test

    def waits(pid):
        if ends and clock.now >= 8:
            plays.unlink(missing_ok=True)
        return row_watchdog.lease_waiting(pid)
    clock = LookClock(monkeypatch, waits)
    assert row_watchdog.watch(p, log, "smoke-lite", timeout=5, limit=4, poll_s=0.2, clock=clock.row(5)) == (want, "ok")
    assert clock.now > 5 or not ends
    log.close()
    text = open(log.name, encoding="utf-8", errors="replace").read()
    assert ("gave up" if want else "launched") in text and not list(tmp_path.glob("lease.row-wait-*"))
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


def test_a_row_queued_for_build_tokens_is_not_hung_but_keeps_its_own_limit(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    monkeypatch.setenv("MC2_BUILD_TOKEN_DIR", str(tmp_path))
    monkeypatch.setattr(row_watchdog, "HANG_LOG", tmp_path / "gate-hang.jsonl")
    ticket = tmp_path / "ticket-00000000000000000001.lock"
    for state, timeout, row_s, want in (("waiter", 300, 5, (0, "ok")), ("holder", 300, 300, (125, "hang")), ("waiter", 2, 300, (124, "timeout"))):
        log, p = _spawn(tmp_path, f"import time; time.sleep({row_s})")   # a row that must be stopped sleeps far longer than any late look
        ticket.write_bytes(b"\0" + json.dumps({"pid": p.pid, "state": state}).encode())
        assert row_watchdog.watch(p, log, "contracts", timeout=timeout, limit=1, poll_s=0.2) == want
        log.close()


def test_a_stage_with_its_own_limit_starts_its_own_clock(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    code = ("import os, time\n"
            "def part(name):\n"
            "    while not os.path.exists(name): time.sleep(0.05)\n"
            f"print('[merge_gate] contracts'); part(r'{tmp_path / 'one'}'); print('[merge_gate] harnesses'); part(r'{tmp_path / 'two'}')\n")
    log, p = _spawn(tmp_path, code)

    def works(pid):   # 3 looks of contracts, then 3 of harnesses; a part that was let go takes no time, however slow the PC is
        part, until = (tmp_path / "two", 6) if row.stage == "harnesses" else (tmp_path / "one", 3)
        if looks.now >= until:
            part.touch()
        return looks.now < until
    looks = LookClock(monkeypatch, works)
    row = looks.row(5, {"harnesses": 30})     # 6 s of work: over the row's 5 s, but each part is inside its own limit
    assert row_watchdog.watch(p, log, "contracts", timeout=5, limit=0, poll_s=0.2, clock=row) == (0, "ok") and row.stage == "harnesses"
    assert looks.now == 6
    log.close()
    log, p = _spawn(tmp_path, "import time; print('[merge_gate] contracts'); time.sleep(300)")
    clock = row_watchdog.RowClock(2, {"harnesses": 30})     # the first part keeps the row's own limit: a slow contracts run still dies at its cap
    assert row_watchdog.watch(p, log, "contracts", timeout=2, limit=0, poll_s=0.2, clock=clock) == (124, "timeout")
    assert (clock.stage, str(clock)) == ("", "2s")
    log.close()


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
    row, _ = _merge_row(lease, MC2_IN_GATE="1", HOLD_S="30")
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
    host_lease.hold("orig-gl-play", 60, timeout_s=40)
    assert out.read_text() == "done" and row.wait(timeout=100) == 0


CAPTURE_STAGE = ("import sys; sys.path.insert(0, r'%s'); from scripts.smoke_lib import host_lease as h\n"
                 "h.acquire('tier1', timeout_s=40, log=lambda m: print(m, flush=True))\n"
                 "with h.gate_capture_lease('head', 'merge-x'): h.release(); print('QUIET', flush=True); sys.stdin.read()\n") % ROOT


@pytest.mark.parametrize("wait_s", [60, 2])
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
