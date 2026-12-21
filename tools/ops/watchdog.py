#!/usr/bin/env python3
"""watchdog - the orchestrator-independent QC watchdog (qc-combined-1210.md section (a)).

  py -3 watchdog.py --once [--exit-on-alarm]    one pass: read everything, update state/watchdog.json, append one
                                                `HH:MM WATCHDOG ALARM|AUTO|CLEAR <check> <detail>` line per state change to W135-queue.txt,
                                                rewrite state/ALARMS (empty when clear)
  py -3 watchdog.py --loop 300 [--exit-on-alarm]  repeat; with --exit-on-alarm the loop ends (exit 2) on the first NEW alarm
  py -3 watchdog.py --ack <check> [--note ...]  acknowledge an open alarm (ACKED until the condition clears)
  py -3 watchdog.py --status                    print every check
  py -3 watchdog.py --once --inject box_idle    fixture mode: overlay a synthetic fault, run the real pipeline (next real run CLEARs it)

States per check: OK / ALARM / ACKED / UNKNOWN. A failed or stale reading is UNKNOWN and counts as an alarm.
DETECT AND ALARM ONLY. The sole automatic actions: (a) `lanes.py poll`, (b) restart the box filler with its own run.sh when its STOP flag is
set without a valid lease (/workspace/filler/STOP.until or state/filler-pause.until) and no merge build ticket is queued, (c) start
`main_red_alarm.py verify` (box build + unit + smoke-lite, the box's own lane admission; never a wide ninja) when main is UNVERIFIED, the
box is reachable and no verify runs (single-flight lock state/main-verify.lock, 20 min cooldown between launches).
This module never kills or stops a process, registers nothing with the OS and never touches Claude settings. (One exception, owner 12-15: the dispatcher pass it runs (dispatch.expire_merge) kills a merge session older than 45 min, by that session's own recorded pid.)
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent
MAIN_ROOT = Path(os.environ.get("MC2_WD_MAIN", "A:/Games/mc2-maintools"))  # drive-path: ok
OPS_DEFAULT = os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops")  # drive-path: ok
for _p in (MAIN_ROOT / "scripts", HERE.parent.parent / "scripts", HERE.parent):
    if _p.is_dir() and str(_p) not in sys.path:
        sys.path.append(str(_p))
try:
    import console_child
except ImportError:  # pragma: no cover - the live copy always finds main's scripts/
    console_child = None

CFG = dict(
    gpu_idle_pct=20, gpu_idle_s=600, filler_stop_s=900, slot_free_s=1200, merge_head_s=1800, merge_head_push_s=3600,
    merge_hb_s=900, job_ghost_s=120, job_stall_s=1200, job_max_age_s=86400, launch_ghost_s=600, launch_window_s=10800,
    hb_stall_s=1200, hb_max_age_s=86400, filler_log_s=1800, verify_cooldown_s=1200, verify_settle_s=600, box_stale_s=300, box_floor_gb=15, drive_floor_gb=30, sup_hb_s=120, drives=["A:/", "C:/", "D:/", "E:/"],  # drive-path: ok
    qc_hb_s=600, poll_timeout=240, box_disk_pct=85, box_disk_s=600, box_evict_gap_s=1800, box_evict_gb=90, install_gc_gap_s=1800, install_gc_min_gap_s=300, install_gc_free_gb=40, install_gc_timeout=1500, orch_silent_s=1200, orch_reboot_grace_s=300,
    build_unexplained_window_s=4 * 3600,   # a cold/long build with no reason alarms for 4 h (or until acked)
)
# The orchestrator's own session transcripts (read only; nothing is ever written there).
ORCH_DIR_DEFAULT = os.environ.get("MC2_ORCH_DIR", "C:/Users/user/.claude/projects/A--Games-mc2-opengl-src")  # drive-path: ok read-only liveness probe of the orchestrator transcripts
# A real refusal is the model's own first-person opening ("I can't help with that"), not a report that mentions a refusal (e.g. "the box refused admission").
REFUSAL = re.compile(r"\A\W*(i can'?t (help|assist|do|comply|continue)|i cannot (help|assist|comply|continue|do)|i won'?t (help|assist|do|comply)|i'?m (unable|not able) to (help|assist|comply)|sorry, but i can'?t|unable to comply)\b", re.I)
ASKING = re.compile(r"(\?\s*$|\b(should i|do you want|would you like|let me know (which|if|whether)|which (option|would you))\b)", re.I)
DONE_SKIP = re.compile(r"\b(DONE|SKIP|MERGED)\b")   # MERGED <sha> is landed too (12-11: landed items inflated the backlog)
# A LOOK item waits for the owner (lane-rules: no look merge without the owner OK): not machine backlog, never a merge_head alarm.
OWNER_HOLD = re.compile(r"\bLOOK\b")


def now_s() -> float:
    return time.time()


# ---------------------------------------------------------------------------------------------- results and state
class Result:
    """One check's verdict for this pass. bad: None (healthy) | 'ALARM' | 'UNKNOWN'."""

    def __init__(self, check, bad=None, detail="", min_age=0, probes=1, since=None, action=None, push=False, kick=None):
        self.check, self.bad, self.detail = check, bad, detail
        self.min_age, self.probes, self.since, self.action, self.push = min_age, probes, since, action, push
        self.kick = kick   # a side action that must NOT clear the alarm (apply() never sees it); pass_once runs it after the state is folded


def hhmm(t=None) -> str:
    return datetime.fromtimestamp(t or now_s()).strftime("%H:%M")


def parse_when(text: str):
    """Epoch seconds from a lease file: epoch digits, or an ISO timestamp (Z or offset; naive = local)."""
    text = (text or "").strip().split()[0] if (text or "").strip() else ""
    if not text:
        return None
    if re.fullmatch(r"\d{9,11}(\.\d+)?", text):
        return float(text)
    try:
        d = datetime.fromisoformat(text.replace("Z", "+00:00"))
        return (d if d.tzinfo else d.astimezone()).timestamp()
    except ValueError:
        return None


class Paths:
    def __init__(self, ops):
        self.ops = Path(ops)
        self.state = self.ops / "state"
        self.w135 = self.ops / "W135-queue.txt"
        self.alarms = self.state / "ALARMS"
        self.wjson = self.state / "watchdog.json"
        self.merge_queue = self.ops / "merge-queue.txt"
        self.merge_hb = self.state / "merge.heartbeat"
        self.pause = self.state / "filler-pause.until"
        self.launch_queue = self.state / "launch-queue.txt"
        self.lanes_jsonl = self.state / "lanes.jsonl"
        self.merge_block = self.state / "MERGE_BLOCKED"
        self.html = self.state / "claudewatch.html"
        self.orch_dir = Path(os.environ.get("MC2_ORCH_DIR", ORCH_DIR_DEFAULT))


def load_state(p: Paths) -> dict:
    try:
        d = json.loads(p.wjson.read_text(encoding="utf-8"))
        if isinstance(d, dict):
            d.setdefault("checks", {})
            d.setdefault("aux", {})
            return d
    except (OSError, ValueError):
        pass
    return {"version": 1, "checks": {}, "aux": {}, "last_run": None}


def save_state(p: Paths, st: dict) -> None:
    p.state.mkdir(parents=True, exist_ok=True)
    tmp = p.wjson.with_suffix(".tmp")
    tmp.write_text(json.dumps(st, indent=1), encoding="utf-8")
    os.replace(tmp, p.wjson)


# ---------------------------------------------------------------------------------------------- running things
def run(argv, timeout, cwd=None, env=None):
    """(rc, stdout+stderr) of a child; rc None on timeout/launch failure. Console-child rules: no window, no focus."""
    try:
        kw = dict(capture_output=True, text=True, encoding="utf-8", errors="replace", stdin=subprocess.DEVNULL, timeout=timeout, cwd=cwd)
        if env:
            kw["env"] = {**os.environ, **env}
        r = console_child.run_console(subprocess.run, argv, **kw) if console_child else subprocess.run(argv, **kw)  # background-launch: allow fallback only when console_child is unavailable; watchdog children are ssh/git/python tools, never the game
        return r.returncode, (r.stdout or "") + (r.stderr or "")
    except subprocess.TimeoutExpired:
        return None, f"timed out after {timeout}s"
    except OSError as ex:
        return None, f"launch failed: {ex}"


PY = console_child.python_exe() if console_child else [sys.executable]   # never the py.exe launcher for a child (12-17 visible py.exe console)


def tools_dir() -> Path:
    for d in (MAIN_ROOT / "tools", HERE.parent):
        if (d / "box_health.py").exists():
            return d
    return MAIN_ROOT / "tools"


# ---------------------------------------------------------------------------------------------- collectors
def box_retired() -> bool:
    """The build box is retired (BOX file `retired=1`, or MC2_BOX_RETIRED=0/1). Read directly (no box_run import: the frozen ClaudeWatch exe has no stdlib for it)."""
    forced = os.environ.get("MC2_BOX_RETIRED")
    if forced in ("0", "1"):
        return forced == "1"
    try:
        for ln in (Path(OPS_DEFAULT) / "BOX").read_text(encoding="utf-8", errors="replace").splitlines():
            k, sep, v = ln.partition("=")
            if sep and not ln.lstrip().startswith("#") and k.strip() == "retired":
                return v.strip().lower() in ("1", "true", "yes")
    except OSError:
        pass
    return False


def collect_box(timeout=60) -> dict:
    if box_retired():
        return {"doc": None, "err": "box retired", "retired": True}
    rc, out = run(PY + [str(tools_dir() / "box_health.py"), "--json"], timeout)
    if rc is None or rc == 3:
        return {"doc": None, "err": f"box unreachable: {out.strip()[:160]}"}
    try:
        doc = json.loads(out)
    except ValueError:
        return {"doc": None, "err": f"box_health gave no JSON (rc={rc}): {out.strip()[:120]}"}
    return {"doc": doc, "err": None}


