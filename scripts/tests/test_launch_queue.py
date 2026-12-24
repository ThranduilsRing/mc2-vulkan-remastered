"""Launch queue slice 1 (A:/Games/mc2-ops/plans/launch-queue-1221/SPEC.md): who goes first, no lane starves, the history and the view, a hold that was
taken away, and checkouts from before 12-22 on the same lease files. Private lease files, no engine."""
import json
import os
import random
import subprocess
import sys
import time

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
sys.path.insert(0, ROOT)
from scripts import console_child  # noqa: E402
from scripts.smoke_lib import host_lease, launch_queue  # noqa: E402

OLD = "80647e502c8e0a5551b049403a8add330c1c3281"     # origin/main before this slice
QUIET = {"scan": lambda: [], "log": lambda m: None}


@pytest.fixture()
def lease(tmp_path, monkeypatch):
    for k, v in (("MC2_HOST_GAME_SLOTS", "1"), ("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json")), ("MC2_OPS_DIR", str(tmp_path / "ops")),
                 ("MC2_LEASE_HOG_OPS", str(tmp_path / "ops"))):
        monkeypatch.setenv(k, v)
    for k in ("MC2_IN_GATE", "MC2_BOX_MERGE", "MC2_GAME_CLASS", host_lease.BATCH_ENV):
        monkeypatch.delenv(k, raising=False)
    monkeypatch.setattr(host_lease, "_registered", False)
    monkeypatch.setattr(launch_queue, "_warned", False)
    (tmp_path / "ops").mkdir()
    yield tmp_path / "lease.json"
    host_lease.release()
    host_lease.release_timing_reservation()
    host_lease._process_state().pop("void", None)   # a test that lost its card: the next one of this process did not


@pytest.fixture()
def other():
    """The pid and start time of another live process: the owner of the tickets and records these tests write."""
    p = subprocess.Popen([sys.executable, "-c", "import sys; sys.stdin.read()"], stdin=subprocess.PIPE, **console_child.child_kwargs(redirected=True))
    yield {"pid": p.pid, "created": host_lease.child_registry.process_create_time(p.pid)}
    p.stdin.close()
    p.wait(timeout=20)


def _line(lease, *tickets):
    host_lease._write_record(lease.with_suffix(".queue.json"), {"tickets": list(tickets)})


def _ticket(other, age=60.0, **more):
    now = time.time()
    return {**other, "id": f"t{age}", "priority": 1, "gate": False, "queued": now - age, "polled": now, "limit_s": 600, "label": "run_smoke x",
            "argv": ["scripts/run_smoke.py"], "cwd": "A:/x/slot04", **more}


def _granted(**kw):
    try:
        host_lease.acquire(kw.pop("label", "run_smoke mine"), wait=False, **QUIET, **kw)
    except host_lease.HostLeaseBusy:
        return False
    return host_lease.holds()


def _rows(lease):
    path = lease.parent / "ops" / "state" / "launch-history.jsonl"
    return [json.loads(ln) for ln in path.read_text(encoding="utf-8").splitlines()] if path.exists() else []


MERGE = [{"MC2_IN_GATE": "1"}, {"MC2_BOX_MERGE": "1"}]


# ---------------------------------------------------------------- order

@pytest.mark.parametrize("env", MERGE)
@pytest.mark.parametrize("old", [{"priority": 0.5, "exclusive": True}, {"priority": 0, "exclusive": True}, {"priority": -1, "exclusive": True}, {"priority": 1}])
def test_a_merge_passes_every_older_lane_ticket_also_those_of_old_checkouts(lease, other, monkeypatch, env, old):
    """An old checkout's lane asks for 0.5 with "perf" in its path, and for -1 with a timing reservation."""
    ticket = _ticket(other, **old, label="run_smoke A:/mc2-seed/perf-x/mc2.exe")
    for k in ("id", "queued", "polled", "limit_s"):
        ticket.pop(k)
    _line(lease, ticket)
    for k, v in env.items():
        monkeypatch.setenv(k, v)
    assert _granted()


@pytest.mark.parametrize("env", MERGE)
def test_a_lanes_timing_reservation_holds_up_nobody(lease, other, monkeypatch, env):
    host_lease._write_record(host_lease.reserve_path(), {**other, "label": "profile-4k", "expires": time.time() + 300})
    assert _granted()
    host_lease.release()
    for k, v in env.items():
        monkeypatch.setenv(k, v)
    assert _granted()


def test_the_gates_own_reservation_still_holds_up_the_row_beside_it(lease, other, monkeypatch):
    host_lease._write_record(host_lease.reserve_path(), {**other, "label": "merge-gate timed row", "merge": True, "expires": time.time() + 300})
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    assert not _granted()
    host_lease.reserve_path().unlink()
    assert host_lease.reserve_timing("mine") and host_lease.timing_reservation()["merge"] is True


@pytest.mark.parametrize("mine", ["mission CPU perf mc2_01", "tracy capture"])
def test_a_measuring_word_in_the_label_protects_the_run_but_passes_nobody(lease, other, mine):
    _line(lease, _ticket(other))
    assert not _granted(label=mine)
    _line(lease)
    assert _granted(label=mine) and host_lease._read(lease)["exclusive"]


def test_the_reserving_lane_waits_like_other_lanes_and_behind_a_merge(lease, other):
    assert host_lease.reserve_timing("profile-4k")
    _line(lease, _ticket(other))
    assert not _granted(label="profile-4k", exclusive=True)
    _line(lease)
    assert _granted(label="profile-4k", exclusive=True)
    host_lease.release()
    _line(lease, _ticket(other, gate=True, priority=0.25))
    assert not _granted(label="profile-4k", exclusive=True)


def test_runs_of_one_rank_keep_the_order_in_which_they_first_asked(lease, other):
    _line(lease, _ticket(other, age=30))
    assert not _granted()                                               # it asked before me
    _line(lease, _ticket(other, age=30))
    assert _granted(queued=time.time() - 45)                            # my first request is older: the place is kept
    host_lease.release()
    now = time.time()
    queue = [_ticket(other, age=30, gate=True, priority=0.25), _ticket(other, age=90)]
    mine = _ticket(other, age=60, gate=True, priority=0.25)
    host_lease._join(queue, mine, now)
    assert queue[0] is mine                                             # two merges, by arrival


