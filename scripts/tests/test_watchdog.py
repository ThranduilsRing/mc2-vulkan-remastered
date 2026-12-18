"""watchdog: one fixture per detection row of qc-combined-1210.md section (a); nothing here touches the box, a process or the real ops dir."""
import json
import os
import sys
from datetime import datetime, timezone

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "ops"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import pytest  # noqa: E402
import proof_gc  # noqa: E402
import watchdog as wd  # noqa: E402

NOW = 1_800_000_000.0

SPAWNED = []


@pytest.fixture(autouse=True)
def _never_start_a_real_gc_or_sweep(monkeypatch):
    """A default-actions pass would run `lane_slot.py gc` and start the detached proofs sweep: stub both so no test can touch real installs or proofs."""
    SPAWNED.clear()
    monkeypatch.setattr(wd, "run", lambda argv, timeout, cwd=None: (0, "[lane_slot] gc freed 0.00 GB in 0 dirs"))
    monkeypatch.setattr(proof_gc, "_spawn_detached", lambda argv: SPAWNED.append(argv) or type("P", (), {"pid": 1})())


def test_proof_gc_action_spawns_detached_once_per_lease_and_never_inline(tmp_path, monkeypatch):
    monkeypatch.setattr(proof_gc, "sweep", lambda *a, **k: (_ for _ in ()).throw(AssertionError("inline sweep")))
    p = paths(tmp_path)
    p.state.mkdir(parents=True)
    ok, txt = wd.act_proof_gc(p, NOW)
    assert ok and "detached" in txt and len(SPAWNED) == 1 and SPAWNED[0][-2:] == ["--apply", "--symbols"]
    assert wd.act_proof_gc(p, NOW + 600) == (None, "") and len(SPAWNED) == 1   # 24 h lease held
    r = run_pass(tmp_path, readings(now=NOW + 700), now=NOW + 700, actions={"proof_gc": lambda: wd.act_proof_gc(p, NOW + 700)})
    assert len(SPAWNED) == 1 and r is not None


def gpu(i, util, procs=0):
    return {"index": i, "util_pct": util, "waiters": 0, "procs": [{"pid": 1 + k, "name": f"/workspace/lanes/x{k}/install/mc2"} for k in range(procs)]}


