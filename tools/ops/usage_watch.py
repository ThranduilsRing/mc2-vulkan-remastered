#!/usr/bin/env python3
"""usage_watch - ClaudeWatch free-capacity counter and alarms (owner 12-13 22:16: "Free is free").

Each watchdog tick `collect()` reads openRouterFree (the free OpenRouter runner, formerly 'Ember'; rate.log, queue dirs, runner pid), GLM (glm_usage.sh, USAGE_RAW=1) and Codex (codex_usage.sh);
the GLM/Codex calls are cached 10 min in state/usage.json. `step()` appends one row per provider window to state/usage-history.csv, writes the
one-line state/USAGE.txt (now.py prints it) and returns the alarm Results the watchdog folds in:
  OPENROUTERFREE_IDLE     runner down, or no request for 30 min under SOFT_CAP with a non-empty queue (we restart the runner once, alarm if still down)
  OPENROUTERFREE_STARVED  runner up, queue empty, under 50% of SOFT_CAP, more than 6 h left in the UTC day: feed openRouterFree
  (owner 12-17 19:03 renamed Ember -> openRouterFree; watchdog --ack still accepts the old ember_idle/ember_starved keys)
  GLM_UNUSED / CODEX_UNUSED  weekly used% behind elapsed% of the window by more than 15 points: feed it (never alarms on a high number)
                 GLM: owner 12-13 22:20, China off-peak (50% cheaper) = our 08:00-18:00 CST: the alarm fires only in that window and the pace
                 math counts off-peak hours of the week, not wall hours
  GLM_EFFORT_HIGH  the 24 h average GLM effort (state/usage-calls.csv, written by ds_lane.sh; minimal=1 .. max=5) is above medium (owner 12-13 22:22)
Claude's own usage has no cheap local source and is omitted.
"""
from __future__ import annotations

import csv
import json
import os
import re
import sys
from datetime import datetime, timedelta, timezone
from pathlib import Path

SOFT_CAP, HARD_CAP, AGENT_REQS = 850, 1000, 4   # mirror openrouterfree_runner.py
ORF_MODEL_SHORT = "glm-5.3:free"   # runner MODEL z-ai/glm-5.3:free (owner 12-16: free, never a paid model)
ORF_PROVIDERS = ("openrouterfree", "ember")   # usage-calls.csv provider labels (old 'ember' rows stay valid)
RUNNER_TOKENS = ("openrouterfree_runner.py", "ember_runner.py")   # cmdline scan: new name + the compat shim / pre-rename process
EMBER_REJECTED = {"429", "529", "exc"}   # mirror openrouterfree_runner.REJECTED: rejected calls are not counted in 'sent' (owner 12-16)
IDLE_S, STARVE_FRAC, STARVE_HOURS, BEHIND_PTS, CACHE_S, REGRACE_S = 1800, 0.5, 6.0, 15.0, 600, 180
OFFPEAK_TZ, OFFPEAK_HOURS = timezone(timedelta(hours=-6), "CST"), (8, 18)   # owner 12-13 22:20: GLM off-peak = our daytime, 08:00-18:00 CST
EFFORT = {"minimal": 1, "low": 2, "medium": 3, "high": 4, "max": 5}
EFFORT_MAX_AVG = EFFORT["medium"]
EMBER = Path(os.environ.get("MC2_EMBER_DIR", "F:/mc2-tmp/ember"))
BASH = "C:/Program Files/Git/bin/bash.exe"
GIT_USR_BIN = "C:/Program Files/Git/usr/bin"   # the ClaudeWatch service (SYSTEM) has no coreutils on PATH: `find` resolved to find.exe and codex_usage.sh timed out


def script_env(py=None, **extra):
    """Env overlay for the ops shell scripts: Git's coreutils first on PATH, the service's python named for scripts that call it (MC2_PYTHON)."""
    env = {"PATH": GIT_USR_BIN + os.pathsep + os.environ.get("PATH", ""), **extra}
    if py:
        env["MC2_PYTHON"] = py
    return env