def test_a_batch_of_the_merge_gate_is_a_merge_without_any_variable(lease, other):
    _line(lease, _ticket(other))
    assert _granted(label="batch merge-gate-77", exclusive=True)
    assert host_lease._read(lease)["merge"] is True


def test_a_gate_started_by_hand_never_waits_for_its_own_capture_window(lease):
    """Its batch holder is a child of the process that wrote the marker, and has no variable that says merge."""
    gate = {"pid": os.getppid(), "created": host_lease.child_registry.process_create_time(os.getppid())}
    host_lease._write_record(host_lease.gate_window_path(), {**gate, "started": time.time()})
    assert host_lease.gate_window_blocks() and _granted(label="batch merge-gate-77", exclusive=True)


@pytest.mark.parametrize("text", ["order", ""])
def test_the_off_switch_restores_the_old_order(lease, other, monkeypatch, text):
    (lease.parent / "ops" / "LAUNCH-QUEUE-OFF").write_text(text, encoding="utf-8")
    _line(lease, _ticket(other))
    assert _granted(label="run_smoke perf")                             # as before: ahead of a plain lane
    host_lease.release()
    host_lease._write_record(host_lease.reserve_path(), {**other, "label": "profile-4k", "expires": time.time() + 300})
    monkeypatch.setenv("MC2_IN_GATE", "1")
    assert not _granted()                                               # as before: a lane's reservation stops the gate
    host_lease.reserve_path().unlink()
    monkeypatch.delenv("MC2_IN_GATE")
    _line(lease, _ticket(other, gate=True, priority=0))
    assert not _granted(queued=time.time() - 9999)                      # no turn by age


def test_another_word_in_the_off_file_leaves_the_order_on(lease, other):
    (lease.parent / "ops" / "LAUNCH-QUEUE-OFF").write_text("history", encoding="utf-8")
    _line(lease, _ticket(other))
    assert not _granted(label="run_smoke perf")
    _line(lease)
    assert _granted() and not (lease.parent / "ops" / "state").exists()   # and no row, no view


@pytest.mark.parametrize("cls", ["timing", "look", "check"])
def test_while_no_timing_exists_a_timing_run_gets_no_card_and_reserves_nothing(lease, monkeypatch, cls):
    """Owner 12-23 15:20: no more 4K speed numbers. With the file a timing run ends at once, naming the line and the file; 4K pictures (look) and
    every other class get the card as before, 4K pictures also when they ask for it alone. Without the file a timing run gets it too.
    A refused run has a NOT-RUN row without `granted`, and no ticket in the line."""
    monkeypatch.setenv("MC2_GAME_CLASS", cls)
    (lease.parent / "ops" / "NO_TIMING").write_text("", encoding="utf-8")
    if cls == "timing":
        with pytest.raises(host_lease.HostLeaseBusy, match="timing: not run, owner 12-23 15:20") as refused:
            host_lease.acquire("profile-4k XTX timing", exclusive=True, wait=False, **QUIET)
        assert "NO_TIMING" in str(refused.value) and getattr(refused.value, "rc", None) == host_lease.QUIET_RC and not host_lease.holds()
        with pytest.raises(host_lease.HostLeaseBusy, match="timing: not run"):
            host_lease.reserve_timing("profile-4k XTX timing")
        assert host_lease.timing_reservation() is None
        assert not (host_lease._read(host_lease.queue_path()) or {}).get("tickets")
        rows = _rows(lease)
        assert [(r["class"], r["outcome"], r["granted"]) for r in rows] == [("timing", "NOT-RUN", None)] * 2
        assert "timing: not run, owner 12-23 15:20" in rows[0]["reason"]
    else:
        assert _granted(label="run_visual_capture 4k", exclusive=True)
        host_lease.release()
        assert all(r["outcome"] != "NOT-RUN" for r in _rows(lease))
    (lease.parent / "ops" / "NO_TIMING").unlink()
    assert _granted(label="profile_4k") and host_lease.reserve_timing("profile-4k XTX timing")


# ---------------------------------------------------------------- no lane starves

@pytest.mark.parametrize("waited, limit, want", [(200, 600, False), (470, 600, False), (490, 600, True), (250, 200, False), (1700, 3600, False), (1810, 3600, True)])
def test_a_lane_gets_its_turn_at_30_minutes_or_shortly_before_it_would_give_up(other, waited, limit, want):
    assert host_lease._aged(_ticket(other, age=waited, limit_s=limit), time.time()) is want


def test_each_merge_row_lets_one_waiting_lane_pass_and_no_second_one(lease, other):
    _line(lease, _ticket(other, age=100, gate=True, priority=0))
    assert not _granted(queued=time.time() - 100)
    assert _granted(queued=time.time() - 1900)
    host_lease.release()
    assert not _granted(queued=time.time() - 1900)                      # this merge row has let one pass
    _line(lease, _ticket(other, age=-1, gate=True, priority=0))         # the next merge row
    assert _granted(queued=time.time() - 1900)


def test_the_longest_waiting_lane_takes_the_turn_and_a_frozen_one_holds_nobody_up(lease, other):
    now = time.time()
    merge, older = _ticket(other, gate=True, priority=0), _ticket(other, age=2500)
    mine = _ticket(other, age=1900)
    assert host_lease._has_turn(mine, [merge, mine], now) and not host_lease._has_turn(mine, [merge, older, mine], now)
    frozen = _ticket(other, age=2500, priority=host_lease.TURN, polled=now - 60)
    assert host_lease._rank(frozen, now) == 1.0 and host_lease._rank(dict(frozen, polled=now), now) == host_lease.TURN


def test_the_turn_never_breaks_into_the_gates_capture_stage(lease, other):
    _line(lease, _ticket(other, gate=True, priority=0))
    host_lease._write_record(host_lease.gate_window_path(), {**other, "started": time.time()})
    ticket_priority = []
    real = host_lease._write_record
    try:
        host_lease._write_record = lambda p, r: (ticket_priority.extend(t["priority"] for t in r.get("tickets", []) if t["pid"] == os.getpid()), real(p, r))
        host_lease.QUIET_OVERRIDE_ENV, keep = "MC2_TEST_UNSET", host_lease.QUIET_OVERRIDE_ENV
        with pytest.MonkeyPatch.context() as m:
            m.setattr(host_lease, "check_gate_quiet", lambda log: None)   # it asked just before the stage began
            assert not _granted(queued=time.time() - 1900)
    finally:
        host_lease._write_record, host_lease.QUIET_OVERRIDE_ENV = real, keep
    assert set(ticket_priority) == {1}                                  # it never stood before the gate's next row, which would block both


