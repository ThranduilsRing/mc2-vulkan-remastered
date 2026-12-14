"""usage_watch: pace math, Ember idle/starved rules, the tick (fake inputs only: no network, no process is started)."""
import os
import sys
import time
from datetime import datetime, timezone

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "ops"))
import usage_watch as uw  # noqa: E402

WEEK = 604800
NOW = datetime(2026, 12, 13, 10, 0, 0, tzinfo=timezone.utc).timestamp()   # 14 h left in the UTC day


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


def _tick(tmp_path, monkeypatch, alive=False, spawned=None):
    em = tmp_path / "ember"
    (em / "queue").mkdir(parents=True)
    (em / "queue" / "a.md").write_text("x")
    log = tmp_path / "rate.log"
    log.write_text("time,kind,name,http,secs,total_tokens,note\n")
    monkeypatch.setenv("MC2_EMBER_RATE_LOG", str(log))
    glm = "RAW\t5-hour\t1\t11925\t12000\t%d\nRAW\tweekly\t19\t48512\t60000\t%d\n" % (NOW + 3600, NOW + 2 * 86400)
    cdx = '"used_percent":79.0,"window_minutes":10080,"resets_at":%d' % (NOW + 3 * 86400)
    run = lambda argv, timeout, env=None: (0, glm if "glm" in argv[1] else cdx)  # noqa: E731
    sp = (lambda: (spawned.append(1) or (True, "started"))) if spawned is not None else None
    return uw.step(tmp_path, NOW, run, lambda pid: alive, sp, ember_dir=em)


def test_tick_restarts_dead_runner_once_then_alarms(tmp_path, monkeypatch):
    spawned = []
    results, auto = _tick(tmp_path, monkeypatch, spawned=spawned)
    assert spawned == [1] and any("ember restart" in a for a in auto)
    assert dict((c, b) for c, b, _ in results)["ember_idle"] is None          # restart grace
    monkeypatch.setattr(uw, "REGRACE_S", 0)
    results, auto = uw.step(tmp_path, NOW + 300, lambda a, t, env=None: (0, ""), lambda p: False, lambda: (True, "x"), ember_dir=tmp_path / "ember")
    assert spawned == [1] and dict((c, b) for c, b, _ in results)["ember_idle"] == "ALARM"   # no second restart inside 30 min


def test_tick_writes_usage_line_and_csv(tmp_path, monkeypatch):
    results, _ = _tick(tmp_path, monkeypatch, alive=True)
    line = (tmp_path / "state" / "USAGE.txt").read_text()
    assert line.startswith("USAGE ember 0/850 today (runner up, 1 queued") and "glm 5h 1% wk 19%" in line and "codex wk 79%" in line
    rows = (tmp_path / "state" / "usage-history.csv").read_text().splitlines()
    assert rows[0] == "ts,provider,window,used,cap,resets_at" and len(rows) == 5
    assert rows[1].startswith("2026-12-13T10:00:00Z,ember,utc-day,0,850,2026-12-14T00:00:00Z")
    assert dict((c, b) for c, b, _ in results)["glm_unused"] == "ALARM"       # 19% used vs 71% elapsed
    assert dict((c, b) for c, b, _ in results)["codex_unused"] is None
