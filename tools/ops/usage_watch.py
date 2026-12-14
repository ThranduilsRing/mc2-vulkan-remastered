#!/usr/bin/env python3
"""usage_watch - ClaudeWatch free-capacity counter and alarms (owner 12-13 22:16: "Free is free").

Each watchdog tick `collect()` reads Ember (rate.log, queue dirs, runner pid), GLM (glm_usage.sh, USAGE_RAW=1) and Codex (codex_usage.sh);
the GLM/Codex calls are cached 10 min in state/usage.json. `step()` appends one row per provider window to state/usage-history.csv, writes the
one-line state/USAGE.txt (now.py prints it) and returns the alarm Results the watchdog folds in:
  EMBER_IDLE     runner down, or no request for 30 min under SOFT_CAP with a non-empty queue (we restart the runner once, alarm if still down)
  EMBER_STARVED  runner up, queue empty, under 50% of SOFT_CAP, more than 6 h left in the UTC day: feed Ember
  GLM_UNUSED / CODEX_UNUSED  weekly used% behind elapsed% of the window by more than 15 points: feed it (never alarms on a high number)
Claude's own usage has no cheap local source and is omitted.
"""
from __future__ import annotations

import csv
import json
import os
import re
from datetime import datetime, timedelta, timezone
from pathlib import Path

SOFT_CAP, HARD_CAP, AGENT_REQS = 850, 1000, 4   # mirror ember_runner.py
IDLE_S, STARVE_FRAC, STARVE_HOURS, BEHIND_PTS, CACHE_S, REGRACE_S = 1800, 0.5, 6.0, 15.0, 600, 180
EMBER = Path(os.environ.get("MC2_EMBER_DIR", "G:/mc2-tmp/ember"))
BASH = "C:/Program Files/Git/bin/bash.exe"


# ---------------------------------------------------------------------------------------------- pure rules
def pace(used_pct, resets_at, window_s, now):
    """(elapsed_pct, projected_end_pct) of a usage window; projected is None until 2% of the window has elapsed."""
    elapsed = min(100.0, max(0.0, 100.0 * (1 - (resets_at - now) / window_s)))
    return elapsed, (used_pct / elapsed * 100.0 if elapsed >= 2.0 else None)


def behind_pace(used_pct, elapsed_pct):
    return used_pct < elapsed_pct - BEHIND_PTS


def utc_day_start(now):
    d = datetime.fromtimestamp(now, timezone.utc)
    return d.replace(hour=0, minute=0, second=0, microsecond=0).timestamp()


def ember_rules(e, now):
    """e: {alive, sent, req30, queued, running}. -> ('IDLE'|'STARVED'|None, detail)."""
    q = e["queued"] + e["running"]
    if not e["alive"]:
        return "IDLE", f"Ember runner is not running ({e['queued']} queued, {e['sent']}/{SOFT_CAP} sent today)"
    if e["req30"] == 0 and e["sent"] < SOFT_CAP and q > 0:
        return "IDLE", f"Ember sent 0 requests in {IDLE_S // 60} min with {q} jobs queued ({e['sent']}/{SOFT_CAP} today)"
    hours_left = (utc_day_start(now) + 86400 - now) / 3600
    if q == 0 and e["sent"] < STARVE_FRAC * SOFT_CAP and hours_left > STARVE_HOURS:
        return "STARVED", f"feed Ember: queue empty, {e['sent']}/{SOFT_CAP} used with {hours_left:.1f} h left in the UTC day"
    return None, ""


def unused_alarm(name, w, now):
    """Weekly window dict {used_pct, resets_at, window_s, remaining?} -> alarm detail or None (alarms only when behind pace)."""
    elapsed, _ = pace(w["used_pct"], w["resets_at"], w["window_s"], now)
    if not behind_pace(w["used_pct"], elapsed):
        return None
    rem = f"{w['remaining']} units, " if w.get("remaining") is not None else ""
    return (f"feed {name}: weekly {w['used_pct']:.0f}% used vs {elapsed:.0f}% of the window elapsed; "
            f"{rem}{(w['resets_at'] - now) / 86400:.1f} days to reset")


def usage_line(ember, glm, codex, now):
    def when(t, fmt="%a"):
        return datetime.fromtimestamp(t).strftime(fmt)
    parts = []
    if ember:
        alive = "runner up" if ember["alive"] else "runner DOWN"
        parts.append(f"ember {ember['sent']}/{SOFT_CAP} today ({alive}, {ember['queued']} queued, {ember['running']} running)")
    else:
        parts.append("ember n/a")
    if glm and glm.get("week"):
        w, h = glm["week"], glm.get("five")
        _, proj = pace(w["used_pct"], w["resets_at"], w["window_s"], now)
        parts.append(f"glm 5h {h['used_pct']:.0f}% " if h else "glm ")
        parts[-1] += f"wk {w['used_pct']:.0f}%" + (f" proj {proj:.0f}%" if proj is not None else "") + f" (resets {when(w['resets_at'])})"
    else:
        parts.append("glm n/a")
    if codex:
        _, proj = pace(codex["used_pct"], codex["resets_at"], codex["window_s"], now)
        parts.append(f"codex wk {codex['used_pct']:.0f}%" + (f" proj {proj:.0f}%" if proj is not None else "")
                     + f" (resets {when(codex['resets_at'], '%a %H:%M')})")
    else:
        parts.append("codex n/a")
    return "USAGE " + " | ".join(parts)