MERGES = ("import os, sys, time; sys.path.insert(0, sys.argv[1]); from scripts.smoke_lib import host_lease as h\n"
          "h.POLL_S = 0.05\n"
          "while not os.path.exists(sys.argv[2]):\n"
          "    h.acquire('merge row', timeout_s=60, log=lambda m: None); time.sleep(0.2); h.release()\n")


def test_a_lane_gets_the_card_while_merges_never_stop_coming(lease, monkeypatch):
    """Three merge rows take turns, so one of them always waits. On the old code the lane waits until they stop."""
    stop = lease.parent / "stop"
    env = dict(os.environ, MC2_IN_GATE="1", MC2_HOST_LEASE_AGE_S="3", MC2_HOST_LEASE_AGE_MIN_S="1")
    rows = [subprocess.Popen([sys.executable, "-c", MERGES, ROOT, str(stop)], env=env, **console_child.child_kwargs(redirected=True)) for _ in range(3)]
    try:
        end = time.monotonic() + 30
        while len((host_lease._read(lease.with_suffix(".queue.json")) or {}).get("tickets", [])) < 2 and time.monotonic() < end:
            time.sleep(0.05)
        monkeypatch.setattr(host_lease, "POLL_S", 0.05)
        if hasattr(host_lease, "AGE_LIMIT_S"):
            monkeypatch.setattr(host_lease, "AGE_LIMIT_S", 3.0)
            monkeypatch.setattr(host_lease, "AGE_MIN_S", 1.0)
        for _ in range(2):                                              # and again: it is not a one-time favour
            host_lease.acquire("run_smoke lane", timeout_s=40, **QUIET)
            assert all(p.poll() is None for p in rows)
            host_lease.release()
    finally:
        stop.write_text("")
        for p in rows:
            p.wait(timeout=60)


# ---------------------------------------------------------------- a damaged file

@pytest.mark.parametrize("text", ["", "{", "[]", '{"tickets": 5}', '{"tickets": [1, null, "x", {"pid": "y"}, {"priority": "z"}]}'])
def test_a_damaged_ticket_file_stops_nobody(lease, text):
    lease.with_suffix(".queue.json").write_text(text, encoding="utf-8")
    assert _granted()


def test_a_waiter_whose_ticket_was_lost_writes_itself_back_at_its_old_place(lease, other):
    host_lease._write_record(lease, {**other, "label": "run_smoke y", "since": time.time(), "slot": 0})
    seen = []

    def damage(_):
        path = lease.with_suffix(".queue.json")
        if not seen:
            path.write_text("damaged", encoding="utf-8")
            _line(lease, _ticket(other, age=10))                        # a later run has written itself back first
        seen.append([t["pid"] for t in host_lease._tickets()])
        if len(seen) == 3:
            lease.unlink()
            _line(lease)
    host_lease.acquire("run_smoke mine", queued=time.time() - 50, timeout_s=60, sleep=damage, **QUIET)
    assert seen[1] == [os.getpid(), other["pid"]]


# ---------------------------------------------------------------- history and view

def test_every_hold_has_one_row_with_waiting_time_card_time_and_whom_it_waited_for(lease, other, monkeypatch):
    monkeypatch.setattr(sys, "argv", ["tools/visual_verify/capture.py", "--install", "x"])
    host_lease._write_record(lease, {**other, "label": "nofocus soak.py", "argv": ["scripts/soak.py"], "class": "check", "id": "a", "since": time.time(), "slot": 0})
    looks = []

    def sleep(_):
        looks.append(host_lease.line_text())
        time.sleep(0.6)
        if len(looks) == 2:
            lease.unlink()
    host_lease.acquire("nofocus capture.py", sleep=sleep, timeout_s=60, **QUIET)
    time.sleep(0.3)
    host_lease.release()
    row, = _rows(lease)
    assert row["class"] == "look" and row["tool"] == "capture" and row["outcome"] is None and row["reason"]
    assert 1.1 <= row["wait_s"] < 20 and list(row["waited_behind"]) == ["check soak"] and 0.2 <= row["card_s"] < 20
    assert row["queued"] <= row["granted"] <= row["released"]
    assert "has the card: check soak" in looks[0] and "1. look capture" in looks[1] and "check soak" in looks[1].splitlines()[-1]
    assert not list((lease.parent / "ops/state/launch-open").iterdir())
    view = (lease.parent / "ops/state/LAUNCH-QUEUE.txt").read_text(encoding="utf-8")
    assert "has the card: nobody" in view and "nobody waits" in view


def test_a_wait_that_was_given_up_has_a_row_too_and_a_mere_look_has_none(lease, other):
    host_lease._write_record(lease, {**other, "label": "run_smoke y", "since": time.time(), "slot": 0})
    assert not _granted() and _rows(lease) == []
    with pytest.raises(host_lease.HostLeaseBusy):
        host_lease.acquire("run_smoke mine", timeout_s=1.2, **QUIET)
    row, = _rows(lease)
    assert row["outcome"] == "ENV:wait-limit" and row["granted"] is None and row["card_s"] is None and row["wait_s"] >= 1


def test_the_view_marks_old_checkouts_and_says_what_each_one_waits_for(lease, other):
    old = {**other, "label": "run_smoke A:/x/mc2.exe", "argv": ["scripts/run_smoke.py"], "cwd": "A:\\Games\\mc2-slot03", "priority": 1}
    host_lease._write_record(lease, {**old, "since": time.time() - 40, "slot": 0})
    _line(lease, old, _ticket(other, gate=True, priority=0, why="lane run_smoke", **{"class": "merge"}))
    text = host_lease.line_text().splitlines()
    assert "lane run_smoke, mc2-slot03 [old checkout], for 40 s" in text[1]
    assert text[2].startswith("1. merge run_smoke, slot04, waits 60 s") and text[2].endswith(": lane run_smoke")
    assert text[3].startswith("2. lane run_smoke, mc2-slot03 [old checkout], waits ?")


DIES = ("import sys, time; sys.path.insert(0, sys.argv[1]); from scripts.smoke_lib import host_lease as h, launch_queue as q\n"
        "row = q.Launch(tool='run_smoke', lane='slot08'); h.acquire('run_smoke x', own_row=True, log=lambda m: None); row.granted()\n"
        "print('held', flush=True); time.sleep(60)\n")


