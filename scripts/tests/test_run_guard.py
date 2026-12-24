"""Launch queue slice 4 (12-22): a game ends with its runner; until it is gone the card is taken; no game of anybody else is ever ended; a jump of
the wall clock makes no living hold look dead."""
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

import pytest

ROOT = str(Path(__file__).resolve().parents[2])
sys.path.insert(0, ROOT)
from scripts import console_child, proc  # noqa: E402
from scripts.smoke_lib import child_registry, host_lease, host_os  # noqa: E402

windows = pytest.mark.skipif(sys.platform != "win32", reason="job objects")
QUIET = {"log": lambda m: None, "scan": lambda: []}
LIMIT_S = 300.0     # only ends a test that hangs: a slow PC is no red. The dummy game plays 900 s, so nothing here ends because its time is over


# ---------------------------------------------------------------- the game ends with its runner (real processes, a dummy game)

#: Starts argv[2] as its game through the launcher every tool uses, prints the game's pid, and stays until it is killed or its stdin closes.
RUNNER = ("import os, sys; sys.path.insert(0, sys.argv[1])\n"
          "from scripts.smoke_lib import host_os, nofocus\n"
          "nofocus._vet_engine_exe = lambda argv: None      # the dummy carries no build fingerprint\n"
          "how = sys.argv[3]\n"
          "if how == 'no job':\n"
          "    def refused(): raise OSError('no job today')\n"
          "    host_os._make_game_job = refused\n"
          "p = nofocus.spawn([sys.argv[2], '-c', os.environ['DUMMY_PLAYS']], env=dict(os.environ), ends_with_runner=how != 'for a person')\n"
          "print('game', p.pid, flush=True); sys.stdin.read()\n")
PARENT = ("import subprocess, sys\n"
          "p = subprocess.Popen([sys.executable, '-c', *sys.argv[1:]], stdin=subprocess.PIPE); print('runner', p.pid, flush=True); p.wait()\n")


@pytest.fixture()
def dummy(tmp_path, monkeypatch):
    """Starts processes that are ended with the test. The 'game' is a copy of pythonw.exe under the toy's name, not mc2.exe: the live queue and the
    other lanes look for that name on this PC."""
    exe = tmp_path / "install" / "mc2_toy_scene.exe"
    exe.parent.mkdir()
    shutil.copyfile(Path(sys.base_prefix) / "pythonw.exe", exe)
    for k, v in (("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json")), ("MC2_CHILD_REGISTRY_DIR", str(tmp_path / "children")), ("MC2_LANE_SCRATCH", str(tmp_path)),
                 ("PYTHONHOME", sys.base_prefix), ("PATH", sys.base_prefix + os.pathsep + os.environ["PATH"]), ("DUMMY_PLAYS", "import time; time.sleep(900)")):
        monkeypatch.setenv(k, v)
    monkeypatch.setattr(child_registry, "REGISTRY_DIR", tmp_path / "children")
    monkeypatch.setattr(host_os, "is_lane_image", lambda path: True)
    started = []

    def start(*argv, **kw):
        started.append(subprocess.Popen(list(argv), **console_child.child_kwargs(
            redirected=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, **kw)))
        return started[-1]
    yield start
    for p in started:
        p.kill()
        p.communicate(timeout=LIMIT_S)


def _exe(tmp_path):
    return str(tmp_path / "install" / "mc2_toy_scene.exe")


def _until(what, seconds=LIMIT_S):
    end = time.monotonic() + seconds
    while not what() and time.monotonic() < end:
        time.sleep(0.05)
    return what()


def _gone(pid):
    return _until(lambda: not host_os.pid_alive(pid))


def _pid(p, who="game"):
    word, pid = p.stdout.readline().split()
    assert word == who
    return int(pid)


def _runner(dummy, tmp_path, how="", **kw):
    p = dummy(sys.executable, "-c", RUNNER, ROOT, _exe(tmp_path), how, **kw)
    return p, _pid(p)


@windows
@pytest.mark.parametrize("end", ["killed hard", "ended normally"])
def test_a_game_ends_with_its_runner_and_a_game_somebody_else_started_does_not(dummy, tmp_path, end):
    bystander = dummy(_exe(tmp_path), "-c", os.environ["DUMMY_PLAYS"])         # the same exe from the same install, not started by the launcher
    runner, game = _runner(dummy, tmp_path)
    assert host_os.pid_alive(game) and host_lease._read(tmp_path / "lease.json")["pid"] == runner.pid
    runner.kill() if end == "killed hard" else runner.stdin.close()
    assert _gone(game) and _gone(runner.pid)
    assert bystander.poll() is None


