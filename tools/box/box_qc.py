#!/usr/bin/env python3
"""box-qc: the box half of the QC watchdog (qc-combined-1210.md (a)). Runs under supervisord as program box-qc (/workspace/bin/box-qc).

Every 60 s it samples GPU use, the sum of every running `ninja -j`, game (engine) CPU pins, the filler STOP flag and its lease, and writes ONE json
document to /workspace/state/qc.json (atomic rename). The PC watchdog (claudewatch) reads it over ssh and alarms when it is more than 10 min old.
The PC writes /workspace/state/pc-heartbeat (epoch seconds) every 5 min; this process alarms (in qc.json "alarms") when that is more than 10 min old.
DETECT AND REPORT, with ONE exception (owner 12-10, "Any j30 needs to die"): a running ninja whose -j is above BUILD_JOBS (a -j30 that got past the
box's ninja shim, e.g. by absolute path) is sent TERM together with its descendants, and one line is appended to qc.json "events" (kept across samples).
Nothing else is ever killed, stopped or restarted; it edits nothing but its own qc.json.
  box-qc [--once]        one sample, print it and exit
"""
import datetime, glob, json, os, re, subprocess, sys, time

W = os.environ.get("MC2_BOX_W", "/workspace")
STATE_DIR = os.environ.get("MC2_BOX_QC_DIR", W + "/state")
FILLER = os.environ.get("MC2_BOX_FILLER", W + "/filler")
CORES = os.environ.get("MC2_BOX_CORES", W + "/locks/cores.env")
PROC = os.environ.get("MC2_BOX_PROC", "/proc")
INTERVAL = 60
PC_HB_MAX_S = 600
STOP_NO_LEASE_S = 900
SIBLING_OFFSET = 32


def read(path, default=""):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return default


def parse_cores(text):
    """{'gpu_cpus': {0: {0, 1}, ...}, 'build_jobs': int|None, 'gate_gpu': int|None} from cores.env."""
    out = {"gpu_cpus": {}, "build_jobs": None, "gate_gpu": None}
    for ln in text.splitlines():
        m = re.match(r"^GPU(\d+)_CPUS=(\S+)", ln)
        if m:
            cpus = set()
            for part in m.group(2).split(","):
                a, _, b = part.partition("-")
                cpus.update(range(int(a), int(b or a) + 1))
            out["gpu_cpus"][int(m.group(1))] = cpus
        m = re.match(r"^(BUILD_JOBS|GATE_GPU)=(\d+)", ln)
        if m:
            out[m.group(1).lower()] = int(m.group(2))
    return out


def procs(proc=PROC):
    """[(pid, argv list)] of every process."""
    res = []
    for d in glob.glob(f"{proc}/[0-9]*"):
        pid = os.path.basename(d)
        try:
            with open(f"{d}/cmdline", "rb") as f:
                argv = [a.decode("utf-8", "replace") for a in f.read().split(b"\0") if a]
        except OSError:
            continue
        if argv:
            res.append((int(pid), argv))
    return res


def ninja_width(plist):
    total, seen = 0, []
    for pid, argv in plist:
        if os.path.basename(argv[0]) != "ninja" or "-C" not in argv:
            continue
        j = None
        for i, a in enumerate(argv):
            if a == "-j" and i + 1 < len(argv) and argv[i + 1].isdigit():
                j = int(argv[i + 1])
            elif re.fullmatch(r"-j\d+", a):
                j = int(a[2:])
        j = j if j is not None else (os.cpu_count() or 1) + 2
        total += j
        seen.append(f"{pid}:-j{j}")
    return total, seen


def ninja_j(argv):
    j = None
    for i, a in enumerate(argv):
        if a == "-j" and i + 1 < len(argv) and argv[i + 1].isdigit():
            j = int(argv[i + 1])
        elif re.fullmatch(r"-j\d+", a):
            j = int(a[2:])
    return j if j is not None else (os.cpu_count() or 1) + 2