def collect_lease(timeout=30) -> dict:
    """Box-side STOP.until + STOP mtime + box clock, and the PC-side lease file."""
    if box_retired():
        return {"err": None, "retired": True, "box_until": None, "stop_mtime": None, "box_now": None, "filler_log_mtime": None}
    sys.path.insert(0, str(tools_dir()))
    try:
        import box_run  # noqa: PLC0415
        out = box_run.ssh_out("echo STOPUNTIL=$(cat /workspace/filler/STOP.until 2>/dev/null); "
                              "echo STOPMT=$(stat -c %Y /workspace/filler/STOP 2>/dev/null); echo NOW=$(date +%s); "
                              "echo FILLERLOG=$(ls -t /workspace/filler/logs/gpu*.log 2>/dev/null | head -1 | xargs -r stat -c %Y)")
    except Exception as ex:  # noqa: BLE001 - any failure is an unreadable lease
        return {"err": f"lease probe failed: {ex}"}
    kv = dict(re.findall(r"^(STOPUNTIL|STOPMT|NOW|FILLERLOG)=(.*)$", out or "", re.M))
    if "NOW" not in kv or not kv["NOW"].strip().isdigit():
        return {"err": "lease probe returned no clock"}
    return {"err": None, "box_until": parse_when(kv.get("STOPUNTIL", "")), "stop_mtime": float(kv["STOPMT"]) if kv.get("STOPMT", "").strip().isdigit() else None,
            "box_now": float(kv["NOW"]), "filler_log_mtime": float(kv["FILLERLOG"]) if kv.get("FILLERLOG", "").strip().isdigit() else None}


SLOT_FULL_ROW = re.compile(r"^(slot\d+)\s+(\S.*?)\s{2,}(True|False)\s+(True|False)\s+(True|False)\s+(yes|no)\b(.*)$")   # == dispatch.SLOT_ROW


def collect_slots(timeout=90) -> dict:
    rc, out = run(PY + [str(tools_dir() / "lane_slot.py"), "status"], timeout, cwd=str(MAIN_ROOT))
    if rc is None or rc != 0:
        return {"slots": None, "err": f"lane_slot status failed: {out.strip()[:120]}"}
    slots, claims = [], []
    for ln in out.splitlines():
        if re.match(r"slot\d", ln):   # not the header row
            free = ln[75:81].strip() == "yes"
            claim = ln[81:].strip()
            row = {"slot": ln[:8].strip(), "free": free, "stale": "STALE:" in claim, "retiring": "RETIRING" in ln[8:75]}   # lane_slot marks a busy slot with no lane activity
            m = SLOT_FULL_ROW.match(ln)
            if m:   # 12-17 18:50: the dispatcher needs branch/claim to tell a merge session's slot from a lane's (stripped rows counted 8 PC lanes for 5)
                row.update(branch=m[2].strip(), clean=m[3] == "True", merged=m[5] == "True", claim=m[7].strip())
            slots.append(row)
            claim = claim.split("STALE:")[0].strip()
            if claim:
                claims.append(claim.split()[0])
    if not slots:
        return {"slots": None, "err": "lane_slot status listed no slots"}
    return {"slots": slots, "claims": claims, "err": None}


def read_lines(path: Path):
    try:
        return path.read_text(encoding="utf-8-sig", errors="replace").splitlines()
    except OSError:
        return None


def collect_jobs(p: Paths, jobs_root=None, now=None) -> dict:
    """Latest lanes.jsonl row per lane name, joined with the Codex job json and its log."""
    now = now or now_s()
    root = Path(jobs_root or os.environ.get("CLAUDE_PLUGIN_DATA", "C:/Users/user/.claude/plugins/data/codex-openai-codex")) / "state"  # drive-path: ok
    rows = {}
    for ln in read_lines(p.lanes_jsonl) or []:
        try:
            r = json.loads(ln)
            rows[r["job"]] = r
        except (ValueError, KeyError):
            continue
    latest = {}
    for r in sorted(rows.values(), key=lambda r: r.get("at", "")):
        latest[r["name"]] = r
    out = []
    for name, r in latest.items():
        try:
            at = datetime.fromisoformat(r["at"].replace("Z", "+00:00")).timestamp()
        except (KeyError, ValueError):
            continue
        if now - at > CFG["job_max_age_s"]:
            continue
        j, jerr = None, None
        src = r.get("source")
        cand = [Path(src)] if src else list(root.glob(f"*/jobs/{r['job']}.json"))
        for c in cand:
            try:
                j = json.loads(c.read_text(encoding="utf-8"))
                break
            except (OSError, ValueError) as ex:
                jerr = str(ex)
        log = Path(j["logFile"]) if j and j.get("logFile") else (cand[0].with_suffix(".log") if cand else None)
        text = ""
        res = Path(r["result"]) if r.get("result") else p.ops / "reviews" / "sol" / f"{name}.md"
        try:
            text = res.read_text(encoding="utf-8", errors="replace")
        except OSError:
            pass
        out.append({"name": name, "job": r["job"], "at": at, "row_state": r.get("state"), "job_json": j, "job_err": jerr,
                    "log_mtime": (log.stat().st_mtime if log and log.exists() else None), "result_text": text})
    return {"jobs": out, "any_open": any(r.get("state") not in ("DONE", "FAILED") for r in latest.values()), "names": set(latest)}


def collect_drives() -> dict:
    out = {}
    for d in CFG["drives"]:
        try:
            out[d] = shutil.disk_usage(d).free / 2**30
        except OSError:
            continue
    return out


def collect_ssd(p: Paths, now=None) -> dict:
    """SSD-WEAR-1215: rolling 24 h bytes written per drive (tools/ops/ssd_writes.py); never raises."""
    try:
        import ssd_writes  # noqa: PLC0415
        return ssd_writes.collect(p.state, now)
    except Exception as ex:  # noqa: BLE001 - a broken reading is UNKNOWN, never a crashed pass
        return {"err": f"ssd_writes failed: {type(ex).__name__}: {ex}", "over": {}}


def collect_builds(p: Paths, now=None) -> dict:
    """Owner 12-17 12:05: a cold build, or one over build_ledger.LONG_S wall, needs a reason. Rows of state/build-ledger.csv (scripts/build_ledger.py)
    from the last BUILD_UNEXPLAINED_WINDOW_S with none -> {"rows": [...], "detail": ...}; never raises."""
    try:
        import build_ledger  # noqa: PLC0415
        rows = build_ledger.unexplained(build_ledger.read_rows(p.state / "build-ledger.csv"), now or now_s(), CFG["build_unexplained_window_s"])
        return {"rows": rows, "detail": build_ledger.alarm_detail(rows) if rows else ""}
    except Exception as ex:  # noqa: BLE001 - a broken reading is UNKNOWN, never a crashed pass
        return {"err": f"build ledger unreadable: {type(ex).__name__}: {ex}", "rows": []}


GATE_HANG_WINDOW_S = 6 * 3600


def collect_gate_hang(p: Paths, now: float) -> dict:
    """Row silence watchdog records (scripts/row_watchdog.py -> state/gate-hang.jsonl) of the last 6 h; never raises."""
    recent = []
    for ln in (read_lines(p.state / "gate-hang.jsonl") or [])[-50:]:
        try:
            rec = json.loads(ln)
            if now - datetime.fromisoformat(rec["t"]).timestamp() <= GATE_HANG_WINDOW_S:
                recent.append(rec)
        except (ValueError, KeyError, TypeError):
            continue
    return {"recent": recent}


def collect_pak_rewrite(p: Paths, now: float) -> dict:
    """scripts/pak_pin.py records (state/pak-rewrite.jsonl) of the last 24 h: a refused or owner-token repack, or a pak off its pin."""
    recent = []
    for ln in (read_lines(p.state / "pak-rewrite.jsonl") or [])[-50:]:
        try:
            rec = json.loads(ln)
            if now - datetime.fromisoformat(rec["t"]).timestamp() <= 24 * 3600:
                recent.append(rec)
        except (ValueError, KeyError, TypeError):
            continue
    return {"recent": recent}


def collect_main_red(timeout=360) -> dict:
    mra = tools_dir() / "main_red_alarm.py"
    if not mra.exists():
        mra = HERE.parent / "main_red_alarm.py"
    if not mra.exists():
        return {"rc": None, "text": "main_red_alarm.py not found next to the tools"}
    rc, out = run(PY + [str(mra), "--root", str(MAIN_ROOT), "check"], timeout)
    return {"rc": rc, "text": out.strip().splitlines()[-1] if out.strip() else ""}


def boot_time(now=None):
    """Epoch seconds of the last PC boot, or None when it cannot be read."""
    now = now or now_s()
    try:
        import psutil  # noqa: PLC0415
        return float(psutil.boot_time())
    except Exception:  # noqa: BLE001 - psutil missing (frozen exe) or failing: fall back to the OS uptime
        pass
    try:
        if os.name == "nt":
            import ctypes  # noqa: PLC0415
            k = ctypes.windll.kernel32
            k.GetTickCount64.restype = ctypes.c_ulonglong
            return now - k.GetTickCount64() / 1000.0
        return now - float(Path("/proc/uptime").read_text().split()[0])
    except Exception:  # noqa: BLE001
        return None


def w135_last_activity(lines, now):
    """Epoch of the newest non-WATCHDOG `HH:MM ...` line in the W135 tail (today, or yesterday when that time is still ahead); None if none."""
    today = datetime.fromtimestamp(now).strftime("%Y-%m-%d")
    for ln in reversed(lines or []):
        m = re.match(r"^(\d\d):(\d\d)\s+(?!WATCHDOG\b)\S", ln)
        if not m:
            continue
        try:
            t = datetime.strptime(f"{today} {m[1]}:{m[2]}", "%Y-%m-%d %H:%M").timestamp()
        except ValueError:
            continue
        return t - 86400 if t > now + 60 else t
    return None


def collect_orch(p: Paths, w135_lines=None, now=None) -> dict:
    """Orchestrator liveness inputs: newest transcript mtime (read only), newest non-WATCHDOG W135 line, PC boot time."""
    now = now or now_s()
    newest, err = None, None
    try:
        ms = [f.stat().st_mtime for f in p.orch_dir.glob("*.jsonl")]
        newest = max(ms) if ms else None
        if not ms:
            err = f"no orchestrator transcripts in {p.orch_dir}"
    except OSError as ex:
        err = f"cannot read {p.orch_dir}: {ex}"
    w = w135_last_activity(w135_lines if w135_lines is not None else (read_lines(p.w135) or [])[-600:], now)
    last = max([t for t in (newest, w) if t is not None], default=None)
    return {"last": last, "boot": boot_time(now), "err": err}


def collect_hb(p: Paths, now=None) -> list:
    """Claude-agent heartbeats (state/hb/*, written by `lanes.py hb`): [{name, age_s, note}]. Not only Codex jobs: `lanes.py poll` runs only while one is open."""
    now = now or now_s()
    out = []
    for f in sorted(p.state.glob("hb/*")):
        try:
            age = now - f.stat().st_mtime
            note = json.loads(f.read_text(encoding="utf-8")).get("note", "")
        except (OSError, ValueError, AttributeError):
            note = ""
            if not f.exists():
                continue
        out.append({"name": f.name, "age_s": age, "note": str(note)})
    return out