@windows
def test_the_games_own_children_end_with_it_too(dummy, tmp_path, monkeypatch):
    child = tmp_path / "child"
    monkeypatch.setenv("DUMMY_PLAYS", "import subprocess, sys, time; p = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(900)']); "
                                      f"f = open({str(child)!r}, 'w'); f.write(str(p.pid)); f.close(); time.sleep(900)")
    runner, game = _runner(dummy, tmp_path)
    assert _until(lambda: child.exists() and child.read_text())
    runner.kill()
    assert _gone(game) and _gone(int(child.read_text()))


@windows
def test_a_killed_parent_never_leaves_a_game_without_a_runner(dummy, tmp_path):
    """Windows does not end the runner with its parent. Here it ends by itself, because its input is gone; the game goes with it."""
    parent = dummy(sys.executable, "-c", PARENT, RUNNER, ROOT, _exe(tmp_path), "")
    pids = dict(reversed(parent.stdout.readline().split()) for _ in range(2))
    runner, game = (int(next(p for p, who in pids.items() if who == name)) for name in ("runner", "game"))
    assert host_lease._read(tmp_path / "lease.json")["pid"] == runner
    parent.kill()
    assert _gone(parent.pid) and _gone(runner) and _gone(game)


@windows
@pytest.mark.skipif(not shutil.which("py"), reason="needs the py launcher")
def test_a_killed_py_launcher_takes_the_runner_and_the_game_with_it(dummy, tmp_path):
    """How a lane starts its tools: py.exe -> python.exe -> the game. py.exe ends python.exe with it, but not what that started."""
    launcher = dummy("py", "-3", "-c", RUNNER, ROOT, _exe(tmp_path), "")
    game = _pid(launcher)
    launcher.kill()
    assert _gone(game)


@windows
def test_a_lane_that_already_runs_in_a_job_ties_its_game_all_the_same(dummy, tmp_path):
    runner = dummy(sys.executable, "-c", RUNNER, ROOT, _exe(tmp_path), "", creationflags=host_os.CREATE_SUSPENDED)
    assert host_os.end_with_this_process(runner) == ""                         # the lane's job: this process's, which stays open
    game = _pid(runner)
    runner.kill()
    assert _gone(game)


@windows
def test_a_game_started_for_a_person_outlives_the_tool_and_is_never_ended(dummy, tmp_path):
    runner, game = _runner(dummy, tmp_path, "for a person")
    runner.kill()
    assert _gone(runner.pid)
    try:
        assert child_registry.read_record(game)["role"] == "user" and not host_lease._runner_died(game)
        assert child_registry.kill_if_orphan(game) == (False, "started for a person at this PC")
        assert not _until(lambda: not host_os.pid_alive(game), 1.0)
    finally:
        proc.kill(game)


@windows
def test_a_game_that_could_not_be_tied_is_ended_by_the_next_launch_and_a_game_somebody_else_started_is_not(dummy, tmp_path):
    bystander = dummy(_exe(tmp_path), "-c", os.environ["DUMMY_PLAYS"])
    runner, game = _runner(dummy, tmp_path, "no job")
    assert not host_lease._runner_died(game)                                   # its runner lives
    runner.kill()
    assert _gone(runner.pid) and host_os.pid_alive(game)
    assert host_lease._runner_died(game) and not host_lease._runner_died(bystander.pid)
    said = []
    for pid in (bystander.pid, game):
        host_lease._end_orphan(pid, "mc2.exe", said.append)
    assert _gone(game) and bystander.poll() is None
    assert "not started by a harness run" in said[0] and "its runner is gone, ended;" in said[1]


@windows
@pytest.mark.parametrize("wrong", ["created", "image", "unknown start"])
def test_a_kill_looks_at_the_very_process_it_ends(dummy, tmp_path, wrong):
    game = dummy(_exe(tmp_path), "-c", os.environ["DUMMY_PLAYS"])
    created, image = host_os.process_create_time(game.pid), host_os.image_path(game.pid)
    assert not host_os.end_process(game.pid, {"created": created + 1, "unknown start": None}.get(wrong, created), "a:/x/mc2.exe" if wrong == "image" else image)
    assert game.poll() is None
    assert host_os.end_process(game.pid, created, image) and game.wait(timeout=LIMIT_S) == 1