def doc(now=NOW, utils=(60, 60, 60, 0), stopped=False, problems=(), waiters=0, holders=(), free=60, hb=10, procs=(0, 0, 0, 0)):
    return {"time": datetime.fromtimestamp(now, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"), "ok": True,
            "gpus": [gpu(i, u, procs[i]) for i, u in enumerate(utils)], "filler": {"stopped": stopped},
            "supervisor": {"heartbeat_age_s": hb, "alive": True, "gate_gpu": {"gate_gpu": 3, "gate_active": False}},
            "disk": {"free_gb": free, "floor_gb": 15}, "problems": list(problems), "warnings": [],
            "build_queue": {"holders": [{"lane": h} for h in holders], "waiters": [{"lane": "w"}] * waiters}}


def readings(now=NOW, **kw):
    r = {"now": now, "box": {"doc": doc(now), "err": None}, "lease": {"err": None, "box_until": None, "stop_mtime": None, "box_now": now},
         "pc_pause_until": None, "slots": {"slots": [{"slot": "slot01", "free": False}], "claims": [], "err": None},
         "merge_lines": [], "merge_hb": now, "launch_backlog": 0,
         "jobs": {"jobs": [], "any_open": False, "names": set()}, "w135": [], "drives": {"A:/": 500.0},
         "main_red": {"rc": 0, "text": "ok"}, "qc_age": None}
    r.update(kw)
    return r


def paths(tmp_path):
    return wd.Paths(tmp_path)


def run_pass(tmp_path, rd, now=NOW, actions=None, inject=None):
    return wd.pass_once(paths(tmp_path), now=now, readings=rd, actions=actions or {}, inject=inject)


def status(r, check):
    return r["state"]["checks"][check]["status"]


def w135(tmp_path):
    f = tmp_path / "W135-queue.txt"
    return f.read_text(encoding="utf-8").splitlines() if f.exists() else []


def test_clear_state_writes_empty_alarms(tmp_path):
    r = run_pass(tmp_path, readings())
    assert r["alarms"] == "" and (tmp_path / "state" / "ALARMS").read_text() == ""
    assert json.loads((tmp_path / "state" / "watchdog.json").read_text())["last_run"] == NOW


def test_stop_without_lease_16_min_restarts_filler(tmp_path):
    called = []
    le = {"err": None, "box_until": None, "stop_mtime": NOW - 960, "box_now": NOW}
    rd = readings(box={"doc": doc(stopped=True, utils=(50, 50, 50, 0)), "err": None}, lease=le)
    r = run_pass(tmp_path, rd, actions={"filler_restart": lambda: (called.append(1) or True, "restarted the idle filler")})
    assert called == [1]
    assert any(ln.endswith("WATCHDOG AUTO filler_stop restarted the idle filler") or "WATCHDOG AUTO filler_stop" in ln for ln in w135(tmp_path))
    assert status(r, "filler_stop") == "OK"


def test_stop_with_valid_lease_is_not_an_alarm(tmp_path):
    le = {"err": None, "box_until": NOW + 3600, "stop_mtime": NOW - 3000, "box_now": NOW}
    rd = readings(box={"doc": doc(stopped=True, utils=(50, 50, 50, 0)), "err": None}, lease=le)
    r = run_pass(tmp_path, rd)
    assert status(r, "filler_stop") == "OK"


def test_stop_with_expired_lease_alarms_and_pc_lease_counts(tmp_path):
    le = {"err": None, "box_until": NOW - 60, "stop_mtime": NOW - 3000, "box_now": NOW}
    rd = readings(box={"doc": doc(stopped=True, utils=(50, 50, 50, 0)), "err": None}, lease=le)
    r = run_pass(tmp_path, rd)  # no action registered -> ALARM
    assert status(r, "filler_stop") == "ALARM"
    t2 = tmp_path / "b"
    rd2 = readings(box={"doc": doc(stopped=True, utils=(50, 50, 50, 0)), "err": None}, lease=le, pc_pause_until=NOW + 600)
    assert status(run_pass(t2, rd2), "filler_stop") == "OK"


def test_stop_with_merge_ticket_queued_does_not_restart(tmp_path):
    called = []
    le = {"err": None, "box_until": None, "stop_mtime": NOW - 960, "box_now": NOW}
    rd = readings(box={"doc": doc(stopped=True, utils=(50, 50, 50, 0), holders=("merge-A_x",)), "err": None}, lease=le)
    r = run_pass(tmp_path, rd, actions={"filler_restart": lambda: (called.append(1) or True, "x")})
    assert called == [] and status(r, "filler_stop") == "ALARM"


def test_gpu_10pct_for_11_min_with_backlog_alarms(tmp_path):
    t = NOW
    for step in range(3):  # 5-minute cadence: samples at 0, 5.5 and 11 min
        rd = readings(now=t, box={"doc": doc(now=t, utils=(10, 10, 10, 0), waiters=2), "err": None})
        r = run_pass(tmp_path, rd, now=t)
        if step < 2:
            assert status(r, "box_idle") == "OK"
        t += 330
    assert status(r, "box_idle") == "ALARM"
    assert any("WATCHDOG ALARM box_idle" in ln for ln in w135(tmp_path))
    assert "box_idle" in r["alarms"] and r["new_alarm"]


def test_gpu_idle_without_backlog_still_alarms_as_empty_queue(tmp_path):
    for t in (NOW, NOW + 700):
        r = run_pass(tmp_path, readings(now=t, box={"doc": doc(now=t, utils=(0, 0, 0, 0)), "err": None}), now=t)
    assert status(r, "box_idle") == "ALARM" and "no queued work" in r["state"]["checks"]["box_idle"]["detail"]


# ---- filler_dead: a filler that is not STOPped but runs no jobs (gap review fix 5)
def le_log(age_s, now=NOW):
    return {"err": None, "box_until": None, "stop_mtime": None, "box_now": now, "filler_log_mtime": None if age_s is None else now - age_s}


def filler_doc(utils, now=NOW):
    d = doc(now=now, utils=utils)
    d["filler"] = {"stopped": False, "workers": {"0": {"alive": True}, "1": {"alive": True}}}
    return d


def test_filler_dead_when_running_but_no_log_for_30_min_and_gpus_idle(tmp_path):
    for t in (NOW, NOW + 60):
        rd = readings(now=t, box={"doc": filler_doc((0, 0, 0, 0), t), "err": None}, lease=le_log(40 * 60, t))
        r = run_pass(tmp_path, rd, now=t)
    assert status(r, "filler_dead") == "ALARM" and "2/2 workers alive" in r["state"]["checks"]["filler_dead"]["detail"]


def test_filler_dead_quiet_when_logs_fresh_gpus_busy_stopped_or_lease_unreadable(tmp_path):
    for utils, le, stopped in (((0, 0, 0, 0), le_log(5 * 60), False), ((70, 70, 70, 0), le_log(90 * 60), False)):
        for t in (NOW, NOW + 60):
            r = run_pass(tmp_path, readings(now=t, box={"doc": filler_doc(utils, t), "err": None}, lease=le), now=t)
        assert status(r, "filler_dead") == "OK"
    d = filler_doc((0, 0, 0, 0))
    d["filler"]["stopped"] = True
    r = run_pass(tmp_path, readings(box={"doc": d, "err": None}, lease=le_log(90 * 60)))
    assert status(r, "filler_dead") == "OK"
    r = run_pass(tmp_path, readings(box={"doc": filler_doc((0, 0, 0, 0)), "err": None}, lease={"err": "lease probe failed", "box_now": NOW}))
    assert status(r, "filler_dead") == "OK"


def test_filler_dead_when_no_log_exists_at_all(tmp_path):
    for t in (NOW, NOW + 60):
        r = run_pass(tmp_path, readings(now=t, box={"doc": filler_doc((0, 0, 0, 0), t), "err": None}, lease=le_log(None, t)), now=t)
    assert status(r, "filler_dead") == "ALARM" and "ever" in r["state"]["checks"]["filler_dead"]["detail"]


def test_merge_head_31_min_alarms_and_60_pushes(tmp_path):
    rd = readings(merge_lines=["# header", "a1 111 DONE abc", "box-x 222 notes"])
    assert status(run_pass(tmp_path, rd), "merge_head") == "OK"
    r = run_pass(tmp_path, readings(now=NOW + 31 * 60, merge_lines=rd["merge_lines"], merge_hb=NOW + 31 * 60), now=NOW + 31 * 60)
    assert status(r, "merge_head") == "ALARM" and "OWNER-PUSH" not in r["alarms"]
    r = run_pass(tmp_path, readings(now=NOW + 61 * 60, merge_lines=rd["merge_lines"], merge_hb=NOW + 61 * 60), now=NOW + 61 * 60)
    assert "OWNER-PUSH" in r["alarms"]


def test_merge_head_advance_clears(tmp_path):
    ml = ["x 1 notes", "y 2 notes"]
    run_pass(tmp_path, readings(merge_lines=ml))
    t = NOW + 2400
    run_pass(tmp_path, readings(now=t, merge_lines=ml, merge_hb=t), now=t)
    t2 = t + 60
    r = run_pass(tmp_path, readings(now=t2, merge_lines=["x 1 DONE aaa", "y 2 notes"], merge_hb=t2), now=t2)
    assert status(r, "merge_head") == "OK" and any("CLEAR merge_head" in ln for ln in w135(tmp_path))


def test_merge_heartbeat_stale_and_missing(tmp_path):
    ml = ["x 1 notes"]
    r = run_pass(tmp_path, readings(merge_lines=ml, merge_hb=NOW - 16 * 60))
    assert status(r, "merge_heartbeat") == "ALARM"
    r = run_pass(tmp_path / "b", readings(merge_lines=ml, merge_hb=None))
    assert status(r, "merge_heartbeat") == "UNKNOWN"


def test_stale_or_failed_box_reading_is_unknown_alarm(tmp_path):
    for t in (NOW, NOW + 60):  # two probes
        r = run_pass(tmp_path, readings(now=t, box={"doc": None, "err": "box unreachable: ssh"}), now=t)
    assert status(r, "box_unreachable") == "UNKNOWN" and "UNKNOWN box_unreachable" in r["alarms"]
    assert any("WATCHDOG ALARM box_unreachable UNKNOWN" in ln for ln in w135(tmp_path))
    old = doc(now=NOW - 3600)
    for t in (NOW, NOW + 60):
        r = run_pass(tmp_path / "s", readings(now=t, box={"doc": old, "err": None}), now=t)
    assert status(r, "box_unreachable") == "UNKNOWN" and status(r, "box_idle") == "UNKNOWN"


def test_overwidth_ninja_alarm_only(tmp_path):
    prob = "running ninja -j sum 60 > BUILD_JOBS 30 (1:-j30, 2:-j30)"
    for t in (NOW, NOW + 60):
        r = run_pass(tmp_path, readings(now=t, box={"doc": doc(now=t, problems=[prob]), "err": None}), now=t)
    assert status(r, "box_ninja_width") == "ALARM" and "nothing is killed" in r["state"]["checks"]["box_ninja_width"]["detail"]


def test_affinity_and_game_pins(tmp_path):
    for t in (NOW, NOW + 60):
        d = doc(now=t, problems=["engine pid 9 (GPU 0) affinity [8] is not inside GPU 0's cores [0]"], procs=(2, 0, 0, 0))
        r = run_pass(tmp_path, readings(now=t, box={"doc": d, "err": None}), now=t)
    assert status(r, "box_affinity") == "ALARM" and status(r, "box_game_pins") == "ALARM"


def test_drive_and_box_disk_and_supervisor(tmp_path):
    for t in (NOW, NOW + 60):
        d = doc(now=t, free=5, hb=900)
        r = run_pass(tmp_path, readings(now=t, box={"doc": d, "err": None}, drives={"C:/": 12.0}), now=t)
    assert [status(r, c) for c in ("drive_space", "box_disk", "box_supervisor")] == ["ALARM"] * 3


def test_pc_slot_free_with_backlog_20_min(tmp_path):
    rd = lambda t: readings(now=t, slots={"slots": [{"slot": "slot06", "free": True}], "claims": [], "err": None}, launch_backlog=2)
    assert status(run_pass(tmp_path, rd(NOW)), "pc_slot_free") == "OK"
    assert status(run_pass(tmp_path, rd(NOW + 1300), now=NOW + 1300), "pc_slot_free") == "ALARM"


def job(name, status_, **kw):
    j = {"name": name, "job": "task-aaa-bbb", "at": NOW - 3000, "row_state": "open", "job_json": {"status": status_, "pid": 5}, "job_err": None,
         "log_mtime": NOW - 10, "result_text": ""}
    j.update(kw)
    return j


def test_job_states_each_alarm(tmp_path):
    jobs = [job("failed-lane", "failed"),
            job("refused-lane", "completed", result_text="I can't help with that request."),
            job("asked-lane", "completed", result_text="Done most of it. Which option do you want me to take?"),
            job("ghost-lane", "running", at=NOW - 300, job_json={"status": "running"}, log_mtime=None),
            job("stall-lane", "running", log_mtime=NOW - 1300),
            job("fine-lane", "running"), job("done-lane", "completed", result_text="All done, tip abc123.")]
    r = run_pass(tmp_path, readings(jobs={"jobs": jobs, "any_open": True, "names": {j["name"] for j in jobs}}))
    got = {k for k, v in r["state"]["checks"].items() if k.startswith("job:") and v["status"] == "ALARM"}
    assert got == {"job:failed-lane:FAILED", "job:refused-lane:REFUSED", "job:asked-lane:ASKED", "job:ghost-lane:GHOST", "job:stall-lane:STALL"}


def test_ack_holds_until_clear_and_empties_alarms(tmp_path):
    p = paths(tmp_path)
    rd = readings(jobs={"jobs": [job("f", "failed")], "any_open": False, "names": {"f"}})
    run_pass(tmp_path, rd)
    st = wd.load_state(p)
    assert wd.ack(st, "job:f:FAILED", NOW).endswith("ACKED")
    wd.save_state(p, st)
    r = run_pass(tmp_path, rd, now=NOW + 60)
    assert status(r, "job:f:FAILED") == "ACKED" and r["alarms"] == ""
    r = run_pass(tmp_path, readings(), now=NOW + 120)
    assert status(r, "job:f:FAILED") == "OK" and any("CLEAR job:f:FAILED" in ln for ln in w135(tmp_path))


def test_ghost_launch_line(tmp_path):
    local = datetime.fromtimestamp(NOW - 1500).strftime("%H:%M")
    ln = f"{local} LANE phantom-1 LAUNCHED (Sonnet, slot01)."
    r = run_pass(tmp_path, readings(w135=[ln]))
    assert status(r, "ghost_launch:phantom-1") == "ALARM"
    r = run_pass(tmp_path / "b", readings(w135=[ln], jobs={"jobs": [], "any_open": False, "names": {"phantom-1"}}))
    assert "ghost_launch:phantom-1" not in r["state"]["checks"]


def test_main_red_blocks_merges(tmp_path):
    r = run_pass(tmp_path, readings(main_red={"rc": 1, "text": "main abc is RED"}))
    assert status(r, "main_red") == "ALARM" and (tmp_path / "state" / "MERGE_BLOCKED").exists() and "OWNER-PUSH" in r["alarms"]
    r = run_pass(tmp_path, readings(main_red={"rc": 0, "text": "ok"}), now=NOW + 60)
    assert not (tmp_path / "state" / "MERGE_BLOCKED").exists()
    r = run_pass(tmp_path / "u", readings(main_red={"rc": None, "text": "git fetch failed"}))
    assert status(r, "main_red") == "UNKNOWN"


def test_inject_box_idle_writes_w135_alarm_line(tmp_path):
    seen = []
    p = paths(tmp_path)
    r = wd.pass_once(p, now=NOW, readings=readings(), inject="box_idle", actions={}, notify=seen.append)
    assert any("WATCHDOG ALARM box_idle [INJECTED]" in ln for ln in w135(tmp_path)) and seen and "box_idle" in r["alarms"]
    r = wd.pass_once(p, now=NOW + 60, readings=readings(now=NOW + 60), actions={})
    assert any("WATCHDOG CLEAR box_idle" in ln for ln in w135(tmp_path)) and r["alarms"] == ""


def test_exit_on_alarm_only_for_new(tmp_path):
    rd = readings(main_red={"rc": 1, "text": "RED"})
    assert run_pass(tmp_path, rd)["new_alarm"] is True
    assert run_pass(tmp_path, rd, now=NOW + 60)["new_alarm"] is False


def test_refusal_regex_ignores_reports_that_mention_refusal():
    import watchdog
    real = "**PASS** Windows build `[ff80f3a85c6b, MEASURED]`. Full unit and lint **NOT RUN** after Box refused admission `[c7c246be0, NOT RUN]`."
    real2 = "- **NOT RUN** for the build. The box refused the earlier `21571693b` run at admission because CPU load and pressure exceeded its limits."
    assert not watchdog.REFUSAL.search(real[:300]) and not watchdog.REFUSAL.search(real2[:300])
    assert watchdog.REFUSAL.search("I can't help with that request.")
    assert watchdog.REFUSAL.search("I'm unable to help with this.")


# ---- orch_silent: orchestrator liveness / reboot alarm (claudewatch-gap-review-1211 fix 2)
def orch(last, boot=None, err=None):
    return {"last": last, "boot": boot, "err": err}


def test_orch_reboot_newer_than_last_turn_alarms_after_grace(tmp_path):
    rd = readings(orch=orch(NOW - 3 * 3600, boot=NOW - 2 * 3600))
    r = run_pass(tmp_path, rd)
    assert status(r, "orch_silent") == "ALARM"
    assert "REBOOTED" in r["state"]["checks"]["orch_silent"]["detail"]
    assert any("WATCHDOG ALARM orch_silent" in ln for ln in w135(tmp_path))


def test_orch_reboot_inside_grace_is_quiet_and_resume_clears(tmp_path):
    rd = readings(orch=orch(NOW - 3600, boot=NOW - 60))
    assert status(run_pass(tmp_path, rd), "orch_silent") == "OK"
    run_pass(tmp_path, readings(orch=orch(NOW - 3 * 3600, boot=NOW - 2 * 3600)))
    r = run_pass(tmp_path, readings(orch=orch(NOW - 10, boot=NOW - 2 * 3600)), now=NOW + 10)
    assert status(r, "orch_silent") == "OK"
    assert any("CLEAR orch_silent" in ln for ln in w135(tmp_path))


def test_orch_silent_over_20_min_alarms_only_while_lanes_open(tmp_path):
    quiet = orch(NOW - 25 * 60, boot=NOW - 86400)
    assert status(run_pass(tmp_path, readings(orch=quiet)), "orch_silent") == "OK"   # nothing open: an idle orchestrator is fine
    claims = {"slots": [{"slot": "slot01", "free": False}], "claims": ["lane-a"], "err": None}
    r = run_pass(tmp_path, readings(orch=quiet, slots=claims))
    assert status(r, "orch_silent") == "ALARM" and "25 min" in r["state"]["checks"]["orch_silent"]["detail"]
    r = run_pass(tmp_path, readings(orch=orch(NOW - 5 * 60, boot=NOW - 86400), slots=claims), now=NOW + 5)
    assert status(r, "orch_silent") == "OK"


def test_orch_open_merge_item_counts_as_open_lane(tmp_path):
    rd = readings(orch=orch(NOW - 30 * 60, boot=NOW - 86400), merge_lines=["box-x CHECKED abc"])
    assert status(run_pass(tmp_path, rd), "orch_silent") == "ALARM"


def test_orch_unreadable_is_unknown(tmp_path):
    r = run_pass(tmp_path, readings(orch=orch(None, boot=NOW - 100, err="cannot read C:/x")))
    assert status(r, "orch_silent") == "OK"   # probes=2: the first miss is not yet an alarm
    r = run_pass(tmp_path, readings(orch=orch(None, boot=NOW - 100, err="cannot read C:/x")), now=NOW + 60)
    assert status(r, "orch_silent") == "UNKNOWN"


def test_collect_orch_reads_newest_transcript_and_never_writes(tmp_path, monkeypatch):
    d = tmp_path / "proj"
    d.mkdir()
    for name, age in (("a.jsonl", 500), ("b.jsonl", 100)):
        (d / name).write_text("x")
        os.utime(d / name, (NOW - age, NOW - age))
    monkeypatch.setenv("MC2_ORCH_DIR", str(d))
    out = wd.collect_orch(wd.Paths(tmp_path / "ops"), w135_lines=["03:00 WATCHDOG ALARM x"], now=NOW)
    assert out["last"] == NOW - 100 and out["err"] is None
    assert sorted(f.name for f in d.iterdir()) == ["a.jsonl", "b.jsonl"]


def test_w135_last_activity_skips_watchdog_lines():
    now = datetime(2026, 12, 11, 4, 40).timestamp()
    t = wd.w135_last_activity(["04:27 orch: resumed", "04:30 WATCHDOG CLEAR main_red ok", "garbage"], now)
    assert t == datetime(2026, 12, 11, 4, 27).timestamp()
    assert wd.w135_last_activity(["23:50 late line"], now) == datetime(2026, 12, 10, 23, 50).timestamp()
    assert wd.w135_last_activity(["04:30 WATCHDOG x"], now) is None


# ---- auto-verify main when UNVERIFIED (gap review fix 4)
UNVER = {"rc": 1, "text": "main_red_alarm: UNVERIFIED: main b44d6be18 has no gate record 31 min after its commit; run `main_red_alarm.py verify`"}


def test_unverified_main_starts_one_verify_and_keeps_the_alarm(tmp_path):
    calls = []
    acts = {"main_verify": lambda: (calls.append(1) or True, "started main_red_alarm.py verify (pid 7)")}
    r = run_pass(tmp_path, readings(main_red=UNVER), actions=acts)
    assert calls == [1]
    assert status(r, "main_red") == "ALARM"                       # starting a verify does not clear the alarm
    assert (tmp_path / "state" / "MERGE_BLOCKED").exists()
    assert any("WATCHDOG AUTO main_red started main_red_alarm.py verify" in ln for ln in w135(tmp_path))
    run_pass(tmp_path, readings(main_red=UNVER, now=NOW + 300), now=NOW + 300, actions=acts)
    assert calls == [1]                                           # cooldown: not again 5 min later
    run_pass(tmp_path, readings(main_red=UNVER, now=NOW + 1300), now=NOW + 1300, actions=acts)
    assert calls == [1, 1]                                        # NO_VERDICT / failed start retried after the cooldown


def test_verify_not_started_for_red_fetch_failure_unreachable_box_or_running_verify(tmp_path):
    calls = []
    acts = {"main_verify": lambda: (calls.append(1) or True, "x")}
    run_pass(tmp_path, readings(main_red={"rc": 1, "text": "main_red_alarm: RED: main abc is RED: gate failed"}), actions=acts)
    run_pass(tmp_path, readings(main_red={"rc": 1, "text": "main_red_alarm: UNVERIFIED: fetch failed"}), actions=acts)
    run_pass(tmp_path, readings(main_red=UNVER, box={"doc": None, "err": "box unreachable"}), actions=acts)
    assert calls == []
    run_pass(tmp_path, readings(main_red=UNVER), actions={"main_verify": lambda: (None, "")})   # single-flight no-op: no W135 line, no cooldown
    assert not any("AUTO main_red" in ln for ln in w135(tmp_path))
    run_pass(tmp_path, readings(main_red=UNVER), actions=acts, now=NOW + 5)
    assert calls == [1]


def test_fresh_verdict_waits_for_cache_instead_of_relaunching(tmp_path):
    calls = []
    acts = {"main_verify": lambda: (calls.append(1) or True, "x")}
    run_pass(tmp_path, readings(main_red=UNVER), actions=acts)
    rec = tmp_path / "state" / "main-verify.json"
    rec.write_text("{}")
    os.utime(rec, (NOW + 1500, NOW + 1500))                        # the verify finished; heavy cache still says UNVERIFIED
    run_pass(tmp_path, readings(main_red=UNVER, now=NOW + 1600), now=NOW + 1600, actions=acts)
    assert calls == [1]


def test_act_main_verify_is_single_flight(tmp_path, monkeypatch):
    class P:
        pid = 4242
    started = []
    monkeypatch.setattr(wd.console_child, "run_console", lambda launch, argv, **kw: (started.append(argv) or P()))
    monkeypatch.setattr(wd, "pid_alive", lambda pid: pid == 4242)
    p = paths(tmp_path)
    ok, txt = wd.act_main_verify(p)
    assert ok is True and "pid 4242" in txt and (tmp_path / "state" / "main-verify.lock").read_text() == "4242"
    assert started[0][-1] == "verify" and "main_red_alarm.py" in started[0][-4]
    assert wd.act_main_verify(p) == (None, "") and len(started) == 1       # a live verify blocks a second
    monkeypatch.setattr(wd, "pid_alive", lambda pid: False)               # dead pid: its lock is stale and gets replaced
    assert wd.act_main_verify(p)[0] is True and len(started) == 2


def test_pid_alive_sees_this_process_and_not_a_bogus_one():
    assert wd.pid_alive(os.getpid()) and not wd.pid_alive(0) and not wd.pid_alive(2**30)


def test_collect_lease_reads_newest_filler_log_mtime(monkeypatch):
    import box_run
    asked = []
    monkeypatch.setattr(box_run, "ssh_out", lambda cmd: (asked.append(cmd) or "STOPUNTIL=\nSTOPMT=\nNOW=1800000000\nFILLERLOG=1799990000\n"))
    out = wd.collect_lease()
    assert out["filler_log_mtime"] == 1799990000.0 and out["box_now"] == 1800000000.0 and "filler/logs/gpu*.log" in asked[0]
    monkeypatch.setattr(box_run, "ssh_out", lambda cmd: "NOW=1800000000\nFILLERLOG=\n")
    assert wd.collect_lease()["filler_log_mtime"] is None


# ---- noise fixes (gap review fix 6)
def test_merged_and_look_lines_are_not_open_merge_items():
    lines = ["box-rscale-fix r 63062 MERGED 424f4f11ee (x)", "box-gameplay-a 5ae0 LOOK (do not merge w/o owner OK)", "# c", "real-item abc CHECKED", "x DONE y", "z SKIP"]
    assert wd.open_merge_items(lines) == ["real-item abc CHECKED"]


def test_merge_head_ignores_look_head_and_landed_items(tmp_path):
    rd = readings(merge_lines=["box-gameplay-a 5ae0 LOOK (owner)", "box-rscale-fix r 1 MERGED 424f"])
    t = NOW
    for _ in range(3):
        r = run_pass(tmp_path, readings(now=t, merge_lines=rd["merge_lines"]), now=t)
        t += 1200
    assert status(r, "merge_head") == "OK" and status(r, "merge_heartbeat") == "OK"


def test_merge_hb_mtime_uses_newest_of_hb_dir_and_legacy_file(tmp_path):
    p = paths(tmp_path)
    assert wd.merge_hb_mtime(p) is None
    (tmp_path / "state" / "hb").mkdir(parents=True)
    legacy = tmp_path / "state" / "merge.heartbeat"
    legacy.write_text("x")
    os.utime(legacy, (NOW - 9000, NOW - 9000))
    assert wd.merge_hb_mtime(p) == NOW - 9000                       # the unwritten legacy file alone is the old (false) STALL source
    fresh = tmp_path / "state" / "hb" / "merge-modvar"
    fresh.write_text("{}")
    os.utime(fresh, (NOW - 60, NOW - 60))
    (tmp_path / "state" / "hb" / "sonnet-1").write_text("{}")       # non-merge agents do not count
    assert wd.merge_hb_mtime(p) == NOW - 60


# ---- heartbeat STALLs of live Claude agents reach ALARMS (gap review fix 7)
def test_stale_agent_heartbeat_alarms_and_clears_when_it_beats_again(tmp_path):
    hb = [{"name": "merge-modvar", "age_s": 4 * 3600, "note": "verify running"}, {"name": "veg-062", "age_s": 300, "note": "building"}]
    r = run_pass(tmp_path, readings(hb=hb))
    assert status(r, "agent_stall:merge-modvar") == "ALARM" and "verify running" in r["alarms"]
    assert "agent_stall:veg-062" not in r["state"]["checks"]
    hb[0]["age_s"] = 30
    r = run_pass(tmp_path, readings(hb=hb), now=NOW + 60)
    assert status(r, "agent_stall:merge-modvar") == "OK"
    assert any("CLEAR agent_stall:merge-modvar" in ln for ln in w135(tmp_path))


def test_finished_legacy_and_ancient_heartbeats_are_not_alarms(tmp_path):
    hb = [{"name": "merge-box4", "age_s": 5 * 3600, "note": "DONE: pushed fdaca5873d"}, {"name": "merge", "age_s": 5 * 3600, "note": "x"},
          {"name": "crash-main-1", "age_s": 5 * 3600, "note": "done; handing back"}, {"name": "old", "age_s": 3 * 86400, "note": "building"}]
    r = run_pass(tmp_path, readings(hb=hb))
    assert r["alarms"] == ""


def test_collect_hb_reads_notes_and_ages(tmp_path):
    d = tmp_path / "state" / "hb"
    d.mkdir(parents=True)
    (d / "a").write_text(json.dumps({"at": "x", "note": "building"}))
    (d / "b").write_text("not json")
    os.utime(d / "a", (NOW - 1500, NOW - 1500))
    got = {h["name"]: h for h in wd.collect_hb(paths(tmp_path), now=NOW)}
    assert got["a"]["note"] == "building" and int(got["a"]["age_s"]) == 1500 and got["b"]["note"] == ""


def test_collect_slots_parses_stale_suffix_without_changing_free_or_claim(monkeypatch):
    hdr = f"{'slot':<8}{'branch':<44}{'clean':<7}{'claimed':<9}{'merged':<7}{'free':<6}claim"
    row = lambda n, b, free, claim: f"{n:<8}{b:<44}{'True':<7}{'True':<9}{'False':<7}{free:<6}{claim}"  # noqa: E731
    out = "\n".join([hdr, row("slot01", "w1-cliff-s1", "no", "w1-cliff-s1 (9h47m) STALE: no activity for 5h00m"), row("slot02", "(detached)", "no", "STALE: no activity for 2h00m"),
                     row("slot05", "(detached)", "yes", "")])
    monkeypatch.setattr(wd, "run", lambda *a, **k: (0, out))
    s = wd.collect_slots()
    assert [x["stale"] for x in s["slots"]] == [True, True, False] and [x["free"] for x in s["slots"]] == [False, False, True]
    assert s["claims"] == ["w1-cliff-s1"]


def test_box_retired_no_box_alarms_and_no_box_probes(tmp_path, monkeypatch):
    """BOX retired=1: collectors never touch ssh/box_health, and no box_* check is UNKNOWN/ALARM."""
    ops = tmp_path / "ops"
    ops.mkdir()
    (ops / "BOX").write_text("host=x\nretired=1\n")
    monkeypatch.delenv("MC2_BOX_RETIRED", raising=False)
    monkeypatch.setattr(wd, "OPS_DEFAULT", str(ops))
    assert wd.box_retired()
    monkeypatch.setattr(wd, "run", lambda *a, **k: (_ for _ in ()).throw(AssertionError("box probed")))
    box = wd.collect_box()
    assert box["retired"] and box["doc"] is None
    assert wd.collect_lease()["retired"]
    r = run_pass(tmp_path, readings(box=box, lease=wd.collect_lease(), qc_expected=True))
    for c, e in r["state"]["checks"].items():
        if c.startswith("box_") or c in ("filler_stop", "filler_dead"):
            assert e["status"] == "OK", (c, e)
    monkeypatch.setenv("MC2_BOX_RETIRED", "0")
    assert not wd.box_retired()


def test_ssd_writes_over_budget_alarms_with_the_top_writer_and_clears(tmp_path):
    """SSD-WEAR-1215: a drive over its 24 h write budget is an ALARM naming the biggest recent writer; back under budget CLEARs."""
    over = {"gb": {"G:": 2100}, "covered_h": 24.0, "over": {"G:": 2100}, "top": [(532.0, "F:/mc2-installs/merge-x-sim")], "err": None}
    rows = {x.check: x for x in wd.evaluate(readings(ssd=over), {"checks": {}, "aux": {}}, NOW)}
    assert rows["ssd_writes"].bad == "ALARM" and "merge-x-sim 532.0 GB" in rows["ssd_writes"].detail
    rows = {x.check: x for x in wd.evaluate(readings(ssd=dict(over, over={}, top=[])), {"checks": {}, "aux": {}}, NOW)}
    assert rows["ssd_writes"].bad is None
    rows = {x.check: x for x in wd.evaluate(readings(ssd={"err": "no disk write counters (wmic)", "over": {}}), {"checks": {}, "aux": {}}, NOW)}
    assert rows["ssd_writes"].bad == "UNKNOWN"
    assert "ssd_writes" not in {x.check for x in wd.evaluate(readings(), {"checks": {}, "aux": {}}, NOW)}   # no reading: no row
    gone = {"gb": {"A:": 10}, "covered_h": 24.0, "over": {}, "top": [], "err": "no disk write counter for monitored drive(s) G: (wmic)"}
    rows = {x.check: x for x in wd.evaluate(readings(ssd=gone), {"checks": {}, "aux": {}}, NOW)}
    assert rows["ssd_writes"].bad == "UNKNOWN" and "G:" in rows["ssd_writes"].detail   # a missing G: counter is never healthy
    rows = {x.check: x for x in wd.evaluate(readings(ssd=dict(gone, over={"A:": 900})), {"checks": {}, "aux": {}}, NOW)}
    assert rows["ssd_writes"].bad == "ALARM"                                             # ...and never hides another drive's overage


def test_build_unexplained_alarms_naming_the_tree_and_clears(tmp_path):
    """Owner 12-17 12:05: a cold or > 300 s build whose ledger reason is blank/unknown raises build_unexplained naming the tree."""
    import time
    import build_ledger
    ledger = tmp_path / "state" / "build-ledger.csv"
    t = time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(NOW - 600))
    build_ledger.record({"time": t, "who": "lane:mc2-slot04", "tree": "A:/Games/mc2-slot04/build64-ninja", "kind": "cold", "wall_s": 840}, ledger)
    build_ledger.record({"time": t, "tree": "A:/Games/mc2-slot05/build64-ninja", "kind": "incremental", "wall_s": 900,
                         "reason": "header fan-out: 700 edges because mclib/gameos.h changed"}, ledger)
    got = wd.collect_builds(wd.Paths(tmp_path), NOW)
    rows = {x.check: x for x in wd.evaluate(readings(builds=got), {"checks": {}, "aux": {}}, NOW)}
    assert rows["build_unexplained"].bad == "ALARM"
    assert "mc2-slot04/build64-ninja" in rows["build_unexplained"].detail and "mc2-slot05" not in rows["build_unexplained"].detail
    later = wd.collect_builds(wd.Paths(tmp_path), NOW + wd.CFG["build_unexplained_window_s"] + 60)
    rows = {x.check: x for x in wd.evaluate(readings(builds=later), {"checks": {}, "aux": {}}, NOW)}
    assert rows["build_unexplained"].bad is None
    assert wd.collect_builds(wd.Paths(tmp_path / "none"), NOW) == {"rows": [], "detail": ""}   # no ledger yet: healthy
    rows = {x.check: x for x in wd.evaluate(readings(builds={"err": "boom", "rows": []}), {"checks": {}, "aux": {}}, NOW)}
    assert rows["build_unexplained"].bad == "UNKNOWN"


