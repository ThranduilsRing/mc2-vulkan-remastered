"""Hard guards for the 12-17 incidents (owner 12:08: "hard caps on all of these issues. they cannot be allowed to reoccur. lanes need to be
locked from merge slot overrides"). Each test replays the day's sequence and shows the refusal. Incident 3 (console windows) is
scripts/tests/test_no_detached_no_window.py. Nothing here touches the real ops dir, a real slot or a real process."""
import json
import os
import sys
from datetime import datetime
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[2]
for p in (ROOT / "tools" / "ops", ROOT / "tools", ROOT / "scripts"):
    sys.path.insert(0, str(p))
import dispatch as dp  # noqa: E402
import lane_slot  # noqa: E402
import merge_run  # noqa: E402
import slot_lock  # noqa: E402
import watchdog  # noqa: E402

T_LAUNCH = datetime(2026, 12, 17, 11, 33).timestamp()   # lane 202 dispatched into mc2-slot03
T_MERGE = datetime(2026, 12, 17, 11, 36).timestamp()    # merge-1217-113612 took mc2-slot03
T_RELEASE = datetime(2026, 12, 17, 11, 56).timestamp()  # "released slot03: its merge session is finished"
LANE_PID = 48272
MERGE = "claude/merge-1217-113612"


def _ops(tmp_path, monkeypatch):
    ops = tmp_path / "ops"
    (ops / "queue" / "ready").mkdir(parents=True)
    (ops / "state").mkdir(parents=True)
    monkeypatch.setenv("MC2_SLOT_LOCK_OPS", str(ops))
    monkeypatch.setattr(slot_lock, "pid_alive", lambda pid: pid == LANE_PID)   # only lane 202 is alive
    monkeypatch.setattr(dp, "pid_alive", lambda pid: pid == LANE_PID)
    return ops


def _dispatch_lane_202(ops):
    """dispatch.do_launch as at 11:33: claim -> mc2-slot03, start -> pid 48272: running brief + slot lock record."""
    (ops / "queue" / "ready" / "202-engine-arch-01-5-s3-overlay-record-1217.md").write_text(
        "slot:\npid:\nstarted:\nstatus: READY\nclass: impl\nbranch: claude/engine-arch-01-5-s3-1217\n\nDo the work.\n", encoding="utf-8")
    q = dp.Q(ops)
    b = dp.read_queue(q, q.ready)[0]
    ok, txt = dp.do_launch(q, {"brief": b}, T_LAUNCH, claim=lambda br: (True, "A:/Games/mc2-slot03"), start=lambda argv, cwd, log: LANE_PID)
    assert ok, txt
    return q


