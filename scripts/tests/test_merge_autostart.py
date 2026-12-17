"""Fast merges (owner 12-14): auto-start merge session, ready-to-merge cap exemptions, READY->pushed latency log + MERGE_SLOW."""
import json
import os
from datetime import datetime
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "ops"))
sys.path.insert(0, os.path.dirname(__file__))
import dispatch as dp  # noqa: E402
import merge_latency as ml  # noqa: E402
import test_dispatch as td  # noqa: E402
import test_watchdog as tw  # noqa: E402

NOW = datetime(2027, 1, 15, 12, 0).timestamp()   # local noon: the day WIP limits (night is 22:00-08:00)
READY = "READY 12-14 lane-a claude/lane-a abc123 (summary)"
READY2 = "READY 12-14 lane-b claude/lane-b def456 (summary)"


def mq(tmp, *lines):
    tmp.mkdir(parents=True, exist_ok=True)
    (tmp / "merge-queue.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")


def step(tmp, now, claims=None, starts=None, slots=None, **kw):
    claims = [] if claims is None else claims
    starts = [] if starts is None else starts
    def claim(b):
        claims.append(b)
        return True, str(tmp / "slotX")
    def start(argv, cwd, log):
        starts.append(argv)
        return 4242
    return dp.step(tmp, "launch", now, td.slots() if slots is None else slots, False, alive=kw.pop("alive", lambda p: False), claim=claim, start=start, **kw)


def test_first_ready_line_starts_a_merge_at_once_when_idle_no_fixed_delay(tmp_path):
    mq(tmp_path, READY)
    claims, starts = [], []
    ok, txt = step(tmp_path, NOW, claims, starts)                                       # first seen now: no 5-minute wait (12-14 hardening)
    assert ok and txt.startswith("launched merge-") and len(claims) == 1
    argv = starts[0]   # default (owner 12-16 15:16): the deterministic merge_run, no LLM
    assert argv[1].replace("\\", "/").endswith("tools/ops/merge_run.py") and argv[argv.index("--window") + 1].startswith("merge-")
    assert argv[argv.index("--repo") + 1] == str(tmp_path / "slotX") and "--agent" not in argv
    w = (tmp_path / "W135-queue.txt").read_text()
    assert "MERGE LAUNCHED merge-" in w and "pid 4242" in w and "mode=run" in w
    meta = json.loads((tmp_path / "state" / "dispatch.json").read_text())
    assert meta["merge_pid"] == 4242 and meta["merge_mode"] == "run"


