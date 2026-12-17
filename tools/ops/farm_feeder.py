#!/usr/bin/env python3
"""farm_feeder - keep the farm laptop and the Mac busy: ClaudeWatch `act_farm` (owner 12-12 19:56: "are we keeping the laptop and mac busy?").

  py -3 tools/ops/farm_feeder.py status                 print state/farm-status.txt
  py -3 tools/ops/farm_feeder.py once [--dry]           one pass now (ignores the 10 min lease; --dry probes and decides, starts nothing)
  py -3 tools/ops/farm_feeder.py mac-start <sha>        (internal, detached) bundle origin/main -> Mac, start tools/farm/mac_farm_job.sh there

Each pass (watchdog act_farm, at most every 10 min, lease state/farm.until) and per host: probe over ssh (key MC2_FARM_KEY, else the service's
MC2_BOX_KEY; never printed or copied); if the host answers, runs no job of ours or anyone else's, and PC `origin/main` is a sha the host has not
been fed, start ONE job there, detached:
  laptop  `laptop_gate.py nightly` (detached_job): builds origin/main on the laptop and runs the nightly rows under the farm queue lock.
          (nightly_dual_gpu.json is the PC's 7900 XTX + 2070 job and fails its device check on the laptop's GPU.)
  mac     tools/farm/mac_farm_job.sh <sha> (build, direct + via-menu smoke, GPU-timestamp perf measure), started nohup over ssh.
Also: the Mac keeps `caffeinate -dimsu` (re-asserted when missing, even while it is busy).
Busy = a game / build / harness process, a queued or running farm-runner job, the farm queue lock held (laptop), a PC-side laptop-gate job, a log
touched in the last 5 min under ~/mc2-lanes (Mac: the farm agent works there), or Mac disk < 6 GB. A farm agent's job is therefore never doubled.
One W135 line per start (`AUTO farm ...`), state in state/farm.json, per-host text in state/farm-status.txt (now.py prints it).
state/FARM-REFUSED (written when a start cannot launch at all) or MC2_CW_FARM=0 disables it; state/farm-<host>.reserved
(text = who it is dedicated to) skips that one host. Never touches the PC's XTX or lane slots.
"""
from __future__ import annotations

import base64
import json
import os
import re
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

HERE = Path(__file__).resolve().parent
OPS_DEFAULT = os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops")  # drive-path: ok
MAIN_ROOT = Path(os.environ.get("MC2_WD_MAIN", "A:/Games/mc2-maintools"))  # drive-path: ok
SVC_KEY = "C:/ProgramData/claudewatch/mc2farm_ed25519"  # drive-path: ok read-only reference to the SYSTEM service key copy
KNOWN_HOSTS = "C:/ProgramData/claudewatch/known_hosts"  # drive-path: ok ssh host-key store beside the service key (no key material)
GAP_S = 600           # act_farm rate limit
MAX_ATTEMPTS = 3      # start attempts per (host, sha) before the sha is skipped
MAC_MIN_FREE_GB = 6
STATUS_STALE_S = 1800
NT_FLAGS = 0x08000000 | 0x00000200  # no window + new process group. NOT DETACHED_PROCESS (0x8): with it CREATE_NO_WINDOW is ignored and
# py.exe's python.exe child allocates a fresh VISIBLE console (12-17: ~17 stacked windows on the owner desktop).
HOSTS = ("laptop", "mac")


def _python() -> list:
    try:
        if str(HERE.parent.parent / "scripts") not in sys.path:
            sys.path.append(str(HERE.parent.parent / "scripts"))
        import console_child  # noqa: PLC0415
        return console_child.python_exe()
    except ImportError:
        return [sys.executable]


def hhmm(t=None):
    return datetime.fromtimestamp(t or time.time()).strftime("%H:%M")


def host_addr(name):
    if name == "laptop":
        return os.environ.get("MC2_FARM_LAPTOP") or os.environ.get("MC2_LAPTOP_HOST") or "Kaitlyn@192.168.68.81"
    return os.environ.get("MC2_FARM_MAC") or "josephmathews@100.76.30.29"