def descendants(root, plist, proc=PROC):
    """pids below root (ppid chain read from /proc/<pid>/stat), deepest first"""
    kids = {}
    for pid, _ in plist:
        try:
            with open(f"{proc}/{pid}/stat") as f:
                pp = int(f.read().rsplit(")", 1)[1].split()[1])
        except (OSError, ValueError, IndexError):
            continue
        kids.setdefault(pp, []).append(pid)
    out, todo = [], [root]
    while todo:
        for c in kids.get(todo.pop(), []):
            out.append(c)
            todo.append(c)
    return out[::-1]


def kill_overwide_ninja(plist, build_jobs, now, kill=os.kill, proc=PROC):
    """TERM every real ninja (argv[0] basename ninja) running at -j > BUILD_JOBS plus its children. Returns (event lines, killed pids). The ninja shim clamps or
    refuses these before they start, so anything found here bypassed it."""
    import signal
    events, dead = [], set()
    if not build_jobs:
        return events, dead
    for pid, argv in plist:
        if os.path.basename(argv[0]) != "ninja":
            continue
        j = ninja_j(argv)
        if j <= build_jobs:
            continue
        try:
            cwd = os.readlink(f"{proc}/{pid}/cwd")
        except OSError:
            cwd = ""
        victims = descendants(pid, plist, proc) + [pid]
        for v in victims:
            try:
                kill(v, signal.SIGTERM)
            except OSError:
                pass
        dead.update(victims)
        stamp = datetime.datetime.fromtimestamp(now, datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
        events.append(f"{stamp} killed ninja pid {pid} -j{j} (> BUILD_JOBS {build_jobs}) in {cwd or '?'} with {len(victims) - 1} child process(es): TERM")
    return events, dead


def previous_events():
    try:
        with open(f"{STATE_DIR}/qc.json") as f:
            return [e for e in json.load(f).get("events", []) if isinstance(e, str)]
    except (OSError, ValueError, AttributeError):
        return []


def gpu_util():
    try:
        out = subprocess.run(["nvidia-smi", "--query-gpu=index,utilization.gpu,pci.bus_id", "--format=csv,noheader,nounits"],
                             capture_output=True, text=True, timeout=20, stdin=subprocess.DEVNULL).stdout
    except (OSError, subprocess.TimeoutExpired):
        return None
    res = {}
    for ln in out.splitlines():
        p = [x.strip() for x in ln.split(",")]
        if len(p) >= 3 and p[0].isdigit() and p[1].isdigit():
            res[int(p[0])] = {"util": int(p[1]), "bus": p[2]}
    return res or None


def apps_by_pid():
    try:
        out = subprocess.run(["nvidia-smi", "--query-compute-apps=pid,gpu_bus_id", "--format=csv,noheader"], capture_output=True, text=True,
                             timeout=20, stdin=subprocess.DEVNULL).stdout
    except (OSError, subprocess.TimeoutExpired):
        return {}
    res = {}
    for ln in out.splitlines():
        p = [x.strip() for x in ln.split(",")]
        if len(p) == 2 and p[0].isdigit():
            res[int(p[0])] = p[1]
    return res


def lease(now):
    """(has_flag, lease_until or None, stop_mtime or None)"""
    stop = os.path.exists(f"{FILLER}/STOP")
    until = None
    txt = read(f"{FILLER}/STOP.until").split()
    if txt:
        t = txt[0]
        try:
            until = float(t) if re.fullmatch(r"\d+(\.\d+)?", t) else datetime.datetime.fromisoformat(t.replace("Z", "+00:00")).timestamp()
        except ValueError:
            until = None
    mt = None
    try:
        mt = os.stat(f"{FILLER}/STOP").st_mtime
    except OSError:
        pass
    return stop, until, mt


def sample(now=None, plist=None, util=None, apps=None, cores_text=None, affinity=None, kill=os.kill, prev_events=None):
    now = now if now is not None else time.time()
    plist = plist if plist is not None else procs()
    cores = parse_cores(cores_text if cores_text is not None else read(CORES))
    util = util if util is not None else gpu_util()
    alarms = []
    new, dead = kill_overwide_ninja(plist, cores["build_jobs"], now, kill)
    events = ((prev_events if prev_events is not None else previous_events()) + new)[-50:]
    for ev in new:
        sys.stderr.write("box-qc: " + ev + "\n")
    width, seen = ninja_width([(p, a) for p, a in plist if p not in dead])
    if cores["build_jobs"] and width > cores["build_jobs"]:
        alarms.append(f"ninja -j sum {width} > BUILD_JOBS {cores['build_jobs']} ({', '.join(seen)})")
    bus = apps if apps is not None else apps_by_pid()
    bus_to_gpu = {v["bus"].lower(): k for k, v in (util or {}).items()}
    pins, per_gpu = [], {}
    for pid, argv in plist:
        if not argv[0].endswith("/mc2"):
            continue
        try:
            aff = affinity(pid) if affinity else os.sched_getaffinity(pid)
        except (OSError, AttributeError):
            aff = None
        g = bus_to_gpu.get(bus.get(pid, "").lower())
        pins.append({"pid": pid, "gpu": g, "affinity": sorted(aff) if aff else None})
        if g is None:
            continue
        per_gpu[g] = per_gpu.get(g, 0) + 1
        allowed = cores["gpu_cpus"].get(g)
        if aff and allowed and not set(aff) <= (allowed | {c + SIBLING_OFFSET for c in allowed}):
            alarms.append(f"engine pid {pid} (GPU {g}) affinity {sorted(aff)} outside GPU {g}'s cores {sorted(allowed)}")
    lane_gpus = [g for g in (util or {}) if g != cores["gate_gpu"]]
    if any(per_gpu.get(g, 0) >= 2 for g in lane_gpus) and any(per_gpu.get(g, 0) == 0 for g in lane_gpus):
        alarms.append(f"games per GPU {per_gpu}: one GPU has 2+ while another has 0")
    stop, until, mt = lease(now)
    valid = bool(until and until > now)
    if stop and not valid and mt is not None and now - mt >= STOP_NO_LEASE_S:
        alarms.append(f"filler STOP without a valid lease for {int((now - mt) / 60)} min")
    pc = read(f"{STATE_DIR}/pc-heartbeat")
    pc_age = int(now - float(pc)) if re.fullmatch(r"\d+(\.\d+)?", pc) else None
    if pc_age is None or pc_age > PC_HB_MAX_S:
        alarms.append(f"PC watchdog heartbeat {'missing' if pc_age is None else str(pc_age) + 's old'} (> {PC_HB_MAX_S}s)")
    if util is None:
        alarms.append("nvidia-smi gave no readings")
    return {"time": now, "gpus": {str(k): v["util"] for k, v in (util or {}).items()}, "ninja_j_sum": width, "build_jobs": cores["build_jobs"],
            "games_per_gpu": {str(k): v for k, v in per_gpu.items()}, "pins": pins,
            "filler": {"stopped": stop, "lease_until": until, "lease_valid": valid, "stop_mtime": mt}, "pc_heartbeat_age_s": pc_age, "alarms": alarms, "events": events}


def write(doc, d=None):
    d = d or STATE_DIR
    os.makedirs(d, exist_ok=True)
    tmp = f"{d}/qc.json.tmp"
    with open(tmp, "w") as f:
        json.dump(doc, f, indent=1)
    os.replace(tmp, f"{d}/qc.json")


def main(argv):
    if "--once" in argv:
        print(json.dumps(sample(), indent=1))
        return 0
    while True:
        try:
            write(sample())
        except Exception as ex:  # noqa: BLE001 - a bad sample must not stop the loop; the PC sees the stale file
            sys.stderr.write(f"box-qc: sample failed: {ex}\n")
        time.sleep(INTERVAL)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