# ---------------------------------------------------------------------------------------------- readings
def ember_reading(now, ember=None, pid_alive=None):
    ember = Path(ember or EMBER)
    log = Path(os.environ.get("MC2_EMBER_RATE_LOG", "A:/Games/mc2-ops/reviews/ember/rate.log"))
    day0, sent, req30, last = utc_day_start(now), 0, 0, None
    try:
        for ln in log.read_text(encoding="utf-8", errors="replace").splitlines()[1:]:
            p = ln.split(",", 2)
            if len(p) < 2 or p[1] != "job":
                continue
            try:
                t = datetime.strptime(p[0], "%Y-%m-%d %H:%M:%S").timestamp()   # rate.log is local naive time, like the runner's own count
            except ValueError:
                continue
            last = t
            if t >= day0:
                sent += AGENT_REQS if "mode=agent" in ln else 1
            if t >= now - IDLE_S:
                req30 += 1
    except OSError:
        pass
    alive = None
    try:
        alive = bool(pid_alive(int((ember / "runner.pid").read_text().strip())))
    except (OSError, ValueError, TypeError):
        pass
    if alive is None:   # runner predating the pidfile: a request or retry in the last 15 min means it is up
        try:
            alive = now - log.stat().st_mtime < 900
        except OSError:
            alive = False
    count = lambda d: len(list((ember / d).glob("*.md"))) if (ember / d).is_dir() else 0  # noqa: E731
    return {"alive": alive, "sent": sent, "req30": req30, "queued": count("queue"), "running": count("running"), "last": last}


def glm_reading(run):
    rc, out = run([BASH, "A:/Games/mc2-ops/glm_usage.sh"], 40, env={"USAGE_RAW": "1"})
    rows = {}
    for ln in (out or "").splitlines():
        p = ln.split("\t")
        if len(p) == 6 and p[0] == "RAW":
            rows[p[1]] = {"used_pct": float(p[2]), "remaining": int(p[3]), "total": int(p[4]), "resets_at": float(p[5] or 0),
                          "window_s": 18000 if p[1] == "5-hour" else 604800}
    if rc != 0 or "weekly" not in rows:
        return {"err": (out or "no output").strip()[:100]}
    return {"week": rows["weekly"], "five": rows.get("5-hour")}


def codex_reading(run):
    rc, out = run([BASH, "A:/Games/mc2-ops/codex_usage.sh"], 40)
    m = re.search(r'"used_percent":([\d.]+),"window_minutes":(\d+),"resets_at":(\d+)', out or "")
    if rc != 0 or not m:
        return {"err": (out or "no rate_limits row").strip()[:100]}
    return {"used_pct": float(m[1]), "window_s": int(m[2]) * 60, "resets_at": float(m[3])}


# ---------------------------------------------------------------------------------------------- the tick
def step(ops, now, run, pid_alive, spawn_runner=None, ember_dir=None):
    """One pass: read, record, write USAGE.txt, return (results, auto_lines). results: [(check, 'ALARM'|None, detail)]."""
    state = Path(ops) / "state"
    state.mkdir(parents=True, exist_ok=True)
    cache_f, cache = state / "usage.json", {}
    try:
        cache = json.loads(cache_f.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        pass
    if now - cache.get("at", 0) >= CACHE_S or "glm" not in cache:
        cache = {"at": now, "glm": glm_reading(run), "codex": codex_reading(run), "restart_at": cache.get("restart_at", 0)}
    glm, codex = cache["glm"], cache["codex"]
    e = ember_reading(now, ember_dir, pid_alive)
    auto, results = [], []
    kind, detail = ember_rules(e, now)
    if kind == "IDLE":
        since = now - cache.get("restart_at", 0)
        if since >= IDLE_S and spawn_runner:   # our own process: restart once, then alarm if it is still idle
            ok, txt = spawn_runner()
            cache["restart_at"] = now
            auto.append(f"usage ember restart: {txt}")
            kind = None
        elif since < REGRACE_S:
            kind = None
    results.append(("ember_idle", "ALARM" if kind == "IDLE" else None, detail))
    results.append(("ember_starved", "ALARM" if kind == "STARVED" else None, detail))
    for name, w, chk in (("GLM", glm.get("week"), "glm_unused"), ("Codex", codex if "used_pct" in codex else None, "codex_unused")):
        d = unused_alarm(name, w, now) if w else None
        results.append((chk, "ALARM" if d else None, d or ""))
    cache_f.write_text(json.dumps(cache), encoding="utf-8")
    (state / "USAGE.txt").write_text(usage_line(e, glm if "week" in glm else None, codex if "used_pct" in codex else None, now) + "\n", encoding="utf-8")
    hist = state / "usage-history.csv"
    new = not hist.exists()
    ts = datetime.fromtimestamp(now, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    iso = lambda t: datetime.fromtimestamp(t, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")  # noqa: E731
    rows = [(ts, "ember", "utc-day", e["sent"], SOFT_CAP, iso(utc_day_start(now) + 86400))]
    for k, nm in (("five", "5h"), ("week", "weekly")):
        w = glm.get(k)
        if w:
            rows.append((ts, "glm", nm, w["total"] - w["remaining"], w["total"], iso(w["resets_at"]) if w["resets_at"] else ""))
    if "used_pct" in codex:
        rows.append((ts, "codex", "weekly", codex["used_pct"], 100, iso(codex["resets_at"])))
    with hist.open("a", encoding="utf-8", newline="") as f:
        w = csv.writer(f)
        if new:
            w.writerow(("ts", "provider", "window", "used", "cap", "resets_at"))
        w.writerows(rows)
    return results, auto


def spawn_ember_runner(spawn):
    """Start ember_runner.py detached from the ops dir (the documented start: `py -3 ember_runner.py` with output to runner.out)."""
    try:
        pid = spawn()
        return True, f"started ember_runner.py pid {pid}"
    except OSError as ex:
        return False, f"launch failed: {ex}"
