#!/usr/bin/env python3
"""claudewatch - the QC watchdog as a long-running service, independent of any Claude session.

  claudewatch run [--ops-dir D]       foreground loop: cheap checks every 60 s, box + lanes + main every 5 min (what the service runs)
  claudewatch once [--inject KIND]    one full pass (same as watchdog.py --once) + status page + toast on new alarms
  claudewatch ack <check>             acknowledge an alarm
  claudewatch status                  print every check
  claudewatch service                 host the Windows service ClaudeWatch (started by the service manager, not by hand)
  claudewatch toast "title" "text"    send one toast (used to test delivery)

Detect and alarm only: nothing here kills or stops a process. The only automatic actions are the watchdog core's `lanes.py poll`, `main_red_alarm.py verify` on an UNVERIFIED main and the box
filler restart and, on box_disk, one `lane_cleanup.sh evict 90` per 30 min. Every status page / ALARMS / W135 write goes through watchdog.pass_once. Install/uninstall commands: tools/claudewatch/INSTALL.txt.
"""
from __future__ import annotations

import base64
import html
import json
import os
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "ops"))
sys.path.insert(0, str(HERE))
import watchdog as wd  # noqa: E402

CHEAP_S = 60
HEAVY_S = 300
APP = "ClaudeWatch"