def test_guard_alarms_slot_override_and_lane_zombie_reach_now(tmp_path):
    """12-17 hard guards: scripts/slot_lock.alarm writes state/guard-alarms/<name>.json; a fresh one is an ALARM (state/ALARMS -> NOW), an hour later clear."""
    st = tmp_path / "state" / "guard-alarms"
    st.mkdir(parents=True)
    for name in ("slot_override_refused", "lane_zombie"):
        (st / f"{name}.json").write_text(json.dumps({"at": NOW - 60, "detail": f"{name} detail", "hits": [{"at": NOW - 60}]}), encoding="utf-8")
    ga = wd.collect_guard_alarms(paths(tmp_path), NOW)
    assert set(ga) == {"slot_override_refused", "lane_zombie"}
    r = run_pass(tmp_path, readings(guard_alarms=ga))
    assert status(r, "slot_override_refused") == "ALARM" and status(r, "lane_zombie") == "ALARM"
    assert wd.collect_guard_alarms(paths(tmp_path), NOW + wd.GUARD_ALARM_TTL_S) == {}


def test_lane_slot_moved_live_invariant_alarms_on_a_simulated_move_and_names_the_mover(tmp_path, monkeypatch):
    """12-17 live invariant (owner 12:36): lane 150 runs in slot03 on its branch; something detaches slot03 at origin/main (12:17-12:28).
    Every tick compares each live running lane's slot HEAD with its brief branch: the move is an ALARM naming slot, lane, expected vs actual,
    the reflog line and the post-checkout hook's slot-moves.log line (the parent command). A detached descendant the lane made itself is fine."""
    import slot_lock
    monkeypatch.setenv("MC2_SLOT_LOCK_OPS", str(tmp_path))
    monkeypatch.setattr(wd, "SLOT_ROOT", str(tmp_path))
    (tmp_path / "mc2-slot03").mkdir()
    run = tmp_path / "queue" / "running"
    run.mkdir(parents=True)
    (run / "150-save-flush-before-replace-1216.md").write_text(
        "slot: mc2-slot03\npid: 58860\nstarted: 2026-12-17T12:05:29\nstatus: READY\nbranch: claude/save-flush-before-replace-1216\n\nx\n", encoding="utf-8")
    (tmp_path / "state").mkdir(exist_ok=True)
    (tmp_path / "state" / "slot-moves.log").write_text(
        "2026-12-17 12:17:46 mc2-slot03 98c5db50a7 -> fdc67c3361 (fdc67c3361) by 1:sh <- 2:git switch --detach origin/main <- 3:py -3 lane_slot.py release slot03 --discard\n",
        encoding="utf-8")
    head = {"ref": "claude/save-flush-before-replace-1216", "desc": True}

    def git(argv, timeout, cwd=None):
        a = argv[3:]
        if a[0] == "symbolic-ref":
            return (0, head["ref"]) if head["ref"] else (1, "")
        if a[0] == "merge-base":
            return (0 if head["desc"] else 1), ""
        if a[0] == "rev-parse":
            return 0, "fdc67c3361"
        if a[0] == "reflog":
            return 0, "HEAD@{12:17:46} checkout: moving from claude/save-flush-before-replace-1216 to origin/main"
        raise AssertionError(a)
    alive = lambda pid: pid == 58860   # noqa: E731
    p = paths(tmp_path)
    assert wd.collect_lane_slots(p, NOW, runner=git, alive=alive) == {"violations": []}   # on its branch: healthy
    head.update(ref="")
    assert wd.collect_lane_slots(p, NOW, runner=git, alive=alive) == {"violations": []}   # the lane's own detached descendant: healthy
    head.update(desc=False)   # the 12:17 move: detached at origin/main, not on the lane's branch
    got = wd.collect_lane_slots(p, NOW, runner=git, alive=alive)
    assert len(got["violations"]) == 1
    r = run_pass(tmp_path, readings(lane_slots=got))
    assert status(r, "lane_slot_moved") == "ALARM"
    detail = r["state"]["checks"]["lane_slot_moved"]["detail"]
    for want in ("slot03", "150-save-flush-before-replace-1216", "expected claude/save-flush-before-replace-1216", "detached fdc67c3361",
                 "moving from claude/save-flush-before-replace-1216 to origin/main", "lane_slot.py release slot03 --discard"):
        assert want in detail, (want, detail)
    head.update(ref="claude/merge-1217-113612")   # another branch checked out there (the 11:36 merge)
    assert "branch claude/merge-1217-113612" in wd.collect_lane_slots(p, NOW, runner=git, alive=alive)["violations"][0]["actual"]
    assert wd.collect_lane_slots(p, NOW, runner=git, alive=lambda pid: False) == {"violations": []}   # a dead lane is the reaper's, not this check's
    import shutil
    shutil.rmtree(tmp_path / "mc2-slot03")
    assert wd.collect_lane_slots(p, NOW, runner=git, alive=alive)["violations"][0]["actual"] == "worktree missing"
    assert slot_lock  # imported via watchdog's path


