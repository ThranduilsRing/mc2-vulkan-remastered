"""dispatch: slot + READY brief -> launch/wake decisions. Nothing here starts a process, claims a real slot or touches the real ops dir."""
import os
from datetime import datetime
import sys

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "ops"))
import dispatch as dp  # noqa: E402

NOW = datetime(2027, 1, 15, 12, 0).timestamp()   # local noon: the day WIP limits (night is 22:00-08:00)
STATUS = """integration ref: origin/main (merged = ancestor of it)
slot    branch                                      clean  claimed  merged free  claim
slot01  claude/cw-dispatch-1212                     True   True     True   no    claude/cw-dispatch-1212 (0m)
slot02  claude/perf-51                              True   False    False  no    STALE: no activity for 12h02m
slot03  (detached)                                  True   False    True   yes
slot04  claude/ui-stretch-1212                      True   True     False  no    claude/ui-stretch-1212 (57m)
slot05  (detached)                                  True   False    True   yes
slot06  claude/rules-vanilla-rel014                 True   False    False  no
slot07  claude/tcache-ship-1212                     True   True     False  no    claude/tcache-ship-1212 (1h03m)
slot11  RETIRING (detached)                         True   False    True   no
"""


def slots(free=("slot03", "slot05"), busy=("slot01", "slot04", "slot06"), stale=("slot02",)):
    return ([{"slot": s, "free": True, "retiring": False, "stale": False} for s in free]
            + [{"slot": s, "free": False, "retiring": False, "stale": False} for s in busy]
            + [{"slot": s, "free": False, "retiring": False, "stale": True} for s in stale]
            + [{"slot": "slot11", "free": False, "retiring": True, "stale": False}])


def brief(ops, name, status="READY", cls="impl", extra="", branch="claude/x"):
    d = ops / "queue" / "ready"
    d.mkdir(parents=True, exist_ok=True)
    (d / f"{name}.md").write_text(f"status: {status}\nclass: {cls}\nbranch: {branch}\n{extra}\nDo the work.\n", encoding="utf-8")


NOON = datetime(2026, 12, 15, 12, 0).timestamp()
MIDNIGHT = datetime(2026, 12, 15, 23, 30).timestamp()


def decide(ops, sl=None, blocked=False, inventory=0, refused=False, alive=lambda p: True, now=NOON):
    q = dp.Q(ops)
    return dp.decide(dp.read_queue(q, q.ready), dp.read_queue(q, q.running), slots() if sl is None else sl, blocked, inventory, refused, alive, now=now)


def test_parse_slots_reads_the_real_lane_slot_table():
    rows = {r["slot"]: r for r in dp.parse_slots(STATUS)}
    assert [s for s, r in rows.items() if r["free"]] == ["slot03", "slot05"]
    assert rows["slot02"]["stale"] and rows["slot11"]["retiring"] and not rows["slot11"]["free"]


def test_launches_lowest_prefix_ready_brief_when_slot_free(tmp_path):
    brief(tmp_path, "20-late")
    brief(tmp_path, "05-head")
    d = decide(tmp_path)
    assert d["action"] == "launch" and d["brief"]["name"] == "05-head" and d["free"] == ["slot03", "slot05"]


def test_never_launches_look_awaiting_draft_or_unready(tmp_path):
    brief(tmp_path, "01-look", cls="look")
    brief(tmp_path, "02-owner", extra="look: yes")
    brief(tmp_path, "03-await", status="AWAIT-OWNER")
    brief(tmp_path, "04-draft", status="DRAFT")
    brief(tmp_path, "05-nobranch", branch="")
    d = decide(tmp_path)
    assert d["action"] == "idle" and len(d["skipped"]) == 5


def test_no_free_slot_or_cap_or_unreadable(tmp_path):
    brief(tmp_path, "01-a")
    assert decide(tmp_path, sl=slots(free=()))["why"] == "no free slot"
    six = slots(free=("slot03",), busy=("a", "b", "c", "d", "e", "f"), stale=())
    assert "cap 6" in decide(tmp_path, sl=six)["why"]
    assert decide(tmp_path, sl=[])["action"] == "idle"
    assert dp.decide([], [], None, False, 0, False)["why"] == "lane_slot status unreadable"


def test_stale_slots_do_not_count_toward_the_cap(tmp_path):
    brief(tmp_path, "01-a")
    sl = slots(free=("slot03",), busy=("a", "b", "c", "d", "e"), stale=("z",))   # 5 live busy + 1 stale = still room
    assert decide(tmp_path, sl=sl)["action"] == "idle"   # 5 impl lanes busy is over the impl+flex limit of 4
    sl = slots(free=("slot03",), busy=("a", "b"), stale=("z",))
    assert decide(tmp_path, sl=sl)["action"] == "launch"


def test_wip_limits_unaccounted_busy_slots_count_as_impl(tmp_path):
    brief(tmp_path, "01-impl")
    brief(tmp_path, "02-integ", cls="integration")
    sl = slots(free=("slot03",), busy=("a", "b", "c", "d"), stale=())   # orchestrator runs 4 impl: under the day impl limit 5
    assert decide(tmp_path, sl=sl)["brief"]["name"] == "01-impl"
    sl = slots(free=("slot03",), busy=("a", "b", "c", "d", "e"), stale=())   # 5 lanes + the merge's place = day cap 6: nothing launches
    d = decide(tmp_path, sl=sl)
    assert d["action"] == "idle" and any("cap 6" in x for x in d["skipped"])
    d = decide(tmp_path, sl=sl, now=MIDNIGHT)   # night: impl 5 < 6 and 6 < cap 7
    assert d["brief"]["name"] == "01-impl"
    sl = slots(free=("slot03",), busy=("a", "b", "c", "d", "e", "f"), stale=())
    assert decide(tmp_path, sl=sl, now=MIDNIGHT)["action"] == "idle"   # night: 6 lanes + the merge = cap 7


def test_running_integration_blocks_a_second_integration_but_dead_pid_does_not(tmp_path):
    brief(tmp_path, "02-integ", cls="integration")
    run = tmp_path / "queue" / "running"
    run.mkdir(parents=True)
    (run / "01-merge.md").write_text("class: integration\nslot: slot01\npid: 4242\n\nx\n", encoding="utf-8")
    sl = slots(free=("slot03",), busy=("slot01",), stale=())
    assert decide(tmp_path, sl=sl, alive=lambda p: True)["action"] == "idle"
    assert decide(tmp_path, sl=sl, alive=lambda p: False)["action"] == "launch"


def test_main_red_holds_impl_but_merge_inventory_never_holds_a_launch(tmp_path):
    brief(tmp_path, "01-impl")
    brief(tmp_path, "02-urgent", cls="urgent")
    assert decide(tmp_path, blocked=True)["brief"]["name"] == "02-urgent"
    d = decide(tmp_path, inventory=40)   # owner 12-17 14:05: 16+ tips waiting no longer stops impl lanes; the count is a note in `why`
    assert d["brief"]["name"] == "01-impl" and "40 tip(s) wait to merge" in d["why"]
    brief(tmp_path, "03-flex", cls="flex")
    assert decide(tmp_path, inventory=14)["brief"]["name"] == "01-impl"


def test_refused_file_stops_everything(tmp_path):
    brief(tmp_path, "01-a")
    assert "REFUSED" in decide(tmp_path, refused=True)["why"]


def test_dry_run_only_logs(tmp_path):
    brief(tmp_path, "01-a")
    ok, txt = dp.step(tmp_path, "dry", NOW, slots(), False, claim=lambda b: (_ for _ in ()).throw(AssertionError("claimed")))
    assert ok and "would launch 01-a" in txt
    assert (tmp_path / "queue" / "ready" / "01-a.md").exists() and not (tmp_path / "state" / "DISPATCH-WAKE.md").exists()
    assert "DISPATCH DRY-RUN would launch 01-a" in (tmp_path / "W135-queue.txt").read_text()


def test_wake_writes_file_once_and_clears_it_when_no_longer_needed(tmp_path):
    brief(tmp_path, "01-a")
    ok, txt = dp.step(tmp_path, "wake", NOW, slots(), False)
    wake = tmp_path / "state" / "DISPATCH-WAKE.md"
    assert ok and wake.read_text().startswith("!SLOT FREE + READY: ") and "01-a.md" in wake.read_text()
    assert dp.step(tmp_path, "wake", NOW + 300, slots(), False) == (None, "")   # same brief: no second W135 line
    assert (tmp_path / "W135-queue.txt").read_text().count("DISPATCH WAKE") == 1
    dp.step(tmp_path, "wake", NOW + 600, slots(free=()), False)
    assert not wake.exists()


