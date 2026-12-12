#!/usr/bin/env python3
"""box-qc: the box half of the QC watchdog (qc-combined-1210.md (a)). Runs under supervisord as program box-qc (/workspace/bin/box-qc).

Every 60 s it samples GPU use, the sum of every running `ninja -j`, game (engine) CPU pins, the filler STOP flag and its lease, and writes ONE json
document to /workspace/state/qc.json (atomic rename). The PC watchdog (claudewatch) reads it over ssh and alarms when it is more than 10 min old.
The PC writes /workspace/state/pc-heartbeat (epoch seconds) every 5 min; this process alarms (in qc.json "alarms") when that is more than 10 min old.
Reaps expired or DONE lane jobs and old unmanaged engines and builds. A live
lane lease protects its processes, including from the over-wide ninja check.
  box-qc [--once]        one sample, print it and exit
"""
import datetime, glob, json, os, re, signal, subprocess, sys, time, uuid
from collections import deque
from contextlib import contextmanager
from pathlib import Path

BOX_DIR = Path(__file__).resolve().parent
sys.path[:0] = [str(BOX_DIR), str(BOX_DIR.parent.parent / "scripts")]
import console_child  # noqa: E402

def _cc_kw(redirected=False):
    """Console-child rule (scripts/console_child.py): no console window from a consoleless parent."""
    try:
        import os as _os, sys as _sys
        from pathlib import Path as _P
        for _d in [_P(__file__).resolve().parent, *_P(__file__).resolve().parents, _P("A:/Games/mc2-maintools")]:  # drive-path: ok PC-only maintools fallback
            if (_d / "scripts" / "console_child.py").is_file():
                _sys.path.insert(0, str(_d / "scripts")); break
        import console_child
        return console_child.child_kwargs(redirected=redirected)
    except Exception:
        return {"creationflags": 0x08000000} if __import__("os").name == "nt" else {}


W = os.environ.get("MC2_BOX_W", "/workspace")
STATE_DIR = os.environ.get("MC2_BOX_QC_DIR", W + "/state")
FILLER = os.environ.get("MC2_BOX_FILLER", W + "/filler")
CORES = os.environ.get("MC2_BOX_CORES", W + "/locks/cores.env")
PROC = os.environ.get("MC2_BOX_PROC", "/proc")
INTERVAL = 60
PC_HB_MAX_S = 600
STOP_NO_LEASE_S = 900
SIBLING_OFFSET = 32
LANE_LEASE_S = 45 * 60
ORPHAN_AGE_S = 10 * 60
LANE_NAME = re.compile(r"[A-Za-z0-9_-][A-Za-z0-9_.-]*")
TAG_NAMES = {b"MC2_BOX_LANE", b"MC2_BOX_JOB_ID", b"MC2_BOX_LEASE_ID"}


@contextmanager
def lane_lock():
    import fcntl

    directory = Path(W) / "locks" / "lanes"
    directory.mkdir(parents=True, exist_ok=True)
    with (directory / ".lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        yield directory


def lane_lease(directory, lane):
    if not lane or not LANE_NAME.fullmatch(lane):
        return {}
    try:
        doc = json.loads(read(directory / f"{lane}.until"))
        if isinstance(doc["until"], (int, float)) and isinstance(doc["renewed"], (int, float)) and isinstance(doc["id"], str):
            return doc
    except (ValueError, KeyError, TypeError):
        pass
    return {}


def set_lane_lease(directory, lane, now, seconds=LANE_LEASE_S, done=False):
    if not LANE_NAME.fullmatch(lane):
        raise ValueError("invalid lane name")
    old = lane_lease(directory, lane)
    generation = old.get("id") if not old.get("done") else None
    doc = {"id": generation or uuid.uuid4().hex,
           "renewed": now, "until": now if done else now + seconds, "done": done}
    path = directory / f"{lane}.until"
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(doc) + "\n")
    tmp.replace(path)
    return doc


def proc_fields(proc, pid):
    try:
        return read(f"{proc}/{pid}/stat").rsplit(")", 1)[1].split()
    except IndexError:
        return []


def job_tag(proc, pid):
    try:
        raw = Path(proc, str(pid), "environ").read_bytes()
    except OSError:
        return ()
    tags = {}
    for entry in raw.split(b"\0"):
        key, _, value = entry.partition(b"=")
        if key in TAG_NAMES:
            tags[key] = value.decode("ascii", errors="replace")
    lane, job, generation = (tags.get(key, "") for key in
                             (b"MC2_BOX_LANE", b"MC2_BOX_JOB_ID", b"MC2_BOX_LEASE_ID"))
    if LANE_NAME.fullmatch(lane) and re.fullmatch(r"[0-9a-f]{32}", job) and re.fullmatch(r"[0-9a-f]{32}", generation):
        return lane, job, generation
    return ()