GUARD_ALARMS = ("slot_override_refused", "lane_zombie", "farm_refused", "laptop_mc2_refused", "tooling_push_red", "nightly_gate_refused")   # main_red_alarm push (tooling_push_red); scripts/slot_lock.alarm (lane_slot, dispatch, merge_run, ninja_build); farm_feeder.guard_alarm (farm_refused); laptop_gate (laptop_mc2_refused)
GUARD_ALARM_TTL_S = 3600


def collect_guard_alarms(p: Paths, now):
    """{name: {"at", "detail", "n"}} for each hard-guard alarm that fired within GUARD_ALARM_TTL_S (state/guard-alarms/<name>.json)."""
    out = {}
    for name in GUARD_ALARMS:
        try:
            d = json.loads((p.state / "guard-alarms" / f"{name}.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        at = float(d.get("at") or 0)
        if now - at < GUARD_ALARM_TTL_S:
            out[name] = {"at": at, "detail": str(d.get("detail") or ""), "n": sum(1 for h in d.get("hits") or [] if now - float(h.get("at") or 0) < GUARD_ALARM_TTL_S)}
    return out


SLOT_ROOT = os.environ.get("MC2_SLOT_ROOT", "A:/Games")  # drive-path: ok  (the live pool: <root>/mc2-slotNN)


def _git_slot(path, *args, runner=None):
    rc, out = (runner or run)(["git", "-C", str(path), *args], 20)
    return rc, (out or "").strip()


def collect_lane_slots(p: Paths, now, runner=None, alive=None):
    """12-17 LIVE INVARIANT (owner 12:36 "add regression checks"; catches unknown paths too): every queue/running brief with a live pid and a pool
    slot must find that slot's worktree on its own branch, or detached at a descendant of it (the lane's own detach). -> {"violations": [...]} with
    slot, lane, expected, actual, and the reflog line plus the last state/slot-moves.log line (the post-checkout hook names the parent command)."""
    try:
        import slot_lock  # noqa: PLC0415
    except ImportError as ex:
        return {"err": f"slot_lock unimportable: {ex}", "violations": []}
    out = []
    moves = (read_lines(p.state / "slot-moves.log") or [])[-200:]
    for name, h in slot_lock.running_briefs(p.ops):
        key = slot_lock.slot_key(h.get("slot"))
        try:
            started = datetime.fromisoformat(h.get("started", "")).timestamp()
        except ValueError:
            started = h.get("_mtime", now)
        if key is None or not slot_lock.pid_live(h.get("pid"), started, now, alive) or not str(h.get("pid") or "").strip().isdigit():
            continue   # farm pool roots, dead lanes (the reaper's job) and launches still starting are not judged
        path = Path(SLOT_ROOT) / f"mc2-{key}"
        want = h.get("branch", "")
        bad = None
        if not path.is_dir():
            bad = "worktree missing"
        else:
            rc, cur = _git_slot(path, "symbolic-ref", "--short", "-q", "HEAD", runner=runner)
            if rc == 0 and cur:
                if want and cur != want:
                    bad = f"branch {cur}"
            elif want and _git_slot(path, "merge-base", "--is-ancestor", want, "HEAD", runner=runner)[0] != 0:
                bad = f"detached {_git_slot(path, 'rev-parse', '--short', 'HEAD', runner=runner)[1][:12]} (not a descendant of {want})"
        if bad:
            refl = _git_slot(path, "reflog", "-1", "--date=format:%H:%M:%S", "--format=%gd %gs", runner=runner)[1][:160] if path.is_dir() else ""
            mv = next((m for m in reversed(moves) if f"mc2-{key}" in m), "")
            out.append({"slot": key, "lane": name, "expected": want, "actual": bad, "reflog": refl, "move": mv[:240]})
    return {"violations": out}


CONSOLE_EXES = {"python.exe", "pythonw.exe", "py.exe", "pyw.exe", "cmd.exe", "conhost.exe"}
OURS = re.compile(r"mc2-|mc2_|tools[\\/]ops|claudewatch|farm_feeder|detached_job|lane_slot|merge_run|dispatch\.py|watchdog\.py|claude", re.I)


def _console_windows():
    """[(pid, title)] of VISIBLE top-level console windows (ConsoleWindowClass; GetWindowThreadProcessId names the console's client process).
    ctypes only: probing must never spawn a child (a child could itself flash a window)."""
    if os.name != "nt":
        return []
    import ctypes  # noqa: PLC0415
    from ctypes import wintypes  # noqa: PLC0415
    u32 = ctypes.windll.user32
    out = []
    proto = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def cb(hwnd, _):
        if u32.IsWindowVisible(hwnd):
            cls = ctypes.create_unicode_buffer(64)
            u32.GetClassNameW(hwnd, cls, 64)
            if cls.value == "ConsoleWindowClass":
                pid = wintypes.DWORD()
                u32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
                title = ctypes.create_unicode_buffer(256)
                u32.GetWindowTextW(hwnd, title, 256)
                out.append((int(pid.value), title.value))
        return True
    u32.EnumWindows(proto(cb), 0)
    return out


def collect_visible_consoles(windows=None, describe=None):
    """12-17 12:38 (owner: "still getting some python windows popping up"): every visible console window whose process is a python/py/cmd we
    started (its command line or an ancestor's names our tooling). -> {"hits": ["pid exe: cmdline <- parent cmdline (title)"]}."""
    try:
        wins = _console_windows() if windows is None else windows
    except Exception as ex:  # noqa: BLE001
        return {"err": f"console probe failed: {ex}", "hits": []}

    def real_describe(pid):
        import psutil  # noqa: PLC0415
        pr = psutil.Process(pid)
        chain = [pr] + pr.parents()[:4]
        return pr.name(), [" ".join(x.cmdline())[:200] for x in chain]
    hits = []
    for pid, title in wins:
        try:
            name, cmds = (describe or real_describe)(pid)
        except Exception:  # noqa: BLE001 -- gone or access denied: not ours to judge
            continue
        if name.lower() in CONSOLE_EXES and any(OURS.search(c or "") for c in cmds):
            hits.append(f"{pid} {name}: {cmds[0][:160]}" + (f" <- {cmds[1][:120]}" if len(cmds) > 1 else "") + f" (window '{title[:60]}')")
    return {"hits": hits}


def collect_merge_latency(p: Paths, mq, now):
    """READY -> pushed latency (tools/ops/merge_latency.py): today's median/max + open READY waits. -> {"line", "slow"} or None when unreadable."""
    try:
        if str(HERE) not in sys.path:
            sys.path.insert(0, str(HERE))
        import merge_latency  # noqa: PLC0415
        import merge_queue  # noqa: PLC0415
        ready = [e.raw for e in map(merge_queue.parse_line, mq or []) if e and e.launchable]
        line, slow = merge_latency.summary_line(p.ops, ready, now)
        return {"line": line, "slow": slow}
    except Exception as ex:  # noqa: BLE001 - a latency reading must never stop the watchdog
        return {"line": f"MERGE latency unreadable ({type(ex).__name__})", "slow": False, "err": True}


def collect_all(p: Paths, now=None) -> dict:
    now = now or now_s()
    mq = read_lines(p.merge_queue)
    hb = merge_hb_mtime(p)
    lq = read_lines(p.launch_queue) or []
    pause = None
    try:
        pause = parse_when(p.pause.read_text(encoding="utf-8"))
    except OSError:
        pass
    return {
        "now": now, "box": collect_box(), "lease": collect_lease(), "pc_pause_until": pause, "slots": collect_slots(),
        "merge_lines": mq, "merge_hb": hb, "launch_backlog": len([x for x in lq if x.strip() and not x.lstrip().startswith("#")]),
        "jobs": collect_jobs(p, now=now), "w135": (read_lines(p.w135) or [])[-600:], "drives": collect_drives(),
        "main_red": collect_main_red(), "orch": collect_orch(p, now=now), "hb": collect_hb(p, now=now),
        "merge_latency": collect_merge_latency(p, mq, now), "ssd": collect_ssd(p, now), "builds": collect_builds(p, now),
        "guard_alarms": collect_guard_alarms(p, now), "lane_slots": collect_lane_slots(p, now),
        "consoles": collect_visible_consoles(),
        "gate_hang": collect_gate_hang(p, now), "pak_rewrite": collect_pak_rewrite(p, now),
    }


# ---------------------------------------------------------------------------------------------- evaluation (pure)
def open_merge_items(lines):
    """Open merge-queue lines (READY or CLAIMED): the one parser is tools/ops/merge_queue.py."""
    import merge_queue  # noqa: PLC0415
    return [e.raw for e in map(merge_queue.parse_line, lines or []) if e and e.open]


def merge_hb_mtime(p: Paths):
    """Newest merge-agent heartbeat: state/hb/merge-* (what merge agents actually write, lanes.py hb) or the legacy state/merge.heartbeat; None if neither exists."""
    ms = []
    for f in [p.merge_hb, *p.state.glob("hb/merge*")]:
        try:
            ms.append(f.stat().st_mtime)
        except OSError:
            pass
    return max(ms, default=None)


def merge_ticket_queued(doc) -> bool:
    q = doc.get("build_queue") or {}
    gate = ((doc.get("supervisor") or {}).get("gate_gpu") or {}).get("gate_active")
    names = [t.get("lane", "") for t in (q.get("holders") or []) + (q.get("waiters") or [])]
    return bool(gate) or any(re.search(r"merge|gate", n, re.I) for n in names)


def lease_valid(rd, doc, now) -> tuple[bool, str]:
    """(valid, text) for STOP leases: state/filler-pause.until or the box STOP.until; an expired lease is not valid."""
    seen = []
    pc = rd.get("pc_pause_until")
    if pc is not None:
        seen.append(("pc", pc))
    le = rd.get("lease") or {}
    if le.get("box_until") is not None:
        # translate the box clock to ours
        off = (le.get("box_now") or now) - now
        seen.append(("box", le["box_until"] - off))
    for k, until in seen:
        if until > now:
            return True, f"{k} lease valid for {int((until - now) / 60)} min"
    return False, ("lease expired" if seen else "no lease")


def evaluate(rd: dict, st: dict, now: float, inject=None) -> list[Result]:
    R: list[Result] = []
    box, doc = rd["box"], rd["box"].get("doc")
    aux = st.setdefault("aux", {})
    open_items = open_merge_items(rd.get("merge_lines"))

    # ---- box reachability / freshness / disk / supervisor
    if box.get("retired"):
        R.append(Result("box_unreachable"))
    elif doc is None:
        R.append(Result("box_unreachable", "UNKNOWN", box.get("err") or "no box reading", probes=2))
    else:
        age = None
        try:
            age = now - datetime.strptime(doc["time"], "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=timezone.utc).timestamp()
        except (KeyError, ValueError):
            pass
        if age is None or age > CFG["box_stale_s"]:
            R.append(Result("box_unreachable", "UNKNOWN", f"box reading stale/undated (age {None if age is None else int(age)}s)", probes=2))
        else:
            R.append(Result("box_unreachable"))
    disk_cause = None
    fresh = doc is not None and not any(r.check == "box_unreachable" and r.bad for r in R)
    if fresh:
        d = doc.get("disk") or {}
        free = d.get("free_gb")
        floor = d.get("floor_gb") or CFG["box_floor_gb"]
        used = d.get("used_pct")
        paused = int((d.get("diskwatch") or {}).get("paused") or 0)
        low = free is None or free < floor
        pressured = (isinstance(used, (int, float)) and used >= CFG["box_disk_pct"]) or paused > 0
        if low or pressured:
            disk_cause = (f"box disk {used}% used ({free} GB free)" + (f", {paused} lane procs paused by diskwatch" if paused else "")
                          + (f" < floor {floor} GB" if low else ""))
        # the 12-11 incident: 89% used, 19 procs paused, GPUs idle for hours with 'box idle' the only alarm. Fire after 10 min (at once below the floor) and evict.
        R.append(Result("box_disk", "ALARM" if low or pressured else None, disk_cause or f"box free {free} GB",
                        min_age=0 if low else CFG["box_disk_s"], probes=2, kick="box_evict", push=True))
        sup = doc.get("supervisor") or {}
        hb = sup.get("heartbeat_age_s")
        R.append(Result("box_supervisor", "ALARM" if hb is None or hb > CFG["sup_hb_s"] or sup.get("alive") is False else None,
                        f"box-supervisor heartbeat {hb}s alive={sup.get('alive')}", probes=2))
        probs = doc.get("problems") or []
        nj = [x for x in probs if "running ninja" in x]
        tick = len((doc.get("build_queue") or {}).get("holders") or [])
        R.append(Result("box_ninja_width", "ALARM" if nj else None, f"{'; '.join(nj)} (ticket holders {tick}; alarm only, nothing is killed)", probes=2))
        af = [x for x in probs if "affinity" in x]
        R.append(Result("box_affinity", "ALARM" if af else None, "; ".join(af), probes=2))
        dr = [x for x in probs if "cores.env" in x]
        R.append(Result("box_cores_drift", "ALARM" if dr else None, "; ".join(dr), probes=2))
        gate = ((sup.get("gate_gpu") or {}).get("gate_gpu"))
        gate = 3 if gate is None else gate
        games = {g["index"]: len([x for x in (g.get("procs") or []) if re.search(r"/mc2(\.exe)?$|mc2$", x.get("name", ""))])
                 for g in doc.get("gpus") or [] if g.get("index") != gate}
        stacked = [i for i, n in games.items() if n >= 2]
        R.append(Result("box_game_pins", "ALARM" if stacked and any(n == 0 for n in games.values()) else None,
                        f"games per GPU {games}: GPU {stacked} has 2+ while another has 0", probes=2))
        rel = [x for x in probs + (doc.get("warnings") or []) if re.search(r"release.*(main|queue)|not built from", x)]
        R.append(Result("box_release", "ALARM" if rel else None, "; ".join(rel), probes=2))

        # ---- idle GPUs while work waits, and the filler STOP / lease
        gpus = [g for g in doc.get("gpus") or [] if g.get("index") != gate]
        utils = [g.get("util_pct") for g in gpus]
        stopped = bool((doc.get("filler") or {}).get("stopped"))
        waiters = len((doc.get("build_queue") or {}).get("waiters") or []) + sum(int(g.get("waiters") or 0) for g in doc.get("gpus") or [])
        backlog = []
        if waiters:
            backlog.append(f"{waiters} queued")
        if stopped:
            backlog.append("filler STOPped")
        if open_items:
            backlog.append(f"{len(open_items)} merge items")
        ok_util = [u for u in utils if isinstance(u, (int, float))]
        mean = sum(ok_util) / len(ok_util) if ok_util else None
        valid, ltext = lease_valid(rd, doc, now)
        le = rd.get("lease") or {}
        mt = le.get("stop_mtime")
        stop_since = (now - (le["box_now"] - mt)) if mt is not None and le.get("box_now") else None
        ticket = merge_ticket_queued(doc)
        restart_ok = stopped and not valid and not ticket
        if stopped and le.get("err") and not valid:
            R.append(Result("filler_stop", "UNKNOWN", f"filler STOPped and the lease could not be read: {le['err']}", probes=2))
        else:
            why = f"{ltext}; " + ("a merge ticket is queued, not restarting" if ticket else "restart is automatic")
            R.append(Result("filler_stop", "ALARM" if stopped and not valid else None, f"STOP set, {why}", min_age=CFG["filler_stop_s"],
                            since=stop_since, action="filler_restart" if restart_ok else None))
        if mean is None:
            R.append(Result("box_idle", "UNKNOWN", "no GPU utilisation readings", probes=2))
        else:
            # no backlog is no excuse (owner 12-11: the box runs near max at ALL times): an empty queue reads "no queued work" and still alarms
            idle = mean < CFG["gpu_idle_pct"]
            R.append(Result("box_idle", "ALARM" if idle else None,
                            (f"CAUSE {disk_cause}: " if disk_cause else "") + f"GPU mean util {mean:.0f}% (<{CFG['gpu_idle_pct']}%) while " + (", ".join(backlog) or "no queued work (box idle with an empty queue)"),
                            min_age=CFG["gpu_idle_s"], action="filler_restart" if restart_ok else None, push=False))
        # a filler that is "RUNNING" but runs no jobs read as healthy all night 12-10/11 (no gpu*.log written 19:33 to 04:37)
        fl, bn = le.get("filler_log_mtime"), le.get("box_now")
        workers = (doc.get("filler") or {}).get("workers") or {}
        alive = sum(1 for v in workers.values() if v.get("alive"))
        if stopped or le.get("err") or bn is None or mean is None:
            R.append(Result("filler_dead"))
        else:
            fl_age = None if fl is None else bn - fl
            dead = mean < CFG["gpu_idle_pct"] and (fl_age is None or fl_age > CFG["filler_log_s"])
            R.append(Result("filler_dead", "ALARM" if dead else None,
                            f"filler not STOPped ({alive}/{len(workers)} workers alive) but lane GPUs average {mean:.0f}% and no /workspace/filler/logs/gpu*.log "
                            f"written for {'ever' if fl_age is None else str(int(fl_age / 60)) + ' min'} (> {CFG['filler_log_s'] // 60} min): it is running no jobs", probes=2))
    else:
        for c in ("box_disk", "box_supervisor", "box_ninja_width", "box_affinity", "box_cores_drift", "box_game_pins", "box_release", "filler_stop", "box_idle", "filler_dead"):
            if box.get("retired"):
                R.append(Result(c))   # BOX retired=1: no box readings, no box alarms
            else:
                R.append(Result(c, "UNKNOWN", "no fresh box reading", probes=2))

    # ---- PC slot free while a backlog waits
    sl = rd["slots"]
    if sl.get("slots") is None:
        R.append(Result("pc_slot_free", "UNKNOWN", sl.get("err") or "no slot reading", probes=2))
    else:
        try:   # a free merge slot is no lane capacity (12-17 designation, scripts/slot_lock.py)
            from slot_lock import MERGE_SLOTS as merge_slots  # noqa: PLC0415
        except ImportError:
            merge_slots = ("slot01", "slot02")
        free = [s["slot"] for s in sl["slots"] if s["free"] and s["slot"] not in merge_slots]
        backlog_n = rd.get("launch_backlog", 0)
        R.append(Result("pc_slot_free", "ALARM" if free and backlog_n else None,
                        f"free {','.join(free)} while {backlog_n} launch-queue item(s) wait", min_age=CFG["slot_free_s"]))

    # ---- merge queue
    head = open_items[0] if open_items else None
    if rd.get("merge_lines") is None:
        R.append(Result("merge_head", "UNKNOWN", "merge-queue.txt unreadable"))
    elif head is None:
        aux.pop("merge_head", None)
        R.append(Result("merge_head"))
    else:
        h = hashlib.sha1(head.encode()).hexdigest()[:12]
        mh = aux.get("merge_head") or {}
        if mh.get("hash") != h:
            mh = {"hash": h, "since": now, "line": head[:100]}
            aux["merge_head"] = mh
        age = now - mh["since"]
        R.append(Result("merge_head", "ALARM" if age >= CFG["merge_head_s"] else None,
                        f"head `{head[:60]}` waiting {int(age / 60)} min" + (" OWNER-PUSH" if age >= CFG["merge_head_push_s"] else ""),
                        push=age >= CFG["merge_head_push_s"]))
    if open_items:
        hb = rd.get("merge_hb")
        if hb is None:
            R.append(Result("merge_heartbeat", "UNKNOWN", "no merge heartbeat (state/hb/merge-*, state/merge.heartbeat) with a non-empty merge queue"))
        else:
            R.append(Result("merge_heartbeat", "ALARM" if now - hb > CFG["merge_hb_s"] else None, f"merge heartbeat {int((now - hb) / 60)} min old"))
    else:
        R.append(Result("merge_heartbeat"))

    # ---- jobs
    jb = rd["jobs"]
    seen_jobs = set()
    for j in jb.get("jobs", []):
        tag, why = None, ""
        js, age = j["job_json"], now - j["at"]
        status = (js or {}).get("status")
        if j["row_state"] not in ("DONE",) and status in ("running", "queued", None) and (
                (js is None and age > CFG["job_ghost_s"]) or (js is not None and age > CFG["job_ghost_s"] and not js.get("pid") and j["log_mtime"] is None)):
            tag, why = "GHOST", "no pid/log within 120 s of launch"
        elif status == "running" and j["log_mtime"] is not None and now - j["log_mtime"] > CFG["job_stall_s"]:
            tag, why = "STALL", f"log silent {int((now - j['log_mtime']) / 60)} min"
        elif status in ("failed", "cancelled", "killed") or (j["row_state"] == "FAILED" and status != "completed"):
            tag, why = "FAILED", f"job status {status or j['row_state']}"
        elif status == "completed" and j["result_text"]:
            txt = j["result_text"].strip()
            if REFUSAL.search(txt[:300]):
                tag, why = "REFUSED", "result text reads as a refusal"
            elif ASKING.search(txt[-600:]):
                tag, why = "ASKED", "final text asks a question"
        for t in ("GHOST", "STALL", "FAILED", "REFUSED", "ASKED"):
            k = f"job:{j['name']}:{t}"
            if t == tag:
                R.append(Result(k, "ALARM", f"{j['job']} {why}"))
                seen_jobs.add(k)
    # ---- W135 LAUNCHED lines with no registry row / claim / job id
    names = set(jb.get("names") or []) | set(rd["slots"].get("claims") or [])
    today = datetime.fromtimestamp(now).strftime("%Y-%m-%d")
    for ln in rd.get("w135") or []:
        m = re.match(r"^(\d\d):(\d\d)\s", ln)
        lm = re.search(r"\bLANE\s+([\w.-]+)\s+LAUNCHED\b", ln)
        if not (m and lm):
            continue
        t = datetime.strptime(f"{today} {m[1]}:{m[2]}", "%Y-%m-%d %H:%M").timestamp()
        if t > now:
            t -= 86400
        age = now - t
        nm = lm[1]
        if CFG["launch_ghost_s"] <= age <= CFG["launch_window_s"] and nm not in names and not re.search(r"\btask-[a-z0-9]+-[a-z0-9]+\b", ln):
            R.append(Result(f"ghost_launch:{nm}", "ALARM", f"W135 says {nm} LAUNCHED {int(age / 60)} min ago; no lanes.jsonl row, slot claim or job id"))

    # ---- Claude-agent heartbeats gone silent (lane/merge agents killed by a reboot were invisible: STALL only printed in a poll that never reached ALARMS)
    for h in rd.get("hb") or []:
        if h["name"] == "merge" or re.match(r"\s*done\b", h.get("note", ""), re.I):   # legacy merge.heartbeat mirror; finished agents that wrote DONE
            continue
        if CFG["hb_stall_s"] < h["age_s"] <= CFG["hb_max_age_s"]:
            R.append(Result(f"agent_stall:{h['name']}", "ALARM", f"agent heartbeat {int(h['age_s'] / 60)} min old (last note: {h.get('note', '')[:60] or 'none'}); "
                            "a stopped agent needs a SendMessage from its orchestrator"))

    # ---- merge latency (owner 12-14: READY -> origin/main within 30 min; ALARM = a lane pushed today took longer, or an open READY has waited longer)
    ml = rd.get("merge_latency")
    if ml is not None:
        R.append(Result("merge_slow", "ALARM" if ml.get("slow") else None, "MERGE_SLOW: " + ml.get("line", "")))

    # ---- hard guards (12-17): a refused slot override or a reaped zombie lane is an ALARM for an hour after it fires
    ga = rd.get("guard_alarms")
    if ga is not None:
        for name in GUARD_ALARMS:
            g = ga.get(name)
            R.append(Result(name, "ALARM" if g else None, f"{name}: {g['n']}x in the last hour, last {datetime.fromtimestamp(g['at']).strftime('%H:%M')}: {g['detail'][:200]}" if g else ""))
    vc = rd.get("consoles")
    if vc is not None:   # 12-17 12:38: a python/py/cmd console of ours is visible on the owner's desktop
        R.append(Result("visible_console", "ALARM" if vc.get("hits") else ("UNKNOWN" if vc.get("err") else None),
                        ("; ".join(vc.get("hits") or []) or vc.get("err", ""))[:600]))
    ls = rd.get("lane_slots")
    if ls is not None:   # 12-17 live invariant: a live lane's slot HEAD is its branch (or its own detached descendant)
        v = ls.get("violations") or []
        R.append(Result("lane_slot_moved", "ALARM" if v else ("UNKNOWN" if ls.get("err") else None),
                        "; ".join(f"{x['slot']} lane {x['lane']}: expected {x['expected'] or '?'}, actual {x['actual']}; reflog [{x['reflog']}]"
                                  + (f"; moved by [{x['move']}]" if x.get("move") else "") for x in v)[:600] or ls.get("err", "")))

    # ---- drives
    low = {d: round(v, 1) for d, v in rd["drives"].items() if v < CFG["drive_floor_gb"]}
    R.append(Result("drive_space", "ALARM" if low else None, f"below {CFG['drive_floor_gb']} GB free: {low}", probes=2))

    # ---- SSD wear (SSD-WEAR-1215): 24 h bytes written per drive over budget
    ssd = rd.get("ssd")
    if ssd is not None:
        import ssd_writes  # noqa: PLC0415
        if ssd.get("err") and not ssd.get("over"):   # a drive over budget still alarms when another drive's counter is missing
            R.append(Result("ssd_writes", "UNKNOWN", ssd["err"], probes=2))
        else:
            R.append(Result("ssd_writes", "ALARM" if ssd.get("over") else None, ssd_writes.detail(ssd), probes=2))

    # ---- cold or long builds with no reason (owner 12-17 12:05; scripts/build_ledger.py)
    bu = rd.get("builds")
    if bu is not None:
        if bu.get("err"):
            R.append(Result("build_unexplained", "UNKNOWN", bu["err"], probes=2))
        else:
            R.append(Result("build_unexplained", "ALARM" if bu.get("rows") else None, bu.get("detail", "")))

    # ---- a merge/gate/pc_run row killed by the silence watchdog (owner 12-17 12:18: contracts checks fail/hang loudly)
    gh = (rd.get("gate_hang") or {}).get("recent") or []
    if "gate_hang" in rd:
        R.append(Result("gate_hang", "ALARM" if gh else None,
                        "GATE_HANG: " + "; ".join(f"row={r.get('row')} silent={r.get('silent')}s at {r.get('t')} ({r.get('where')}) log={r.get('log')}"
                                                   for r in gh[-3:])))

    # ---- pinned game paks (owner 12-17 12:08: never rewrite the game asset pak): a repack attempt or a pak off its pin
    pr = (rd.get("pak_rewrite") or {}).get("recent") or []
    if "pak_rewrite" in rd:
        R.append(Result("pak_rewrite", "ALARM" if pr else None,
                        "PAK_REWRITE: " + "; ".join(f"{r.get('kind')} {r.get('detail', '')[:160]} at {r.get('t')} target={r.get('target')}"
                                                     for r in pr[-3:])))

    # ---- main red
    mr = rd["main_red"]
    if mr.get("rc") is None:
        R.append(Result("main_red", "UNKNOWN", mr.get("text") or "main_red_alarm gave no verdict"))
    elif mr["rc"] == 0:
        R.append(Result("main_red"))
    elif mr["rc"] == 1:
        txt = mr.get("text", "main RED or UNVERIFIED")
        box_ok = not any(r.check == "box_unreachable" and r.bad for r in R)
        kick = "main_verify" if (box_ok and "UNVERIFIED" in txt and "fetch failed" not in txt) else None
        R.append(Result("main_red", "ALARM", txt + " (merges blocked: state/MERGE_BLOCKED)", push=True, kick=kick))
    else:
        R.append(Result("main_red", "UNKNOWN", f"main_red_alarm rc={mr['rc']}: {mr.get('text', '')}"))

    # ---- the orchestrator itself: a dead or silent session was invisible to every other check (12-11 reboot: 3.5 h with nobody to resume the lanes)
    orch = rd.get("orch")
    if orch is not None:
        last, boot = orch.get("last"), orch.get("boot")
        lanes_open = bool(open_items or rd["jobs"].get("any_open") or (rd["slots"].get("claims") or []))
        if last is None:
            R.append(Result("orch_silent", "UNKNOWN", orch.get("err") or "no orchestrator activity reading", probes=2))
        elif boot is not None and boot > last:
            R.append(Result("orch_silent", "ALARM", f"PC REBOOTED at {hhmm(boot)}, orchestrator not resumed (last activity {hhmm(last)}); "
                            "stopped lane agents need a SendMessage from the orchestrator", min_age=CFG["orch_reboot_grace_s"], since=boot, push=True))
        elif lanes_open and now - last > CFG["orch_silent_s"]:
            R.append(Result("orch_silent", "ALARM", f"no orchestrator activity for {int((now - last) / 60)} min (last {hhmm(last)}) while lanes are open", push=True))
        else:
            R.append(Result("orch_silent"))

    # ---- the box companion heartbeat (written by the box qc sampler; its absence is only an alarm once the box side is deployed)
    qa = rd.get("qc_age")
    if box.get("retired"):
        R.append(Result("box_qc_heartbeat"))
    elif rd.get("qc_expected") and (qa is None or qa > CFG["qc_hb_s"]):
        R.append(Result("box_qc_heartbeat", "UNKNOWN", f"/workspace/state/qc.json heartbeat {qa}s old (> {CFG['qc_hb_s']}s)", probes=2))
    elif rd.get("qc_expected"):
        R.append(Result("box_qc_heartbeat"))
    if rd.get("qc_alarms"):
        R.append(Result("box_qc_alarms", "ALARM", "box companion reports: " + "; ".join(rd["qc_alarms"])[:300], probes=2))
    else:
        R.append(Result("box_qc_alarms"))
    if inject:
        R = inject_faults(R, st, now, inject)
    return R


def inject_faults(R, st, now, kind):
    """Fixture mode: overlay a synthetic fault whose condition began long enough ago to fire at once."""
    spec = {"box_idle": ("box_idle", "UNKNOWN" if False else "ALARM", "[INJECTED] GPU mean util 0% (<20%) while filler STOPped"),
            "filler_stop": ("filler_stop", "ALARM", "[INJECTED] STOP set, no lease"),
            "merge_head": ("merge_head", "ALARM", "[INJECTED] head waiting 45 min"),
            "box_unreachable": ("box_unreachable", "UNKNOWN", "[INJECTED] box unreachable")}
    if kind not in spec:
        raise SystemExit(f"--inject: unknown kind {kind}; choose from {', '.join(spec)}")
    c, bad, detail = spec[kind]
    R = [r for r in R if r.check != c]
    R.append(Result(c, bad, detail, since=now - 3600, probes=1))
    st["checks"].setdefault(c, {})["streak"] = 99
    return R


# ---------------------------------------------------------------------------------------------- state machine
def apply(st: dict, results: list[Result], now: float, actions: dict, ack_events=None) -> tuple[list[str], bool]:
    """Fold this pass into the state. Returns (W135 lines without the HH:MM prefix, any NEW alarm)."""
    lines, new_alarm = [], False
    checks = st.setdefault("checks", {})
    done = {}
    present = {r.check for r in results}
    for r in results:
        e = checks.setdefault(r.check, {"status": "OK", "since": None, "streak": 0, "detail": ""})
        prior = e.get("status", "OK")
        if r.bad:
            e["streak"] = e.get("streak", 0) + 1
            if r.since is not None:
                e["cond_since"] = r.since if e.get("cond_since") is None else min(e["cond_since"], r.since)
            elif e.get("cond_since") is None:
                e["cond_since"] = now
            fire = e["streak"] >= r.probes and now - e["cond_since"] >= r.min_age
        else:
            e["streak"], e["cond_since"], fire = 0, None, False
        e["detail"], e["last_seen"], e["push"] = r.detail, now, r.push
        if fire:
            auto = None
            if r.action and r.action in actions:
                if r.action not in done:
                    done[r.action] = actions[r.action]()
                ok, txt = done[r.action]
                auto = (ok, txt)
            if auto and auto[0]:
                if prior != "OK":
                    e["status"], e["since"] = "OK", None
                lines.append(f"AUTO {r.check} {auto[1]}")
                e["last_auto"] = now
                continue
            if auto:
                r.detail += f" [auto action failed: {auto[1]}]"
                e["detail"] = r.detail
            if prior == "ACKED" and e.get("acked_kind") == r.bad:
                continue
            if prior != r.bad:
                e["status"], e["since"], e["acked_kind"] = r.bad, now, None
                lines.append(f"ALARM {r.check} {r.detail}" if r.bad == "ALARM" else f"ALARM {r.check} UNKNOWN: {r.detail}")
                new_alarm = True
        elif not r.bad and prior != "OK":
            e["status"], e["since"], e["acked_kind"] = "OK", None, None
            lines.append(f"CLEAR {r.check} {r.detail or 'back to normal'}")
    for name, e in checks.items():  # checks that vanished (a job acked or finished) clear
        if name not in present and e.get("status") != "OK":
            e.update(status="OK", since=None, streak=0, cond_since=None)
            lines.append(f"CLEAR {name} no longer reported")
    st["last_run"] = now
    return lines, new_alarm


CHECK_ALIASES = {"ember_idle": "openrouterfree_idle", "ember_starved": "openrouterfree_starved"}   # owner 12-17 19:03 rename: old keys still ack


def ack(st: dict, check: str, now: float, note="") -> str:
    check = CHECK_ALIASES.get(check, check)
    e = st.get("checks", {}).get(check)
    if not e or e.get("status") not in ("ALARM", "UNKNOWN"):
        return f"{check}: nothing to ack (status {e.get('status') if e else 'unknown check'})"
    e["acked_kind"], e["status"], e["acked_at"], e["ack_note"] = e["status"], "ACKED", now, note
    return f"{check}: ACKED"


def alarms_text(st: dict, now: float) -> str:
    out = []
    for name, e in sorted(st.get("checks", {}).items()):
        if e.get("status") in ("ALARM", "UNKNOWN"):
            age = int((now - (e.get("since") or now)) / 60)
            out.append(f"{e['status']} {name} (since {hhmm(e.get('since'))}, {age} min){' [OWNER-PUSH]' if e.get('push') else ''}: {e.get('detail', '')}")
    return "\n".join(out) + ("\n" if out else "")


# ---------------------------------------------------------------------------------------------- actions
def act_filler_restart() -> tuple[bool, str]:
    """The ONLY box action: start the idle filler with its own script (run.sh clears STOP; it stops nothing)."""
    sys.path.insert(0, str(tools_dir()))
    try:
        import box_run  # noqa: PLC0415
        out = box_run.ssh_out("bash /workspace/filler/run.sh")
    except Exception as ex:  # noqa: BLE001
        return False, f"run.sh failed: {ex}"
    ok = "started" in out or "alive" in out
    return ok, ("restarted the idle filler (bash /workspace/filler/run.sh): " + " ".join(out.split())[:120]) if ok else f"run.sh gave: {out.strip()[:120]}"


def act_box_evict(p=None, now=None, probe=None):
    """box_disk remediation: `lane_cleanup.sh evict <gb>` on the box in ONE ssh call, at most once per box_evict_gap_s (lease file state/box-evict.until).
    Never waits on an exhausted ssh pool (alarm only). evict itself protects live lanes. -> (None, why) when skipped, else (ok, 'free A -> B GB')."""
    now = now or now_s()
    lease = (p.state / "box-evict.until") if p else None
    if lease is not None:
        try:
            until = parse_when(lease.read_text(encoding="utf-8"))
            if until and until > now:
                return None, "evict lease held"
        except OSError:
            pass
    sys.path.insert(0, str(tools_dir()))
    try:
        import box_run  # noqa: PLC0415
        # no free ssh ticket within 5 s = pool exhausted: do not sit 120 s in the watch loop, just alarm
        tk = (probe or (lambda: box_run.build_tokens.acquire(1, total=4, minimum=1, directory=str(box_run.SSH_POOL), poll_s=0.2, timeout_s=5)))()
        if hasattr(tk, "__enter__"):
            with tk as t:
                got = bool(t)
        else:
            got = bool(tk)
        if not got:
            return None, "ssh pool exhausted, not evicting"
        if lease is not None:
            lease.parent.mkdir(parents=True, exist_ok=True)
            lease.write_text(str(int(now + CFG["box_evict_gap_s"])), encoding="utf-8")   # lease first: a hung or failed run is never retried in a loop
        df = "df -BG --output=avail / | tail -1 | tr -dc 0-9"
        out = box_run.ssh_out(f"echo B=$({df}); timeout 600 bash /workspace/mc2-box/lane_cleanup.sh evict {CFG['box_evict_gb']} >/dev/null 2>&1; echo A=$({df})")
    except Exception as ex:  # noqa: BLE001
        return False, f"evict failed: {ex}"
    kv = dict(re.findall(r"^([BA])=(\d*)$", out or "", re.M))
    return bool(kv.get("A")), f"box evict {CFG['box_evict_gb']}: free {kv.get('B') or '?'} -> {kv.get('A') or '?'} GB"


def install_gc_triggers(floor_of=None, roots=None) -> list:
    """[(drive, trigger GiB)] for every install root (lane_slot.install_roots(): F: merge/scratch, A: lane installs + seed). Brief 190: trigger at the
    root's gc floor (= max(acquire floor, 30)) + 5 GiB, never below install_gc_free_gb (F: steady-state target, F-FLOOR-1217)."""
    if floor_of is None or roots is None:
        try:
            if str(tools_dir()) not in sys.path:
                sys.path.insert(0, str(tools_dir()))
            import lane_slot  # noqa: PLC0415
            floor_of, roots = floor_of or lane_slot.gc_floor, roots if roots is not None else lane_slot.install_roots()
        except Exception:  # noqa: BLE001 lane_slot unimportable: the old F:-only probe
            return [("D:", CFG["install_gc_free_gb"])]  # drive-path: ok F: (installs) fallback probe
    out = {}
    for r in roots:
        drive = os.path.splitdrive(os.path.abspath(str(r)))[0].upper()
        out[drive] = max(out.get(drive, 0), floor_of(r) + 5, CFG["install_gc_free_gb"])
    return list(out.items())


def _drive_free(drive):
    try:
        return shutil.disk_usage(drive + "/").free / 2**30
    except OSError:
        return None


def act_install_gc(p=None, now=None, free_gb=None, runner=None, pruner=None, frees=None, triggers=None, drafts=None):
    """DISK-G-RCA-1211 fix 1: `lane_slot.py gc` (2 h TTL transient installs, 6 h others, never protected/in-use) every install_gc_gap_s (lease file
    state/install-gc.until) and at once when ANY install root's drive is under its trigger (install_gc_triggers: gc floor + 5 GiB; brief 190 added A:)
    (still spaced install_gc_min_gap_s apart by state/install-gc.min.until, so a drive that stays low is not hammered).
    `free_gb` (tests, legacy) = F:'s free space; `frees` = {drive: GiB}. -> (None, why) when skipped, else (ok, 'install gc freed X GB ...')."""
    now = now or now_s()
    triggers = install_gc_triggers() if triggers is None else triggers
    if frees is None:
        frees = {d: (free_gb if free_gb is not None and d in ("D:", "F:") else (None if free_gb is not None else _drive_free(d))) for d, _t in triggers}  # drive-path: ok F: legacy scalar
    lows = [d for d, t in triggers if frees.get(d) is not None and frees[d] < t]
    low = bool(lows)
    leases = [((p.state / "install-gc.min.until") if p else None, CFG["install_gc_min_gap_s"], True),
              ((p.state / "install-gc.until") if p else None, CFG["install_gc_gap_s"], False)]
    for lease, _gap, always in leases:
        if lease is None or (not always and low):
            continue
        try:
            until = parse_when(lease.read_text(encoding="utf-8"))
            if until and until > now:
                return None, "install gc lease held"
        except OSError:
            pass
    for lease, gap, _always in leases:   # leases first: a hung or failed run is never retried in a loop
        if lease is not None:
            lease.parent.mkdir(parents=True, exist_ok=True)
            lease.write_text(str(int(now + gap)), encoding="utf-8")
    script = tools_dir() / "lane_slot.py"
    rc, out = (runner or (lambda: run(PY + [str(script), "gc"], CFG["install_gc_timeout"])))()
    pruned = ""
    if pruner is None and runner is None:   # live tick: also prune leaked test scratch (2 h old) at the top of D:/mc2-tmp (12-17: ~600 dirs in 2 h)
        try:
            if str(tools_dir()) not in sys.path:
                sys.path.insert(0, str(tools_dir()))
            import scratch_reap  # noqa: PLC0415
            pruner = lambda: scratch_reap.prune_test_scratch(hours=2.0, apply=True)[0]   # noqa: E731
        except Exception:  # noqa: BLE001
            pruner = None
    if pruner is not None:
        try:
            pruned = f"; test scratch pruned {pruner()}"
        except Exception as ex:  # noqa: BLE001
            pruned = f"; test scratch prune failed: {ex}"
    if drafts is None and runner is None:   # live tick: drop draft worktrees nobody needs (F-FLOOR-1217: 18 of them = 13 GB on F:)
        drafts = lambda: run(PY + [str(HERE / "draft_feeder.py"), "gc"], 600)[1].count("dropped ")   # noqa: E731
    if drafts is not None:
        try:
            pruned += f"; draft worktrees dropped {drafts()}"
        except Exception as ex:  # noqa: BLE001
            pruned += f"; draft gc failed: {ex}"
    m = re.search(r"gc freed ([\d.]+) GB in (\d+) dirs", out or "")
    fmt = lambda v: "?" if v is None else f"{v:.0f}"   # noqa: E731
    probe = (lambda d: frees.get(d)) if runner is not None else _drive_free   # tests: no live disk probe
    drives = ", ".join(f"{d} free {fmt(frees.get(d))} -> {fmt(probe(d))} GB" for d, _t in triggers)
    if rc == 0 and m:
        return True, f"install gc freed {m.group(1)} GB in {m.group(2)} dirs ({drives}{'; low-disk trigger ' + '+'.join(lows) if low else ''}){pruned}"
    return False, f"install gc failed rc={rc}: {' '.join((out or '').split())[-160:]}{pruned}"


def act_proof_gc(p=None, now=None, launch=None):
    """DISK-G-RCA-1211 fix 2: once per 24 h start `proof_gc.py --apply --symbols` DETACHED (the ~20 min proofs scan must never run inside the tick).
    Lease state/proof-gc.until is written before the spawn (tools/proof_gc.py proof_gc_launch). -> (None, '') when the lease is held, else (ok, text)."""
    now = now or now_s()
    try:
        sys.path.insert(0, str(tools_dir()))
        import proof_gc  # noqa: PLC0415
        txt = (launch or proof_gc.proof_gc_launch)(p.state, now)
    except Exception as ex:  # noqa: BLE001
        return False, f"proof_gc failed to start: {ex}"
    return (True, txt) if txt else (None, "")


def act_dispatch(p, now=None, rd=None, step=None):
    """OPERATING-MODEL queue dispatcher (tools/ops/dispatch.py), gated by MC2_CW_DISPATCH (unset/auto = launch when the claude CLI has its own login,
    else write state/DISPATCH-WAKE.md for the NOW.md hook; dry = log only; 0 = off). Reuses this pass's lane_slot reading. -> (None, '') when idle."""
    mode = (os.environ.get("MC2_CW_DISPATCH") or "auto").lower()
    if mode in ("0", "off", "no"):
        return None, ""
    try:
        if step is None:
            import dispatch  # noqa: PLC0415
            dispatch.PY = PY   # the service's pinned python (a SYSTEM service has no `py` launcher; a frozen exe's sys.executable is the exe)
            step = dispatch.step
        rows = ((rd or {}).get("slots") or {}).get("slots") or []
        # no slot reading (missing/failed/empty): None makes the dispatcher read lane_slot itself; [] would mean "no slot is free" and idle silently
        # only full rows (branch/claim/clean/merged, as dispatch.parse_slots): 12-17 18:50 stripped rows hid merge-session slots, so they counted
        # as PC lanes (8 for 5 lanes + a merge) and a finished merge's slot was never released; a "(not created)" row is no slot at all
        rows = [s for s in rows if "branch" in s]
        return step(p.ops, mode, now, slots=[{**s, "free": bool(s.get("free")), "stale": bool(s.get("stale")), "retiring": bool(s.get("retiring"))} for s in rows] or None)
    except Exception as ex:  # noqa: BLE001 - a dispatcher fault must never stop the watchdog
        return False, f"dispatch failed: {type(ex).__name__}: {ex}"[:200]


def act_usage(p, now=None, step=None):
    """Free-capacity counter (tools/ops/usage_watch.py): writes state/USAGE.txt + usage-history.csv each tick, restarts a dead openRouterFree runner once.
    -> ([(check, 'ALARM'|None, detail)], [AUTO lines]); fault-isolated like the other feeders."""
    try:
        import usage_watch  # noqa: PLC0415
        import dispatch  # noqa: PLC0415

        def spawn():
            return dispatch.real_start(PY + ["openrouterfree_runner.py"], str(p.ops), usage_watch.EMBER / "runner.out")
        return (step or usage_watch.step)(p.ops, now, run, pid_alive, lambda: usage_watch.spawn_ember_runner(spawn), py=" ".join(PY))
    except Exception as ex:  # noqa: BLE001 - a usage fault must never stop the watchdog
        return [], [f"usage failed: {type(ex).__name__}: {ex}"[:200]]


def act_farm(p, now=None, step=None):
    """Farm feeder (tools/ops/farm_feeder.py): at most every 10 min probe the laptop and the Mac over ssh and, for an idle reachable host that has not run
    origin/main's tip yet, start its job detached; also keeps the Mac's `caffeinate -dimsu` alive. MC2_CW_FARM=0 or state/FARM-REFUSED disables it.
    -> (None, '') when nothing to report. Fault-isolated: a feeder error is one AUTO line, never a stopped watchdog."""
    try:
        if step is None:
            import farm_feeder  # noqa: PLC0415
            ff = farm_feeder.Real(console_child=console_child, py=PY, pid_alive=pid_alive)
            step = lambda ops, now: farm_feeder.step(ops, now, io=ff)  # noqa: E731
        return step(p.ops, now)
    except Exception as ex:  # noqa: BLE001 - a feeder fault must never stop the watchdog
        return False, f"farm feeder failed: {type(ex).__name__}: {ex}"[:200]


def pid_alive(pid: int) -> bool:
    """True while pid exists. ctypes on Windows: the frozen service exe has neither psutil nor scripts/proc.py."""
    if pid <= 0:
        return False
    if os.name == "nt":
        import ctypes  # noqa: PLC0415
        k = ctypes.windll.kernel32
        k.OpenProcess.restype = ctypes.c_void_p
        h = k.OpenProcess(0x1000, False, pid)   # PROCESS_QUERY_LIMITED_INFORMATION
        if not h:
            return False
        code = ctypes.c_ulong()
        ok = k.GetExitCodeProcess(ctypes.c_void_p(h), ctypes.byref(code))
        k.CloseHandle(ctypes.c_void_p(h))
        return bool(ok) and code.value == 259   # STILL_ACTIVE
    return Path(f"/proc/{pid}").exists()   # not os.kill(pid, 0): that is TerminateProcess on Windows (background-launch lint)


def _win_proc_created(pid: int):
    """Process create time (epoch s) via ctypes, None when the pid is gone. The frozen service exe has no psutil."""
    import ctypes  # noqa: PLC0415
    from ctypes import wintypes  # noqa: PLC0415
    k = ctypes.windll.kernel32
    k.OpenProcess.restype = ctypes.c_void_p
    h = k.OpenProcess(0x1000, False, pid)
    if not h:
        return None
    try:
        c, e, ke, u = (wintypes.FILETIME() for _ in range(4))
        if not k.GetProcessTimes(ctypes.c_void_p(h), ctypes.byref(c), ctypes.byref(e), ctypes.byref(ke), ctypes.byref(u)):
            return None
        return ((c.dwHighDateTime << 32 | c.dwLowDateTime) - 116444736000000000) / 1e7
    finally:
        k.CloseHandle(ctypes.c_void_p(h))


def _win_resume(pid: int) -> bool:
    import ctypes  # noqa: PLC0415
    k = ctypes.windll.kernel32
    k.OpenProcess.restype = ctypes.c_void_p
    h = k.OpenProcess(0x0800, False, pid)   # PROCESS_SUSPEND_RESUME
    if not h:
        return False
    try:
        return ctypes.windll.ntdll.NtResumeProcess(ctypes.c_void_p(h)) == 0
    finally:
        k.CloseHandle(ctypes.c_void_p(h))


def act_build_freeze_resume(p: Paths, now=None, created=None, resume=None, alive=None):
    """BUILD FREEZE backstop (scripts/smoke_lib/build_freeze.py): every pass, a freeze record past its deadline (+5 s), or whose holder died (crash,
    reboot), has its recorded processes resumed (pid AND create time must still match, so a reused pid is never touched) and is deleted. -> (None, '')
    when there is nothing to do, else (True, text)."""
    now = now or now_s()
    rec_path = p.state / "build-freeze.json"
    try:
        rec = json.loads(rec_path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None, ""
    if not isinstance(rec, dict):
        return None, ""
    created = created or _win_proc_created
    resume = resume or _win_resume
    alive = alive or (lambda pid, cr: pid_alive(pid) and (cr is None or (created(pid) is not None and abs(created(pid) - float(cr)) < 2.0)))
    try:
        past = now >= float(rec.get("deadline", 0)) + 5.0
        owner_gone = not alive(int(rec.get("owner_pid", 0) or 0), rec.get("owner_created"))
    except (TypeError, ValueError):
        past, owner_gone = True, True
    if not (past or owner_gone):
        return None, ""
    n, failed = 0, []
    procs = rec.get("procs") or []
    for e in procs:
        try:
            pid, cr = int(e["pid"]), e.get("created")
        except (KeyError, TypeError, ValueError):
            continue                     # malformed entry: nothing to resume from it
        try:
            if not alive(pid, cr):
                continue                 # gone or replaced: done
            if resume(pid):
                n += 1
                continue
        except OSError:
            pass
        failed.append(e)                 # live and still suspended: keep it for the next pass (Astra #138)
    why = 'past its deadline' if past else 'holder gone'
    if failed:
        try:
            tmp = rec_path.with_suffix(".watchdog.tmp")
            tmp.write_text(json.dumps(dict(rec, procs=failed)), encoding="utf-8")
            os.replace(tmp, rec_path)
        except OSError as ex:
            return False, f"build-freeze '{rec.get('tag')}' {why}: resume FAILED for pids {[e.get('pid') for e in failed]} and the record could not be rewritten: {ex}"
        return False, (f"build-freeze '{rec.get('tag')}' {why}: resumed {n}/{len(procs)} pids, resume FAILED for pids "
                       f"{[e.get('pid') for e in failed]}; record kept, retried next pass")
    try:
        rec_path.unlink()
    except OSError:
        pass
    return True, f"build-freeze '{rec.get('tag')}' {why}: resumed {n}/{len(procs)} pids, record cleared"


LANE_REPIN_EVERY_S = 30.0


def act_lane_repin(p: Paths, now=None, runner=None):
    """LANE BUILD AFFINITY backstop (scripts/smoke_lib/lane_pin.py): at most every 30 s run `lane_pin.py repin`, which moves every lane-owned build
    process (cmake ninja MSBuild Tracker cl link ... lane pytest) found on a game core off it and lowers it to BELOW_NORMAL. Same lane-owned rule as the
    build freeze: never the owner's builds, Defender, firefox, the game or system processes. -> (None, '') when nothing changed, else (True, text)."""
    now = now or now_s()
    stamp = p.state / "lane-repin.at"
    try:
        if now - float(stamp.read_text().strip()) < LANE_REPIN_EVERY_S:
            return None, ""
    except (OSError, ValueError):
        pass
    try:
        p.state.mkdir(parents=True, exist_ok=True)
        stamp.write_text(str(now))
    except OSError:
        pass
    script = MAIN_ROOT / "scripts" / "smoke_lib" / "lane_pin.py"
    if not script.exists():
        return None, ""
    rc, out = (runner or run)(PY + [str(script), "repin"], 60, cwd=str(MAIN_ROOT))
    if rc is None:
        return False, f"lane repin failed: {out}"[:200]
    lines = [ln.strip() for ln in out.splitlines()[1:] if ln.strip()]
    if not lines:
        return None, ""
    return True, f"lane build affinity: re-pinned {len(lines)} stray process(es) off the game cores: " + "; ".join(lines[:8])


def act_main_verify(p: Paths) -> tuple:
    """Start `main_red_alarm.py verify` on main's tip, detached and single-flight. -> (None, '') when one already runs (nothing to report),
    (True, text) when started, (False, text) when it could not start. The gate runs on the box (box_run.py build unit smoke-lite)."""
    p.state.mkdir(parents=True, exist_ok=True)
    lock = p.state / "main-verify.lock"
    for _ in range(2):
        try:
            fd = os.open(str(lock), os.O_CREAT | os.O_EXCL | os.O_WRONLY)
            break
        except FileExistsError:
            try:
                pid = int(lock.read_text().strip() or 0)
            except (OSError, ValueError):
                pid = 0
            if pid and pid_alive(pid) or (not pid and now_s() - lock.stat().st_mtime < 60):
                return None, ""
            lock.unlink(missing_ok=True)   # a dead verify's lock
    else:
        return None, ""
    mra = tools_dir() / "main_red_alarm.py"
    env = dict(os.environ, MC2_IN_GATE="1")
    try:
        with open(p.state / "main-verify.log", "ab") as log:
            kw = dict(cwd=str(MAIN_ROOT), env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
            argv = PY + [str(mra), "--root", str(MAIN_ROOT), "verify"]
            proc = console_child.run_console(subprocess.Popen, argv, **kw) if console_child else subprocess.Popen(argv, **kw)  # background-launch: allow fallback only when console_child is unavailable; this is the python gate driver, never the game
        os.write(fd, str(proc.pid).encode())
    except OSError as ex:
        os.close(fd)
        lock.unlink(missing_ok=True)
        return False, f"main_red_alarm verify could not start: {ex}"
    os.close(fd)
    return True, f"started main_red_alarm.py verify (pid {proc.pid}, box build+unit+smoke-lite) because main is UNVERIFIED"


def act_lanes_poll(p: Paths) -> tuple[bool, str]:
    rc, out = run(PY + [str(p.ops / "lanes.py"), "poll"], CFG["poll_timeout"], cwd=str(p.ops))
    return rc is not None, " | ".join(x for x in out.splitlines() if re.match(r"(DONE|FAILED) ", x))[:300]


# ---------------------------------------------------------------------------------------------- one pass
def pass_once(p: Paths, now=None, readings=None, inject=None, actions=None, notify=None) -> dict:
    now = now or now_s()
    p.state.mkdir(parents=True, exist_ok=True)
    st = load_state(p)
    acts = {"filler_restart": act_filler_restart, "main_verify": lambda: act_main_verify(p), "box_evict": lambda: act_box_evict(p, now), "install_gc": lambda: act_install_gc(p, now), "proof_gc": lambda: act_proof_gc(p, now), "dispatch": lambda: act_dispatch(p, now, readings), "farm": lambda: act_farm(p, now), "usage": lambda: act_usage(p, now), "lane_repin": lambda: act_lane_repin(p, now)} if actions is None else actions
    poll_line = None
    if readings is None:
        readings = collect_all(p, now)
        if readings["jobs"]["any_open"] and "lanes_poll" not in (acts.get("_skip") or ()):
            ok, txt = act_lanes_poll(p)
            if txt:
                poll_line = f"AUTO lanes_poll collected: {txt}"
            readings["jobs"] = collect_jobs(p, now=now)  # re-read after the poll
    results = evaluate(readings, st, now, inject)
    if (readings.get("merge_latency") or {}).get("line"):   # NOW.md reads this one line (now.py r_merge_latency)
        try:
            (p.state / "MERGE-LATENCY.txt").write_text(readings["merge_latency"]["line"] + "\n", encoding="utf-8")
        except OSError:
            pass
    usage_lines = []
    if acts.get("usage"):   # state/USAGE.txt + the free-capacity alarms (usage_watch.py)
        urs, ulines = acts["usage"]()
        usage_lines = [f"AUTO {x}" for x in ulines]
        results += [Result(c, bad, d) for c, bad, d in urs]
    lines, new_alarm = apply(st, results, now, acts)
    lines.extend(usage_lines)
    if poll_line:
        lines.insert(0, poll_line)
    kick = next((r.kick for r in results if r.check == "main_red" and r.kick), None)
    if kick and acts.get(kick):
        aux = st.setdefault("aux", {})
        last = aux.get("verify_kick_at") or 0
        try:
            verdict_at = (p.state / "main-verify.json").stat().st_mtime
        except OSError:
            verdict_at = 0
        # a verdict written since the last launch means the 5 min heavy cache is just stale: wait for it instead of launching again
        settling = verdict_at >= last > 0 and now - verdict_at < CFG["verify_settle_s"]
        if now - last >= CFG["verify_cooldown_s"] and not settling:
            ok, txt = acts[kick]()
            if ok is not None:
                aux["verify_kick_at"] = now
                lines.append(f"AUTO main_red {txt}")
    ev = next((r for r in results if r.kick == "box_evict"), None)
    if ev and acts.get("box_evict") and st["checks"].get(ev.check, {}).get("status") == "ALARM":
        ok, txt = acts["box_evict"]()
        if ok is not None:
            lines.append(f"AUTO box_disk {txt}")
    try:
        ok, txt = acts.get("freeze_resume", lambda: act_build_freeze_resume(p, now))()   # always: a stuck freeze starves every lane
    except Exception as ex:  # noqa: BLE001 - fault-isolated like the other feeders
        ok, txt = False, f"build-freeze resume failed: {type(ex).__name__}: {ex}"[:200]
    if ok is not None:
        lines.append(f"AUTO {txt}")
    try:
        ok, txt = acts["lane_repin"]() if acts.get("lane_repin") else (None, "")   # a lane build on a game core fails every timing gate
    except Exception as ex:  # noqa: BLE001 - fault-isolated like the other feeders
        ok, txt = False, f"lane repin failed: {type(ex).__name__}: {ex}"[:200]
    if ok is not None:
        lines.append(f"AUTO {txt}")
    if acts.get("install_gc"):
        ok, txt = acts["install_gc"]()
        if ok is not None:
            lines.append(f"AUTO {txt}")
    if acts.get("proof_gc"):
        ok, txt = acts["proof_gc"]()
        if ok is not None:
            lines.append(f"AUTO {txt}")
    if acts.get("dispatch"):
        ok, txt = acts["dispatch"]()
        if ok is not None:
            lines.append(f"AUTO dispatch {txt}")
    if acts.get("farm"):
        try:
            ok, txt = acts["farm"]()
        except Exception as ex:  # noqa: BLE001 - injected/odd actions are fault-isolated too
            ok, txt = False, f"farm feeder failed: {type(ex).__name__}: {ex}"[:200]
        if ok is not None:
            lines.extend(f"AUTO farm {ln}" for ln in (txt or "").split("\n") if ln)
    save_state(p, st)
    if lines:
        with p.w135.open("ab") as f:
            for ln in lines:
                f.write(f"{hhmm(now)} WATCHDOG {ln}\n".encode("utf-8"))
    txt = alarms_text(st, now)
    p.alarms.write_text(txt, encoding="utf-8")
    mr = st["checks"].get("main_red", {}).get("status")
    if mr in ("ALARM", "ACKED"):
        p.merge_block.write_text(st["checks"]["main_red"].get("detail", "main red"), encoding="utf-8")
    elif p.merge_block.exists() and mr == "OK":   # UNKNOWN / missing keeps the block until a positive verify (main_red_alarm check/accept/verify)
        p.merge_block.unlink()
    new = [ln for ln in lines if ln.startswith("ALARM")]
    if notify and new:
        try:
            notify(new)
        except Exception as ex:  # noqa: BLE001 - a failed toast must never stop the watchdog
            print(f"watchdog: notify failed: {ex}", file=sys.stderr)
    return {"state": st, "lines": lines, "new_alarm": new_alarm, "alarms": txt, "results": results}


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ops-dir", default=OPS_DEFAULT)
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--once", action="store_true")
    g.add_argument("--loop", type=int, metavar="SECONDS")
    g.add_argument("--ack", metavar="CHECK")
    g.add_argument("--status", action="store_true")
    ap.add_argument("--note", default="")
    ap.add_argument("--exit-on-alarm", action="store_true")
    ap.add_argument("--inject", metavar="KIND")
    a = ap.parse_args(argv)
    p = Paths(a.ops_dir)
    if a.ack:
        st = load_state(p)
        print(ack(st, a.ack, now_s(), a.note))
        save_state(p, st)
        p.alarms.write_text(alarms_text(st, now_s()), encoding="utf-8")
        return 0
    if a.status:
        st = load_state(p)
        for n, e in sorted(st["checks"].items()):
            print(f"{e.get('status', '?'):8} {n:28} {e.get('detail', '')[:110]}")
        print(f"last_run {hhmm(st.get('last_run')) if st.get('last_run') else 'never'}")
        return 0
    while True:
        r = pass_once(p, inject=a.inject)
        for ln in r["lines"]:
            print(f"WATCHDOG {ln}")
        if a.once:
            return 2 if (a.exit_on_alarm and r["new_alarm"]) else (1 if r["alarms"] else 0)
        if a.exit_on_alarm and r["new_alarm"]:
            return 2
        time.sleep(max(5, a.loop))


if __name__ == "__main__":
    sys.exit(main())