def test_auto_wakes_without_a_cli_login_and_launches_with_one(tmp_path):
    brief(tmp_path, "01-a")
    ok, txt = dp.step(tmp_path, "auto", NOW, slots(), False, logged_in=lambda: False, claim=lambda b: (_ for _ in ()).throw(AssertionError("claimed")), trigger=lambda: (False, "no schtasks in tests"))
    assert txt.startswith("wake")
    slot = tmp_path / "slot03"
    calls = []
    ok, txt = dp.step(tmp_path, "auto", NOW + 1, slots(), False, logged_in=lambda: True, claim=lambda b: (True, str(slot)),
                      start=lambda argv, cwd, log: calls.append((argv, cwd)) or 777)
    assert ok and "pid 777" in txt
    argv, cwd = calls[0]
    assert argv[1:6] == ["-p", "--model", "sonnet", "--permission-mode", "auto"] and cwd == str(slot)
    assert "queue/running/01-a.md" in argv[-1]
    assert "HAND-BACK" in argv[-1] and "merge-queue.txt" in argv[-1] and "merge_queue.py ready" in argv[-1] and " 01-a`" in argv[-1]   # lanes 11/84/90 exited with no READY line
    for must in ("never push", "STEP 0", "--kind NO-OP", "detached_job.py", "DON'T use Bash run_in_background"):
        assert must in argv[-1], must
    assert "echo \"READY" not in argv[-1]
    r = (tmp_path / "queue" / "running" / "01-a.md").read_text()
    assert r.startswith("slot: slot03\npid: 777\n") and not (tmp_path / "queue" / "ready" / "01-a.md").exists()
    assert "DISPATCH LAUNCHED 01-a slot slot03 pid 777" in (tmp_path / "W135-queue.txt").read_text()


def test_failed_claim_or_start_writes_refused_and_keeps_the_brief_ready(tmp_path):
    brief(tmp_path, "01-a")
    ok, txt = dp.step(tmp_path, "launch", NOW, slots(), False, claim=lambda b: (False, "nope"))
    assert ok is False and (tmp_path / "state" / "DISPATCH-REFUSED").exists() and (tmp_path / "queue" / "ready" / "01-a.md").exists()
    (tmp_path / "state" / "DISPATCH-REFUSED").unlink()

    def boom(argv, cwd, log):
        raise OSError("denied")
    ok, txt = dp.step(tmp_path, "launch", NOW, slots(), False, claim=lambda b: (True, str(tmp_path / "slot03")), start=boom)
    assert ok is False and (tmp_path / "queue" / "ready" / "01-a.md").exists() and (tmp_path / "state" / "DISPATCH-REFUSED").exists()
    ok, txt = dp.step(tmp_path, "launch", NOW, slots(), False)   # a refusal is final until the file is removed, and said once
    assert ok and "DISPATCH-REFUSED" in txt and dp.step(tmp_path, "launch", NOW, slots(), False) == (None, "")


def test_off_mode_does_nothing_and_cli_started_finish_move_briefs(tmp_path, monkeypatch):
    brief(tmp_path, "01-a")
    assert dp.step(tmp_path, "0", NOW, slots(), False) == (None, "")
    assert dp.main(["--ops-dir", str(tmp_path), "started", "01-a", "--slot", "slot03"]) == 0
    assert (tmp_path / "queue" / "running" / "01-a.md").read_text().startswith("slot: slot03\npid: manual\n")
    assert dp.main(["--ops-dir", str(tmp_path), "finish", "01-a"]) == 0
    assert (tmp_path / "queue" / "done" / "01-a.md").exists() and not (tmp_path / "queue" / "running" / "01-a.md").exists()


def test_finish_matches_the_file_name_and_a_second_finish_is_a_clean_noop(tmp_path, capsys):
    brief(tmp_path, "01-a")
    assert dp.main(["--ops-dir", str(tmp_path), "started", "01-a", "--slot", "slot03"]) == 0
    run_path = tmp_path / "queue" / "running" / "01-a.md"
    assert dp.main(["--ops-dir", str(tmp_path), "finish", str(run_path)]) == 0   # a full path works: matched by Path(brief).name
    assert "FINISHED 01-a" in capsys.readouterr().out
    assert dp.main(["--ops-dir", str(tmp_path), "finish", str(run_path)]) == 0
    assert "ALREADY-FINISHED" in capsys.readouterr().out
    assert dp.main(["--ops-dir", str(tmp_path), "finish", "nope"]) == 1


def test_class_limits_table_drives_the_wip_limits():
    assert dp.LIMITS == {"impl": 5, "integration": 1, "urgent": 1, "flex": 1} and set(dp.CLASS_LIMITS) == set(dp.LIMITS)
    assert all(v["claim_s"] > 0 for v in dp.CLASS_LIMITS.values())


def test_watchdog_act_dispatch_reuses_its_slot_reading_and_honours_the_switch(tmp_path, monkeypatch):
    sys.path.insert(0, os.path.join(ROOT, "scripts"))
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import watchdog as wd  # noqa: PLC0415
    seen = []
    full = {"branch": "(detached)", "claim": "", "clean": True, "merged": True}
    rd = {"slots": {"slots": [{"slot": "slot03", "free": True, "stale": False, **full}, {"slot": "slot11", "free": False, "stale": False, "retiring": True, **full}]}}
    step = lambda ops, mode, now, slots: seen.append((mode, slots)) or (True, "wake: x")   # noqa: E731
    monkeypatch.delenv("MC2_CW_DISPATCH", raising=False)
    assert wd.act_dispatch(wd.Paths(tmp_path), NOW, rd, step) == (True, "wake: x")
    assert seen[0][0] == "auto" and seen[0][1][0] == {"slot": "slot03", "free": True, "stale": False, "retiring": False, **full} and seen[0][1][1]["retiring"]
    wd.act_dispatch(wd.Paths(tmp_path), NOW, {"slots": {"slots": [{"slot": "slot03", "free": False, "stale": False}]}}, step)
    assert seen[-1][1] is None   # a row without branch/claim (12-17 18:50 overcount) is never handed over: the dispatcher reads lane_slot itself
    del seen[1:]
    monkeypatch.setenv("MC2_CW_DISPATCH", "0")
    assert wd.act_dispatch(wd.Paths(tmp_path), NOW, rd, step) == (None, "") and len(seen) == 1
    monkeypatch.setenv("MC2_CW_DISPATCH", "dry")
    ok, txt = wd.act_dispatch(wd.Paths(tmp_path), NOW, rd, lambda *a, **k: 1 / 0)   # a dispatcher fault never stops the watchdog
    assert ok is False and "dispatch failed" in txt


def test_empty_slot_reading_falls_back_to_the_dispatchers_own_read_and_idle_reasons_are_logged_once(tmp_path, monkeypatch):
    sys.path.insert(0, os.path.join(ROOT, "scripts"))
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import watchdog as wd  # noqa: PLC0415
    seen = []
    step = lambda ops, mode, now, slots: seen.append(slots) or (None, "")   # noqa: E731
    monkeypatch.delenv("MC2_CW_DISPATCH", raising=False)
    wd.act_dispatch(wd.Paths(tmp_path), NOW, {"slots": {"slots": None, "err": "boom"}}, step)
    wd.act_dispatch(wd.Paths(tmp_path), NOW, {}, step)
    assert seen == [None, None]                                   # [] would have meant "no slot free" and stalled silently
    brief(tmp_path, "01-a")
    no_slot = [{"slot": "slot01", "free": False, "retiring": False, "stale": False}]
    ok, txt = dp.step(tmp_path, "dry", NOW, no_slot, False)
    assert ok and txt == "skipped: no free slot"
    assert dp.step(tmp_path, "dry", NOW, no_slot, False) == (None, "")   # same reason: no repeat line
    assert (tmp_path / "W135-queue.txt").read_text().count("DISPATCH SKIPPED: no free slot") == 1
    brief(tmp_path, "02-b", status="AWAIT-OWNER")
    (tmp_path / "queue" / "ready" / "01-a.md").unlink()
    assert dp.step(tmp_path, "dry", NOW, slots(), False) == (None, "")   # only non-READY briefs: normal, silent


def test_wip_limit_hold_is_reported(tmp_path):
    brief(tmp_path, "01-a")
    ok, txt = dp.step(tmp_path, "dry", NOW, slots(free=("slot03",), busy=("slot01", "slot04", "slot06", "slot07", "slot08")), False, alive=lambda p: True)
    assert ok and ("WIP limit" in txt or "cap" in txt)


def _refs(local=False, remote=False):
    def r(argv, timeout, cwd=None):
        ref = argv[-1]
        return (0 if (ref.startswith("refs/heads/") and local) or (ref.startswith("refs/remotes/origin/") and remote) else 1), ""
    return r