def test_slot_move_log_hook_names_the_process_chain(tmp_path, monkeypatch):
    """The post-checkout hook line: a branch checkout in a pool slot appends one slot-moves.log line naming the parent command chain."""
    sys.path.insert(0, os.path.join(ROOT, "scripts", "hooks"))
    import slot_move_log
    slot = tmp_path / "mc2-slot03"
    gitdir = tmp_path / "gitdir"
    gitdir.mkdir()
    (gitdir / "HEAD").write_text("fdc67c3361412c89fb27e80e56cc1dc074f8a671\n", encoding="utf-8")
    slot.mkdir()
    (slot / ".git").write_text(f"gitdir: {gitdir}\n", encoding="utf-8")
    monkeypatch.setenv("MC2_OPS_DIR", str(tmp_path / "ops"))
    monkeypatch.chdir(slot)
    assert slot_move_log.main(["98c5db50a7aaaa", "fdc67c3361bbbb", "1"]) == 0
    assert slot_move_log.main(["98c5db50a7aaaa", "fdc67c3361bbbb", "0"]) == 0   # a file checkout: not logged
    lines = (tmp_path / "ops" / "state" / "slot-moves.log").read_text(encoding="utf-8").splitlines()
    assert len(lines) == 1 and " mc2-slot03 98c5db50a7 -> fdc67c3361 (fdc67c3361412c" in lines[0] and " by " in lines[0]
    assert "pytest" in lines[0] or "python" in lines[0].lower()   # the chain names this test process's parents
    monkeypatch.chdir(tmp_path)
    assert slot_move_log.main(["a", "b", "1"]) == 0   # not a pool slot: nothing logged
    assert len((tmp_path / "ops" / "state" / "slot-moves.log").read_text(encoding="utf-8").splitlines()) == 1


