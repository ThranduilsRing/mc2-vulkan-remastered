"""usage_watch: pace math, Ember idle/starved rules, the tick (fake inputs only: no network, no process is started)."""
import os
import sys
import time
from datetime import datetime, timedelta, timezone

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "ops"))
import usage_watch as uw  # noqa: E402

WEEK = 604800
NOW = datetime(2026, 12, 13, 10, 0, 0, tzinfo=timezone.utc).timestamp()   # 14 h left in the UTC day; 04:00 CST = GLM peak
NOW_OFF = datetime(2026, 12, 13, 18, 0, 0, tzinfo=timezone.utc).timestamp()   # 12:00 CST = GLM off-peak


def ember(**kw):
    e = {"alive": True, "sent": 400, "req30": 5, "queued": 10, "running": 2, "last": NOW}
    e.update(kw)
    return e


def test_pace_half_elapsed():
    el, proj = uw.pace(30, NOW + WEEK / 2, WEEK, NOW)
    assert round(el) == 50 and round(proj) == 60


def test_pace_projection_withheld_at_window_start():
    assert uw.pace(1, NOW + WEEK - 60, WEEK, NOW)[1] is None


def test_behind_pace_margin_is_15_points():
    assert uw.behind_pace(34, 50) and not uw.behind_pace(35, 50) and not uw.behind_pace(99, 50)


def test_unused_alarm_names_remaining_and_days():
    w = {"used_pct": 19, "resets_at": NOW + 2 * 86400, "window_s": WEEK, "remaining": 48512}
    d = uw.unused_alarm("GLM", w, NOW)
    assert "feed GLM" in d and "48512 units" in d and "2.0 days" in d
    w["used_pct"] = 79
    assert uw.unused_alarm("Codex", w, NOW) is None   # ahead of pace: never an alarm


def test_ember_runner_down_is_idle():
    assert uw.ember_rules(ember(alive=False), NOW)[0] == "IDLE"


def test_ember_no_requests_with_queue_is_idle_but_empty_queue_is_not():
    assert uw.ember_rules(ember(req30=0), NOW)[0] == "IDLE"
    assert uw.ember_rules(ember(req30=0, queued=0, running=0), NOW)[0] != "IDLE"
    assert uw.ember_rules(ember(req30=0, sent=860), NOW)[0] is None   # over SOFT_CAP the pause is by design


def test_ember_starved_needs_empty_queue_low_use_and_time_left():
    e = ember(queued=0, running=0, sent=100)
    assert uw.ember_rules(e, NOW)[0] == "STARVED"
    assert uw.ember_rules(dict(e, sent=500), NOW)[0] is None                   # 50% of the cap used
    assert uw.ember_rules(e, NOW + 9 * 3600)[0] is None                        # only 5 h left
    assert uw.ember_rules(dict(e, queued=1), NOW)[0] is None


def _tick(tmp_path, monkeypatch, alive=False, spawned=None, now=NOW, calls=None):
    em = tmp_path / "ember"
    (em / "queue").mkdir(parents=True)
    (em / "queue" / "a.md").write_text("x")
    log = tmp_path / "rate.log"
    log.write_text("time,kind,name,http,secs,total_tokens,note\n")
    monkeypatch.setenv("MC2_EMBER_RATE_LOG", str(log))
    glm = "RAW\t5-hour\t1\t11925\t12000\t%d\nRAW\tweekly\t19\t48512\t60000\t%d\n" % (now + 3600, now + 2 * 86400)
    cdx = '"used_percent":79.0,"window_minutes":10080,"resets_at":%d' % (now + 3 * 86400)
    run = lambda argv, timeout, env=None: (0, glm if "glm" in argv[1] else cdx)  # noqa: E731
    sp = (lambda: (spawned.append(1) or (True, "started"))) if spawned is not None else None
    return uw.step(tmp_path, now, run, lambda pid: alive, sp, ember_dir=em, calls=calls)


def test_tick_restarts_dead_runner_once_then_alarms(tmp_path, monkeypatch):
    spawned = []
    results, auto = _tick(tmp_path, monkeypatch, spawned=spawned)
    assert spawned == [1] and any("openRouterFree restart" in a for a in auto)
    assert dict((c, b) for c, b, _ in results)["openrouterfree_idle"] is None          # restart grace
    monkeypatch.setattr(uw, "REGRACE_S", 0)
    results, auto = uw.step(tmp_path, NOW + 300, lambda a, t, env=None: (0, ""), lambda p: False, lambda: (True, "x"), ember_dir=tmp_path / "ember")
    assert spawned == [1] and dict((c, b) for c, b, _ in results)["openrouterfree_idle"] == "ALARM"   # no second restart inside 30 min