def test_existing_local_branch_is_acquired_without_base():
    assert dp.branch_base_args("claude/x", _refs(local=True, remote=True)) == []


def test_origin_only_branch_is_based_on_its_own_remote_tip():
    assert dp.branch_base_args("claude/x", _refs(remote=True)) == ["--base", "origin/claude/x"]


def test_new_branch_is_cut_from_origin_main_and_never_resets():
    assert dp.branch_base_args("claude/x", _refs()) == ["--base", "origin/main"]
    for r in (_refs(), _refs(local=True), _refs(remote=True)):
        assert "--reset-branch" not in dp.branch_base_args("claude/x", r)


def test_real_claim_passes_no_base_for_existing_branch(monkeypatch):
    calls = []

    def fake(argv, timeout, cwd=None):
        calls.append(argv)
        return 0, "A:/Games/mc2-slot03\n"   # rc 0 for the ref check = branch exists
    monkeypatch.setattr(dp, "run", fake)
    monkeypatch.setenv("MC2_DISPATCH_LIVE_OK", "1")   # `run` is faked: nothing reaches the live pool
    ok, _ = dp.real_claim("claude/x")
    acq = [c for c in calls if "acquire" in c][0]
    assert ok and "--base" not in acq and "--reset-branch" not in acq


def test_auto_without_login_triggers_the_user_task_rate_limited_and_falls_back_to_wake(tmp_path):
    brief(tmp_path, "01-a")
    runs = []
    noclaim = lambda b: (_ for _ in ()).throw(AssertionError("claimed"))  # noqa: E731
    ok, txt = dp.step(tmp_path, "auto", NOW, slots(), False, logged_in=lambda: False, claim=noclaim, trigger=lambda: runs.append(1) or (True, "ok"))
    assert ok and txt.startswith("triggered mc2-dispatch") and len(runs) == 1 and not (tmp_path / "state" / "DISPATCH-WAKE.md").exists()
    assert "DISPATCH TRIGGERED 01-a" in (tmp_path / "W135-queue.txt").read_text()
    assert dp.step(tmp_path, "auto", NOW + 60, slots(), False, logged_in=lambda: False, claim=noclaim, trigger=lambda: runs.append(1) or (True, "ok")) == (None, "")
    assert len(runs) == 1   # inside the 2 min gap
    dp.step(tmp_path, "auto", NOW + 130, slots(), False, logged_in=lambda: False, claim=noclaim, trigger=lambda: runs.append(1) or (True, "ok"))
    assert len(runs) == 2
    ok, txt = dp.step(tmp_path, "auto", NOW + 400, slots(), False, logged_in=lambda: False, claim=noclaim, trigger=lambda: (False, "ERROR: not found"))
    assert txt.startswith("wake") and (tmp_path / "state" / "DISPATCH-WAKE.md").exists()


def test_trigger_not_used_when_logged_in_or_nothing_to_launch(tmp_path):
    boom = lambda: (_ for _ in ()).throw(AssertionError("triggered"))  # noqa: E731
    brief(tmp_path, "01-a")
    dp.step(tmp_path, "auto", NOW, slots(free=()), False, logged_in=lambda: False, trigger=boom)   # no free slot: never triggers
    ok, txt = dp.step(tmp_path, "auto", NOW, slots(), False, logged_in=lambda: True, claim=lambda b: (False, "x"), trigger=boom)
    assert ok is False
    assert dp.step(tmp_path, "dry", NOW, slots(), False, logged_in=lambda: False, trigger=boom)[0]


def test_install_task_xml_has_no_trigger_and_runs_as_interactive_user():
    import install_dispatch_task as it
    x = it.task_xml(["once", "--mode", "launch"], "PC\\Joe", "C:/py/pyw.exe")
    assert "<Triggers/>" in x and "InteractiveToken" in x and "<Hidden>true</Hidden>" in x and "<Password" not in x
    assert "dispatch.py --log D:/mc2-tmp/dispatch-task.log once --mode launch" in x and "<WorkingDirectory>A:/Games/mc2-maintools" in x
    seen = []
    rc = it.install(["status"], run=lambda argv, **k: seen.append(argv) or type("R", (), {"returncode": 0, "stdout": "ok", "stderr": ""})())
    assert rc == 0 and seen[0][:5] == ["schtasks", "/Create", "/F", "/TN", "mc2-dispatch"]


def test_duplicate_blank_header_keys_do_not_erase_dispatcher_pid(tmp_path):
    p = tmp_path / "93-x.md"
    p.write_text("slot: mc2-slot01\npid: 65912\nstarted: t\nslot:\npid:\nstarted:\nstatus: READY\nbranch: claude/x\n\nbody\n", encoding="utf-8")
    h = dp.parse_brief(p)["header"]
    assert h["pid"] == "65912" and h["slot"] == "mc2-slot01" and h["status"] == "READY"
    b = {"header": h, "class": "impl", "name": "93-x", "path": p}
    r = dp.decide([], [b, dict(b), dict(b), dict(b)], slots(), False, 0, False, alive=lambda pid: False)   # dead pid: not live
    assert r["action"] == "idle" and "WIP" not in r["why"]


def test_farm_host_lane_is_outside_the_pc_cap(tmp_path):
    six = slots(free=("slot07",), busy=("slot01", "slot02", "slot03", "slot04", "slot05", "slot06"), stale=())
    brief(tmp_path, "01-impl")
    brief(tmp_path, "02-port", cls="flex", extra="host: laptop")
    d = decide(tmp_path, sl=six, inventory=99)   # a RED main still blocks it (test_red_main_blocks_farm_impl_lanes_but_not_urgent_ones)
    assert d["action"] == "launch" and d["brief"]["name"] == "02-port"
    assert any("cap 6" in x for x in d["skipped"])
    # a second laptop lane waits while one is live; the live one does not use up a PC lane
    run = tmp_path / "queue" / "running"
    run.mkdir(parents=True, exist_ok=True)
    (tmp_path / "queue" / "ready" / "02-port.md").rename(run / "02-port.md")
    brief(tmp_path, "03-port2", cls="flex", extra="host: laptop", branch="claude/port2")   # own branch: the HOST_WIP gate, not the branch gate
    five_plus_port = slots(free=("slot07",), busy=("slot01", "slot02", "slot03", "slot04", "slot05"), stale=())
    d = decide(tmp_path, sl=five_plus_port)
    assert any("laptop already has a live lane" in x for x in d["skipped"])
    brief(tmp_path, "00-urgent", cls="urgent", branch="claude/urgent")
    d = decide(tmp_path, sl=five_plus_port)
    assert d["action"] == "launch" and d["brief"]["name"] == "00-urgent"    # 5 busy slots, one the laptop lane: 4 PC lanes + the merge's place < cap 6


def merge_slot(slot, window, merged=True):
    return {"slot": slot, "free": False, "retiring": False, "stale": False, "clean": True, "merged": merged, "branch": f"claude/{window}", "claim": f"claude/{window} (4h)"}


def test_due_merge_holds_lanes_even_when_it_cannot_start_this_pass(tmp_path):
    (tmp_path / "merge-queue.txt").write_text("READY 12-14 01-a claude/01-a abc123 (x)\n", encoding="utf-8")
    brief(tmp_path, "05-lane")
    boom = lambda b: (_ for _ in ()).throw(AssertionError("a lane claimed the slot the merge needs"))  # noqa: E731
    sl = lambda: slots(free=("slot01", "slot03", "slot05"))   # noqa: E731 -- 12-17: a merge waits for a free merge slot (slot01/02)
    r = dp.step(tmp_path, "auto", NOW, sl(), False, logged_in=lambda: False, claim=boom, trigger=lambda: (False, "no schtasks"))
    assert r == (None, "") and (tmp_path / "queue" / "ready" / "05-lane.md").exists()
    got = []   # logged in: the merge takes the free slot and the lane waits for the next pass
    ok, txt = dp.step(tmp_path, "launch", NOW + 1, sl(), False, claim=lambda b: got.append(b) or (True, str(tmp_path / "mc2-slot01")), start=lambda argv, cwd, log: 4242)
    assert ok and got[0].startswith("claude/merge-") and (tmp_path / "queue" / "ready" / "05-lane.md").exists()