def test_incident1_merge_never_takes_or_resets_a_live_lane_slot(tmp_path, monkeypatch):
    ops = _ops(tmp_path, monkeypatch)
    q = _dispatch_lane_202(ops)
    rec = json.loads((ops / "state" / "slot-locks" / "mc2-slot03.json").read_text(encoding="utf-8"))
    assert rec["kind"] == "lane" and rec["pid"] == str(LANE_PID) and rec["brief"].startswith("202-") and rec["branch"] == "claude/engine-arch-01-5-s3-1217"
    owner = slot_lock.lane_owner("A:/Games/mc2-slot03", now=T_MERGE)
    assert owner and owner["brief"].startswith("202-")

    # 11:36 the dispatcher's merge pass: slot03 even reads free in a stale status snapshot -> the merge decision never offers a lane slot
    stale = [{"slot": s, "free": True, "retiring": False, "stale": False} for s in ("slot03", "slot04")]
    assert dp.decide_merge({"x": {"first": T_MERGE - 3600}}, None, False, [], stale, False, T_MERGE)["action"] == "idle"

    # lane_slot acquire for the merge branch: only merge slots are candidates and slot03 is lane-owned (claimed) whatever the registry says
    monkeypatch.setattr(lane_slot, "strip_stale_excludes", lambda: None)
    monkeypatch.setattr(lane_slot, "claimed_worktrees", lambda: set())
    monkeypatch.setattr(lane_slot, "slot_info", lambda p, c: dict(path=p, exists=True, clean=True, claimed=False, merged=True, branch=""))
    monkeypatch.setattr(lane_slot, "SLOT_PATHS", ["A:/Games/mc2-slot01", "A:/Games/mc2-slot02", "A:/Games/mc2-slot03"])
    infos = lane_slot.guard_designation(lane_slot.guard_running([lane_slot.slot_info(p, set()) for p in lane_slot.SLOT_PATHS], MERGE), MERGE)
    assert [lane_slot.is_free(i) for i in infos] == [True, True, False]
    lane = lane_slot.guard_designation(lane_slot.guard_running([lane_slot.slot_info(p, set()) for p in lane_slot.SLOT_PATHS], "claude/other"), "claude/other")
    assert [lane_slot.is_free(i) for i in lane] == [False, False, False]   # a lane gets neither the merge slots nor lane 202's slot
    monkeypatch.setattr(lane_slot, "git", lambda *a, **k: pytest.fail("no git call may touch a refused slot"))
    monkeypatch.setattr(lane_slot, "SLOT_PATHS", ["A:/Games/mc2-slot03"])
    with pytest.raises(SystemExit, match="merge slots slot01,slot02 are busy"):
        lane_slot._claim_slot(MERGE, None, False)

    # the dispatcher launching a merge into slot03 anyway (a claim that returned a lane slot): refused, lease freed, nothing started
    monkeypatch.setattr(dp.merge_lease, "acquire", lambda *a, **k: (True, {"session": "s"}))
    released = []
    monkeypatch.setattr(dp.merge_lease, "release", lambda ops_, sess: released.append(sess))
    ok, why = dp.do_merge_launch(q, T_MERGE, claim=lambda b: (True, "A:/Games/mc2-slot03"),
                                 start=lambda *a: pytest.fail("a merge must never start in a lane slot"), release=lambda s: pytest.fail("no release"))
    assert ok is False and "slot_override_refused" in why and released == ["s"]

    # merge_run's every tree mutation in slot03 (prepare, reset --hard, cherry-pick, checkout): exit 13 with a named reason
    me = SimpleNamespace(c=SimpleNamespace(repo="A:/Games/mc2-slot03", window="merge-1217-113612", ops=str(ops)))
    for action in ("prepare", "git reset", "git cherry-pick", "git checkout"):
        with pytest.raises(merge_run.Fallback) as ex:
            merge_run.Merge.guard_slot(me, action)
        assert ex.value.rc == 13 and "slot_override_refused" in ex.value.reason and "202-" in ex.value.reason

    me4 = SimpleNamespace(c=SimpleNamespace(repo="A:/Games/mc2-slot04", window="merge-1217-113612", ops=str(ops)))   # no lane there: still a lane slot
    with pytest.raises(merge_run.Fallback, match="a merge may use only slot01,slot02"):
        merge_run.Merge.guard_slot(me4, "prepare")
    merge_run.Merge.guard_slot(SimpleNamespace(c=SimpleNamespace(repo="A:/Games/mc2-slot01", window="merge-1217-113612", ops=str(ops))), "git reset")

    # 11:56 dispatch "released slot03: its merge session is finished" under the lane: refused, release never called
    sl = {"slot": "slot03", "clean": True, "claim": MERGE, "branch": MERGE}
    assert dp.release_slot(q, sl, T_RELEASE, release=lambda s: pytest.fail("a live lane's slot must not be released")) is False
    assert "release REFUSED slot03" in (ops / "W135-queue.txt").read_text(encoding="utf-8")

    # lane_slot release / release --discard of slot03 by anyone but lane 202's own process tree: refused before any git call
    monkeypatch.setattr(lane_slot, "slot_path", lambda a: "A:/Games/mc2-slot03")
    monkeypatch.setattr(lane_slot, "known_slots", lambda: ["A:/Games/mc2-slot03"])
    for discard in (False, True):
        with pytest.raises(slot_lock.SlotLocked):
            lane_slot.release("slot03", discard=discard)

    # the alarm reaches NOW (watchdog check slot_override_refused)
    alarm = json.loads((ops / "state" / "guard-alarms" / "slot_override_refused.json").read_text(encoding="utf-8"))
    assert len(alarm["hits"]) >= 7
    got = watchdog.collect_guard_alarms(SimpleNamespace(state=ops / "state"), T_RELEASE + 60)
    assert "slot_override_refused" in got and got["slot_override_refused"]["n"] >= 7

    # once lane 202 hands back (brief -> done/), its slot is ordinary again: release passes the lock
    for f in (ops / "queue" / "running").glob("*.md"):
        f.rename(ops / "queue" / "ready" / f.name)
    slot_lock.check("A:/Games/mc2-slot03", None, "release", now=T_RELEASE)