def load_config() -> dict:
    """claudewatch.json beside the exe/script: {"python": "<full path of the python the box tools run under>"} (a service has no `py` launcher on PATH)."""
    base = Path(sys.executable).parent if getattr(sys, "frozen", False) else HERE
    try:
        return json.loads((base / "claudewatch.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def apply_config() -> None:
    cfg = load_config()
    # "env": {"MC2_WD_MAIN": ..., "MC2_BOX_KEY": ...}: a service has none of the owner's environment. watchdog.MAIN_ROOT is read at its import, so
    # re-point it here; box_run (imported lazily) and every child process pick the rest up from os.environ.
    for k, v in (cfg.get("env") or {}).items():
        os.environ[str(k)] = str(v)
    if os.environ.get("MC2_WD_MAIN"):
        wd.MAIN_ROOT = Path(os.environ["MC2_WD_MAIN"])
    if cfg.get("python"):
        wd.PY = [cfg["python"]]
    elif getattr(sys, "frozen", False):
        wd.PY = wd.console_child.python_exe() if wd.console_child else ["python"]   # a frozen exe's sys.executable is the exe itself; never the launcher when it can be avoided


# ---------------------------------------------------------------------------------------------- box companion
def _log_hb_failure(rc, out) -> None:
    """A service has no stderr: append a failed heartbeat write to <ops>/state/claudewatch.log so the cause is findable."""
    try:
        f = Path(wd.OPS_DEFAULT) / "state" / "claudewatch.log"
        with f.open("a", encoding="utf-8") as fh:
            fh.write(f"{time.strftime('%m-%d %H:%M:%S')} PC heartbeat NOT written rc={rc}: {(out or '').strip()[-300:]}\n")
    except OSError:
        pass


def collect_qc(now: float) -> dict:
    """/workspace/state/qc.json over ssh (the box companion's heartbeat) and push the PC heartbeat back. -> {qc_age, qc_alarms, qc_err}"""
    # box_run runs in the configured python child, never imported here: the frozen exe has no stdlib for it (shlex ...) and the child inherits MC2_BOX_KEY
    if wd.box_retired():   # BOX retired=1: no ssh, no heartbeat write on the retired box
        return {"qc_age": None, "qc_err": None}
    td = str(wd.tools_dir()).replace("\\", "/")

    def ssh(cmd: str) -> tuple[int | None, str]:
        code = f"import sys;sys.path.insert(0,{td!r});import box_run;sys.stdout.write(box_run.ssh_out(sys.argv[1]))"
        return wd.run(wd.PY + ["-c", code, cmd], 90)
    # heartbeat first and alone: mkdir BEFORE the write (the old `echo > file && mkdir` chain never created the dir), and its failure is reported
    rc, hb = ssh(f"mkdir -p /workspace/state && echo {int(now)} > /workspace/state/pc-heartbeat.tmp && "
                 f"mv -f /workspace/state/pc-heartbeat.tmp /workspace/state/pc-heartbeat && echo HB_OK")
    if "HB_OK" not in (hb or ""):
        _log_hb_failure(rc, hb)
        print(f"claudewatch: PC heartbeat NOT written on the box (rc={rc}, key {os.environ.get('MC2_BOX_KEY', 'BOX-file default')}): {(hb or '').strip()[-200:]}", file=sys.stderr)
        return {"qc_age": None, "qc_err": f"box ssh failed rc={rc}: {(hb or '').strip()[-120:]}"}
    out = ssh("cat /workspace/state/qc.json 2>/dev/null")[1]
    try:
        doc = json.loads(out.strip())
    except ValueError:
        return {"qc_age": None, "qc_err": "no qc.json on the box"}
    return {"qc_age": now - float(doc.get("time", 0)), "qc_alarms": doc.get("alarms") or [], "qc_err": None}


# ---------------------------------------------------------------------------------------------- status page
def render_html(st: dict, now: float, runs: dict) -> str:
    rows = []
    for name, e in sorted(st.get("checks", {}).items()):
        s = e.get("status", "OK")
        cls = {"OK": "ok", "ACKED": "ack"}.get(s, "bad")
        rows.append(f"<tr class='{cls}'><td>{html.escape(name)}</td><td>{s}</td><td>{html.escape(wd.hhmm(e.get('since')) if e.get('since') else '')}</td>"
                    f"<td>{html.escape(e.get('detail', ''))}</td></tr>")
    bad = [n for n, e in st.get("checks", {}).items() if e.get("status") in ("ALARM", "UNKNOWN")]
    sections = "".join(f"<h2>{html.escape(t)}</h2><ul>{''.join('<li>' + html.escape(x) + '</li>' for x in items) or '<li>none</li>'}</ul>" for t, items in runs.items())
    return (f"<!doctype html><meta charset='utf-8'><meta http-equiv='refresh' content='60'><title>claudewatch</title>"
            "<style>body{font:14px system-ui;margin:20px}table{border-collapse:collapse}td{padding:3px 10px;border-bottom:1px solid #ccc}"
            ".bad{background:#fdd}.ack{background:#ffd}.ok{color:#383}</style>"
            f"<h1>claudewatch: {'ALARM x' + str(len(bad)) if bad else 'all clear'}</h1><p>updated {time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(now))}, "
            f"last full pass {wd.hhmm(st.get('last_run'))}</p>{sections}"
            f"<h2>Checks</h2><table>{''.join(rows)}</table>")


def summarize_runs(rd: dict) -> dict:
    """What runs / idle / blocked, for the status page."""
    doc = (rd.get("box") or {}).get("doc") or {}
    gp = [f"GPU{g.get('index')}: {g.get('util_pct')}% {g.get('holder') or ('filler' if g.get('filler') else 'idle')}" for g in doc.get("gpus") or []]
    jobs = [f"{j['name']} ({(j.get('job_json') or {}).get('status') or j.get('row_state')})" for j in (rd.get("jobs") or {}).get("jobs", [])]
    slots = [f"{s['slot']}: {'FREE (idle)' if s['free'] else 'busy, STALE (no lane activity)' if s.get('stale') else 'busy'}" for s in ((rd.get("slots") or {}).get("slots") or [])]
    ml = wd.open_merge_items(rd.get("merge_lines"))
    blocked = [f"merge head waiting: {ml[0][:80]}"] if ml else []
    return {"Running on the box GPUs": gp, "Codex lanes (last 24 h)": jobs, "PC slots": slots, "Merge queue (open)": [m[:100] for m in ml], "Blocked / waiting": blocked}


# ---------------------------------------------------------------------------------------------- toast
def _toast_script(title: str, text: str) -> str:
    esc = lambda s: s.replace("'", "''")  # noqa: E731
    return ("[Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, ContentType=WindowsRuntime] | Out-Null;"
            "$x=[Windows.UI.Notifications.ToastNotificationManager]::GetTemplateContent([Windows.UI.Notifications.ToastTemplateType]::ToastText02);"
            f"$n=$x.GetElementsByTagName('text');$n.Item(0).AppendChild($x.CreateTextNode('{esc(title)}'))|Out-Null;"
            f"$n.Item(1).AppendChild($x.CreateTextNode('{esc(text)}'))|Out-Null;"
            "[Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier('ClaudeWatch').Show([Windows.UI.Notifications.ToastNotification]::new($x))")


def toast(title: str, text: str) -> bool:
    """A Windows toast. From the service (session 0, no desktop) it is launched into the active console user's session; no window, no focus steal."""
    argv = ["powershell.exe", "-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden", "-EncodedCommand",
            base64.b64encode(_toast_script(title[:60], text[:200]).encode("utf-16-le")).decode()]
    try:
        import win32ts  # noqa: PLC0415
        sid = win32ts.WTSGetActiveConsoleSessionId()
        if os.environ.get("SESSIONNAME") is None and getattr(sys, "frozen", False) and _in_session0() and sid != 0xFFFFFFFF:
            import win32con, win32process, win32security  # noqa: PLC0415,E401
            token = win32ts.WTSQueryUserToken(sid)
            si = win32process.STARTUPINFO()
            si.lpDesktop = "winsta0\\default"
            win32process.CreateProcessAsUser(token, None, subprocess.list2cmdline(argv), None, None, False,
                                             win32con.CREATE_NO_WINDOW | win32con.BELOW_NORMAL_PRIORITY_CLASS, None, None, si)
            return True
    except Exception as ex:  # noqa: BLE001
        print(f"claudewatch: session-launch toast failed, trying direct: {ex}", file=sys.stderr)
    rc, _ = wd.run(argv, 30)
    return rc == 0


def _in_session0() -> bool:
    try:
        import win32api, win32ts  # noqa: PLC0415,E401
        return win32ts.ProcessIdToSessionId(win32api.GetCurrentProcessId()) == 0
    except Exception:  # noqa: BLE001
        return False


def notify(lines: list[str]) -> None:
    for ln in lines[:3]:
        parts = ln.split(" ", 2)
        toast(f"MC2 watchdog ALARM: {parts[1] if len(parts) > 1 else ''}", parts[2] if len(parts) > 2 else ln)


# ---------------------------------------------------------------------------------------------- the loop
class Watch:
    def __init__(self, ops: str, notifier=notify):
        self.p = wd.Paths(ops)
        self.heavy: dict | None = None
        self.heavy_at = 0.0
        self.notifier = notifier

    def readings(self, now: float) -> dict:
        p = self.p
        if self.heavy is None or now - self.heavy_at >= HEAVY_S:
            qc = collect_qc(now)
            h = {"box": wd.collect_box(), "lease": wd.collect_lease(), "slots": wd.collect_slots(), "main_red": wd.collect_main_red(), **qc}
            jobs = wd.collect_jobs(p, now=now)
            if jobs["any_open"]:
                ok, txt = wd.act_lanes_poll(p)
                h["poll_line"] = f"AUTO lanes_poll collected: {txt}" if txt else None
                jobs = wd.collect_jobs(p, now=now)
            h["jobs"] = jobs
            if qc.get("qc_age") is not None:
                st = wd.load_state(p)
                st["aux"]["qc_seen"] = True
                wd.save_state(p, st)
            self.heavy, self.heavy_at = h, now
        h = dict(self.heavy)
        mq = wd.read_lines(p.merge_queue)
        hb = wd.merge_hb_mtime(p)
        lq = wd.read_lines(p.launch_queue) or []
        pause = None
        try:
            pause = wd.parse_when(p.pause.read_text(encoding="utf-8"))
        except OSError:
            pass
        h.update(now=now, merge_lines=mq, merge_hb=hb, pc_pause_until=pause, drives=wd.collect_drives(),
                 launch_backlog=len([x for x in lq if x.strip() and not x.lstrip().startswith("#")]), w135=(wd.read_lines(p.w135) or [])[-600:],
                 qc_expected=bool(wd.load_state(p)["aux"].get("qc_seen")), orch=wd.collect_orch(p, now=now), hb=wd.collect_hb(p, now=now),
                 builds=wd.collect_builds(p, now),   # build_unexplained: a CSV tail read, cheap every pass
                 guard_alarms=wd.collect_guard_alarms(p, now),   # 12-17 hard guards: slot_override_refused, lane_zombie (two small JSON reads)
                 lane_slots=wd.collect_lane_slots(p, now),   # 12-17 live invariant lane_slot_moved: 1-3 git reads per running lane
                 consoles=wd.collect_visible_consoles())   # 12-17 visible_console: EnumWindows via ctypes, no child process
        return h

    def tick(self, inject=None, now=None) -> dict:
        now = now or time.time()
        rd = self.readings(now)
        r = wd.pass_once(self.p, now=now, readings=rd, inject=inject, actions={"filler_restart": wd.act_filler_restart, "main_verify": lambda: wd.act_main_verify(self.p), "box_evict": lambda: wd.act_box_evict(self.p, now), "install_gc": lambda: wd.act_install_gc(self.p, now), "proof_gc": lambda: wd.act_proof_gc(self.p, now), "farm": lambda: wd.act_farm(self.p, now), "dispatch": lambda: wd.act_dispatch(self.p, now, rd), "usage": lambda: wd.act_usage(self.p, now), "lane_repin": lambda: wd.act_lane_repin(self.p, now)}, notify=self.notifier)
        poll = (self.heavy or {}).pop("poll_line", None)
        if poll:
            with self.p.w135.open("ab") as f:
                f.write(f"{wd.hhmm(now)} WATCHDOG {poll}\n".encode("utf-8"))
        try:
            self.p.html.write_text(render_html(r["state"], now, summarize_runs(rd)), encoding="utf-8")
        except OSError as ex:
            print(f"claudewatch: status page write failed: {ex}", file=sys.stderr)
        return r

    def run_forever(self, stop=lambda: False, wait=lambda s: time.sleep(s)):
        while not stop():
            try:
                self.tick()
            except Exception as ex:  # noqa: BLE001 - the loop must survive any single failed pass
                print(f"claudewatch: pass failed: {ex}", file=sys.stderr)
            wait(CHEAP_S)


# ---------------------------------------------------------------------------------------------- Windows service
def host_service(ops: str) -> int:  # pragma: no cover - needs the service manager
    import servicemanager, win32event, win32service, win32serviceutil  # noqa: PLC0415,E401

    class Svc(win32serviceutil.ServiceFramework):
        _svc_name_ = APP
        _svc_display_name_ = "ClaudeWatch QC watchdog"
        _svc_description_ = "MC2 orchestration QC watchdog: detects idle box GPUs, stuck merges, failed lanes, red main. Alarms only; never kills processes."

        def __init__(self, args):
            super().__init__(args)
            self.evt = win32event.CreateEvent(None, 0, 0, None)

        def SvcStop(self):
            self.ReportServiceStatus(win32service.SERVICE_STOP_PENDING)
            win32event.SetEvent(self.evt)

        SvcShutdown = SvcStop  # accept SERVICE_CONTROL_SHUTDOWN too

        def SvcDoRun(self):
            import threading  # noqa: PLC0415
            apply_config()
            servicemanager.LogInfoMsg("ClaudeWatch started")
            # the watch loop runs on a daemon thread: a pass can sit in a 360 s subprocess, and stop must not wait for it
            threading.Thread(target=Watch(ops).run_forever, kwargs=dict(
                stop=lambda: win32event.WaitForSingleObject(self.evt, 0) == win32event.WAIT_OBJECT_0,
                wait=lambda s: win32event.WaitForSingleObject(self.evt, s * 1000)), daemon=True).start()
            win32event.WaitForSingleObject(self.evt, win32event.INFINITE)
            servicemanager.LogInfoMsg("ClaudeWatch stopped")

    servicemanager.Initialize()
    servicemanager.PrepareToHostSingle(Svc)
    servicemanager.StartServiceCtrlDispatcher()
    return 0


def main(argv=None) -> int:
    argv = list(sys.argv[1:] if argv is None else argv)
    ops = wd.OPS_DEFAULT
    if "--ops-dir" in argv:
        i = argv.index("--ops-dir")
        ops = argv[i + 1]
        del argv[i:i + 2]
    apply_config()
    cmd = argv[0] if argv else "run"
    if cmd == "service":
        return host_service(ops)
    if cmd == "run":
        Watch(ops).run_forever()
        return 0
    if cmd == "once":
        inject = argv[argv.index("--inject") + 1] if "--inject" in argv else None
        r = Watch(ops).tick(inject=inject)
        for ln in r["lines"]:
            print(f"WATCHDOG {ln}")
        return 1 if r["alarms"] else 0
    if cmd == "ack" and len(argv) > 1:
        return wd.main(["--ops-dir", ops, "--ack", argv[1]])
    if cmd == "status":
        return wd.main(["--ops-dir", ops, "--status"])
    if cmd == "toast" and len(argv) > 2:
        return 0 if toast(argv[1], argv[2]) else 1
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