@pytest.mark.parametrize("runner_created, now, gone", [(7, 7, False), (7, 8, True), (None, 8, False), (7, None, False)])
def test_a_reused_pid_is_not_the_runner_and_what_is_not_known_counts_as_alive(runner_created, now, gone):
    rec = {"runner_pid": 5, "runner_created": runner_created}
    assert child_registry.runner_gone(rec, alive=lambda pid: True, created=lambda pid: now) is gone
    assert child_registry.runner_gone(rec, alive=lambda pid: False, created=lambda pid: now) is True


# ---------------------------------------------------------------- the queue

@pytest.fixture()
def lease(tmp_path, monkeypatch):
    for k, v in (("MC2_HOST_GAME_SLOTS", "1"), ("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json")), ("MC2_OPS_DIR", str(tmp_path / "ops")),
                 ("MC2_LEASE_HOG_OPS", str(tmp_path / "ops"))):
        monkeypatch.setenv(k, v)
    for k in ("MC2_IN_GATE", "MC2_BOX_MERGE", "MC2_GAME_CLASS", host_lease.BATCH_ENV):
        monkeypatch.delenv(k, raising=False)
    monkeypatch.setattr(host_lease, "_registered", False)
    (tmp_path / "ops").mkdir()
    yield tmp_path / "lease.json"
    host_lease.release()
    host_lease.release_timing_reservation()


@pytest.fixture()
def other():
    p = subprocess.Popen([sys.executable, "-c", "import sys; sys.stdin.read()"], stdin=subprocess.PIPE, **console_child.child_kwargs(redirected=True))
    yield {"pid": p.pid, "created": child_registry.process_create_time(p.pid)}
    p.stdin.close()
    p.wait(timeout=LIMIT_S)


GAME = (4242, "mc2.exe")
DEAD = 2 ** 22 + 12345
#: What our launcher wrote about the game of a runner that was killed.
ORPHAN = {"pid": 4242, "create_time": 99, "exe": "a:/mc2-seed/x/mc2.exe", "runner_pid": DEAD, "runner_created": 1, "lease_holder": {"pid": DEAD, "created": 1}}


class Stray:
    """A lane's game that no lease answers for, on a host that is not looked at. `record`: what our launcher wrote about it."""

    def __init__(self, monkeypatch, record):
        self.here, self.ended = True, 0
        monkeypatch.setattr(host_lease, "unleased_lane_engines", lambda holders: [GAME] if self.here else [])
        monkeypatch.setattr(child_registry, "read_record", lambda pid: record if pid == GAME[0] else None)
        real = child_registry.process_create_time
        monkeypatch.setattr(child_registry, "process_create_time", lambda pid: 99 if pid == GAME[0] else real(pid))
        monkeypatch.setattr(child_registry, "kill_if_orphan", self.end)

    def end(self, pid):
        self.ended += 1
        return True, "orphan"


def _ask(**kw):
    """'' when the card was granted at once, else why not."""
    try:
        host_lease.acquire("run_smoke mine", wait=False, **{**QUIET, **kw})
    except host_lease.HostLeaseBusy as exc:
        return str(exc)
    return ""


@pytest.mark.parametrize("env", [{}, {"MC2_IN_GATE": "1"}, {"MC2_BOX_MERGE": "1"}])
def test_the_card_is_taken_until_the_game_of_a_killed_runner_is_gone(lease, monkeypatch, env):
    for k, v in env.items():
        monkeypatch.setenv(k, v)
    game = Stray(monkeypatch, ORPHAN)
    assert "a lane engine runs with no lease record: mc2.exe pid 4242" in _ask() and game.ended == 1 and not host_lease.holds()
    game.here = False
    assert _ask() == "" and host_lease.holds()


@pytest.mark.parametrize("record", [None, dict(ORPHAN, runner_pid=os.getppid(), runner_created=None), dict(ORPHAN, create_time=98), dict(ORPHAN, role="user"),
                                    dict(ORPHAN, exe="a:/games/mc2-opengl/mc2-win64-v0.4/mc2.exe"), dict(ORPHAN, create_time=None)])