def test_incident1_merge_lock_wait_fails_fast_with_a_named_reason(tmp_path):
    """merge-1217-113612's ninja waited 905 s on the lane's tree lock; a merge now waits at most 60 s and exits 13 naming the holder."""
    me = SimpleNamespace(c=SimpleNamespace())
    env = merge_run.Merge.env(me)
    assert env["MC2_BUILD_LOCK_WAIT"] == "60" == str(merge_run.MERGE_LOCK_WAIT_S)
    log = tmp_path / "build.log"
    log.write_text("[ninja_build] another build holds this tree (pid 48272 since 11:33); waiting\n"
                   "[ninja_build] build64-ninja is being built by another process (pid 48272 since 11:33); not starting a second build in the same tree\n",
                   encoding="utf-8")
    sign = merge_run.infra_sign(str(log))
    assert "is being built by another process (pid 48272" in sign


def test_lane_own_acquire_and_lock_record_lifecycle(tmp_path, monkeypatch):
    """The owning lane itself is never refused (re-acquire of its own branch), and the starting-pid record expires when a launch died."""
    ops = _ops(tmp_path, monkeypatch)
    _dispatch_lane_202(ops)
    slot_lock.check("A:/Games/mc2-slot03", "claude/engine-arch-01-5-s3-1217", "acquire", now=T_MERGE)   # its own branch: passes
    slot_lock.check("A:/Games/mc2-slot03", None, "release", now=T_MERGE, caller_is=lambda pid: pid == str(LANE_PID))   # its own process tree
    slot_lock.write("A:/Games/mc2-slot04", "lane", "claude/y", pid="starting", now=T_LAUNCH)
    assert slot_lock.lane_owner("A:/Games/mc2-slot04", now=T_LAUNCH + 60)
    assert slot_lock.lane_owner("A:/Games/mc2-slot04", now=T_LAUNCH + slot_lock.STARTING_GRACE_S + 1) is None
    assert slot_lock.slot_allowed("A:/Games/mc2-slot01", MERGE) and not slot_lock.slot_allowed("A:/Games/mc2-slot03", MERGE)
    assert not slot_lock.slot_allowed("A:/Games/mc2-slot02", "claude/lane") and slot_lock.slot_allowed("F:/mc2-tmp/wt-pool-01", MERGE)