def test_finished_merge_slots_are_released_on_the_next_pass(tmp_path):
    hb = tmp_path / "state" / "hb"
    hb.mkdir(parents=True)
    for name, age in (("merge-1214-1118", 7200), ("merge-1214-185627", 60)):   # dead for 2 h / live
        (hb / name).write_text("{}", encoding="utf-8")
        os.utime(hb / name, (NOW - age, NOW - age))
    sl = slots(free=("slot03",), busy=("slot01",), stale=()) + [merge_slot("slot07", "merge-1214-1118"), merge_slot("slot08", "merge-1214-185627"),
                                                                  merge_slot("slot09", "merge-1214-1726"), merge_slot("slot10", "merge-1214-0900", merged=False)]
    q = dp.Q(tmp_path)
    assert dp.finished_merge_slots(q, sl, NOW, lambda p: False) == ["slot07", "slot09", "slot10"]   # slot09: no heartbeat = done; slot10 has unmerged work
    freed = []
    out = dp.release_finished_merges(q, sl, NOW, lambda p: False, lambda s: (freed.append(s) or True, "ok"))
    assert freed == ["slot07", "slot09", "slot10"] and {s["slot"] for s in out if s["free"]} >= {"slot03", "slot07", "slot09"}
    assert "released slot07" in (tmp_path / "W135-queue.txt").read_text()
    dp.save_meta(q, merge_window="merge-1214-1118", merge_pid=99)
    assert "slot07" not in dp.finished_merge_slots(q, sl, NOW, lambda p: True)   # its own pid still alive: not finished


def test_parse_slots_carries_branch_and_claim():
    rows = {r["slot"]: r for r in dp.parse_slots(STATUS)}
    assert rows["slot01"]["claim"].startswith("claude/cw-dispatch-1212") and rows["slot01"]["merged"] and rows["slot04"]["clean"]


def test_farm_lane_takes_a_pool_worktree_and_no_pc_slot(tmp_path):
    brief(tmp_path, "14-mac", cls="flex", extra="host: mac", branch="claude/mac-x")
    brief(tmp_path, "05-pc")
    d = decide(tmp_path, sl=slots(free=()))   # no free PC slot: the farm lane still launches, the PC lane waits
    assert d["action"] == "launch" and d["brief"]["name"] == "14-mac" and any("05-pc: no free slot" in x for x in d["skipped"])
    claimed = {}
    ok, txt = dp.step(tmp_path, "launch", NOW, slots(free=()), False, claim=lambda b: (_ for _ in ()).throw(AssertionError("PC slot claimed")),
                      claim_pool=lambda b, n: claimed.update(b=b, n=n) or (True, str(tmp_path / "wt-pool-03")), start=lambda argv, cwd, log: 777)
    assert ok and claimed == {"b": "claude/mac-x", "n": "14-mac"} and "slot: wt-pool-03" in (tmp_path / "queue" / "running" / "14-mac.md").read_text()
    six = slots(free=("slot07",), busy=("slot01", "slot02", "slot03", "slot04", "slot05", "slot06"), stale=())
    assert decide(tmp_path, sl=six)["action"] == "idle"   # the pool-root lane made no room: 6 live PC lanes


def test_impl_wip_is_6_between_22_and_08_local_else_5():
    """owner 12-17 19:59 "as many as you want overnight as long as it increases throughput": impl 5 by day, 6 at night; PC cap 6 by day, 7 at night."""
    assert dp.class_limits(NOON)["impl"] == 5 and dp.class_limits(MIDNIGHT)["impl"] == 6
    assert dp.class_limits(datetime(2026, 12, 15, 7, 59).timestamp())["impl"] == 6 and dp.class_limits(datetime(2026, 12, 15, 8, 0).timestamp())["impl"] == 5
    assert dp.class_limits(datetime(2026, 12, 15, 22, 0).timestamp())["impl"] == 6 and dp.class_limits(datetime(2026, 12, 15, 21, 59).timestamp())["impl"] == 5
    assert dp.CAP == 6 and dp.pc_cap(NOON) == 6 and dp.pc_cap(MIDNIGHT) == 7
    assert dp.pc_cap(datetime(2026, 12, 15, 7, 59).timestamp()) == 7 and dp.pc_cap(datetime(2026, 12, 15, 8, 0).timestamp()) == 6


def test_night_cap_admits_a_seventh_pc_lane_and_day_cap_does_not(tmp_path):
    brief(tmp_path, "05-pc")
    five = slots(free=("slot07", "slot08"), busy=("slot03", "slot04", "slot05", "slot06", "slot09"), stale=())
    assert decide(tmp_path, sl=five)["action"] == "idle"                      # day: 5 lanes + the merge's place >= cap 6
    assert decide(tmp_path, sl=five, now=MIDNIGHT)["action"] == "launch"      # night: cap 7 admits the 6th lane


def test_night_admits_a_6th_impl_beyond_the_day_cap(tmp_path):
    brief(tmp_path, "01-impl")
    q = dp.Q(tmp_path)
    sl = slots(free=("slot03",), busy=("a", "b", "c", "d", "e"), stale=())   # 5 unaccounted impl lanes
    day = dp.decide(dp.read_queue(q, q.ready), dp.read_queue(q, q.running), sl, False, 0, False, lambda p: True, now=NOON)
    night = dp.decide(dp.read_queue(q, q.ready), dp.read_queue(q, q.running), sl, False, 0, False, lambda p: True, now=MIDNIGHT)
    assert day["action"] == "idle" and night["action"] == "launch"


def _died_setup(tmp_path, lines, window="merge-1215-102955", pid=7520, age=3600):
    (tmp_path / "merge-queue.txt").write_text("".join(lines), encoding="utf-8")
    q = dp.Q(tmp_path)
    dp.save_meta(q, merge_pid=pid, merge_window=window, merge_at=NOW - age)
    return q


def test_dead_merge_reaped_after_max_age_requeues_lands_and_frees_lease_and_slot(tmp_path):
    w = "merge-1215-102955"
    q = _died_setup(tmp_path, [f"CLAIMED({w}) 12-15 01-a claude/01-a aaa111 (x)\n", f"CLAIMED({w}) 12-15 02-b claude/02-b bbb222 (x)\n",
                               "CLAIMED(merge-other) 12-15 03-c claude/03-c ccc333 (x)\n"])
    (tmp_path / "state").mkdir(exist_ok=True)
    (tmp_path / "state" / "hb").mkdir()
    (tmp_path / "state" / "hb" / w).write_text("{}", encoding="utf-8")
    freed, killed = [], []
    dp.merge_lease.acquire(str(tmp_path), w, pid=7520, now=NOW - 3600)
    sl = [merge_slot("slot07", w, merged=False)]
    txt = dp.expire_merge(q, NOW, alive=lambda p: False, kill=killed.append, release=lambda s: (freed.append(s) or True, "ok"), slots=sl, in_main=lambda sha: sha == "aaa111")
    assert txt and "MERGE DIED" in txt and killed == []   # never kills
    mq = (tmp_path / "merge-queue.txt").read_text()
    assert "DONE(aaa111) 12-15 01-a" in mq and "READY 12-15 02-b claude/02-b bbb222 (x) (merge died unpushed)" in mq
    assert "CLAIMED(merge-other)" in mq   # another window's lines stay
    assert freed == ["slot07"] and sl[0]["free"] and not (tmp_path / "state" / "merge.lease").exists() and not (tmp_path / "state" / "hb" / w).exists()
    assert "MERGE DIED" in (tmp_path / "W135-queue.txt").read_text()
    assert dp.expire_merge(q, NOW + 1, alive=lambda p: False, in_main=lambda s: False) is None   # once only


def test_dead_merge_young_waits_five_minutes_then_is_reaped(tmp_path):
    w = "merge-1215-102955"
    q = _died_setup(tmp_path, [f"CLAIMED({w}) 12-15 01-a claude/01-a aaa111 (x)\n"], age=600)
    assert dp.expire_merge(q, NOW, alive=lambda p: False, in_main=lambda s: False) is None   # first sight of the dead pid: grace starts
    assert "CLAIMED(" in (tmp_path / "merge-queue.txt").read_text()
    assert dp.expire_merge(q, NOW + dp.MERGE_DEAD_GRACE_S - 1, alive=lambda p: False, in_main=lambda s: False) is None
    assert dp.expire_merge(q, NOW + dp.MERGE_DEAD_GRACE_S, alive=lambda p: False, in_main=lambda s: False)
    assert "READY 12-15 01-a" in (tmp_path / "merge-queue.txt").read_text()


def test_live_young_merge_is_left_alone_and_other_windows_lease_is_kept(tmp_path):
    w = "merge-1215-102955"
    q = _died_setup(tmp_path, [f"CLAIMED({w}) 12-15 01-a claude/01-a aaa111 (x)\n"], age=60)
    assert dp.expire_merge(q, NOW, alive=lambda p: True, in_main=lambda s: False) is None
    q = _died_setup(tmp_path, [f"CLAIMED({w}) 12-15 01-a claude/01-a aaa111 (x)\n"], age=3600)
    dp.merge_lease.acquire(str(tmp_path), "merge-1215-new", pid=os.getpid(), now=NOW)   # a fresh merge already holds the lease
    assert dp.expire_merge(q, NOW, alive=lambda p: False, in_main=lambda s: False)
    assert (tmp_path / "state" / "merge.lease").exists() and "READY 12-15 01-a" in (tmp_path / "merge-queue.txt").read_text()