def key_path():
    for k in (os.environ.get("MC2_FARM_KEY"), os.environ.get("MC2_BOX_KEY"), SVC_KEY):
        if k and os.path.exists(k):
            return k
    return None


# ---------------------------------------------------------------------------------------------- remote probes
LAPTOP_PROBE = r"""
$ErrorActionPreference='SilentlyContinue'
$b=@()
foreach ($f in Get-ChildItem 'C:/mc2farm/jobs' -Force) { if ($f.Extension -in '.json','.running','.upload') { $b += 'farm-job:' + $f.Name } }
$q='C:/mc2farm/queue.lock'
if (Test-Path $q) {
  try { $fs=[IO.File]::Open($q,'Open','ReadWrite','ReadWrite'); try { $fs.Lock(0,1); $fs.Unlock(0,1) } catch { $b += 'queue-lock' } finally { $fs.Close() } } catch { $b += 'queue-lock' }
}
$n=@{}
foreach ($p in Get-CimInstance Win32_Process) {
  if ($p.Name -match '^(mc2|ninja|cl|link|cmake|tracy.*)\.exe$') { $n[$p.Name]=1 }
  elseif ($p.CommandLine -match 'merge_gate|run_smoke|laptop_gate|paired_cpu|nightly_dual') { $n['harness']=1 }
}
foreach ($k in $n.Keys) { $b += 'proc:' + $k }
'UP'
foreach ($x in $b) { 'BUSY ' + $x }
'END'
"""

MAC_PROBE = r"""
export PATH=/opt/homebrew/bin:$PATH
echo UP
pgrep -q 'caffeinat[e]' && echo CAFF=1 || echo CAFF=0
echo FREE=$(df -g ~ | awk 'NR==2{print $4}')
pgrep -fl '[n]inja|[c]make --build|[r]un_smoke|[m]ac_farm_job|[m]c2 --mission|[/]mc2( |$)|[c]lang' | head -3 | while read l; do echo "BUSY proc:${l%% *}:$(echo ${l#* } | cut -c1-40)"; done
f=$(find ~/mc2-lanes -maxdepth 3 -name '*.log' -mmin -5 2>/dev/null | head -1); [ -n "$f" ] && echo "BUSY recent-log:${f##*/}"
[ -f ~/mc2-lanes/farm-feeder/last-result.txt ] && echo "LASTRES $(head -c 300 ~/mc2-lanes/farm-feeder/last-result.txt)"
echo END
"""


def parse_probe(out, host):
    """-> {'reach': bool, 'busy': [...], 'caff': bool|None, 'free': int|None, 'lastres': str|None}"""
    lines = [ln.strip() for ln in (out or "").replace("\r", "").splitlines()]
    r = {"reach": "UP" in lines and "END" in lines, "busy": [], "caff": None, "free": None, "lastres": None}
    for ln in lines:
        if ln.startswith("BUSY "):
            r["busy"].append(ln[5:][:60])
        elif ln.startswith("CAFF="):
            r["caff"] = ln == "CAFF=1"
        elif ln.startswith("FREE="):
            m = re.fullmatch(r"FREE=(\d+)", ln)
            r["free"] = int(m.group(1)) if m else None
        elif ln.startswith("LASTRES "):
            r["lastres"] = ln[8:]
    if host == "mac" and r["reach"] and r["free"] is not None and r["free"] < MAC_MIN_FREE_GB:
        r["busy"].append(f"disk-low:{r['free']}GB")
    return r