def test_incident2_zombie_lanes_are_reaped_and_requeued_without_losing_commits(tmp_path, monkeypatch):
    """150 (pid dead since ~00:30), 163 and rebase-198 sat in queue/running with dead pids and no READY line for hours, holding the impl WIP."""
    ops = _ops(tmp_path, monkeypatch)
    logs = tmp_path / "logs"
    logs.mkdir()
    monkeypatch.setenv("MC2_DISPATCH_LOGS", str(logs))
    run = ops / "queue" / "running"
    run.mkdir(parents=True)
    t0 = datetime(2026, 12, 17, 0, 30).timestamp()
    (run / "150-save-flush-before-replace-1216.md").write_text(
        "slot: mc2-slot05\npid: 111\nstarted: 2026-12-16T23:50:00\nslot:\npid:\nstarted:\nstatus: READY\nbranch: claude/save-flush-before-replace-1216\nclass: urgent\n\nDo it.\n", encoding="utf-8")
    (run / "00-rebase-198-tool-gate-1217-7ac251490.md").write_text(
        "slot: mc2-slot06\npid: 222\nstarted: 2026-12-17T11:03:00\nstatus: READY\nbranch: claude/tool-gate-1217\nclass: impl\n\nRebase.\n", encoding="utf-8")
    (run / "202-live.md").write_text(f"slot: mc2-slot03\npid: {LANE_PID}\nstarted: 2026-12-17T11:33:00\nstatus: READY\nbranch: claude/live\nclass: impl\n\nx\n", encoding="utf-8")
    (logs / "150-save-flush-before-replace-1216.log").write_text("last words\n", encoding="utf-8")
    os.utime(logs / "150-save-flush-before-replace-1216.log", (t0, t0))
    (ops / "merge-queue.txt").write_text("HANDBACK 12-17 00-rebase-198-tool-gate-1217-7ac251490 claude/tool-gate-1217 7ac251490 (conflict)\n", encoding="utf-8")
    slot_lock.write("mc2-slot05", "lane", "claude/save-flush-before-replace-1216", brief="150-save-flush-before-replace-1216", pid=111, ops=ops)
    q = dp.Q(ops)
    released, counted = [], []
    now = datetime(2026, 12, 17, 11, 50).timestamp()

    # WIP held: the dead lanes' claimed slots count as busy impl lanes before the reap
    alive = lambda pid: pid == LANE_PID   # noqa: E731 -- only lane 202 (the live one) is alive
    assert dp.reap_zombie_lanes(q, now, alive, release=lambda s: released.append(s) or (True, "ok"), count=lambda b, c: counted.append(b) or 3) == []   # first seen: grace
    texts = dp.reap_zombie_lanes(q, now + dp.ZOMBIE_GRACE_S, alive, release=lambda s: released.append(s) or (True, "ok"), count=lambda b, c: counted.append(b) or 3)
    assert len(texts) == 2 and all(t.startswith("REAPED zombie lane") for t in texts)
    back = (ops / "queue" / "ready" / "150-save-flush-before-replace-1216.md").read_text(encoding="utf-8")
    assert back.startswith("resume: ") and "claude/save-flush-before-replace-1216 holds 3 commit(s)" in back and "never reset" in back
    hdr = dp.parse_brief(ops / "queue" / "ready" / "150-save-flush-before-replace-1216.md")["header"]
    assert hdr["status"] == "READY" and hdr["branch"] == "claude/save-flush-before-replace-1216" and not hdr.get("pid") and not hdr.get("slot")
    assert (ops / "queue" / "done" / "00-rebase-198-tool-gate-1217-7ac251490.md").exists()   # it had a merge-queue line: done, not re-run
    assert (run / "202-live.md").exists() and sorted(released) == ["slot05", "slot06"] and counted == ["claude/save-flush-before-replace-1216"]
    assert slot_lock.read("mc2-slot05", ops) is None
    w = (ops / "W135-queue.txt").read_text(encoding="utf-8")
    assert "REAPED zombie lane 150-save-flush-before-replace-1216: pid 111 dead (sat 682 min)" in w
    z = json.loads((ops / "state" / "guard-alarms" / "lane_zombie.json").read_text(encoding="utf-8"))
    assert "150-save-flush" in z["detail"]
    # the freed WIP: the next pass can launch a READY lane again (the requeued 150 itself is the first candidate)
    d = dp.decide(dp.read_queue(q, q.ready), dp.read_queue(q, q.running), [{"slot": "slot05", "free": True, "retiring": False, "stale": False}],
                  False, 0, False, alive=alive, now=now + dp.ZOMBIE_GRACE_S)
    assert d["action"] == "launch" and d["brief"]["name"] == "150-save-flush-before-replace-1216"


def test_starting_pid_that_never_launched_is_a_zombie(tmp_path, monkeypatch):
    ops = _ops(tmp_path, monkeypatch)
    run = ops / "queue" / "running"
    run.mkdir(parents=True)
    f = run / "163-mc1-settings-briefing-1216.md"
    f.write_text("slot: wt-pool-01\npid: starting\nstarted: 2026-12-17T06:00:00\nstatus: READY\nbranch: claude/mc1-port\n\nx\n", encoding="utf-8")
    b = dp.parse_brief(f)
    assert dp.lane_dead(b, datetime(2026, 12, 17, 6, 10).timestamp()) is False
    assert dp.lane_dead(b, datetime(2026, 12, 17, 6, 16).timestamp()) is True
    b["header"]["pid"] = "manual"
    assert dp.lane_dead(b, datetime(2026, 12, 18).timestamp()) is False   # hand-started: never judged dead here