def _killed(lease):
    p = subprocess.Popen([sys.executable, "-c", DIES, ROOT], **console_child.child_kwargs(redirected=True, stdout=subprocess.PIPE, text=True))
    assert p.stdout.readline().strip() == "held"
    p.kill()
    p.communicate(timeout=20)
    return p.pid


@pytest.mark.parametrize("started, outcome", [(0.0, "ENV:runner-died"), (float("inf"), "ENV:machine-restart")])
def test_the_next_launch_writes_the_row_of_a_killed_run_once_and_gets_the_card(lease, monkeypatch, started, outcome):
    pid = _killed(lease)
    monkeypatch.setattr(launch_queue, "_machine_started", lambda: started)
    assert _granted()                                                   # at once: a dead holder holds nothing
    host_lease.release()
    launch_queue.close_dead()
    dead, mine = _rows(lease)
    assert dead["outcome"] == outcome and str(pid) in dead["reason"] and dead["lane"] == "slot08" and dead["granted"] and dead["released"] is None
    assert mine["outcome"] is None and not list((lease.parent / "ops/state/launch-open").iterdir())


def test_a_history_that_cannot_be_written_stops_no_run(lease, capsys):
    (lease.parent / "ops" / "state").write_text("a file where the folder should be", encoding="utf-8")
    assert _granted()
    host_lease.release()
    assert "was not written" in capsys.readouterr().err and not host_lease.holds()


def test_a_test_that_plays_the_real_host_never_writes_into_the_live_ops_folder(lease, monkeypatch):
    monkeypatch.delenv("MC2_OPS_DIR")
    monkeypatch.setattr(host_lease, "redirected", lambda: False)
    monkeypatch.setattr(launch_queue, "ops_dir", lambda: lease.parent / "ops")      # stands for the live one
    monkeypatch.setattr(host_lease, "_host_engines", lambda: [])                    # and never look at the real one
    assert _granted()
    host_lease.release()
    assert list((lease.parent / "ops").iterdir()) == []


def test_a_pc_without_the_ops_folder_gets_none_and_no_warning(lease, monkeypatch, capsys):
    monkeypatch.setenv("MC2_OPS_DIR", str(lease.parent / "not here"))
    assert _granted()
    host_lease.release()
    assert not (lease.parent / "not here").exists() and "launch-queue" not in capsys.readouterr().err


def test_a_batch_has_one_row_for_its_holder_and_its_runs_have_no_card_time(lease, monkeypatch):
    host_lease.hold("orig-gl-play", 60, timeout_s=30, log=lambda m: None)
    monkeypatch.setenv(host_lease.BATCH_ENV, "orig-gl-play")
    member = launch_queue.Launch(tool="run_smoke", at_exit=False)
    host_lease.acquire("run_smoke", own_row=True, **QUIET)
    member.granted()
    host_lease.release()
    member.end("PASS")
    host_lease.release_batch("orig-gl-play")
    end = time.monotonic() + 30
    while len(_rows(lease)) < 2 and time.monotonic() < end:
        time.sleep(0.05)
    run, batch = _rows(lease)
    assert run["batch"] == batch["batch"] == "orig-gl-play" and run["card_s"] is None and batch["tool"] == "batch" and batch["card_s"] >= 0
    assert batch["outcome"] is None                                     # released, not taken away
    text = launch_queue.summary(1)
    assert "check: 1 waits" in text


# ---------------------------------------------------------------- a hold that was taken away (12-22 03:55)

GATE = ("import sys, time; sys.path.insert(0, sys.argv[1]); from scripts.smoke_lib import host_lease as h\n"
        "h.acquire('tier1', timeout_s=30, log=lambda m: None); print('held', flush=True); sys.stdin.read(); h.release()\n")


def gate_takes_it(root=ROOT, **env):
    p = subprocess.Popen([sys.executable, "-c", GATE, root], env=dict(os.environ, MC2_IN_GATE="1", **env),
                         **console_child.child_kwargs(redirected=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))
    assert p.stdout.readline().strip() == "held"
    return p


def _held_for(lease, seconds):
    host_lease._write_record(lease, dict(host_lease._read(lease), since=time.time() - seconds, since_boot=host_lease._boot() - seconds))


def test_a_tool_whose_card_the_merge_took_is_told_so_and_leaves_the_gates_lease_alone(lease, capsys):
    host_lease.acquire("nofocus soak.py", **QUIET)
    assert host_lease.lost_lease() == ""
    _held_for(lease, 193)
    gate = gate_takes_it()
    try:
        assert "the merge took it" in host_lease.lost_lease() and str(gate.pid) in host_lease.lost_lease()
        host_lease.release()
        assert host_lease._read(lease)["pid"] == gate.pid
    finally:
        gate.communicate(timeout=20)
    assert "VOID: nofocus soak.py lost the host game lease (the merge took it" in capsys.readouterr().err
    assert [r["outcome"] for r in _rows(lease)][-1] == "ENV:lease-lost" or [r["outcome"] for r in _rows(lease)][0] == "ENV:lease-lost"
    host_lease.acquire("nofocus soak.py", **QUIET)                      # its next run starts clean
    assert host_lease.lost_lease() == ""


def test_a_merges_own_row_is_never_broken_as_a_lane(lease, monkeypatch):
    """12-21 23:51: the gate broke the lease of its window's save row (run_smoke merge-standing, cwd mc2-slot02) after 180 s."""
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    assert _granted()
    rec = dict(host_lease._read(lease), since=time.time() - 400, since_boot=host_lease._boot() - 400)
    assert not host_lease._hog(rec, time.time()) and host_lease._hog(dict(rec, merge=False), time.time())


def test_a_launch_that_lost_its_card_under_the_folder_lock_is_an_environment_red(lease, monkeypatch):
    """It was a LockOrderError: a crash of the runner, which reads as the tip's fault."""
    sys.path.insert(0, os.path.join(ROOT, "scripts"))
    import merge_gate
    host_lease.acquire("run_smoke x", **QUIET)
    lease.unlink()                                                      # an older checkout broke it: no note
    monkeypatch.setattr(host_lease, "_folders_held_here", lambda: ["A:/x"])
    with pytest.raises(host_lease.HostLeaseBusy) as busy:
        host_lease.ensure_held("nofocus run_smoke.py", log=lambda m: None)
    assert "an older checkout" in str(busy.value) and merge_gate.infra_status(4, f"[runner] ERROR: {busy.value}").startswith("INFRA (4):")