# ---------------------------------------------------------------------------------------------- the real world (injectable for tests)
class Real:
    def __init__(self, console_child=None, py=None, pid_alive=None):
        self.cc = console_child
        self.py = py or _python()   # never the py.exe launcher: 12-17 12:38 its mac-start child showed a visible console titled ...\\py.exe
        self._pid_alive = pid_alive
        self.key = key_path()

    def _run(self, argv, timeout, input=None, cwd=None):
        # bytes in and out: text mode would turn every \n of a script piped to zsh into \r\n on Windows
        kw = dict(capture_output=True, timeout=timeout, cwd=cwd)
        kw["input"] = input.replace("\r", "").encode("utf-8") if input is not None else b""
        try:
            r = self.cc.run_console(subprocess.run, argv, **kw) if self.cc else subprocess.run(argv, **kw)  # background-launch: allow fallback only when console_child is unavailable; ssh/git/python tools, never the game
            return r.returncode, ((r.stdout or b"") + (r.stderr or b"")).decode("utf-8", "replace")
        except subprocess.TimeoutExpired:
            return None, f"timed out after {timeout}s"
        except OSError as ex:
            return None, f"launch failed: {ex}"

    def ssh_argv(self, host):
        return ["ssh", "-i", self.key, "-o", "BatchMode=yes", "-o", "ConnectTimeout=10", "-o", "IdentitiesOnly=yes",
                "-o", "StrictHostKeyChecking=accept-new", "-o", f"UserKnownHostsFile={KNOWN_HOSTS}", host_addr(host)]

    def probe(self, host):
        if not self.key:
            return None, "no ssh key (MC2_FARM_KEY / MC2_BOX_KEY / service key copy)"
        if host == "laptop":
            enc = base64.b64encode(("$ProgressPreference='SilentlyContinue'\n" + LAPTOP_PROBE).encode("utf-16le")).decode("ascii")
            return self._run(self.ssh_argv(host) + ["powershell -NoProfile -EncodedCommand " + enc], 40)
        return self._run(self.ssh_argv(host) + ["zsh -s"], 40, input=MAC_PROBE)

    def mac_caffeinate(self):
        rc, out = self._run(self.ssh_argv("mac") + ["zsh -s"], 30,
                            input="nohup caffeinate -dimsu </dev/null >/dev/null 2>&1 &\nsleep 1; pgrep -q 'caffeinat[e]' && echo OK\n")
        return rc == 0 and "OK" in (out or "")

    def origin_sha(self):
        rc, out = self._run(["git", "-C", str(MAIN_ROOT), "rev-parse", "origin/main"], 20)
        out = (out or "").strip()
        return out if rc == 0 and re.fullmatch(r"[0-9a-f]{40}", out) else None

    def jobs_dir(self):
        return Path(os.environ.get("MC2_JOBS_DIR") or "F:/mc2-tmp/jobs")  # drive-path: ok detached_job state dir

    def pid_alive(self, pid):
        if self._pid_alive:
            return self._pid_alive(pid)
        try:
            pid = int(pid)
        except (ValueError, TypeError):
            return False
        if os.name == "nt":   # never os.kill(pid, 0) as a liveness probe
            import ctypes
            k = ctypes.windll.kernel32
            k.OpenProcess.restype = ctypes.c_void_p
            h = k.OpenProcess(0x1000, False, pid)   # PROCESS_QUERY_LIMITED_INFORMATION
            if not h:
                return False
            code = ctypes.c_ulong()
            ok = k.GetExitCodeProcess(ctypes.c_void_p(h), ctypes.byref(code))
            k.CloseHandle(ctypes.c_void_p(h))
            return bool(ok) and code.value == 259
        return os.path.exists(f"/proc/{pid}")

    def job_state(self, name):
        try:
            return json.loads((self.jobs_dir() / f"{name}.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return None

    def pc_gate_running(self):
        """True while any PC-side laptop-gate / farm-laptop detached job is alive (the 04:30 nightly, a merge window's gate)."""
        try:
            for f in self.jobs_dir().glob("*.json"):
                if f.name.startswith(("laptop-gate", "farm-laptop", "cwfarm-laptop")):
                    st = json.loads(f.read_text(encoding="utf-8"))
                    if st.get("state") in ("starting", "running") and self.pid_alive(st.get("supervisor_pid")):
                        return f.stem
        except (OSError, ValueError):
            pass
        return None

    def start(self, host, sha):
        """Start the host's job detached. -> (ok, text, job_name_or_None)"""
        s8 = sha[:8]
        if host == "laptop":
            name = f"cwfarm-laptop-{s8}"
            log = str(self.jobs_dir().parent / "farm" / f"{name}.log")
            os.makedirs(os.path.dirname(log), exist_ok=True)
            argv = self.py + [str(MAIN_ROOT / "tools" / "detached_job.py"), "start", "--name", name, "--log", log, "--timeout", "7200",
                              "--cwd", str(MAIN_ROOT), "--"] + self.py + [str(MAIN_ROOT / "tools" / "laptop_gate.py"), "nightly", "--laptop-only"]
            rc, out = self._run(argv, 60, cwd=str(MAIN_ROOT))
            return rc == 0, f"laptop_gate nightly via detached_job {name}" if rc == 0 else f"detached_job start rc={rc}: {' '.join((out or '').split())[-150:]}", name
        script = MAIN_ROOT / "tools" / "ops" / "farm_feeder.py"
        if not (script.is_file() and (MAIN_ROOT / "tools" / "farm" / "mac_farm_job.sh").is_file()):
            return False, f"mac job files missing in {MAIN_ROOT} (refresh the maintools checkout)", None
        argv = self.py + [str(script), "mac-start", sha]
        pidf = Path(OPS_DEFAULT) / "state" / "farm-mac-start.pid"
        try:
            old = int(pidf.read_text().strip())
        except (OSError, ValueError):
            old = 0
        if old and self.pid_alive(old):   # one transfer at a time: never stack mac-start children
            return False, f"mac-start already running (pid {old})", None
        try:
            log = open(Path(OPS_DEFAULT) / "state" / "farm-mac-start.log", "ab")
            kw = dict(cwd=str(MAIN_ROOT), stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, creationflags=NT_FLAGS if os.name == "nt" else 0)
            child = subprocess.Popen(argv, **kw)  # background-launch: allow hidden python transfer child (bundle + ssh), never the game
            pidf.write_text(str(child.pid))
        except OSError as ex:
            return False, f"mac-start could not launch: {ex}", None
        return True, f"mac_farm_job.sh {s8} (build + smoke + perf) via mac-start", f"cwfarm-mac-{s8}"


# ---------------------------------------------------------------------------------------------- the pass
def load(path):
    try:
        d = json.loads(Path(path).read_text(encoding="utf-8"))
        return d if isinstance(d, dict) else {}
    except (OSError, ValueError):
        return {}


def save(path, d):
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(d, indent=1), encoding="utf-8")
    os.replace(tmp, path)


def host_pass(host, st, now, io, sha, dry=False):
    """One host. Mutates st[host]. -> (status_word, w135_line|None)"""
    h = st.setdefault(host, {})
    rc, out = io.probe(host)
    h["probed"] = now
    pr = parse_probe(out, host) if rc == 0 else {"reach": False, "busy": [], "caff": None, "free": None, "lastres": None}
    if not pr["reach"]:
        h["state"] = "unreachable"
        h["why"] = (out or "")[-80:].strip().replace("\n", " ") if rc != 0 else "probe incomplete"
        return "unreachable", None
    line = None
    if host == "mac" and pr["caff"] is False and not dry:
        ok = io.mac_caffeinate()
        line = "mac caffeinate -dimsu " + ("re-asserted" if ok else "was missing and could NOT be restarted")
    # result bookkeeping
    if host == "laptop" and h.get("job"):
        js = io.job_state(h["job"])
        if js and js.get("state") == "done":
            h["result"] = f"{'PASS' if js.get('rc') == 0 else 'FAIL'} rc={js.get('rc')}"
        elif js and js.get("state") == "lost":
            h["result"] = "LOST"
    if host == "mac" and pr["lastres"]:
        m = re.match(r"([0-9a-f]{8}) (.*)", pr["lastres"])
        if m and h.get("last_sha", "").startswith(m.group(1)):
            h["result"] = m.group(2)[:120]
    busy = list(pr["busy"])
    if host == "laptop":
        g = io.pc_gate_running()
        if g:
            busy.append(f"pc-job:{g}")
    if busy:
        h["state"] = "busy"
        h["why"] = ",".join(busy)[:100]
        return "busy", line
    h["state"], h["why"] = "idle", ""
    if not sha or h.get("last_sha") == sha:
        return "idle", line
    att = h.setdefault("attempts", {})
    if att.get(sha, 0) >= MAX_ATTEMPTS:
        return "idle", line
    if dry:
        return "idle", f"{host} DRY would start on {sha[:9]}"
    att[sha] = att.get(sha, 0) + 1
    ok, txt, job = io.start(host, sha)
    if not ok:
        h["why"] = txt[:100]
        return "idle", f"{host} start FAILED on {sha[:9]} (attempt {att[sha]}/{MAX_ATTEMPTS}): {txt}"
    h.update(state="busy", last_sha=sha, last_start=now, job=job, result="running", why="started")
    return "busy", f"{host} started {txt} on origin/main {sha[:9]}"


def OPS_STATE_RESERVED(host, ops=None):
    """Text of state/farm-<host>.reserved (who the host is dedicated to), or None."""
    f = Path(ops or OPS_DEFAULT) / "state" / f"farm-{host}.reserved"
    try:
        return f.read_text(encoding="utf-8").strip()[:80] or "reserved"
    except OSError:
        return None


def status_text(st, sha, now, ops=None):
    rows = [f"# farm status {hhmm(now)} (ClaudeWatch farm feeder; origin/main {(sha or '?')[:7]})"]
    for host in HOSTS:
        h = st.get(host) or {}
        res = OPS_STATE_RESERVED(host, ops)
        if res is not None:
            rows.append(f"{host} reserved ({res})")
            continue
        if not h.get("probed"):
            rows.append(f"{host} unknown")
            continue
        age = f" probed={hhmm(h['probed'])}"
        why = f"({h['why']})" if h.get("why") and h.get("state") != "idle" else ""
        rows.append(f"{host} {h.get('state', '?')}{why} sha={(h.get('last_sha') or '-')[:7]} result={h.get('result') or '-'}{age}")
    return "\n".join(rows) + "\n"


def step(ops, now=None, io=None, dry=False, force=False):
    """The pass. -> (ok|None, text) in the act_* shape: (None, '') when nothing to report; one line per start/failure, newline-joined."""
    now = now or time.time()
    mode = (os.environ.get("MC2_CW_FARM") or "auto").lower()
    if mode in ("0", "off", "no"):
        return None, ""
    ops = Path(ops)
    state = ops / "state"
    if (state / "FARM-REFUSED").exists():
        return None, ""
    lease = state / "farm.until"
    if not force:
        try:
            if float(lease.read_text(encoding="utf-8").strip()) > now:
                return None, ""
        except (OSError, ValueError):
            pass
    state.mkdir(parents=True, exist_ok=True)
    lease.write_text(str(int(now + GAP_S)), encoding="utf-8")   # lease first: a hung probe is never retried in a loop
    io = io or Real()
    st = load(state / "farm.json")
    sha = io.origin_sha()
    lines = []
    for host in HOSTS:
        if (state / f"farm-{host}.reserved").exists():   # owner 12-14 12:51: a host can be dedicated to one lane; the feeder starts nothing there
            continue
        try:
            word, line = host_pass(host, st, now, io, sha, dry)
        except Exception as ex:  # noqa: BLE001 - one host's fault never stops the other or the watchdog
            word, line = "error", f"{host} pass failed: {type(ex).__name__}: {ex}"[:200]
            st.setdefault(host, {}).update(state="error", why=str(ex)[:80], probed=now)
        if line:
            lines.append(line)
        if line and "start FAILED" in line and "could not launch" in line:
            (state / "FARM-REFUSED").write_text(line, encoding="utf-8")
            lines.append("DISABLED (state/FARM-REFUSED): a start could not launch; remove the file to re-enable")
            break
    if not dry:
        save(state / "farm.json", st)
    (state / "farm-status.txt").write_text(status_text(st, sha, now, ops), encoding="utf-8")
    return (True, "\n".join(l[:240] for l in lines)) if lines else (None, "")


# ---------------------------------------------------------------------------------------------- Mac start (detached child)
def mac_start(sha, io=None):
    """Bundle origin/main (incremental over the sha the Mac already has when known), copy it over, start mac_farm_job.sh nohup. -> rc"""
    io = io or Real()
    if not io.key:
        print("no ssh key")
        return 2
    tmp = Path(os.environ.get("MC2_LANE_SCRATCH", "F:/mc2-tmp/farm"))  # drive-path: ok scratch for the bundle
    tmp.mkdir(parents=True, exist_ok=True)
    bundle = tmp / f"farm-mac-{sha[:8]}.bundle"
    rc, out = io._run(["git", "-C", str(MAIN_ROOT), "bundle", "create", str(bundle), "refs/remotes/origin/main"], 300)
    if rc != 0:
        print("bundle failed:", out[-200:])
        return 1
    try:
        script = (HERE.parent / "farm" / "mac_farm_job.sh").read_text(encoding="utf-8").replace("\r\n", "\n")
        base = io.ssh_argv("mac")
        rc, out = io._run(base + ["zsh -s"], 60, input="mkdir -p ~/mc2-lanes/farm-feeder/results; cat > ~/mc2-lanes/farm-feeder/mac_farm_job.sh <<'FARM_EOF'\n" + script + "\nFARM_EOF\nchmod +x ~/mc2-lanes/farm-feeder/mac_farm_job.sh; echo OK\n")
        if rc != 0 or "OK" not in out:
            print("script upload failed:", out[-200:])
            return 1
        scp = ["scp", "-i", io.key, "-o", "BatchMode=yes", "-o", "IdentitiesOnly=yes", "-o", "StrictHostKeyChecking=accept-new",
               "-o", f"UserKnownHostsFile={KNOWN_HOSTS}", str(bundle), f"{host_addr('mac')}:mc2-lanes/farm-feeder/in.bundle"]
        rc, out = io._run(scp, 1800)
        if rc != 0:
            print("bundle copy failed:", out[-200:])
            return 1
        rc, out = io._run(base + ["zsh -s"], 60, input=f"cd ~/mc2-lanes/farm-feeder && nohup ./mac_farm_job.sh {sha} </dev/null >job.out 2>&1 &\nsleep 2; pgrep -f '[m]ac_farm_job' >/dev/null && echo STARTED\n")
        print("mac job", "STARTED" if "STARTED" in (out or "") else "NOT confirmed: " + (out or "")[-120:])
        return 0 if "STARTED" in (out or "") else 1
    finally:
        bundle.unlink(missing_ok=True)


def main(argv=None):
    import argparse
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("status")
    o = sub.add_parser("once")
    o.add_argument("--dry", action="store_true")
    m = sub.add_parser("mac-start")
    m.add_argument("sha")
    a = ap.parse_args(argv)
    if a.cmd == "status":
        p = Path(OPS_DEFAULT) / "state" / "farm-status.txt"
        print(p.read_text(encoding="utf-8") if p.exists() else "no farm status yet")
        return 0
    if a.cmd == "mac-start":
        if not re.fullmatch(r"[0-9a-f]{40}", a.sha):
            return 2
        rc = mac_start(a.sha)
        if rc:   # let the next pass retry (bounded by MAX_ATTEMPTS)
            f = Path(OPS_DEFAULT) / "state" / "farm.json"
            st = load(f)
            st.get("mac", {}).pop("last_sha", None)
            save(f, st)
        return rc
    ok, txt = step(OPS_DEFAULT, io=None, dry=a.dry, force=True)
    print(txt or "nothing to start")
    return 0


if __name__ == "__main__":
    sys.exit(main())