def test_dead_merge_keeps_frozen_stack_and_next_prompt_resumes_it(tmp_path):
    w = "merge-1215-102955"
    q = _died_setup(tmp_path, [f"CLAIMED({w}) 12-15 02-b claude/02-b bbb222 (x)\n"])
    dp.merge_queue.freeze(tmp_path, w, "claude/stack-x", "feed1234beef", "D:/mc2-tmp/rep")
    assert "RESUME" not in dp.merge_prompt("merge-new", tmp_path)   # live / not yet orphaned: today's prompt
    txt = dp.expire_merge(q, NOW, alive=lambda p: False, in_main=lambda s: False)
    assert "claude/stack-x@feed1234beef" in txt
    p = dp.merge_prompt("merge-new", tmp_path)
    assert "RESUME A FROZEN STACK" in p and "claude/stack-x@feed1234beef" in p and "claim --window merge-new 02-b:bbb222" in p and "NO new tips" in p
    assert "OLDEST 5" in p and "ALL open READY" not in p


def test_merge_prompt_without_frozen_stack_is_the_capped_claim(tmp_path):
    p = dp.merge_prompt("merge-x", tmp_path)
    assert "RESUME" not in p and "OLDEST 5 runtime" in p and "Re-read the queue" not in p


def test_dead_merge_whose_stack_landed_drops_the_frozen_record(tmp_path):
    w = "merge-1215-170219"
    q = _died_setup(tmp_path, [f"CLAIMED({w}) 12-15 02-b claude/02-b bbb222 (x)\n"], window=w)
    dp.merge_queue.freeze(tmp_path, w, "claude/stack-x", "feed1234beef", "D:/mc2-tmp/rep")
    txt = dp.expire_merge(q, NOW, alive=lambda p: False, in_main=lambda s: False)   # tips unpushed, but the frozen sha is checked separately
    assert "kept for the next merge" in txt
    q = _died_setup(tmp_path, [f"CLAIMED({w}) 12-15 02-b claude/02-b bbb222 (x)\n"], window=w)
    dp.merge_queue.freeze(tmp_path, w, "claude/stack-x", "feed1234beef", "D:/mc2-tmp/rep")
    dp.save_meta(q, merge_expired="")
    txt = dp.expire_merge(q, NOW, alive=lambda p: False, in_main=lambda s: s == "feed1234beef")
    assert "frozen stack" not in txt and not (tmp_path / "state" / "frozen-stack.json").exists()
    assert "RESUME" not in dp.merge_prompt("merge-new", tmp_path, in_main=lambda s: True)


def test_orphaned_frozen_stack_already_on_main_is_never_in_the_prompt(tmp_path):
    w = "merge-1215-170219"
    (tmp_path / "merge-queue.txt").write_text("READY 12-15 02-b claude/02-b bbb222 (x)\n", encoding="utf-8")
    dp.merge_queue.freeze(tmp_path, w, "claude/stack-x", "feed1234beef", "", ["02-b:bbb222"])
    dp.merge_queue.orphan_frozen(tmp_path, w)
    assert "RESUME" in dp.merge_prompt("m", tmp_path, in_main=lambda s: False)
    assert "RESUME" not in dp.merge_prompt("m", tmp_path, in_main=lambda s: True)
    assert dp.merge_queue.resumable_frozen(tmp_path) is None   # record dropped


def test_timed_out_merge_with_no_claimed_lines_is_finished_not_killed(tmp_path):
    w = "merge-1215-170219"
    q = _died_setup(tmp_path, ["DONE(aaa111) 12-15 01-a claude/01-a aaa111 (x)\n"], window=w, pid=os.getpid())
    (tmp_path / "state" / "hb").mkdir(parents=True)
    (tmp_path / "state" / "hb" / w).write_text("{}", encoding="utf-8")   # still beating (post-push work): the legacy over-age path, not S1
    dp.merge_queue.freeze(tmp_path, w, "claude/stack-x", "feed1234beef")
    dp.merge_lease.acquire(str(tmp_path), w, pid=os.getpid(), now=NOW - 3600)
    freed, killed = [], []
    sl = [merge_slot("slot07", w, merged=False)]
    txt = dp.expire_merge(q, NOW, alive=lambda p: True, kill=killed.append, release=lambda s: (freed.append(s) or True, "ok"), slots=sl, in_main=lambda s: True)
    assert txt and "MERGE FINISHED" in txt and "TIMEOUT" not in txt and killed == [] and freed == ["slot07"]
    assert not (tmp_path / "state" / "merge.lease").exists() and not (tmp_path / "state" / "frozen-stack.json").exists()


def test_pass_lock_blocks_a_second_launch_pass(tmp_path):
    import json
    brief(tmp_path, "01-a")
    (tmp_path / "state").mkdir(exist_ok=True)
    pid = os.getpid()
    (tmp_path / "state" / "dispatch.pass.lock").write_text(
        json.dumps({"pid": pid, "pid_start": dp.merge_lease.pid_start(pid), "at": NOW, "session": "abc"}), encoding="utf-8")
    noclaim = lambda b: (_ for _ in ()).throw(AssertionError("claimed"))  # noqa: E731
    assert dp.step(tmp_path, "launch", NOW, slots(), False, claim=noclaim) == (None, "pass in progress")
    assert not (tmp_path / "state" / "DISPATCH-REFUSED").exists()


def test_pass_lock_reclaims_only_a_dead_owner(tmp_path):
    import json
    (tmp_path / "state").mkdir(exist_ok=True)
    lock = tmp_path / "state" / "dispatch.pass.lock"
    lock.write_text(json.dumps({"pid": 2 ** 22 + 12345, "pid_start": 1.0, "at": NOW, "session": "dead"}), encoding="utf-8")
    q = dp.Q(tmp_path)
    mine = dp.take_pass_lock(q, NOW)
    assert mine and json.loads(lock.read_text(encoding="utf-8"))["session"] == mine["session"]
    assert dp.take_pass_lock(q, NOW) is None                       # now live: not reclaimable


def test_pass_lock_reclaim_rechecks_under_mutex(tmp_path, monkeypatch):
    """A contender that read a stale lock must not take the live replacement another contender installed meanwhile."""
    import json
    (tmp_path / "state").mkdir(exist_ok=True)
    lock = tmp_path / "state" / "dispatch.pass.lock"
    q = dp.Q(tmp_path)
    pid = os.getpid()
    live = {"pid": pid, "pid_start": dp.merge_lease.pid_start(pid), "at": NOW, "session": "live"}
    lock.write_text(json.dumps(live), encoding="utf-8")            # the replacement is already in place
    assert dp._reclaim_stale_pass_lock(q, lock, NOW) is False
    assert json.loads(lock.read_text(encoding="utf-8"))["session"] == "live"
    fd = dp._os_lock(lock.with_name(lock.name + ".reclaim"))
    assert fd is not None                                          # mutex released (re-lockable)
    dp._os_unlock(fd)


def test_pass_lock_busy_reclaim_mutex_and_fresh_partial_lock_are_not_taken(tmp_path):
    (tmp_path / "state").mkdir(exist_ok=True)
    lock = tmp_path / "state" / "dispatch.pass.lock"
    q = dp.Q(tmp_path)
    lock.write_text("", encoding="utf-8")                          # creator mid-write
    assert dp.take_pass_lock(q, NOW) is None and lock.exists()
    held = dp._os_lock(lock.with_name(lock.name + ".reclaim"))   # another reclaimer is active
    assert held is not None
    os.utime(lock, (1, 1))
    try:
        assert dp._reclaim_stale_pass_lock(q, lock, NOW) is False and lock.exists()
    finally:
        dp._os_unlock(held)


def test_reclaim_mutex_cannot_be_stolen_by_an_old_mtime(tmp_path):
    """facdaf8b91 review: a contender that saw an expired mutex used to unlink the replacement another reclaimer had just taken.
    The mutex is an OS lock now: an ancient mtime on the held file changes nothing, and a second reclaimer is refused until release."""
    (tmp_path / "state").mkdir(exist_ok=True)
    lock = tmp_path / "state" / "dispatch.pass.lock"
    mutex = lock.with_name(lock.name + ".reclaim")
    q = dp.Q(tmp_path)
    lock.write_text("", encoding="utf-8")
    os.utime(lock, (1, 1))                                         # an old unreadable lock: reclaimable
    first = dp._os_lock(mutex)                                     # reclaimer A is inside
    assert first is not None
    os.utime(mutex, (1, 1))                                        # "expired" by the old 60 s rule
    assert dp._os_lock(mutex) is None                              # B cannot enter (old code unlinked and re-created here)
    assert dp._reclaim_stale_pass_lock(q, lock, NOW) is False and lock.exists() and mutex.exists()
    dp._os_unlock(first)                                           # A done: only now may B reclaim
    assert dp._reclaim_stale_pass_lock(q, lock, NOW) is True and not lock.exists()