def process_owners(plist, proc=PROC):
    """Collect session and ancestry even when a subprocess replaced its environment."""
    stats = {}
    tags = {}
    for pid, _ in plist:
        fields = proc_fields(proc, pid)
        if len(fields) >= 20 and fields[0] != "Z":
            stats[pid] = (int(fields[1]), int(fields[3]), int(fields[19]))
            tag = job_tag(proc, pid)
            if tag:
                tags[pid] = tag
    sessions = {stats[pid][1]: tag for pid, tag in tags.items() if stats[pid][1] > 1}
    for pid, (_, session, _) in stats.items():
        if pid not in tags and session in sessions:
            tags[pid] = sessions[session]
    return stats, tags


def legacy_lane(proc, pid, argv):
    prefix = W + "/lanes/"
    try:
        cwd = os.readlink(f"{proc}/{pid}/cwd")
    except OSError:
        cwd = ""
    for path in (*argv, cwd):
        if path.startswith(prefix):
            lane = path[len(prefix):].split("/", 1)[0]
            if LANE_NAME.fullmatch(lane):
                return lane
    return None


def proc_details(plist, stats, tags, directory, now, proc):
    commands = dict(plist)
    leases = {}
    details = {}
    for pid in stats:
        chain, p = [], pid
        while p in stats and p not in chain:
            chain.append(p)
            p = stats[p][0]
        tag = next((tags[p] for p in chain if p in tags), ())
        lane = tag[0] if tag else None
        if not lane:
            for p in chain:
                lane = legacy_lane(proc, p, commands[p])
                if lane:
                    break
        if lane not in leases:
            leases[lane] = lane_lease(directory, lane)
        lease_doc = leases[lane]
        current = not tag or lease_doc.get("id") == tag[2]
        live = current and lease_doc.get("until", 0) > now and not lease_doc.get("done")
        managed = not tag and not lease_doc and any(
            arg in {f"{FILLER}/worker.sh", f"{FILLER}/run_job.py"} or
            (arg.startswith(f"{W}/lanes/") and arg.endswith("/.job") and (Path(arg) / "lock").is_file() and
             not (Path(arg) / "rc").exists() and fresh_run_log(arg, now))
            for p in chain for arg in commands[p])
        details[pid] = {"pid": pid, "lane": lane, "job": tag[1] if tag else None,
                        "lease_age_s": max(0, int(now - lease_doc["renewed"])) if lease_doc else None,
                        "live": live, "managed": managed,
                        "done": bool(lease_doc.get("done") or not current)}
    return details


def fresh_run_log(job, now):
    try:
        return now - Path(job, "run.log").stat().st_mtime < 90 * 60
    except OSError:
        return False


def workload(argv):
    return os.path.basename(argv[0]).lower() in {"mc2", "mc2.exe", "ninja", "ninja.exe", "cl", "cl.exe"}


def signal_process(pid, start, proc):
    # Pin the process identity before signaling, even when /proc changes during
    # the scan. pidfd is supported by the box's Linux and Python runtimes.
    try:
        fd = os.pidfd_open(pid)
        try:
            fields = proc_fields(proc, pid)
            if len(fields) < 20 or int(fields[19]) != start or fields[0] == "Z":
                return False
            signal.pidfd_send_signal(fd, signal.SIGKILL)
            return True
        finally:
            os.close(fd)
    except ProcessLookupError:
        return False


def reap(directory, now=None, proc=None, plist=None, kill=None, build_jobs=None):
    """Run with lane_lock held. Return one event per successful signal."""
    now = time.time() if now is None else now
    proc = PROC if proc is None else proc
    plist = procs(proc) if plist is None else plist
    stats, tags = process_owners(plist, proc)
    details = proc_details(plist, stats, tags, directory, now, proc)
    uptime = read(f"{proc}/uptime").split()
    ticks = os.sysconf("SC_CLK_TCK") if uptime else None
    reasons = {}
    for pid, argv in plist:
        if pid not in details or details[pid]["live"]:
            continue
        detail = details[pid]
        old = uptime and float(uptime[0]) - stats[pid][2] / ticks >= ORPHAN_AGE_S
        if detail["job"]:
            reasons[pid] = "DONE" if detail["done"] else "lease expired"
        elif build_jobs and not detail["managed"] and os.path.basename(argv[0]) == "ninja" and ninja_j(argv) > build_jobs:
            for child in [pid, *descendants(pid, plist, proc)]:
                if child in details and not (details[child]["live"] or details[child]["managed"]):
                    reasons.setdefault(child, f"ninja {pid} exceeds BUILD_JOBS")
        elif old and workload(argv) and not detail["managed"]:
            reasons[pid] = "unleased orphan"
    events = []
    if not reasons:
        return events
    Path(STATE_DIR).mkdir(parents=True, exist_ok=True)
    with open(f"{STATE_DIR}/reaped.log", "a", buffering=1) as log:
        # Stop launchers first so they cannot replace the children in the snapshot.
        for pid in sorted(reasons, key=lambda p: (p != stats[p][1], p)):
            if not (kill or signal_process)(pid, stats[pid][2], proc):
                continue
            detail = details[pid]
            stamp = datetime.datetime.fromtimestamp(now, datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
            event = (f"{stamp} reaped pid={pid} lane={detail['lane'] or '-'} "
                     f"job={detail['job'] or '-'} reason={reasons[pid]}")
            print(event, file=log)
            events.append((pid, event))
    return events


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


def previous_sample():
    try:
        with open(f"{STATE_DIR}/qc.json") as f:
            return json.load(f)
    except (OSError, ValueError, AttributeError):
        return {}


def gpu_util():
    try:
        out = subprocess.run(["nvidia-smi", "--query-gpu=index,utilization.gpu,pci.bus_id", "--format=csv,noheader,nounits"],
                             capture_output=True, text=True, timeout=20, stdin=subprocess.DEVNULL, **_cc_kw(True)).stdout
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
                             timeout=20, stdin=subprocess.DEVNULL, **_cc_kw(True)).stdout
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