def test_merge_run_fallback_flag_starts_the_llm_agent_once_then_merge_run_again(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_MERGE_MODE", raising=False)
    mq(tmp_path, READY)
    (tmp_path / "state").mkdir(parents=True, exist_ok=True)
    (tmp_path / "state" / dp.MERGE_FALLBACK_FILE).write_text(json.dumps({"reason": "lane-a: rebase conflict in x.cpp"}), encoding="utf-8")
    starts = []
    step(tmp_path, NOW, [], starts)
    argv = starts[0]
    assert "--agent" in argv and argv[argv.index("--agent") + 1] == "mc2-merge" and argv[argv.index("--model") + 1] == "sonnet"
    assert "merge-queue.txt" in argv[-1] and "OLDEST 5 runtime" in argv[-1] and "merge_latency.py finish" in argv[-1]
    assert "FALLBACK FROM merge_run" in argv[-1] and "rebase conflict in x.cpp" in argv[-1]
    assert not (tmp_path / "state" / dp.MERGE_FALLBACK_FILE).exists() and (tmp_path / "state" / "merge-use-agent.used.json").exists()   # consumed once
    assert "mode=agent" in (tmp_path / "W135-queue.txt").read_text()
    assert dp.merge_mode(dp.Q(tmp_path)) == ("run", "")
    monkeypatch.setenv("MC2_MERGE_MODE", "agent")
    assert dp.merge_mode(dp.Q(tmp_path))[0] == "agent"


def test_post_push_hold_keeps_the_merge_slot_until_the_deploy_ends(tmp_path):
    w = "merge-1214-1118"
    q = dp.Q(tmp_path)
    (tmp_path / "state" / "post-push").mkdir(parents=True)
    (tmp_path / "state" / "post-push" / f"{w}.json").write_text(json.dumps({"pid": 777}), encoding="utf-8")
    sl = [td.merge_slot("slot07", w)]
    assert dp.post_push_holds(q, w, lambda p: p == 777)
    assert dp.finished_merge_slots(q, sl, NOW, lambda p: p == 777) == []          # deploy running from the slot: kept
    assert dp.finished_merge_slots(q, sl, NOW, lambda p: False) == ["slot07"]      # deploy over (pid gone): released
    assert not dp.post_push_holds(q, "merge-other", lambda p: True)


def test_one_merge_at_a_time_pid_alive_or_fresh_heartbeat_or_no_slot_or_done_lines(tmp_path):
    mq(tmp_path, READY)
    step(tmp_path, NOW)
    claims = []
    step(tmp_path, NOW + 400, claims)
    assert len(claims) == 1
    # the launched merge is alive (pid) and has a fresh dispatcher heartbeat: no second launch even 20 min later while its pid lives
    assert step(tmp_path, NOW + 1500, claims, alive=lambda p: p == 4242) == (None, "") and len(claims) == 1
    # a live manual merge (fresh merge.heartbeat) blocks too
    t = tmp_path / "b"
    mq(t, READY)
    step(t, NOW)
    (t / "state").mkdir(parents=True, exist_ok=True)
    hb = t / "state" / "merge.heartbeat"
    hb.write_text("{}")
    os.utime(hb, (NOW + 390, NOW + 390))
    c2 = []
    assert step(t, NOW + 400, c2) == (None, "") and not c2
    # stale heartbeat (>15 min) allows it
    os.utime(hb, (NOW - 100, NOW - 100))
    step(t, NOW + 1200, c2)
    assert len(c2) == 1
    # no free slot / MERGED line: nothing
    t2 = tmp_path / "c"
    mq(t2, READY)
    step(t2, NOW)
    c3 = []
    assert step(t2, NOW + 400, c3, slots=td.slots(free=())) == (None, "") and not c3
    mq(t2, READY + " MERGED aaa")
    assert step(t2, NOW + 900, c3) == (None, "") and not c3


def test_decide_merge_pure_cases():
    seen = {"k": {"item": "a", "first": NOW - 400}}
    sl = td.slots()
    assert dp.decide_merge(seen, None, False, [], sl, False, NOW)["action"] == "launch"
    assert dp.decide_merge({}, None, False, [], sl, False, NOW)["action"] == "idle"
    assert dp.decide_merge(seen, 899, False, [], sl, False, NOW)["action"] == "idle"
    assert dp.decide_merge(seen, 901, False, [], sl, False, NOW)["action"] == "launch"
    assert dp.decide_merge(seen, None, False, [], sl, True, NOW)["action"] == "idle"          # DISPATCH-REFUSED
    integ = {"header": {"pid": "7"}, "class": "integration", "name": "m", "path": None}
    assert dp.decide_merge(seen, None, False, [integ], sl, False, NOW, alive=lambda p: True)["action"] == "idle"
    assert dp.decide_merge(seen, None, False, [integ], sl, False, NOW, alive=lambda p: False)["action"] == "launch"


def test_failed_claim_writes_refused_and_does_not_launch(tmp_path):
    mq(tmp_path, READY)
    step(tmp_path, NOW)
    ok, txt = dp.step(tmp_path, "launch", NOW + 400, td.slots(), False, alive=lambda p: False, claim=lambda b: (False, "no"),
                      start=lambda *a: (_ for _ in ()).throw(AssertionError("started")))
    assert ok is False and (tmp_path / "state" / "DISPATCH-REFUSED").exists()


def test_auto_without_cli_login_triggers_the_task_for_the_merge(tmp_path):
    mq(tmp_path, READY)
    runs = []
    ok, txt = dp.step(tmp_path, "auto", NOW, td.slots(), False, logged_in=lambda: False, trigger=lambda: runs.append(1) or (True, "ok"))
    assert ok and "triggered" in txt and len(runs) == 1                                  # at once: no fixed delay and "TRIGGERED merge" in (tmp_path / "W135-queue.txt").read_text()


def test_ready_cap_never_holds_urgent_integration_or_tooling_lanes(tmp_path):
    td.brief(tmp_path, "01-impl", cls="impl")
    assert td.decide(tmp_path, inventory=dp.MERGE_INVENTORY_MAX)["action"] == "idle"
    td.brief(tmp_path, "02-tool", cls="impl", extra="tooling: yes")
    assert td.decide(tmp_path, inventory=dp.MERGE_INVENTORY_MAX)["brief"]["name"] == "02-tool"
    (tmp_path / "queue" / "ready" / "02-tool.md").unlink()
    td.brief(tmp_path, "03-tool2", cls="impl", extra="kind: tooling")
    assert td.decide(tmp_path, inventory=dp.MERGE_INVENTORY_MAX + 2)["brief"]["name"] == "03-tool2"
    (tmp_path / "queue" / "ready" / "03-tool2.md").unlink()
    td.brief(tmp_path, "04-urgent", cls="urgent")
    assert td.decide(tmp_path, inventory=dp.MERGE_INVENTORY_MAX + 6)["brief"]["name"] == "04-urgent"


def test_latency_record_uses_dispatcher_first_seen_and_stats(tmp_path):
    mq(tmp_path, READY, READY2)
    step(tmp_path, NOW)
    row = ml.record(tmp_path, "lane-a", "abcdef1234567890", now=NOW + 12 * 60)
    assert row["minutes"] == "12.0" and row["sha"] == "abcdef123456"
    row2 = ml.record(tmp_path, "lane-b", "fff", now=NOW + 45 * 60)
    assert row2["minutes"] == "45.0"
    ml.record(tmp_path, "unknown", "e", now=NOW + 60)                       # no first-seen: blank minutes, ignored by stats
    st = ml.stats(tmp_path, NOW + 3600)
    assert st["n"] == 2 and st["median"] == 28.5 and st["max"] == 45.0 and st["slow"] == ["lane-b"]
    assert (tmp_path / "state" / "merge-latency.csv").read_text().splitlines()[0] == "date,item,ready_ts,pushed_ts,minutes,sha"
    line, slow = ml.summary_line(tmp_path, [READY], NOW + 3600)
    assert slow and "n=2" in line and "max 45m" in line and "lane-a" in line


def test_open_ready_waiting_over_30_min_is_slow_and_watchdog_alarms_merge_slow(tmp_path):
    mq(tmp_path, READY)
    step(tmp_path, NOW)
    line, slow = ml.summary_line(tmp_path, [READY], NOW + 20 * 60)
    assert not slow
    line, slow = ml.summary_line(tmp_path, [READY], NOW + 31 * 60)
    assert slow
    r = tw.run_pass(tmp_path, tw.readings(merge_latency={"line": line, "slow": True}))
    assert tw.status(r, "merge_slow") == "ALARM" and "MERGE_SLOW" in r["alarms"]
    r = tw.run_pass(tmp_path / "ok", tw.readings(merge_latency={"line": "MERGE latency today n=0", "slow": False}))
    assert tw.status(r, "merge_slow") == "OK"
    assert (tmp_path / "state" / "MERGE-LATENCY.txt").read_text().startswith("MERGE latency")


def test_merge_older_than_45_min_is_killed_claims_back_to_ready_and_a_fresh_merge_starts(tmp_path):
    import merge_lease as lease_mod
    mq(tmp_path, READY, READY2)
    step(tmp_path, NOW)                                                    # launches merge window, pid 4242, lease handed to it
    meta = json.loads((tmp_path / "state" / "dispatch.json").read_text())
    window = meta["merge_window"]
    import merge_queue as mqm
    mqm.claim(tmp_path, window)
    assert "CLAIMED(" + window + ")" in (tmp_path / "merge-queue.txt").read_text()
    kills, claims, starts = [], [], []
    lease = lease_mod.read(str(tmp_path))
    assert lease and lease["pid"] == 4242
    # 44 min: untouched
    assert step(tmp_path, NOW + 44 * 60, claims, starts, alive=lambda p: p == 4242, kill=lambda p: kills.append(p) or True) == (None, "") and not kills
    ok, txt = step(tmp_path, NOW + 46 * 60, claims, starts, alive=lambda p: p == 4242 and not kills, kill=lambda p: kills.append(p) or True)
    assert kills == [4242] and ok and txt.startswith("launched merge-") and len(starts) == 1
    q = (tmp_path / "merge-queue.txt").read_text()
    assert "CLAIMED" not in q and q.count("READY") == 2 and q.count("(merge timeout 45m)") == 2
    w = (tmp_path / "W135-queue.txt").read_text()
    assert "MERGE TIMEOUT " + window in w and "pid 4242" in w and "killed" in w and w.count("MERGE LAUNCHED") == 2
    assert [e.item for e in mqm.open_ready(tmp_path)] == ["lane-a", "lane-b"]   # still parseable READY lines


def test_merge_cap_never_kills_an_unproven_pid(tmp_path):
    mq(tmp_path, READY)
    step(tmp_path, NOW)
    kills = []
    (tmp_path / "state" / "merge.lease").unlink()                          # no lease under that pid: the pid may be reused, never kill
    step(tmp_path, NOW + 50 * 60, [], [], alive=lambda p: True, kill=lambda p: kills.append(p) or True)
    assert kills == []


def test_failed_agent_launch_keeps_the_fallback_request(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_MERGE_MODE", raising=False)
    mq(tmp_path, READY)
    (tmp_path / "state").mkdir(parents=True, exist_ok=True)
    (tmp_path / "state" / dp.MERGE_FALLBACK_FILE).write_text(json.dumps({"reason": "conflict"}), encoding="utf-8")
    def boom(argv, cwd, log):
        raise OSError("no claude")
    ok, txt = dp.do_merge_launch(dp.Q(tmp_path), NOW, claim=lambda b: (True, str(tmp_path / "slotX")), start=boom, release=lambda s: None)
    assert not ok and (tmp_path / "state" / dp.MERGE_FALLBACK_FILE).exists()


def _agent_flag(tmp):
    (tmp / "state").mkdir(parents=True, exist_ok=True)
    (tmp / "state" / dp.MERGE_FALLBACK_FILE).write_text(json.dumps({"reason": "the re-gated stack failed again: contracts"}), encoding="utf-8")


def test_agent_merge_claims_one_explicit_stack(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_MERGE_MODE", raising=False)
    mq(tmp_path, READY, READY2)
    _agent_flag(tmp_path)
    starts = []
    step(tmp_path, NOW, [], starts)
    p = starts[0][-1]
    assert "--agent" in starts[0] and "claim --window merge-" in p and "lane-a:abc123 lane-b:def456" in p and "ONE stack" in p


def test_tips_of_a_timed_out_agent_merge_are_never_retried_by_an_agent_merge(tmp_path, monkeypatch):
    """12-17: merge-1217-044303 / -065707 (agent) ran 45 min, were killed unpushed, and the same tips went to the next agent merge again."""
    import merge_queue as mqm
    monkeypatch.delenv("MC2_MERGE_MODE", raising=False)
    mq(tmp_path, READY, READY2)
    _agent_flag(tmp_path)
    kills, starts = [], []
    step(tmp_path, NOW, [], starts)                                        # agent merge launched (pid 4242)
    window = json.loads((tmp_path / "state" / "dispatch.json").read_text())["merge_window"]
    mqm.claim(tmp_path, window, ["lane-a:abc123"])                         # the agent took lane-a only
    _agent_flag(tmp_path)                                                  # a later merge_run asks for the agent again
    starts2 = []
    ok, txt = step(tmp_path, NOW + 46 * 60, [], starts2, alive=lambda p: p == 4242 and not kills, kill=lambda p: kills.append(p) or True)
    assert kills == [4242] and ok
    p = starts2[0][-1]
    assert "--agent" in starts2[0] and "lane-b:def456" in p and "lane-a:abc123" not in p   # the timed-out tip is not retried there
    assert "lane-a" in json.loads((tmp_path / "state" / dp.AGENT_TIMEDOUT_FILE).read_text())["specs"][0]


def test_agent_fallback_with_only_timed_out_tips_runs_merge_run_instead(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_MERGE_MODE", raising=False)
    mq(tmp_path, READY)
    (tmp_path / "state").mkdir(parents=True, exist_ok=True)
    (tmp_path / "state" / dp.AGENT_TIMEDOUT_FILE).write_text(json.dumps({"specs": ["lane-a:abc123"]}), encoding="utf-8")
    _agent_flag(tmp_path)
    starts = []
    step(tmp_path, NOW, [], starts)
    assert "--agent" not in starts[0] and starts[0][1].replace("\\", "/").endswith("tools/ops/merge_run.py")
    assert not (tmp_path / "state" / dp.MERGE_FALLBACK_FILE).exists()
    assert "mode=run" in (tmp_path / "W135-queue.txt").read_text()