# ---------------------------------------------------------------------------------------------- pure rules
def pace(used_pct, resets_at, window_s, now):
    """(elapsed_pct, projected_end_pct) of a usage window; projected is None until 2% of the window has elapsed."""
    elapsed = min(100.0, max(0.0, 100.0 * (1 - (resets_at - now) / window_s)))
    return elapsed, (used_pct / elapsed * 100.0 if elapsed >= 2.0 else None)


def offpeak_seconds(t0, t1):
    """Seconds of [t0, t1] inside the daily 08:00-18:00 CST GLM off-peak window."""
    if t1 <= t0:
        return 0.0
    d = datetime.fromtimestamp(t0, OFFPEAK_TZ).replace(hour=0, minute=0, second=0, microsecond=0)
    total = 0.0
    while d.timestamp() < t1:
        a = d.replace(hour=OFFPEAK_HOURS[0]).timestamp()
        b = d.replace(hour=OFFPEAK_HOURS[1]).timestamp()
        total += max(0.0, min(b, t1) - max(a, t0))
        d += timedelta(days=1)
    return total


def in_offpeak(now):
    return OFFPEAK_HOURS[0] <= datetime.fromtimestamp(now, OFFPEAK_TZ).hour < OFFPEAK_HOURS[1]


def pace_offpeak(used_pct, resets_at, window_s, now):
    """Like pace() but the clock is off-peak hours of the window: (elapsed_pct, projected_end_pct, offpeak_hours_left)."""
    start = resets_at - window_s
    full = offpeak_seconds(start, resets_at)
    done = offpeak_seconds(start, min(now, resets_at))
    elapsed = 100.0 * done / full if full else 0.0
    return elapsed, (used_pct / elapsed * 100.0 if elapsed >= 2.0 else None), (full - done) / 3600.0


def behind_pace(used_pct, elapsed_pct):
    return used_pct < elapsed_pct - BEHIND_PTS


def utc_day_start(now):
    d = datetime.fromtimestamp(now, timezone.utc)
    return d.replace(hour=0, minute=0, second=0, microsecond=0).timestamp()


def ember_rules(e, now):
    """e: {alive, sent, req30, queued, running}. -> ('IDLE'|'STARVED'|None, detail)."""
    q = e["queued"] + e["running"]
    if not e["alive"]:
        return "IDLE", f"openRouterFree runner is not running ({e['queued']} queued, {e['sent']}/{SOFT_CAP} sent today)"
    if e["req30"] == 0 and e["sent"] < SOFT_CAP and q > 0:
        return "IDLE", f"openRouterFree sent 0 requests in {IDLE_S // 60} min with {q} jobs queued ({e['sent']}/{SOFT_CAP} today)"
    hours_left = (utc_day_start(now) + 86400 - now) / 3600
    if q == 0 and e["sent"] < STARVE_FRAC * SOFT_CAP and hours_left > STARVE_HOURS:
        return "STARVED", f"feed openRouterFree: queue empty, {e['sent']}/{SOFT_CAP} used with {hours_left:.1f} h left in the UTC day"
    return None, ""


def unused_alarm(name, w, now, offpeak=False):
    """Weekly window dict {used_pct, resets_at, window_s, remaining?} -> alarm detail or None (alarms only when behind pace).
    offpeak=True (GLM): pace is measured in off-peak hours and the alarm fires only while the off-peak window (08:00-18:00 CST) is open."""
    if offpeak:
        if not in_offpeak(now):
            return None
        elapsed, _, hrs = pace_offpeak(w["used_pct"], w["resets_at"], w["window_s"], now)
        tail = f"{hrs:.0f} off-peak h to reset"
    else:
        elapsed, _ = pace(w["used_pct"], w["resets_at"], w["window_s"], now)
        tail = ""
    if not behind_pace(w["used_pct"], elapsed):
        return None
    rem = f"{w['remaining']} units, " if w.get("remaining") is not None else ""
    return (f"feed {name}: weekly {w['used_pct']:.0f}% used vs {elapsed:.0f}% of the {'off-peak ' if offpeak else ''}window elapsed; "
            f"{rem}{(w['resets_at'] - now) / 86400:.1f} days to reset" + (f" ({tail})" if tail else ""))