# ---------------------------------------------------------------------------------------------------------------------------------------------------
# 12:05-12:30 live repro: lane 150 dispatched into mc2-slot03 (queue/running: slot mc2-slot03, pid 58860, NO lane-registry claim). slot03's reflog
# shows "checkout: moving from claude/save-flush-before-replace-1216 to origin/main" at 12:17:46, 12:24:25, 12:26:37, 12:28:35, each 4-8 s after a
# pytest run of test_dispatch: a step() with no injected `release` let the zombie reaper run the REAL `lane_slot.py release slot03 --discard` on the
# live pool (detach + registry claim drop), then launch a REAL `claude` lane from the reaped test brief 170-pc into live slot01.
# SAFETY: every spawn layer below is stubbed to pytest.fail BEFORE a guarded function is called, so a regressed guard fails here and runs nothing.
T_LANE150 = datetime(2026, 12, 17, 12, 5).timestamp()
PID150 = 58860
BR150 = "claude/save-flush-before-replace-1216"


def _no_spawn(monkeypatch):
    import console_child  # noqa: PLC0415
    boom = lambda *a, **k: pytest.fail(f"a test spawned a process: {a[:2]}")   # noqa: E731
    monkeypatch.setattr(dp, "run", boom)
    monkeypatch.setattr(dp.subprocess, "run", boom)
    monkeypatch.setattr(dp.subprocess, "Popen", boom)
    monkeypatch.setattr(console_child, "run_console", boom)


def test_live_repro_a_test_can_never_reach_the_live_pool(tmp_path, monkeypatch):
    """The exact leak: step() with no injected release, past the reaper's grace, on a dead test lane in 'slot03' -> LiveHookFromTest, no spawn."""
    ops = _ops(tmp_path, monkeypatch)
    _no_spawn(monkeypatch)
    run = ops / "queue" / "running"
    run.mkdir(parents=True)
    (run / "170-pc.md").write_text("slot: slot03\npid: 99\nstarted: 2027-01-15T12:00:00\nstatus: READY\nclass: impl\nbranch: claude/pc\n\nDo the work.\n",
                                   encoding="utf-8")
    now = datetime(2027, 1, 15, 12, 0).timestamp()
    dp.save_meta(dp.Q(ops), zombie_seen={"170-pc": now - dp.ZOMBIE_GRACE_S - 1})
    monkeypatch.setattr(dp, "real_commit_count", lambda b, c=None: 0)
    with pytest.raises(dp.LiveHookFromTest, match="release --discard reached the LIVE pool"):
        dp.step(ops, "launch", now, [], False, alive=lambda pid: False, claim=lambda b: pytest.fail("claim"), start=lambda *a: pytest.fail("start"))
    for hook in (lambda: dp.real_release("slot03"), lambda: dp.real_release_lane("slot03"), lambda: dp.real_claim("claude/pc"),
                 lambda: dp.real_claim_pool("claude/pc"), lambda: dp.real_trigger()):
        with pytest.raises(dp.LiveHookFromTest):
            hook()
    import ast  # noqa: PLC0415
    import inspect  # noqa: PLC0415
    for fn in (dp.real_start, dp.real_kill):   # never called, even stubbed: their first statement (after a docstring) must be the guard
        body = [s for s in ast.parse(inspect.getsource(fn)).body[0].body if not (isinstance(s, ast.Expr) and isinstance(s.value, ast.Constant))]
        assert ast.unparse(body[0]).startswith("live_hook("), fn.__name__
    # second layer, below dispatch: no git mutation of a live slot or the live tools tree from any test (children inherit PYTEST_CURRENT_TEST)
    for path in ("A:/Games/mc2-slot03", "A:\\Games\\mc2-slot01", "A:/Games/mc2-maintools"):
        with pytest.raises(slot_lock.SlotLocked, match="slot_test_leak"):
            lane_slot.git(path, "switch", "--detach", "origin/main")
        with pytest.raises(slot_lock.SlotLocked, match="slot_test_leak"):
            merge_run.sh(["git", "-C", path, "checkout", "-q", "--detach", "origin/main"])
    slot_lock.refuse_live_from_test("A:/Games/mc2-slot03", ["status", "--porcelain"])   # reads stay allowed (not executed here)
    slot_lock.refuse_live_from_test(str(tmp_path / "mc2-slot03"), ["switch", "--detach", "x"])   # temp trees are the tests' own