def test_tick_writes_usage_line_and_csv(tmp_path, monkeypatch):
    results, _ = _tick(tmp_path, monkeypatch, alive=True)
    line = (tmp_path / "state" / "USAGE.txt").read_text()
    assert line.startswith("USAGE openRouterFree 0/850 (glm-5.3:free) today (runner up, 1 queued") and "glm 5h 1% wk 19%" in line and "codex wk 79%" in line
    rows = (tmp_path / "state" / "usage-history.csv").read_text().splitlines()
    assert rows[0] == "ts,provider,window,used,cap,resets_at" and len(rows) == 5
    assert rows[1].startswith("2026-12-13T10:00:00Z,openrouterfree,utc-day,0,850,2026-12-14T00:00:00Z")
    assert dict((c, b) for c, b, _ in results)["glm_unused"] is None          # behind pace, but 04:00 CST is GLM peak: no alarm
    assert dict((c, b) for c, b, _ in results)["codex_unused"] is None
    assert "window peak" in line


def test_service_env_gives_scripts_coreutils_and_the_python(monkeypatch):
    """12-13: under the SYSTEM service `find` was find.exe (codex timed out) and `py` did not exist (glm_usage.sh rc=127): both readings were n/a."""
    seen = []
    run = lambda argv, timeout, env=None: seen.append(env) or (0, "")  # noqa: E731
    uw.glm_reading(run, "C:/py/python.exe")
    uw.codex_reading(run, "C:/py/python.exe")
    for env in seen:
        assert env["PATH"].startswith(uw.GIT_USR_BIN) and env["MC2_PYTHON"] == "C:/py/python.exe"
    assert seen[0]["USAGE_RAW"] == "1"


def test_tick_glm_unused_alarms_in_offpeak_window(tmp_path, monkeypatch):
    results, _ = _tick(tmp_path, monkeypatch, alive=True, now=NOW_OFF)
    r = dict((c, (b, d)) for c, b, d in results)
    assert r["glm_unused"][0] == "ALARM" and "off-peak window elapsed" in r["glm_unused"][1] and "off-peak h to reset" in r["glm_unused"][1]
    assert "window off-peak" in (tmp_path / "state" / "USAGE.txt").read_text()


def test_offpeak_seconds_and_window_edges():
    day = datetime(2026, 12, 13, 0, 0, 0, tzinfo=timezone(timedelta(hours=-6))).timestamp()   # 00:00 CST
    assert uw.offpeak_seconds(day, day + 86400) == 10 * 3600
    assert uw.offpeak_seconds(day, day + 8 * 3600) == 0 and uw.offpeak_seconds(day + 12 * 3600, day + 13 * 3600) == 3600
    assert uw.offpeak_seconds(day, day + 7 * 86400) == 70 * 3600
    assert uw.in_offpeak(day + 8 * 3600) and uw.in_offpeak(day + 18 * 3600 - 1) and not uw.in_offpeak(day + 18 * 3600) and not uw.in_offpeak(day + 3600)


def test_pace_offpeak_counts_offpeak_hours_not_wall_hours():
    start = datetime(2026, 12, 7, 0, 0, 0, tzinfo=timezone(timedelta(hours=-6))).timestamp()
    reset = start + WEEK
    now = start + 3 * 86400 + 23 * 3600          # 3 d 23 h in: wall 56%, off-peak 3.0 days x 10 h + 10 h = 40 of 70 h
    el, proj, left = uw.pace_offpeak(20, reset, WEEK, now)
    assert uw.pace_offpeak(20, reset, WEEK, start + 8 * 3600)[0] == 0   # peak hours do not move the off-peak clock
    assert round(el, 1) == round(100 * 40 / 70, 1) and round(left) == 30 and round(proj) == round(20 / el * 100)


def test_unused_alarm_offpeak_silent_in_peak_and_when_on_pace():
    start = datetime(2026, 12, 7, 0, 0, 0, tzinfo=timezone(timedelta(hours=-6))).timestamp()
    w = {"used_pct": 10, "resets_at": start + WEEK, "window_s": WEEK, "remaining": 5}
    noon, night = start + 3 * 86400 + 12 * 3600, start + 3 * 86400 + 2 * 3600
    assert "feed GLM" in uw.unused_alarm("GLM", w, noon, offpeak=True)
    assert uw.unused_alarm("GLM", w, night, offpeak=True) is None            # 02:00 CST peak
    assert uw.unused_alarm("GLM", dict(w, used_pct=45), noon, offpeak=True) is None


def _calls(tmp_path, rows):
    f = tmp_path / "usage-calls.csv"
    f.write_text("ts_start,ts_end,provider,model,variant,name,rc\n" + "".join(r + "\n" for r in rows))
    return f