def _ts(v):
    try:
        return datetime.strptime(v.strip(), "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=timezone.utc).timestamp()
    except (ValueError, AttributeError):
        return None


def read_calls(path):
    """state/usage-calls.csv rows (ts_start,ts_end,provider,model,variant,name,rc) -> [{t0, t1, provider, variant}]; bad rows skipped."""
    out = []
    try:
        with Path(path).open(encoding="utf-8", newline="") as f:
            for r in csv.DictReader(f):
                t0, t1 = _ts(r.get("ts_start") or ""), _ts(r.get("ts_end") or "")
                if t0 is not None:
                    out.append({"t0": t0, "t1": t1, "provider": (r.get("provider") or "").strip(), "variant": (r.get("variant") or "").strip()})
    except OSError:
        pass
    return out


def effort_stats(calls, now):
    """GLM (every provider but openRouterFree/codex) runs: today's count/mix/average effort/average minutes (CST day) and the 24 h average effort."""
    glm = [c for c in calls if c["provider"] not in ORF_PROVIDERS + ("codex",)]
    day0 = datetime.fromtimestamp(now, OFFPEAK_TZ).replace(hour=0, minute=0, second=0, microsecond=0).timestamp()
    today = [c for c in glm if c["t0"] >= day0]
    avg = lambda rows: (sum(EFFORT[c["variant"]] for c in rows) / len(rows)) if rows else None  # noqa: E731
    known = lambda rows: [c for c in rows if c["variant"] in EFFORT]  # noqa: E731
    mins = [(c["t1"] - c["t0"]) / 60 for c in today if c["t1"] is not None and c["t1"] >= c["t0"]]
    mix = {}
    for c in today:
        mix[c["variant"] or "?"] = mix.get(c["variant"] or "?", 0) + 1
    last24 = known([c for c in glm if c["t0"] >= now - 86400])
    return {"runs_today": len(today), "mix": mix, "avg_today": avg(known(today)), "avg_min": (sum(mins) / len(mins)) if mins else None,
            "avg_24h": avg(last24), "n_24h": len(last24)}


def effort_high(st):
    """-> alarm detail when the 24 h average GLM effort is above medium, else None."""
    if st["avg_24h"] is not None and st["avg_24h"] > EFFORT_MAX_AVG:
        return (f"GLM effort high: 24 h average {st['avg_24h']:.1f} over {st['n_24h']} runs (medium = {EFFORT_MAX_AVG}); "
                "run GLM lanes at medium (GLM_VARIANT=medium) unless the task needs more")
    return None


def usage_line(ember, glm, codex, now, effort=None):
    def when(t, fmt="%a"):
        return datetime.fromtimestamp(t).strftime(fmt)
    parts = []
    if ember:
        alive = "runner up" if ember["alive"] else "runner DOWN"
        parts.append(f"openRouterFree {ember['sent']}/{SOFT_CAP} ({ORF_MODEL_SHORT}) today ({alive}, {ember['queued']} queued, {ember['running']} running, "
                     f"{ember['sent']} accepted/{ember.get('attempted', ember['sent'])} attempted)")
    else:
        parts.append("openRouterFree n/a")
    if glm and glm.get("week"):
        w, h = glm["week"], glm.get("five")
        _, proj, _h = pace_offpeak(w["used_pct"], w["resets_at"], w["window_s"], now)
        parts.append(f"glm 5h {h['used_pct']:.0f}% " if h else "glm ")
        parts[-1] += (f"wk {w['used_pct']:.0f}%" + (f" proj {proj:.0f}%" if proj is not None else "") + f" (resets {when(w['resets_at'])})"
                      + f" window {'off-peak' if in_offpeak(now) else 'peak'}")
    else:
        parts.append(f"glm n/a window {'off-peak' if in_offpeak(now) else 'peak'}")
    if effort is not None:
        mix = " ".join(f"{k} x{v}" for k, v in sorted(effort["mix"].items(), key=lambda kv: (EFFORT.get(kv[0], 9), kv[0])))
        bits = ([mix] if mix else []) + ([f"avg effort {effort['avg_today']:.1f}"] if effort["avg_today"] is not None else []) \
            + ([f"{effort['avg_min']:.1f} min/run"] if effort["avg_min"] is not None else []) \
            + ([f"24h avg {effort['avg_24h']:.1f}"] if effort["avg_24h"] is not None else [])
        parts[-1] += f" | glm runs today {effort['runs_today']}" + (f" ({'; '.join(bits)})" if bits else "")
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
    day0, sent, attempted, req30, last = utc_day_start(now), 0, 0, 0, None
    try:
        for ln in log.read_text(encoding="utf-8", errors="replace").splitlines()[1:]:
            p = ln.split(",", 4)
            if len(p) < 2 or p[1] != "job":
                continue
            try:
                t = datetime.strptime(p[0], "%Y-%m-%d %H:%M:%S").timestamp()   # rate.log is local naive time, like the runner's own count
            except ValueError:
                continue
            last = t
            if t >= day0:   # 'sent' = ACCEPTED (the runner's daily count); 429/529/exc only count as attempted
                w = AGENT_REQS if "mode=agent" in ln else 1
                attempted += w
                if len(p) < 4 or p[3].strip() not in EMBER_REJECTED:
                    sent += w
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
    return {"alive": alive, "sent": sent, "attempted": attempted, "req30": req30, "queued": count("queue"), "running": count("running"), "last": last}


def glm_reading(run, py=None):
    rc, out = run([BASH, "A:/Games/mc2-ops/glm_usage.sh"], 40, env=script_env(py, USAGE_RAW="1"))  # drive-path: ok PC-only ops script (ClaudeWatch runs on the PC)
    rows = {}
    for ln in (out or "").splitlines():
        p = ln.split("\t")
        if len(p) == 6 and p[0] == "RAW":
            rows[p[1]] = {"used_pct": float(p[2]), "remaining": int(p[3]), "total": int(p[4]), "resets_at": float(p[5] or 0),
                          "window_s": 18000 if p[1] == "5-hour" else 604800}
    if rc != 0 or "weekly" not in rows:
        return {"err": (out or "no output").strip()[:100]}
    return {"week": rows["weekly"], "five": rows.get("5-hour")}


def codex_reading(run, py=None):
    rc, out = run([BASH, "A:/Games/mc2-ops/codex_usage.sh"], 40, env=script_env(py))  # drive-path: ok PC-only ops script (ClaudeWatch runs on the PC)
    m = re.search(r'"used_percent":([\d.]+),"window_minutes":(\d+),"resets_at":(\d+)', out or "")
    if rc != 0 or not m:
        return {"err": (out or "no rate_limits row").strip()[:100]}
    return {"used_pct": float(m[1]), "window_s": int(m[2]) * 60, "resets_at": float(m[3])}


# ---------------------------------------------------------------------------------------------- the tick
def step(ops, now, run, pid_alive, spawn_runner=None, ember_dir=None, calls=None, py=None):
    """One pass: read, record, write USAGE.txt, return (results, auto_lines). results: [(check, 'ALARM'|None, detail)]."""
    state = Path(ops) / "state"
    state.mkdir(parents=True, exist_ok=True)
    cache_f, cache = state / "usage.json", {}
    try:
        cache = json.loads(cache_f.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        pass
    if now - cache.get("at", 0) >= CACHE_S or "glm" not in cache:
        cache = {"at": now, "glm": glm_reading(run, py), "codex": codex_reading(run, py), "restart_at": cache.get("restart_at", 0)}
    glm, codex = cache["glm"], cache["codex"]
    e = ember_reading(now, ember_dir, pid_alive)
    auto, results = [], []
    kind, detail = ember_rules(e, now)
    if kind == "IDLE":
        since = now - cache.get("restart_at", 0)
        if since >= IDLE_S and spawn_runner:   # our own process: restart once, then alarm if it is still idle
            ok, txt = spawn_runner()
            cache["restart_at"] = now
            auto.append(f"usage openRouterFree restart: {txt}")
            kind = None
        elif since < REGRACE_S:
            kind = None
    results.append(("openrouterfree_idle", "ALARM" if kind == "IDLE" else None, detail))
    results.append(("openrouterfree_starved", "ALARM" if kind == "STARVED" else None, detail))
    for name, w, chk, off in (("GLM", glm.get("week"), "glm_unused", True), ("Codex", codex if "used_pct" in codex else None, "codex_unused", False)):
        d = unused_alarm(name, w, now, offpeak=off) if w else None
        results.append((chk, "ALARM" if d else None, d or ""))
    eff = effort_stats(read_calls(Path(calls) if calls else state / "usage-calls.csv"), now)
    d = effort_high(eff)
    results.append(("glm_effort_high", "ALARM" if d else None, d or ""))
    cache_f.write_text(json.dumps(cache), encoding="utf-8")
    (state / "USAGE.txt").write_text(usage_line(e, glm if "week" in glm else None, codex if "used_pct" in codex else None, now, eff) + "\n", encoding="utf-8")
    hist = state / "usage-history.csv"
    new = not hist.exists()
    ts = datetime.fromtimestamp(now, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    iso = lambda t: datetime.fromtimestamp(t, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")  # noqa: E731
    rows = [(ts, "openrouterfree", "utc-day", e["sent"], SOFT_CAP, iso(utc_day_start(now) + 86400))]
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


def ember_runner_pids(self_pid=None):
    """PIDs of live python processes whose command line contains a RUNNER_TOKENS name (cmdline scan, not the pidfile)."""
    out = []
    try:
        import psutil  # noqa: PLC0415
        # name first (cheap, no handle): only python images pay for a cmdline read, so a hung GUI process is never opened
        import time as _t  # noqa: PLC0415
        deadline = _t.monotonic() + 5.0   # a wedged foreign python can never hold the scan: partial result after 5 s
        for pr in psutil.process_iter(["pid", "name"]):
            if _t.monotonic() > deadline:
                break
            nm = (pr.info.get("name") or "").lower()
            if not (nm.startswith("python") or nm.startswith("py")):
                continue
            try:
                cl = " ".join(pr.cmdline() or [])
            except (psutil.Error, OSError):
                continue
            if any(tok in cl for tok in RUNNER_TOKENS):
                out.append(pr.info["pid"])
    except ImportError:
        import subprocess  # noqa: PLC0415
        ps = ("Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -match '(openrouterfree|ember)_runner\\.py' -and $_.Name -match '^py' } "
              "| ForEach-Object { $_.ProcessId }")
        sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
        import console_child  # noqa: PLC0415  (windowless console children)
        r = subprocess.run(["powershell", "-NoProfile", "-Command", ps], text=True, timeout=30,
                           **console_child.child_kwargs(redirected=True, capture_output=True))
        out = [int(x) for x in r.stdout.split() if x.isdigit()]
    return [p for p in out if p != (self_pid or os.getpid())]


def ember_hold(ember=None):
    """Name of the file that forbids (re)starting the runner (STOP or DAILY_STOP present), else ''."""
    ember = Path(ember or EMBER)
    for n in ("STOP", "DAILY_STOP"):
        if (ember / n).exists():
            return n
    return ""


def spawn_ember_runner(spawn, procs=None, ember=None):
    """Start openrouterfree_runner.py detached from the ops dir (the documented start: `py -3 openrouterfree_runner.py` with output to runner.out).
    Never starts a second one: refuses when any python process has a RUNNER_TOKENS name on its command line, or STOP/DAILY_STOP exists."""
    hold = ember_hold(ember)
    if hold:
        return False, f"not started: {hold} file present"
    live = (procs or ember_runner_pids)()
    if live:
        return False, f"not started: openRouterFree runner already running pid {live}"
    try:
        pid = spawn()
        return True, f"started openrouterfree_runner.py pid {pid}"
    except OSError as ex:
        return False, f"launch failed: {ex}"