def test_pass_lock_released_after_launch(tmp_path):
    brief(tmp_path, "01-a")
    ok, txt = dp.step(tmp_path, "launch", NOW, slots(), False, claim=lambda b: (True, str(tmp_path / "slot03")), start=lambda a, c, l: 5)
    assert ok and not (tmp_path / "state" / "dispatch.pass.lock").exists()


def test_failed_unlink_does_not_leave_a_running_copy(tmp_path, monkeypatch):
    from pathlib import Path
    brief(tmp_path, "01-a")
    real = Path.unlink

    def deny(self, *a, **k):
        if self.parent.name == "ready":
            raise PermissionError("denied")
        return real(self, *a, **k)
    monkeypatch.setattr(Path, "unlink", deny)
    ok, txt = dp.step(tmp_path, "launch", NOW, slots(), False, claim=lambda b: (True, str(tmp_path / "slot03")), start=lambda a, c, l: 5)
    assert ok is False and "brief move failed" in txt
    assert not (tmp_path / "queue" / "running" / "01-a.md").exists() and (tmp_path / "queue" / "ready" / "01-a.md").exists()
    assert (tmp_path / "state" / "DISPATCH-REFUSED").exists()


def test_merge_prompt_binds_runs_to_the_slot_worktree_and_forbids_duplicate_contracts(tmp_path):
    p = dp.merge_prompt("merge-x", tmp_path)
    assert "--repo <your slot worktree> --expect-head <stack tip>" in p and "EACH CONTRACT ROW ONCE PER SHA" in p


def test_finished_merge_with_lingering_pid_is_killed_after_grace_and_next_window_can_start(tmp_path):
    """S1: `hb done` + no CLAIMED line = finished. The lingering claude -p pid blocked the next merge up to 21 min (082817)."""
    w = "merge-1216-082817"
    q = _died_setup(tmp_path, ["DONE(abc) 12-16 01-a claude/01-a aaa111 (x)\n", "READY 12-16 02-b claude/02-b bbb222 (x)\n"], window=w, pid=os.getpid(), age=15 * 60)
    (tmp_path / "state").mkdir(exist_ok=True)
    dp.merge_lease.acquire(str(tmp_path), w, pid=os.getpid(), now=NOW - 900)
    freed, killed = [], []
    sl = [merge_slot("slot07", w, merged=False)]
    kw = dict(alive=lambda p: True, kill=lambda p: killed.append(p) or True, release=lambda s: (freed.append(s) or True, "ok"), slots=sl, in_main=lambda s: True)
    assert dp.expire_merge(q, NOW, **kw) is None and killed == []                 # first sighting: grace starts
    assert dp.expire_merge(q, NOW + 60, **kw) is None and killed == []            # inside the grace
    txt = dp.expire_merge(q, NOW + dp.MERGE_FINISH_GRACE_S + 1, **kw)
    assert txt and "MERGE FINISHED" in txt and killed == [os.getpid()] and freed == ["slot07"]
    assert not (tmp_path / "state" / "merge.lease").exists()


def test_merge_with_heartbeat_or_claimed_lines_or_young_is_not_finished(tmp_path):
    w = "merge-1216-082817"
    kw = dict(alive=lambda p: True, kill=lambda p: (_ for _ in ()).throw(AssertionError("killed")), release=lambda s: None, slots=[], in_main=lambda s: True)
    for n, (lines, hb, age) in enumerate(((["CLAIMED(%s) 12-16 01-a b aaa111 (x)\n" % w], False, 900), (["DONE(abc) 12-16 01-a b aaa111 (x)\n"], True, 900), (["DONE(abc) 12-16 01-a b aaa111 (x)\n"], False, 120))):
        sub = tmp_path / f"c{n}"
        sub.mkdir()
        q = _died_setup(sub, lines, window=w, pid=os.getpid(), age=age)
        (sub / "state").mkdir(exist_ok=True)
        if hb:
            (sub / "state" / "hb").mkdir()
            (sub / "state" / "hb" / w).write_text("{}", encoding="utf-8")
        dp.merge_lease.acquire(str(sub), w, pid=os.getpid(), now=NOW - age)
        assert dp.expire_merge(q, NOW, **kw) is None
        assert dp.expire_merge(q, NOW + 4 * 60, **kw) is None


def test_merge_prompt_names_the_standing_install(tmp_path):
    p = dp.merge_prompt("merge-x", tmp_path)
    assert "merge_install.py prepare" in p and "/merge-standing" in p


def test_merge_prompt_names_the_seed_volume_standing_install(tmp_path, monkeypatch):
    """F-FLOOR-1217: the prompt must name merge_install.path() (next to the lean seed on A:), not a hard-coded F: path."""
    import merge_install
    monkeypatch.setattr(merge_install, "ROOT", tmp_path / "seedvol")
    p = dp.merge_prompt("merge-x", tmp_path)
    assert (tmp_path / "seedvol" / "merge-standing").as_posix() in p and "D:/mc2-installs/merge-standing" not in p


# ---- same-branch serial lanes (MC1 port 163-171 on ONE branch claude/mc1-port, 12-17: a branch-claimed acquire wrote DISPATCH-REFUSED and
# ---- stopped every merge and PC lane until a human removed it)
CLAIMED = "acquire: claude/mc1-port is checked out in D:/mc2-tmp/wt-pool-02, which another lane claims (`lane_slot.py status`)"


def NO_GIT(wt, args, timeout=120):   # handoff_branch cannot list worktrees: the claimed branch is memoed as before
    return 1, "no git in tests"


def _done(ops, name):
    d = ops / "queue" / "done"
    d.mkdir(parents=True, exist_ok=True)
    (d / f"{name}.md").write_text("status: READY\nbranch: claude/mc1-port\n\nx\n", encoding="utf-8")


def test_after_line_in_header_or_body_waits_for_that_brief_in_done(tmp_path):
    brief(tmp_path, "163-a", extra="host: laptop\n\nbody\nafter: 162", branch="claude/mc1-port")
    brief(tmp_path, "164-b", extra="host: laptop\nafter: 163 (168 is independent)", branch="claude/mc1-port")
    assert dp.parse_brief(tmp_path / "queue" / "ready" / "163-a.md")["after"] == "162"
    assert dp.parse_brief(tmp_path / "queue" / "ready" / "164-b.md")["after"] == "163"
    q = dp.Q(tmp_path)
    d = dp.decide(dp.read_queue(q, q.ready), [], slots(), False, 0, False, now=NOON, done=dp.done_names(q))
    assert d["action"] == "idle" and any("163-a: waits for 162" in x for x in d["skipped"]) and any("164-b: waits for 163" in x for x in d["skipped"])
    _done(tmp_path, "162-prev")
    d = dp.decide(dp.read_queue(q, q.ready), [], slots(), False, 0, False, now=NOON, done=dp.done_names(q))
    assert d["action"] == "launch" and d["brief"]["name"] == "163-a"


def test_brief_whose_branch_a_live_lane_holds_is_skipped_and_the_next_brief_launches(tmp_path):
    brief(tmp_path, "05-pc", branch="claude/pc")
    brief(tmp_path, "03-port", extra="host: mac", branch="claude/mc1-port")
    run = tmp_path / "queue" / "running"
    run.mkdir(parents=True, exist_ok=True)
    (run / "02-port.md").write_text("pid: 4242\nstatus: READY\nclass: impl\nbranch: claude/mc1-port\nhost: laptop\n\nx\n", encoding="utf-8")
    d = decide(tmp_path)
    assert d["action"] == "launch" and d["brief"]["name"] == "05-pc"
    assert any("03-port: branch claude/mc1-port claimed by live lane 02-port" in x for x in d["skipped"])
    q = dp.Q(tmp_path)   # a branch the memo says is claimed (seen on a failed acquire) is skipped the same way
    d = dp.decide(dp.read_queue(q, q.ready), [], slots(), False, 0, False, now=NOON, busy_branches={"claude/mc1-port": "D:/mc2-tmp/wt-pool-02"})
    assert d["action"] == "launch" and d["brief"]["name"] == "05-pc" and any("03-port: branch claude/mc1-port claimed by another lane (D:/mc2-tmp/wt-pool-02)" in x for x in d["skipped"])