def test_visible_console_alarm_names_our_python_window_not_the_owners(tmp_path):
    """12-17 12:38: python.exe 61692 (`python.exe ...farm_feeder.py mac-start 13441bafd4`, parent py.exe 56252) owned a visible console titled
    ...\\py.exe. ALARM visible_console naming the command line; the owner's own cmd window (nothing of ours in its chain) is not flagged."""
    procs = {61692: ("python.exe", ["python.exe A:/Games/mc2-maintools/tools/ops/farm_feeder.py mac-start 13441bafd4",
                                    "py -3 A:/Games/mc2-maintools/tools/ops/farm_feeder.py mac-start 13441bafd4"]),
             4242: ("cmd.exe", ["C:\\Windows\\system32\\cmd.exe", "C:\\Windows\\explorer.exe"])}
    wins = [(61692, "C:\\Users\\user\\AppData\\Local\\Programs\\Python\\Launcher\\py.exe"), (4242, "Command Prompt")]
    got = wd.collect_visible_consoles(windows=wins, describe=lambda pid: procs[pid])
    assert len(got["hits"]) == 1 and "farm_feeder.py mac-start 13441bafd4" in got["hits"][0] and "61692" in got["hits"][0]
    r = run_pass(tmp_path, readings(consoles=got))
    assert status(r, "visible_console") == "ALARM" and "mac-start" in r["state"]["checks"]["visible_console"]["detail"]
    assert status(run_pass(tmp_path / "b", readings(consoles=wd.collect_visible_consoles(windows=[wins[1]], describe=lambda pid: procs[pid]))),
                  "visible_console") != "ALARM"
    if os.name == "nt":   # the real probe runs and spawns nothing
        assert "hits" in wd.collect_visible_consoles()


def test_ack_accepts_pre_rename_ember_key():
    """owner 12-17 19:03 Ember -> openRouterFree: `--ack ember_starved` acks the renamed openrouterfree_starved alarm."""
    st = {"checks": {"openrouterfree_starved": {"status": "ALARM"}}}
    assert wd.ack(st, "ember_starved", NOW) == "openrouterfree_starved: ACKED"
    assert st["checks"]["openrouterfree_starved"]["status"] == "ACKED"