def test_a_release_through_another_import_of_the_module_is_no_loss(lease, capsys):
    sys.path.insert(0, os.path.join(ROOT, "scripts"))
    from smoke_lib import host_lease as second
    assert second is not host_lease
    assert _granted()
    second.release()
    assert host_lease.lost_lease() == ""
    host_lease.release()
    assert "VOID" not in capsys.readouterr().err and [r["outcome"] for r in _rows(lease)] == [None]


# ---------------------------------------------------------------- old checkouts on the same files

@pytest.fixture(scope="module")
def old_root(tmp_path_factory):
    root = tmp_path_factory.mktemp("old")
    tar = root / "old.tar"
    got = console_child.run_console(subprocess.run, ["git", "-C", ROOT, "archive", "-o", str(tar), OLD, "scripts/smoke_lib", "scripts/console_child.py",
                                                     "scripts/build_tokens.py"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if got.returncode:
        pytest.skip(f"{OLD[:10]} is not in this clone")
    import tarfile
    with tarfile.open(tar) as t:
        t.extractall(root, filter="data")
    return str(root)


def test_an_old_checkout_waits_for_a_new_holder_and_the_other_way_round(lease, old_root):
    script = GATE.replace("timeout_s=30", "timeout_s=60")
    host_lease.acquire("run_smoke new", **QUIET)
    p = subprocess.Popen([sys.executable, "-c", script, old_root], **console_child.child_kwargs(redirected=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))
    try:
        end = time.monotonic() + 30
        while not host_lease.waiting_ticket(p.pid) and time.monotonic() < end:
            time.sleep(0.05)
        assert "[old checkout]" in host_lease.line_text() and host_lease.holds()
        assert "id" not in host_lease.waiting_ticket(p.pid)
        host_lease.release()
        assert p.stdout.readline().strip() == "held"
        assert host_lease._read(lease)["pid"] == p.pid and not _granted()   # now the new code waits
        assert host_lease.lost_lease() == ""
    finally:
        p.communicate(timeout=30)
    assert _granted()


def test_a_new_run_learns_that_an_old_gate_took_its_card(lease, old_root):
    host_lease.acquire("nofocus soak.py", **QUIET)
    _held_for(lease, 193)
    gate = gate_takes_it(old_root)
    try:
        assert "an older checkout" in host_lease.lost_lease()
    finally:
        gate.communicate(timeout=20)


WORKER = ("import os, random, sys, time; sys.path.insert(0, sys.argv[1]); from scripts.smoke_lib import host_lease as h\n"
          "h.POLL_S = 0.05; rng = random.Random(int(sys.argv[3])); inside = os.path.join(sys.argv[2], 'inside')\n"
          "for n in range(4):\n"
          "    h.acquire('run_smoke ' + rng.choice(['a', 'perf']), timeout_s=150, log=lambda m: None)\n"
          "    mark = inside + str(os.getpid())\n"
          "    open(mark, 'x').close(); others = [f for f in os.listdir(sys.argv[2]) if f.startswith('inside')]\n"
          "    time.sleep(rng.random() * 0.1); others += [f for f in os.listdir(sys.argv[2]) if f.startswith('inside')]\n"
          "    print(' '.join(sorted(set(others))), flush=True); os.unlink(mark); h.release()\n"
          "print('end', flush=True)\n")


def test_old_and_new_runs_never_hold_the_card_together_and_kills_leave_nothing_behind(lease, old_root):
    """Ten processes, half of them old code, a third merges; three are killed at a random moment. The others all finish."""
    rng, area = random.Random(1222), lease.parent / "area"
    area.mkdir()
    procs = []
    for n in range(10):
        env = dict(os.environ, **([{"MC2_IN_GATE": "1"}, {"MC2_BOX_MERGE": "1"}, {}][n] if n < 2 else {}))
        procs.append(subprocess.Popen([sys.executable, "-c", WORKER, [ROOT, old_root][n % 2], str(area), str(n)], env=env,
                                      **console_child.child_kwargs(redirected=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)))
    killed = {}
    time.sleep(2)
    for n in (4, 5, 8):
        time.sleep(rng.random())
        procs[n].kill()
        killed[f"inside{procs[n].pid}"] = n
    try:
        for n, p in enumerate(procs):
            out, err = p.communicate(timeout=180)
            for ln in out.splitlines():
                assert ln == "end" or [f for f in ln.split() if f not in killed] in ([f"inside{p.pid}"], []), (n, ln)
            assert n in killed.values() or out.splitlines()[-1] == "end", (n, err[-2000:])
    finally:
        for p in procs:
            if p.poll() is None:
                p.kill()
    assert _granted()
    host_lease.release()
    assert host_lease._tickets() == [] and not lease.exists()


def test_the_command_that_shows_the_line(lease):
    out = subprocess.run([sys.executable, os.path.join(ROOT, "scripts", "smoke_lib", "host_lease.py"), "line"], text=True, stdout=subprocess.PIPE,
                         **{k: v for k, v in console_child.child_kwargs(redirected=True).items() if k != "stdout"})
    assert out.returncode == 0 and "has the card: nobody" in out.stdout and "nobody waits" in out.stdout


# ---------------------------------------------------------------- second reader, 12-22

def _own_tickets(monkeypatch, field):
    """What this process writes into `field` of its own ticket."""
    seen, real = [], host_lease._write_record
    monkeypatch.setattr(host_lease, "_write_record", lambda p, r: (seen.extend(
        t[field] for t in r.get("tickets", []) if t["pid"] == os.getpid()), real(p, r)))
    return seen


def test_a_waiter_that_stopped_looking_holds_nobody_up(lease, other):
    """Its process lives (suspended, or stuck in a write to a pipe nobody reads): its ticket stood first and no game on the PC could start."""
    now = time.time()
    _line(lease, _ticket(other, age=400, gate=True, priority=0, polled=now - 20))
    assert not _granted()                                               # slow is not stuck
    _line(lease, _ticket(other, age=400, gate=True, priority=0, polled=now - 200))
    assert _granted()


@pytest.mark.parametrize("junk", [b"\0" * 280, b""], ids=["zeros", "empty"])
def test_a_card_record_that_a_crash_of_the_pc_left_unreadable_does_not_block_the_card_for_ever(lease, junk):
    lease.write_bytes(junk)
    assert not _granted()                                               # somebody may be half way through writing it
    os.utime(lease, (time.time() - 300, time.time() - 300))
    assert _granted()


def test_a_card_record_that_only_cannot_be_opened_is_never_removed(lease, other, monkeypatch):
    host_lease._write_record(lease, {**other, "label": "run_smoke y", "since": time.time() - 300, "slot": 0})
    os.utime(lease, (time.time() - 300, time.time() - 300))
    real = type(lease).read_bytes

    def denied(self):
        if self == lease:
            raise PermissionError(13, "in use")
        return real(self)
    with monkeypatch.context() as m:
        m.setattr(type(lease), "read_bytes", denied)
        assert not _granted()
    assert host_lease._read(lease)["pid"] == other["pid"]


def test_a_lane_past_its_age_limit_does_not_stand_before_a_merge_whose_reservation_stops_it(lease, other, monkeypatch):
    """Neither could start until the reservation or the lane's patience ran out."""
    host_lease._write_record(host_lease.reserve_path(), {**other, "label": "profile-4k", "merge": True, "expires": time.time() + 300})
    _line(lease, _ticket(other, gate=True, priority=0))
    seen = _own_tickets(monkeypatch, "priority")
    assert not _granted(queued=time.time() - 1900) and set(seen) == {1}


def test_a_merge_behind_a_lane_whose_turn_it_is_still_breaks_the_lease_of_a_third_run(lease, other, monkeypatch):
    host_lease._write_record(lease, {**other, "label": "nofocus soak.py", "since": time.time() - host_lease.HOG_S - 60, "slot": 0, "id": "h"})
    _line(lease, _ticket(other, age=1900, priority=host_lease.TURN))
    monkeypatch.setenv("MC2_IN_GATE", "1")
    assert not _granted() and not lease.exists()                        # the lane plays now, not after the third run


def test_a_lane_that_got_its_turn_keeps_the_card_for_the_run_it_waited_for(lease, other):
    _line(lease, _ticket(other, age=100, gate=True, priority=0))
    assert _granted(queued=time.time() - 1900)
    mine = host_lease._read(lease)["id"]
    host_lease.ensure_held("nofocus soak.py", log=lambda m: None)
    assert host_lease._read(lease)["id"] == mine


def test_a_run_that_gave_up_and_asks_again_keeps_the_time_of_its_first_request(lease, other, monkeypatch):
    """profile_4k asks for 285 s at a time and nobody has a turn before 300 s: it got none for as long as merges kept coming."""
    host_lease._write_record(lease, {**other, "label": "run_smoke y", "since": time.time(), "slot": 0})
    queued, times = _own_tickets(monkeypatch, "queued"), []
    for label in ("profile-4k", "profile-4k", "something else"):
        with pytest.raises(host_lease.HostLeaseBusy):
            host_lease.acquire(label, timeout_s=0.3, **QUIET)
        times.append(set(queued))
        queued.clear()
    assert len(times[0]) == 1 and times[0] == times[1] and times[2] != times[0]


def test_no_message_is_printed_with_the_queue_lock_in_hand(lease):
    """A print into a pipe that nobody reads blocks for ever. With the lock in hand it stopped every launch on the PC, not only its own."""
    host_lease._write_record(lease, {"pid": 2 ** 30, "created": 1, "label": "run_smoke of a dead process", "since": time.time() - 9, "slot": 0, "id": "h"})
    said = []

    def log(message):
        with lease.with_suffix(".queue.lock").open("a+b") as fh, host_lease.host_os.file_lock(fh, bound_s=0.2):
            said.append(message)
    host_lease.acquire("run_smoke mine", scan=lambda: [], log=log)
    assert host_lease.holds() and any("dead holder" in m for m in said)


def test_a_clock_that_was_set_back_stops_no_turn(lease, other):
    now = time.time()
    host_lease._write_record(host_lease.turn_path(), {"at": now + 7200})
    merge, mine = _ticket(other, gate=True, priority=0), _ticket(other, age=1900)
    assert host_lease._has_turn(mine, [merge, mine], now)


def test_a_merge_stands_in_the_line_while_a_timing_run_plays(lease, other, monkeypatch, tmp_path):
    """It waited for the quiet lease outside the line: no lane saw it, and the lanes in the line went first when the timing run ended."""
    now = time.time()
    monkeypatch.setenv("MC2_QUIET_LEASE_PATH", str(tmp_path / "quiet.json"))
    (tmp_path / "quiet.json").write_text(json.dumps({"id": "q", "pid": other["pid"], "tag": "4k", "acquired": now, "expires": now + 99, "deadline": now + 99}))
    host_lease._write_record(lease, {**other, "label": "profile-4k XTX timing", "exclusive": True, "since": now, "slot": 0})
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    gate = _own_tickets(monkeypatch, "gate")
    with pytest.raises(host_lease.HostLeaseBusy, match="held by profile-4k"):
        host_lease.acquire("save row", timeout_s=0.3, **QUIET)
    assert gate and all(gate)


# ---------------------------------------------------------------- a batch that ended under a run, and the exit code

def _in_batch(monkeypatch):
    host_lease.hold("lane-chain", 60, timeout_s=30, log=lambda m: None)
    monkeypatch.setenv(host_lease.BATCH_ENV, "lane-chain")
    host_lease.ensure_held("nofocus run_smoke.py", log=lambda m: None)
    assert host_lease.lost_lease() == ""


def test_a_run_inside_a_batch_learns_that_the_batch_ended_under_it(lease, monkeypatch):
    """At its limit a batch gives the card to the next run while a member's game plays on, and that member reported PASS."""
    _in_batch(monkeypatch)
    host_lease.release_batch("lane-chain")
    assert "lane-chain" in host_lease.lost_lease()
    host_lease.release()
    assert host_lease.lost_lease() == ""


def test_a_batch_that_ended_before_the_launch_is_an_environment_red_not_a_crash(lease, monkeypatch):
    _in_batch(monkeypatch)
    host_lease.release_batch("lane-chain")
    monkeypatch.setattr(host_lease, "_folders_held_here", lambda: ["A:/x"])
    with pytest.raises(host_lease.HostLeaseBusy, match="host game lease"):
        host_lease.ensure_held("nofocus run_smoke.py", log=lambda m: None)


def test_the_holder_of_a_batch_outlives_a_heartbeat_that_cannot_be_written(lease, monkeypatch):
    """A disk that was full for one moment ended the batch, and the card went to somebody else beside the member's game."""
    monkeypatch.setattr(host_lease, "HEARTBEAT_INTERVAL_S", 0.0)
    real, beats = host_lease._write_record, []

    def write(path, rec):
        if path == lease and (host_lease._read(lease) or {}).get("batch"):
            beats.append(1)
            if len(beats) == 1:
                raise OSError(28, "No space left on device")
        real(path, rec)
    monkeypatch.setattr(host_lease, "_write_record", write)

    def sleep(_):
        if len(beats) >= 2:
            host_lease.release_batch("t")
    assert host_lease.holder_loop("t", 30, sleep=sleep, log=lambda m: None, timeout_s=5) == 0
    assert len(beats) >= 2


TOOL = ("import sys; sys.path.insert(0, sys.argv[1]); from scripts.smoke_lib import nofocus, host_lease as h\n"
        "h.ensure_held('nofocus soak.py', log=lambda m: None)\n"
        "print('held', flush=True); sys.stdin.readline(); sys.exit(int(sys.argv[2]))\n")


@pytest.mark.parametrize("taken, rc, off, want", [(True, 0, "", 8), (True, 1, "", 8), (False, 0, "", 0), (False, 1, "", 1), (True, 0, "checks", 0)])
def test_no_tool_ends_as_a_pass_when_the_card_was_taken_from_its_game(lease, taken, rc, off, want):
    """Some thirty tools start games; all but run_smoke printed VOID and kept their exit code."""
    sys.path.insert(0, os.path.join(ROOT, "scripts"))
    import merge_gate
    if off:
        (lease.parent / "ops" / "LAUNCH-QUEUE-OFF").write_text(off, encoding="utf-8")
    p = subprocess.Popen([sys.executable, "-c", TOOL, ROOT, str(rc)], **console_child.child_kwargs(
        redirected=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True))
    gate = None
    try:
        assert p.stdout.readline().strip() == "held"
        if taken:
            _held_for(lease, 193)
            gate = gate_takes_it()
        _, err = p.communicate("\n", timeout=30)
    finally:
        if gate:
            gate.communicate(timeout=20)
    assert p.returncode == want, err
    if want == 8:
        assert merge_gate.infra_status(8, err) == "INFRA (8): [runner] VOID: "


def test_a_tool_that_lost_the_card_after_its_game_had_ended_keeps_its_verdict():
    """It still holds the card while it compares pictures, and the merge takes it then: its game played alone."""
    now = host_lease._boot()
    held, note = {"launched": now - 100}, {**host_lease._stamp("at"), "why": "x", "game": False}
    assert not host_lease._beside(held, note) and not host_lease._beside(held, {k: note[k] for k in ("at", "game")})     # the note of an older checkout
    assert host_lease._beside(held, dict(note, game=True)) and host_lease._beside(held, dict(note, game=None))
    assert host_lease._beside(held, None)                               # an older checkout leaves no word
    assert host_lease._beside({"launched": now - 1}, note)              # the game was just being started
    assert not host_lease._beside({"launched": False}, dict(note, game=True))  # it never started one
    assert host_lease._beside({"launched": None}, None)                 # nobody knows: a tool that takes the card itself and starts something else


def test_two_runs_that_start_a_new_history_file_at_once_lose_nothing(lease, monkeypatch):
    path = lease.parent / "ops" / "state" / "launch-history.jsonl"
    path.parent.mkdir()
    monkeypatch.setattr(launch_queue, "HISTORY_MAX", 10)
    monkeypatch.setattr(launch_queue.time, "strftime", lambda *a: "20261222-060000")
    for n in range(3):
        launch_queue.record({"id": str(n), "reason": "long enough"})
    kept = [json.loads(ln)["id"] for f in path.parent.glob("launch-history*.jsonl") for ln in f.read_text(encoding="utf-8").splitlines()]
    assert sorted(kept) == ["0", "1", "2"]

    def gone(a, b):
        raise FileNotFoundError(2, "the other run was faster")
    monkeypatch.setattr(launch_queue.os, "replace", gone)
    monkeypatch.setattr(launch_queue.os, "rename", gone)
    launch_queue.record({"id": "3"})
    assert '"3"' in path.read_text(encoding="utf-8")


# ---------------------------------------------------------------- the card goes back when the last game has ended (12-23)

class Ended:
    def __init__(self, rc=0):
        self.rc = rc

    def poll(self):
        return self.rc


def _group(other, tag="lane-slot04-7", age=10.0):
    now = time.time()
    host_lease._write_record(host_lease.slot_path(0), {**other, "label": f"batch {tag}", "batch": tag, "since": now - age, "heartbeat": now, "slot": 0, "id": "b1"})
    return tag


def test_a_tool_gives_the_card_back_while_it_still_has_pictures_to_compare(lease):
    host_lease.ensure_held("nofocus run_frame_sequence.py", log=lambda m: None)
    assert not host_lease.game_over(Ended(None)) and host_lease.holds()      # the game still runs
    assert host_lease.game_over(Ended(), log=lambda m: None) and not host_lease.holds()
    assert [r["outcome"] for r in _rows(lease)] == [None]                     # an ordinary end, no lost card
    assert not host_lease.game_over(Ended()) and host_lease.lost_lease() == ""
    host_lease.ensure_held("nofocus run_frame_sequence.py", log=lambda m: None)   # a second game after all: it asks again
    assert host_lease.holds()


def test_a_merge_row_keeps_the_card_to_its_end(lease, monkeypatch):
    host_lease.ensure_held("nofocus run_frame_sequence.py", log=lambda m: None)
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    assert not host_lease.game_over(Ended()) and host_lease.holds()
    monkeypatch.delenv("MC2_BOX_MERGE")
    assert host_lease.game_over(Ended(), log=lambda m: None)


def test_a_card_that_was_taken_away_is_still_reported(lease, other, monkeypatch):
    host_lease.ensure_held("nofocus run_visual_capture.py", log=lambda m: None)
    host_lease._write_record(host_lease.slot_path(0), {**other, "label": "merge-gate", "since": time.time(), "slot": 0, "id": "m1"})
    assert not host_lease.game_over(Ended())
    assert host_lease.lost_lease()
    host_lease.release()
    assert host_lease._process_state().pop("void", "")


@pytest.mark.parametrize("tag, last, age, given", [("lane-slot04-7", True, 10, True), ("lane-slot04-7", False, 10, False), ("lane-slot04-7", False, 130, True),
                                                   ("merge-gate-7", True, 500, False), ("by-hand", True, 500, False)])
def test_a_group_ends_with_its_last_game_or_when_it_may_start_no_other(lease, other, monkeypatch, tag, last, age, given):
    monkeypatch.setenv(host_lease.BATCH_ENV, _group(other, tag, age))
    if last:
        monkeypatch.setenv(host_lease.LAST_GAME_ENV, tag)
    host_lease.ensure_held("nofocus run_visual_capture.py", log=lambda m: None)
    assert host_lease.game_over(Ended(), log=lambda m: None) is given
    assert host_lease.slot_path(0).exists() is not given
    if given:
        host_lease.release()
        assert host_lease.lost_lease() == "" and not host_lease._process_state().get("void")


def test_a_wrong_last_game_only_costs_the_place_in_the_line(lease, other, monkeypatch):
    tag = _group(other)
    monkeypatch.setenv(host_lease.BATCH_ENV, tag)
    monkeypatch.setenv(host_lease.LAST_GAME_ENV, tag)
    host_lease.ensure_held("nofocus x.py", log=lambda m: None)
    assert host_lease.game_over(Ended(), log=lambda m: None)
    host_lease.ensure_held("nofocus x.py", log=lambda m: None)
    assert host_lease._read(host_lease.slot_path(0))["pid"] == os.getpid()


# ---------------------------------------------------------------- one game run is the proof (owner 12-23 21:43)

@pytest.fixture()
def budget(lease, monkeypatch, tmp_path):
    """The counter of the live bundle, faked: it writes down what it is asked and answers with the exit code and text in answer.txt."""
    tool = tmp_path / "orch" / "b1" / "tools" / "ops" / "run_budget.py"
    tool.parent.mkdir(parents=True)
    (tmp_path / "orch" / "CURRENT").write_text("b1\n")
    tool.write_text("import sys, pathlib\nd = pathlib.Path(__file__).parent\nwith (d / 'asked.txt').open('a') as f:\n    f.write(' '.join(sys.argv[1:]) + '\\n')\n"
                    "code, _, text = (d / 'answer.txt').read_text().partition(' ')\nprint(text)\nsys.exit(int(code))\n")
    monkeypatch.setenv(launch_queue.ORCH_ENV, str(tmp_path / "orch"))
    monkeypatch.setenv(launch_queue.COUNTED_ENV, "")
    monkeypatch.setattr(launch_queue, "_counted", {"yes": False, "starts": 0})

    def answer(text):
        (tool.parent / "answer.txt").write_text(text)
        return tool.parent / "asked.txt"
    return answer


def test_a_refused_run_gets_no_card_and_joins_no_line(lease, budget):
    asked = budget("3 RUN REFUSED: it had its game run")
    with pytest.raises(launch_queue.RunRefused, match="RUN REFUSED") as refused:
        host_lease.acquire("run_visual_capture x", wait=False, **QUIET)
    assert refused.value.rc == host_lease.QUIET_RC and not host_lease.holds() and not (host_lease._read(host_lease.queue_path()) or {}).get("tickets")
    assert [(r["outcome"], r["granted"]) for r in _rows(lease)] == [("NOT-RUN", None)]
    assert f"--pid {os.getpid()}" in asked.read_text()


def test_a_tool_asks_once_and_a_batch_or_its_child_never(lease, budget, monkeypatch):
    asked = budget("0 ")
    assert _granted(label="batch lane-x")
    host_lease.release()
    assert not asked.exists()
    assert _granted() and _granted()
    host_lease.release()
    assert len(asked.read_text().splitlines()) == 1
    monkeypatch.setitem(launch_queue._counted, "yes", False)          # the child of a counted tool
    monkeypatch.setenv(launch_queue.COUNTED_ENV, str(os.getppid()))
    launch_queue.refuse_extra()
    assert len(asked.read_text().splitlines()) == 1
    monkeypatch.setenv(launch_queue.COUNTED_ENV, "4")                 # a number that is no parent of this process
    launch_queue.refuse_extra()
    assert len(asked.read_text().splitlines()) == 2


def test_a_headless_game_asks_too_and_a_long_series_in_one_tool_asks_again(lease, budget):
    from scripts.smoke_lib import nofocus
    asked = budget("0 ")
    for _ in range(launch_queue.STARTS_PER_RUN + 1):
        nofocus._hold_host_lease(["D:/x/mc2.exe", "--headless"], {})
    assert len(asked.read_text().splitlines()) == 2


@pytest.mark.parametrize("answer", ["1 Traceback", "9 ", "3 "])
def test_a_broken_counter_never_stops_a_game(lease, budget, answer):
    budget(answer)
    assert _granted()


def test_a_row_knows_the_start_of_its_own_game_and_a_game_without_a_line_is_0(lease, tmp_path):
    for n, (text, noted) in enumerate([("frame 1", None), ("", None), ("frame 1", 7.0)]):
        row = launch_queue.Launch(at_exit=False)
        row.granted()
        with open(tmp_path / f"{n}.log", "w") as log:
            launch_queue.game_started(log)
            log.write(text)
        if noted:
            row.note(game_start=noted)
        row.end("FAIL")
    first, *others = [r["game_start"] for r in _rows(lease)]
    assert first > 7 and others == [0, 7.0]


def test_no_live_bundle_no_question(lease, budget, monkeypatch, tmp_path):
    budget("3 RUN REFUSED")
    with monkeypatch.context() as gate:
        gate.setenv("MC2_IN_GATE", "1")
        launch_queue.refuse_extra()
    monkeypatch.setenv(launch_queue.ORCH_ENV, str(tmp_path / "nothing"))
    assert _granted()


def test_pc_run_asks_for_whole_programs_without_taking_the_game_run(lease, budget):
    asked = budget("3 RUN REFUSED (pc_run unit)")
    with pytest.raises(launch_queue.RunRefused):
        launch_queue.refuse_extra(rows=["build", "unit"], root="E:/out/abc")
    assert "--root E:/out/abc --rows build unit" in asked.read_text() and launch_queue.refuse_extra(rows=[]) is None and len(asked.read_text().splitlines()) == 1 and not launch_queue._counted["yes"] and _rows(lease) == []