def test_branch_claimed_acquire_never_writes_refused_and_the_pass_launches_the_next_brief(tmp_path):
    brief(tmp_path, "163-port", extra="host: laptop", branch="claude/mc1-port")
    brief(tmp_path, "170-pc", branch="claude/pc")
    started, released = [], []
    ok, txt = dp.step(tmp_path, "launch", NOW, slots(), False, claim=lambda b: (True, str(tmp_path / "slot03")),
                      claim_pool=lambda b, n: (False, CLAIMED), start=lambda argv, cwd, log: started.append(cwd) or 99,
                      release=lambda s: released.append(s) or (True, "ok"), git=NO_GIT)
    assert not (tmp_path / "state" / "DISPATCH-REFUSED").exists()
    assert ok and "170-pc" in txt and (tmp_path / "queue" / "running" / "170-pc.md").exists() and (tmp_path / "queue" / "ready" / "163-port.md").exists()
    log = (tmp_path / "W135-queue.txt").read_text(encoding="utf-8")
    assert "DISPATCH SKIPPED 163-port: branch claude/mc1-port claimed by another lane" in log and "REFUSED" not in log
    # the next pass does not retry the claimed branch (memo) and does not refuse either
    ok, txt = dp.step(tmp_path, "launch", NOW + 60, slots(), False, claim=lambda b: (_ for _ in ()).throw(AssertionError("claimed")),
                      claim_pool=lambda b, n: (_ for _ in ()).throw(AssertionError("retried a claimed branch")),
                      start=lambda *a: pytest.fail("no second launch"), release=lambda s: released.append(s) or (True, "ok"))
    assert not (tmp_path / "state" / "DISPATCH-REFUSED").exists() and ok is not False
    # the memo expires: the brief is tried again later
    seen = []
    # 12-17: this pass once ran the REAL release (slot03 x4) and launched a REAL lane from the reaped 170-pc: every hook is injected
    dp.step(tmp_path, "launch", NOW + dp.BRANCH_BUSY_S + 61, slots(), False, claim_pool=lambda b, n: seen.append(b) or (False, CLAIMED),
            claim=lambda b: (True, str(tmp_path / "slot04")), start=lambda argv, cwd, log: started.append(cwd) or 98,
            release=lambda s: released.append(s) or (True, "ok"), alive=lambda pid: False, git=NO_GIT)
    assert seen == ["claude/mc1-port"] and not (tmp_path / "state" / "DISPATCH-REFUSED").exists()


def test_other_claim_failures_still_refuse(tmp_path):
    brief(tmp_path, "01-a")
    ok, txt = dp.step(tmp_path, "launch", NOW, slots(), False, claim=lambda b: (False, "acquire: no free slot"))
    assert ok is False and (tmp_path / "state" / "DISPATCH-REFUSED").exists()


def test_dead_slot_release_failure_and_dirty_throttle(tmp_path):
    q = dp.Q(tmp_path)
    sl = [merge_slot("slot07", "merge-1214-1118", merged=False)]
    out = dp.release_finished_merges(q, sl, NOW, lambda p: False, lambda s: (False, "denied"))
    assert not out[0]["free"]
    assert "release FAILED slot07: denied" in q.w135.read_text()
    sl[0]["clean"] = False
    for t in (NOW, NOW + 60):
        dp.release_finished_merges(q, sl, t, lambda p: False, lambda s: (_ for _ in ()).throw(AssertionError(s)))
    assert q.w135.read_text().count("dirty after merge-1214-1118: needs a look") == 1


def test_dead_run_reaped_without_grace(tmp_path):
    q = dp.Q(tmp_path)
    dp.save_meta(q, merge_window="merge-1214-1118", merge_pid=99, merge_at=NOW-10, merge_mode="agent")
    assert dp.expire_merge(q, NOW, alive=lambda p: False, slots=[]) is None
    dp.save_meta(q, merge_mode="run")
    assert "MERGE DIED" in dp.expire_merge(q, NOW, alive=lambda p: False, slots=[])


def test_leaked_merges_do_not_consume_wip_or_cap(tmp_path):
    brief(tmp_path, "01-next")
    sl = slots(free=("slot01", "slot03", "slot05"), busy=("a", "b", "c"), stale=()) + [merge_slot("slot07", "merge-1214-1118"), merge_slot("slot08", "merge-1214-1119"), merge_slot("slot09", "merge-1214-1120")]   # 12-17: a merge needs a free merge slot (slot01/02)
    q = dp.Q(tmp_path)
    assert dp.decide(dp.read_queue(q, q.ready), [], sl, False, 0, False, now=MIDNIGHT)["action"] == "launch"
    assert dp.decide_merge({"x": {"first": NOW-60}}, None, False, [], sl, False, NOW)["action"] == "launch"


def test_real_release_reports_nonzero_exit(monkeypatch):
    monkeypatch.setattr(dp, "run", lambda *a, **k: (1, "detail\nrefused\n"))
    monkeypatch.setenv("MC2_DISPATCH_LIVE_OK", "1")   # `run` is faked: nothing reaches the live pool
    assert dp.real_release("slot07") == (False, "refused")


def test_previous_dead_run_is_reaped_without_overwriting_current(tmp_path):
    q = dp.Q(tmp_path)
    (tmp_path / "merge-queue.txt").write_text("CLAIMED(merge-1214-1118) 12-15 01-a claude/01-a aaa111 (x)\n", encoding="utf-8")
    old = {"merge_pid": 98, "merge_window": "merge-1214-1118", "merge_at": NOW-10, "merge_mode": "run"}
    dp.save_meta(q, merge_pid=99, merge_window="merge-1214-1120", merge_at=NOW, merge_prev=[old])
    dp.expire_merge(q, NOW, alive=lambda p: p == 99, slots=[])
    assert len(dp.load_meta(q)["merge_prev"]) == 1                     # holds a line: waits out the dead grace
    dp.expire_merge(q, NOW + dp.MERGE_DEAD_GRACE_S + 1, alive=lambda p: p == 99, slots=[], in_main=lambda s: False)
    meta = dp.load_meta(q)
    assert meta["merge_prev"] == [] and "READY 12-15 01-a" in (tmp_path / "merge-queue.txt").read_text()
    assert meta["merge_window"] == "merge-1214-1120"
    assert "MERGE DIED merge-1214-1118" in q.w135.read_text()


def test_dead_prev_window_without_lines_is_dropped_silently(tmp_path):
    q = dp.Q(tmp_path)
    old = {"merge_pid": 98, "merge_window": "merge-1214-1118", "merge_at": NOW-10, "merge_mode": "run"}
    dp.save_meta(q, merge_pid=99, merge_window="merge-1214-1120", merge_at=NOW, merge_prev=[old])
    dp.expire_merge(q, NOW, alive=lambda p: p == 99, slots=[])
    assert dp.load_meta(q)["merge_prev"] == [] and not q.w135.exists()


def test_fallen_back_unmerged_slot_released_but_not_while_it_holds_lines(tmp_path):
    q = dp.Q(tmp_path)
    w = "merge-1217-080533"
    (tmp_path / "merge-queue.txt").write_text(f"CLAIMED({w}) 12-17 01-a claude/01-a aaa111 (x)\n", encoding="utf-8")
    sl = [merge_slot("slot01", w, merged=False)]
    assert dp.finished_merge_slots(q, sl, NOW, lambda p: False) == []          # lines still claimed: reap path owns it
    (tmp_path / "merge-queue.txt").write_text("READY 12-17 01-a claude/01-a aaa111 (x)\n", encoding="utf-8")
    freed = []
    dp.release_finished_merges(q, sl, NOW, lambda p: False, lambda s: (freed.append(s) or True, "released"))
    assert freed == ["slot01"] and sl[0]["free"] and "DISPATCH released slot01" in q.w135.read_text()