@pytest.mark.parametrize("merge, limit", [(False, host_lease.STRAY_S), (True, host_lease.HOG_S)])
def test_any_other_lane_game_is_waited_for_with_a_bound_and_never_ended(lease, monkeypatch, record, merge, limit):
    if merge:
        monkeypatch.setenv("MC2_BOX_MERGE", "1")
    now, alarms = [1000.0], lease.parent / "ops" / "W135-queue.txt"
    monkeypatch.setattr(host_lease, "_boot", lambda: now[0])
    game = Stray(monkeypatch, record)
    assert _ask() != ""
    now[0] += limit - 1
    assert _ask() != "" and not alarms.exists()
    now[0] += 2
    assert _ask() == "" and game.ended == 0
    host_lease.release()
    assert _ask() == "" and alarms.read_text().count("GUARD STRAY_GAME mc2.exe pid 4242") == 1      # said once per game


@pytest.mark.parametrize("places, held, size, kw, waits", [
    (3, 0, "854x480", {}, False), (2, 0, "854x480", {}, False), (2, 1, "854x480", {}, True), (3, 1, "854x480", {}, False),
    (3, 0, "4096x2160", {}, True), (3, 0, "854x480", {"exclusive": True}, True)])
def test_a_small_one_takes_one_place(lease, other, monkeypatch, places, held, size, kw, waits):
    """12-24 02:00: the lease-less game of lane 1060 stopped four runs for 13 min."""
    monkeypatch.setattr(host_lease, "slot_count", lambda: places)
    monkeypatch.setattr(host_lease, "_plays_big_now", lambda pid: host_lease.plays_big({"MC2_CAPTURE_RES": size}))
    if held:
        host_lease._write_record(lease, {**other, "label": "run_smoke other", "since": time.time(), "slot": 0})
    game = Stray(monkeypatch, None)
    assert ("no lease record" in _ask(**kw)) is waits and game.ended == 0


def test_a_timing_run_waits_for_it_without_a_bound(lease, monkeypatch):
    now = [1000.0]
    monkeypatch.setattr(host_lease, "_boot", lambda: now[0])
    Stray(monkeypatch, None)
    assert _ask(exclusive=True) != ""
    now[0] += 10 * host_lease.STRAY_S
    assert _ask(exclusive=True) != ""


def test_a_merge_does_not_wait_for_the_game_whose_card_it_took(lease, other, monkeypatch):
    host_lease._write_record(lease, {**other, "label": "nofocus soak.py", "since": time.time() - 200, "slot": 0})
    Stray(monkeypatch, dict(ORPHAN, runner_pid=other["pid"], runner_created=other["created"], lease_holder=other))
    monkeypatch.setenv("MC2_IN_GATE", "1")
    assert _ask() == "" and host_lease._read(lease)["pid"] == os.getpid()
    host_lease.release()
    monkeypatch.delenv("MC2_IN_GATE")
    assert _ask() != ""                                                        # a lane does


def test_a_launch_that_has_the_card_waits_for_the_game_of_a_killed_batch_member(lease, monkeypatch):
    """Inside a batch that game counts as the batch's own, so the line does not see it."""
    looks = iter([[GAME], [GAME]])
    host_lease.acquire("run_smoke mine", **QUIET)
    monkeypatch.setattr(host_lease, "POLL_S", 0.01)
    monkeypatch.setattr(host_lease, "_orphans", lambda log: next(looks, []))
    said = []
    host_lease.ensure_held("nofocus run_smoke.py", log=said.append)
    assert next(looks, None) is None and any("mc2.exe pid 4242" in m for m in said)


def test_the_off_word_guard_brings_the_old_behaviour_back(lease, monkeypatch):
    (lease.parent / "ops" / "LAUNCH-QUEUE-OFF").write_text("guard", encoding="utf-8")
    game = Stray(monkeypatch, ORPHAN)
    monkeypatch.setattr(host_lease, "redirected", lambda: False)
    assert host_lease._orphans(print) == []
    monkeypatch.undo()
    assert game.ended == 0


def test_with_guard_off_a_lane_starts_beside_the_game_as_before(lease, monkeypatch):
    (lease.parent / "ops" / "LAUNCH-QUEUE-OFF").write_text("guard", encoding="utf-8")
    monkeypatch.setattr(host_lease._launch_queue(), "part_on", lambda part: part != "guard")
    game = Stray(monkeypatch, ORPHAN)
    assert _ask() == "" and game.ended == 0