def test_live_repro_refresh_free_and_release_never_move_lane150_without_a_registry_claim(tmp_path, monkeypatch):
    """Lane 150 holds slot03 only through queue/running (live pid, no registry claim, clean tree, merged/archived branch, so is_free() is True):
    refresh-free (post_push after every main push) and release must both leave it alone with no git call; dispatch's launch owns it atomically."""
    ops = _ops(tmp_path, monkeypatch)
    _no_spawn(monkeypatch)
    run = ops / "queue" / "running"
    run.mkdir(parents=True)
    brief150 = run / "150-save-flush-before-replace-1216.md"
    brief150.write_text(f"slot: mc2-slot03\npid: {PID150}\nstarted: 2026-12-17T12:05:29\nstatus: READY\nclass: impl\nbranch: {BR150}\n\nDo the work.\n",
                        encoding="utf-8")
    monkeypatch.setattr(slot_lock, "pid_alive", lambda pid: pid == PID150)
    monkeypatch.setattr(lane_slot, "SLOT_PATHS", ["A:/Games/mc2-slot03"])
    monkeypatch.setattr(lane_slot, "claimed_worktrees", lambda: set())   # the missing registry claim
    monkeypatch.setattr(lane_slot, "slot_info", lambda p, c: dict(path=p, exists=True, clean=True, claimed=False, merged=True, branch=BR150))
    assert lane_slot.is_free(lane_slot.slot_info("A:/Games/mc2-slot03", set()))   # the registry/tree view alone says free: the hole
    gits = []
    monkeypatch.setattr(lane_slot, "git", lambda root, *a, **k: gits.append((root, a)) or (0, "d" * 40, ""))
    monkeypatch.setattr(lane_slot, "_start_warm", lambda *a, **k: pytest.fail("refresh-free warmed (switched) a live lane's slot"))
    monkeypatch.setattr(lane_slot, "_start_unit_warm", lambda *a, **k: pytest.fail("unit warm on a live lane's slot"))
    monkeypatch.setattr(lane_slot, "_slot_lock", lambda name: __import__("contextlib").nullcontext())
    assert lane_slot.refresh_free(target="origin/main", root=str(tmp_path)) == []
    assert not [g for g in gits if "slot03" in g[0]], gits    # only the tip lookup in root: nothing ran in slot03
    monkeypatch.setattr(lane_slot, "slot_path", lambda a: "A:/Games/mc2-slot03")
    monkeypatch.setattr(lane_slot, "known_slots", lambda: ["A:/Games/mc2-slot03"])
    gits.clear()
    for discard in (False, True):
        with pytest.raises(slot_lock.SlotLocked, match="150-save-flush"):
            lane_slot.release("slot03", discard=discard)
    assert gits == []
    # dispatch's launch writes the lock record (atomic replace) before the brief moves: owned from the first instant, registry or not
    brief150.unlink()
    assert slot_lock.lane_owner("A:/Games/mc2-slot03", now=T_LANE150) is None
    ready = ops / "queue" / "ready" / "150-save-flush-before-replace-1216.md"
    ready.write_text(f"status: READY\nclass: impl\nbranch: {BR150}\n\nDo the work.\n", encoding="utf-8")
    seen = {}

    def start(argv, cwd, log):
        seen["owner"] = slot_lock.lane_owner("A:/Games/mc2-slot03", now=T_LANE150)   # mid-launch, before the pid exists
        return PID150
    ok, _ = dp.do_launch(dp.Q(ops), {"brief": dp.parse_brief(ready)}, T_LANE150, claim=lambda br: (True, "A:/Games/mc2-slot03"), start=start)
    assert ok and seen["owner"] and seen["owner"]["brief"] == "150-save-flush-before-replace-1216"
    rec = slot_lock.read("A:/Games/mc2-slot03")
    assert rec["kind"] == "lane" and rec["pid"] == str(PID150) and rec["branch"] == BR150