def test_effort_stats_mix_average_minutes_and_ember_excluded(tmp_path):
    f = _calls(tmp_path, [
        "2026-12-13T16:00:00Z,2026-12-13T16:10:00Z,zai,m,medium,a,0",
        "2026-12-13T16:20:00Z,2026-12-13T16:40:00Z,zai,m,high,b,0",
        "2026-12-13T16:30:00Z,2026-12-13T16:31:00Z,ember,m,-,e,200",
        "2026-12-13T17:00:00Z,garbage,zai,m,low,c,0",
        "2026-12-10T10:00:00Z,2026-12-10T10:10:00Z,zai,m,max,old,0"])
    st = uw.effort_stats(uw.read_calls(f), NOW_OFF)
    assert st["runs_today"] == 3 and st["mix"] == {"medium": 1, "high": 1, "low": 1}
    assert round(st["avg_today"], 2) == 3.0 and round(st["avg_min"], 1) == 15.0   # (10 + 20) / 2 timed runs
    assert st["n_24h"] == 3 and uw.effort_high(st) is None                       # exactly medium is fine


def test_effort_high_alarm_over_medium_in_24h_only(tmp_path):
    hi = ["2026-12-13T16:00:00Z,2026-12-13T16:10:00Z,zai,m,high,a,0", "2026-12-13T16:20:00Z,2026-12-13T16:30:00Z,zai,m,medium,b,0",
          "2026-12-13T16:40:00Z,2026-12-13T16:50:00Z,zai,m,high,c,0"]
    st = uw.effort_stats(uw.read_calls(_calls(tmp_path, hi)), NOW_OFF)
    assert "GLM effort high" in uw.effort_high(st)
    assert uw.effort_high(uw.effort_stats(uw.read_calls(_calls(tmp_path, hi)), NOW_OFF + 30 * 3600)) is None   # all older than 24 h
    assert uw.effort_high(uw.effort_stats([], NOW_OFF)) is None and uw.read_calls(tmp_path / "missing.csv") == []


def test_tick_shows_glm_effort_and_raises_alarm(tmp_path, monkeypatch):
    f = _calls(tmp_path, ["2026-12-13T16:00:00Z,2026-12-13T16:12:00Z,zai,m,high,a,0", "2026-12-13T16:20:00Z,2026-12-13T16:30:00Z,zai,m,max,b,0"])
    results, _ = _tick(tmp_path, monkeypatch, alive=True, now=NOW_OFF, calls=f)
    line = (tmp_path / "state" / "USAGE.txt").read_text()
    assert "glm runs today 2 (high x1 max x1; avg effort 4.5; 11.0 min/run; 24h avg 4.5)" in line
    assert dict((c, b) for c, b, _ in results)["glm_effort_high"] == "ALARM"


def test_effort_stats_excludes_codex_rows(tmp_path):
    f = _calls(tmp_path, [
        "2026-12-13T16:00:00Z,2026-12-13T16:10:00Z,zai,m,medium,a,0",
        "2026-12-13T16:20:00Z,2026-12-13T16:40:00Z,codex,m,max,b,0"])
    st = uw.effort_stats(uw.read_calls(f), NOW_OFF)
    assert st["runs_today"] == 1 and st["n_24h"] == 1 and uw.effort_high(st) is None


def test_ember_reading_counts_accepted_only(tmp_path, monkeypatch):
    t = datetime.fromtimestamp(NOW - 60).strftime("%Y-%m-%d %H:%M:%S")   # rate.log is local naive time
    rows = "".join(f"{t},job,j{i},{c},1.0,0,n=0\n" for i, c in enumerate([200, 429, 529, "exc", 200]))
    log = tmp_path / "rate.log"
    log.write_text("time,kind,name,http,secs,total_tokens,note\n" + rows + f"{t},job,a,200,1.0,0,mode=agent\n{t},backoff,x,429,0,0,\n")
    monkeypatch.setenv("MC2_EMBER_RATE_LOG", str(log))
    e = uw.ember_reading(NOW, tmp_path / "ember", lambda pid: True)
    assert (e["sent"], e["attempted"], e["req30"]) == (2 + uw.AGENT_REQS, 5 + uw.AGENT_REQS, 6)
    assert f"{e['sent']} accepted/{e['attempted']} attempted" in uw.usage_line(e, None, None, NOW)


def test_openrouterfree_rename_keeps_old_ember_names_working(monkeypatch):
    """owner 12-17 19:03 Ember -> openRouterFree: the compat shim / pre-rename runner still counts as live, old csv rows stay excluded from GLM."""
    assert "ember_runner.py" in uw.RUNNER_TOKENS and "openrouterfree_runner.py" in uw.RUNNER_TOKENS
    assert set(uw.ORF_PROVIDERS) == {"ember", "openrouterfree"}
    ok, txt = uw.spawn_ember_runner(lambda: 1, procs=lambda: [42], ember="Z:/nonexistent-orf")
    assert not ok and "already running" in txt