def _status_1217(slot05_busy):
    """`lane_slot.py status` at 12-17 18:50 (exact columns): 5 lanes, live merge slot01, FINISHED merge slot02, (not created) slot09, RETIRING slot11."""
    def row(slot, branch, clean, claimed, merged, free, claim=""):
        return f"{slot:<8}{branch:<44}{clean:<7}{claimed:<9}{merged:<7}{free:<6}{claim}"
    s05 = (row("slot05", "claude/terrain-06-fov-sweep-1217", "True", "True", "False", "no", "claude/terrain-06-fov-sweep-1217 (25m)") if slot05_busy
           else row("slot05", "(detached)", "True", "False", "True", "yes"))
    return "\n".join([
        "integration ref: origin/main (merged = ancestor of it)",
        "slot    branch                                      clean  claimed  merged free  claim",
        row("slot01", "claude/merge-1217-184704", "True", "True", "False", "no", "claude/merge-1217-184704 (5m)"),
        row("slot02", "claude/merge-1217-182254", "True", "True", "True", "no", "claude/merge-1217-182254 (29m)"),
        row("slot03", "claude/vk-low-priority-gate-queue-1217", "True", "True", "False", "no", "claude/vk-low-priority-gate-queue-1217 (28m)"),
        row("slot04", "claude/rel014-forward-port-1217", "True", "True", "False", "no", "claude/rel014-forward-port-1217 (2m)"),
        s05,
        row("slot06", "claude/lighting-21-beam-off-identity-1217", "False", "True", "False", "no", "claude/lighting-21-beam-off-identity-1217 (22m)"),
        row("slot07", "claude/land-searchlights-1217", "True", "True", "False", "no", "claude/land-searchlights-1217 (1m)"),
        row("slot08", "(detached)", "True", "False", "True", "yes"),
        "slot09  (not created)",
        row("slot11", "RETIRING (detached)", "True", "False", "True", "no"),
    ]) + "\n"


@pytest.mark.parametrize("slot05_busy,count", [(True, 6), (False, 5)])
def test_watchdog_slot_rows_count_live_lanes_plus_one_merge_1217(tmp_path, monkeypatch, slot05_busy, count):
    """12-17 18:50: the watchdog handed the dispatcher stripped slot rows (no branch/claim), so both merge-session slots and the "(not created)"
    slot09 counted as lanes: "8 live PC lanes >= cap 6" for 5 lanes + 1 merge, and the finished merge's slot02 was never released.
    pc_busy must be live lane slots + 1 for the live merge, and slot02 must be a finished-merge release candidate."""
    sys.path.insert(0, os.path.join(ROOT, "scripts"))
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import watchdog as wd  # noqa: PLC0415
    monkeypatch.setattr(wd, "run", lambda *a, **k: (0, _status_1217(slot05_busy)))
    rd = {"slots": wd.collect_slots()}
    seen = []
    monkeypatch.delenv("MC2_CW_DISPATCH", raising=False)
    wd.act_dispatch(wd.Paths(tmp_path), NOW, rd, lambda ops, mode, now, slots: seen.append(slots) or (None, ""))
    sl = seen[0]
    assert sl == dp.parse_slots(_status_1217(slot05_busy))              # the same rows the dispatcher's own read gives
    brief(tmp_path, "01-a", cls="urgent")
    q = dp.Q(tmp_path)
    d = dp.decide(dp.read_queue(q, q.ready), [], sl, False, 0, False, lambda p: True, True, NOON)
    if slot05_busy:
        assert d["action"] == "idle" and d["skipped"] == [f"01-a: {count} live PC lanes >= cap 6"]
    else:
        assert d["action"] == "launch" and d["brief"]["name"] == "01-a"
    assert "slot02" in dp.finished_merge_slots(q, sl, NOW, lambda p: False)   # the pushed merge's slot is released on the next pass


# ---- 791 Astra HIGH 12-19: wake mode is observational; a failed kill never revokes the merge's ownership; RED main gates farm lanes too
def _overdue_merge(tmp_path, lines=None, age=None):
    w = "merge-1219-090000"
    age = age or dp.MERGE_MAX_AGE_S + 600
    q = _died_setup(tmp_path, lines or [f"CLAIMED({w}) 12-19 01-a claude/01-a aaa111 (x)\n"], window=w, pid=os.getpid(), age=age)
    (tmp_path / "state").mkdir(exist_ok=True)
    dp.merge_lease.acquire(str(tmp_path), w, pid=os.getpid(), now=NOW - age)
    return q, w


def test_wake_mode_never_expires_an_overdue_merge(tmp_path):
    """#123: `once --mode wake` ran expire_merge (only dry was excluded): an observational pass could kill a merge and requeue its lines."""
    q, w = _overdue_merge(tmp_path)
    killed = []
    noclaim = lambda b: (_ for _ in ()).throw(AssertionError("claimed"))  # noqa: E731
    dp.merge_step(q, "wake", NOW, [merge_slot("slot07", w, merged=False)], lambda p: True, noclaim, None, lambda: False, lambda: (False, ""),
                  kill=lambda p: killed.append(p) or True, release=lambda s: (_ for _ in ()).throw(AssertionError("released")), in_main=lambda s: False)
    assert killed == [] and dp.load_meta(q).get("merge_expired") != w
    assert dp.merge_queue.entries(tmp_path)[0].state == "CLAIMED" and (tmp_path / "state" / "merge.lease").exists()


def test_failed_kill_of_a_timed_out_merge_keeps_its_lease_claims_and_slot_and_retries(tmp_path):
    """#124: kill(pid) failed, yet the timeout path marked the window expired, put its CLAIMED lines back to READY and freed lease + slot."""
    q, w = _overdue_merge(tmp_path)
    freed = []
    kw = dict(alive=lambda p: True, release=lambda s: (freed.append(s) or True, "ok"), slots=[merge_slot("slot07", w, merged=False)], in_main=lambda s: False)
    txt = dp.expire_merge(q, NOW, kill=lambda p: False, **kw)
    assert txt and "kill FAILED" in txt
    assert dp.load_meta(q).get("merge_expired") != w and dp.merge_queue.entries(tmp_path)[0].state == "CLAIMED"
    assert (tmp_path / "state" / "merge.lease").exists() and freed == []
    txt = dp.expire_merge(q, NOW + 60, kill=lambda p: True, **kw)   # the next pass retries and, once the kill holds, takes the work back
    assert txt and "MERGE TIMEOUT" in txt and dp.merge_queue.entries(tmp_path)[0].state == "READY" and freed == ["slot07"]
    assert not (tmp_path / "state" / "merge.lease").exists()


def test_failed_kill_of_a_lingering_finished_merge_keeps_its_lease_and_slot(tmp_path):
    """#124 (finished-process cleanup): same rule for the `hb done` + no CLAIMED line path."""
    q, w = _overdue_merge(tmp_path, ["DONE(abc) 12-19 01-a claude/01-a aaa111 (x)\n"], age=15 * 60)
    freed = []
    kw = dict(alive=lambda p: True, release=lambda s: (freed.append(s) or True, "ok"), slots=[merge_slot("slot07", w, merged=False)], in_main=lambda s: True)
    assert dp.expire_merge(q, NOW, kill=lambda p: False, **kw) is None                       # grace starts
    txt = dp.expire_merge(q, NOW + dp.MERGE_FINISH_GRACE_S + 1, kill=lambda p: False, **kw)
    assert txt and "kill FAILED" in txt and dp.load_meta(q).get("merge_expired") != w
    assert (tmp_path / "state" / "merge.lease").exists() and freed == []
    txt = dp.expire_merge(q, NOW + dp.MERGE_FINISH_GRACE_S + 61, kill=lambda p: True, **kw)
    assert txt and "MERGE FINISHED" in txt and freed == ["slot07"] and not (tmp_path / "state" / "merge.lease").exists()


def test_red_main_blocks_farm_impl_lanes_but_not_urgent_ones(tmp_path):
    """#125: a READY host: laptop/mac impl brief launched before the MERGE_BLOCKED check."""
    brief(tmp_path, "01-farm", extra="host: laptop", branch="claude/farm")
    brief(tmp_path, "02-mac", cls="flex", extra="host: mac", branch="claude/mac")
    d = decide(tmp_path, blocked=True)
    assert d["action"] == "idle" and sum("main RED" in x for x in d["skipped"]) == 2
    brief(tmp_path, "03-fix", cls="urgent", extra="host: laptop", branch="claude/fix")
    d = decide(tmp_path, blocked=True)
    assert d["action"] == "launch" and d["brief"]["name"] == "03-fix"


def test_partial_post_push_hold_file_still_holds_the_slot(tmp_path):
    """#134: a hold file read mid-write (empty/partial JSON) was treated as no hold, so the dispatcher could free the gated slot under the deploy."""
    q = dp.Q(tmp_path)
    hold = tmp_path / "state" / "post-push" / "merge-1219-090000.json"
    hold.parent.mkdir(parents=True)
    for partial in ("", '{"pid": 12'):
        hold.write_text(partial, encoding="utf-8")
        assert dp.post_push_holds(q, "merge-1219-090000", alive=lambda p: False) is True
    os.utime(hold, (1, 1))   # an unreadable file nobody finished writing for minutes is a crashed writer, not a hold
    assert dp.post_push_holds(q, "merge-1219-090000", alive=lambda p: False) is False
    assert dp.post_push_holds(q, "merge-none", alive=lambda p: True) is False