# ---------------------------------------------------------------- the clock

@pytest.fixture()
def jump(monkeypatch):
    """jump(s): the wall clock is set forward by s seconds. The clock of this boot stands still, so a slow PC makes nothing old either."""
    wall, boot = [time.time()], host_lease._boot()
    monkeypatch.setattr(time, "time", lambda: wall[0])
    monkeypatch.setattr(host_lease, "_boot", lambda: boot)
    return lambda s: wall.__setitem__(0, wall[0] + s)


def _batch(other):
    return {**other, "batch": "proof", "label": "batch proof", "slot": 0, "owner_pid": other["pid"], "owner_created": other["created"],
            **host_lease._stamp("since"), **host_lease._stamp("heartbeat")}


@pytest.mark.parametrize("kind", ["batch", "lane"])
def test_a_jump_of_the_clock_takes_no_card_from_a_living_hold(lease, other, jump, monkeypatch, kind):
    rec = _batch(other) if kind == "batch" else {**other, "label": "run_smoke y", "slot": 0, **host_lease._stamp("since")}
    host_lease._write_record(lease, rec)
    assert _ask() != ""                                                        # also starts the count of its idle time
    jump(7200)
    monkeypatch.setenv("MC2_IN_GATE", "1")                                     # the merge would break a hog
    assert _ask() != "" and host_lease._read(lease) == rec


def test_a_batch_that_really_stopped_is_still_dead_and_a_silent_lane_still_a_hog(other, monkeypatch):
    boot = [host_lease._boot()]
    monkeypatch.setattr(host_lease, "_boot", lambda: boot[0])
    batch, lane = _batch(other), {**other, "label": "run_smoke y", **host_lease._stamp("since")}
    assert host_lease._holder_alive(batch) and not host_lease._hog(lane, time.time())
    boot[0] += 200
    assert not host_lease._holder_alive(batch) and host_lease._hog(lane, time.time())


def test_the_records_of_older_checkouts_are_read_by_the_wall_clock_as_before(other, jump):
    now = time.time()                                                          # it stands still
    assert host_lease._holder_alive({**other, "batch": "b", "heartbeat": now - 60}) and not host_lease._holder_alive({**other, "batch": "b", "heartbeat": now - 200})
    assert host_lease._hog({**other, "label": "x", "since": now - 200}, now) and not host_lease._hog({**other, "label": "x", "since": now - 60}, now)


def test_a_jump_of_the_clock_empties_no_line_ends_no_reservation_and_gives_no_turn(lease, other, jump, monkeypatch):
    ticket = {**other, "id": "t", "priority": 1, "limit_s": 600, "label": "run_smoke x", **host_lease._stamp("queued"), **host_lease._stamp("polled")}
    host_lease._write_record(lease.with_suffix(".queue.json"), {"tickets": [ticket]})
    assert host_lease.reserve_timing("mine")
    jump(7200)
    assert host_lease.waiting_ticket(other["pid"]) == ticket and host_lease.timing_reservation()
    assert not host_lease._aged(ticket, time.time())
    boot = host_lease._boot
    monkeypatch.setattr(host_lease, "_boot", lambda: boot() + host_lease.RESERVE_TTL_S + 1)
    assert not host_lease.waiting_ticket(other["pid"]) and not host_lease.timing_reservation()


def test_a_batch_holder_keeps_its_card_through_a_jump_and_ends_at_its_limit(lease, jump, monkeypatch):
    now, looks = [host_lease._boot()], []
    monkeypatch.setattr(host_lease, "_boot", lambda: now[0])

    def sleep(s):
        looks.append(host_lease._holder_alive(host_lease._read(lease)))
        now[0] += 25
        jump(3600)
    assert host_lease.holder_loop("proof", 100, sleep=sleep, log=lambda m: None) == 0
    assert looks == [True] * 4 and not lease.exists()


def test_the_boot_clock_runs_and_is_the_same_in_every_process():
    here = host_os.boot_clock()
    there = float(subprocess.run([sys.executable, "-c", f"import sys; sys.path.insert(0, {ROOT!r}); from scripts.smoke_lib import host_os; print(host_os.boot_clock())"],
                                 text=True, stdout=subprocess.PIPE, **console_child.child_kwargs(redirected=True)).stdout)
    assert 0 < here <= there <= host_os.boot_clock()