def granted_merge(gate_gpu):
    locks = Path(W) / "locks"
    for ticket in (locks / "build.queue").glob("0*.merge"):
        pid = read(ticket)
        if pid.isdigit() and proc_fields(PROC, pid)[:1] not in ([], ["Z"]):
            return True
    for owner in locks.glob(f"gpu{gate_gpu}*.owner"):
        if not re.fullmatch(rf"gpu{gate_gpu}(?:\.s\d+)?\.owner", owner.name):
            continue
        fields = read(owner).split()
        if fields and fields[0].isdigit() and (locks / f"merge.{fields[0]}").exists():
            if proc_fields(PROC, fields[0])[:1] not in ([], ["Z"]):
                return True
    return False


def idle_start(now, util, cores, stop, valid, previous):
    filler_gpus = cores["gpu_cpus"].keys() - {cores["gate_gpu"]}
    if not filler_gpus or stop and valid or granted_merge(cores["gate_gpu"]):
        return None
    if not all(g in (util or {}) and util[g]["util"] < 5 for g in filler_gpus):
        return None
    since = previous.get("idle_since")
    last = previous.get("time")
    if since is not None and last is not None and since <= last <= now <= last + INTERVAL * 2:
        return since
    return now


def sample(now=None, plist=None, util=None, apps=None, cores_text=None, affinity=None, dead=(), previous=None):
    now = now if now is not None else time.time()
    plist = plist if plist is not None else procs()
    cores = parse_cores(cores_text if cores_text is not None else read(CORES))
    util = util if util is not None else gpu_util()
    alarms = []
    previous = previous_sample() if previous is None else previous
    try:
        with open(f"{STATE_DIR}/reaped.log") as log:
            events = [line.rstrip() for line in deque(log, maxlen=max(50, len(dead)))]
    except FileNotFoundError:
        events = []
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
    idle_since = idle_start(now, util, cores, stop, valid, previous)
    if idle_since is not None and now - idle_since >= 600:
        alarms.insert(0, "box idle")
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
            "filler": {"stopped": stop, "lease_until": until, "lease_valid": valid, "stop_mtime": mt}, "pc_heartbeat_age_s": pc_age,
            "idle_since": idle_since, "alarms": alarms, "events": events}


def write(doc, d=None):
    d = d or STATE_DIR
    os.makedirs(d, exist_ok=True)
    tmp = f"{d}/qc.json.tmp"
    with open(tmp, "w") as f:
        json.dump(doc, f, indent=1)
    os.replace(tmp, f"{d}/qc.json")


def reap_once():
    with lane_lock() as directory:
        return reap(directory, build_jobs=parse_cores(read(CORES))["build_jobs"])


def tick():
    events = reap_once()
    return sample(dead={pid for pid, _ in events})


def job_command(action, args):
    with lane_lock() as directory:
        now = time.time()
        if action == "done":
            set_lane_lease(directory, args[0], now, done=True)
        elif action == "renew":
            owner = json.loads(Path(args[0], "lane.json").read_text())
            current = lane_lease(directory, owner["lane"])
            if not current.get("done") and current.get("id") == owner["id"]:
                set_lane_lease(directory, owner["lane"], now)
        else:
            lane, job, jobdir, *command = args
            metadata = Path(jobdir, "lane.json")
            if metadata.exists():
                prior = json.loads(metadata.read_text())
                current = lane_lease(directory, lane)
                if current.get("done") or current.get("id") != prior["id"]:
                    return 0
            owner = set_lane_lease(directory, lane, now)
            metadata.write_text(json.dumps({"lane": lane, "id": owner["id"]}))
            env = dict(os.environ, MC2_BOX_LANE=lane, MC2_BOX_JOB_ID=job, MC2_BOX_LEASE_ID=owner["id"])
            console_child.run_console(subprocess.Popen, ["bash", *command], env=env, start_new_session=True)
    return 0


def main(argv):
    if argv and argv[0] in {"done", "renew", "start"}:
        return job_command(argv[0], argv[1:])
    if "--once" in argv:
        print(json.dumps(tick(), indent=1))
        return 0
    while True:
        try:
            write(tick())
        except Exception as ex:  # noqa: BLE001 - a bad sample must not stop the loop; the PC sees the stale file
            sys.stderr.write(f"box-qc: sample failed: {ex}\n")
        time.sleep(INTERVAL)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
