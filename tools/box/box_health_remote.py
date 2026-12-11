#!/usr/bin/env python3
"""Box health as one JSON document (deployed as /workspace/bin/box-health; PC side: py -3 tools/box_health.py).

usage: box-health [--floor-gb 15] [--rows 12]     exit 0 = healthy, 1 = at least one problem (the JSON says which)
  gpus        per GPU: util, memory, lock holder pid + alive, the row it runs, compute processes
  filler      STOP flag, current/mirror sha, per-worker alive + script version, results/failures at the current sha
  supervisor  heartbeat age, restarts, backoff, gate GPU guard state, the problems of its last tick
  disk        free GB vs the floor, diskwatch state, lane dir sizes, ccache size/max
  cpu         nproc, the cgroup quota (cpu.max), load and load / quota, throttling
  toolchain   clang-20 / cmake / ninja / driver versions, VVL dir
  rows        the last N box_run rows (lane, sha, row, rc) and the latest filler results and failures
Process ownership diagnostics report lane, job and lease metadata.
"""
import argparse, glob, hashlib, json, os, re, subprocess, sys, time

sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
import box_supervisor as sup   # noqa: E402
import box_qc as qc            # noqa: E402
import console_child           # noqa: E402  (box_supervisor put the release on sys.path)
import status                  # noqa: E402  (box_supervisor put filler/ on sys.path)

CGROUP = os.environ.get("MC2_BOX_CGROUP", "/sys/fs/cgroup")
VVL_DIR = sup.W + "/toolchains/vvl-1.4.350.0"
HEARTBEAT_MAX_S = 120
WARN_FREE_GB = 30
SYSFS = os.environ.get("MC2_BOX_SYSFS", "/sys")
PSI = os.environ.get("MC2_BOX_PSI", "")   # "" = the container's own cgroup cpu.pressure (falls back to the host-wide /proc/pressure/cpu when the cgroup has none)
HOST_PSI = "/proc/pressure/cpu"
PSI_PROBLEM = 25.0               # CPU pressure "some" avg60 (%) above which the box is over its quota
THROTTLE_PROBLEM = 0.02          # share of cgroup periods throttled over the last ~10 min above which the box is over its quota
TREND_WINDOW_S = 600
ORPHAN_STALE_S = 3600 + 1800     # a detached job is an orphan only after its run.log was quiet for the longest row timeout (lint, 3600 s) plus 30 min
STARVE_UTIL_PCT = 20             # lane GPUs (every GPU but the gate GPU) averaging below this while lane rows wait for a GPU or a build = the box is not being used
SHIM_LOG = os.environ.get("MC2_NINJA_SHIM_LOG", sup.W + "/logs/ninja-shim.log")
CORRECTED_WINDOW_S = 3600
INFRA_CPUS = 2.5                 # sshd, supervisord + the vast services, box-supervisor, xvfb, python harnesses, checkpoint tar (box-reset plan section 2)


def parse_cpus(spec):
    """'8-31,40-63' -> {8..31, 40..63}; junk parts are skipped"""
    out = set()
    for part in "".join(str(spec or "").split()).split(","):
        lo, _, hi = part.partition("-")
        if lo.isdigit() and (not hi or hi.isdigit()):
            out.update(range(int(lo), int(hi or lo) + 1))
    return out


def cores_env_map(txt):
    """key -> value of the non-comment KEY=VALUE lines of a cores.env"""
    env = {}
    for ln in txt.splitlines():
        if "=" in ln and not ln.lstrip().startswith("#"):
            k, v = (x.strip().strip('"') for x in ln.split("=", 1))
            env[k] = v
    return env


def thread_siblings(cpu, offset):
    """The SMT threads of cpu's physical core: the kernel's thread_siblings_list when readable (the truth), else cpu and cpu+offset. -> (set, from_sysfs)"""
    got = parse_cpus(read(f"{SYSFS}/devices/system/cpu/cpu{cpu}/topology/thread_siblings_list"))
    return (got, True) if got else ({cpu, cpu + offset} if offset else {cpu}, False)


def sh(cmd, timeout=10):
    try:
        r = console_child.run_console(subprocess.run, cmd, capture_output=True, text=True, timeout=timeout)
        return r.returncode, r.stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        return -1, ""


def read(path, default=""):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return default


def read_json(path):
    try:
        with open(path) as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def gpus(now, problems):
    rc, out = sh(["nvidia-smi", "--query-gpu=index,pci.bus_id,utilization.gpu,memory.used,memory.total", "--format=csv,noheader,nounits"], 20)
    if rc != 0:
        problems.append("nvidia-smi failed")
        return []
    _, apps = sup.nvidia_query()
    holders = status.lock_holders()
    res = []
    for ln in out.splitlines():
        p = [x.strip() for x in ln.split(",")]
        if len(p) < 5 or not p[0].isdigit():
            continue
        n, bus = int(p[0]), p[1].upper()
        e = {"index": n, "bus": bus, "util_pct": int(p[2]) if p[2].isdigit() else None,
             "mem_mb": int(p[3]) if p[3].isdigit() else None, "mem_total_mb": int(p[4]) if p[4].isdigit() else None}
        e.update(status.gpu_entry(n, now, set(holders)))
        e["procs"] = [{"pid": pid, "name": name, "mem_mb": mem} for b, pid, name, mem in (apps or []) if b == bus]
        for nm in status.owner_names(n):
            own = f"{sup.LOCKS}/{nm}.owner"
            if os.path.exists(own) and not sup.alive(sup.read_pidfile(own)):
                try:
                    age = now - os.stat(own).st_mtime
                except OSError:
                    age = 0
                if age > HEARTBEAT_MAX_S:
                    problems.append(f"{nm}.owner names a dead pid for {int(age)}s (supervisor not reaping?)")
        if e.get("idle_waiter_s") and e["idle_waiter_s"] > 60:
            problems.append(f"gpu{n}: a lane has waited {e['idle_waiter_s']}s while a slot was free ({e['held']}/{e['k']} held)")
        res.append(e)
    want = sup.gpu_count()   # the one core map (locks/cores.env GPU<n>_CPUS), not a hardcoded count
    if want and len(res) < want:
        problems.append(f"nvidia-smi sees {len(res)} GPUs (configured {want})")
    return res


def filler_lease_problems(F, stopped, sha, problems, now=None):
    """The filler's pause is a lease and its install must exist. WHY: 12-10 the filler sat STOPped 86 min with no lease, and its install was deleted
    ~49 min before anybody saw it. STOP.until = epoch seconds (written by stop.sh --until <minutes>)."""
    now = time.time() if now is None else now
    if stopped:
        until = read(f"{F}/STOP.until").strip()
        if not until.isdigit():
            problems.append("filler STOP present without a lease file /workspace/filler/STOP.until (epoch seconds): the filler may stay stopped forever")
        elif int(until) < now:
            problems.append(f"filler STOP lease expired {int(now) - int(until)}s ago (/workspace/filler/STOP.until): restart it (bash /workspace/filler/run.sh) or renew the lease")
    if not os.path.isdir(f"{F}/install"):
        problems.append("filler install missing (/workspace/filler/install): the filler cannot run; re-sync it (bash /workspace/filler/sync.sh)")
    if not sha:
        problems.append("filler current_sha missing (/workspace/filler/current_sha): no verified install to run")


def filler(problems):
    F = sup.FILLER
    stopped = os.path.exists(f"{F}/STOP")
    sha = read(f"{F}/current_sha")
    filler_lease_problems(F, stopped, sha, problems)
    rc, tip = sh(["git", "--git-dir", sup.MIRROR, "rev-parse", "-q", "--verify", sup.NIFTY + "^{commit}"])
    workers = {}
    for g in sup.filler_gpus():
        ok = sup.worker_alive(g)
        workers[str(g)] = {"alive": ok, "pid": sup.read_pidfile(f"{F}/worker{g}.pid"), "ver": read(f"{F}/worker{g}.ver"),
                           "active": os.path.exists(f"{F}/active.{g}")}
        if not ok and not stopped:
            problems.append(f"filler worker{g} not running")
    if stopped:   # a STOP flag is a lease (STOP.until = epoch seconds, written by whoever stops the filler), never an open-ended state
        until = read(f"{F}/STOP.until").strip()
        if not until.isdigit():
            problems.append("filler STOP present without a lease file /workspace/filler/STOP.until (epoch seconds): the filler may stay stopped forever")
        elif int(until) < time.time():
            problems.append(f"filler STOP lease expired {int(time.time()) - int(until)}s ago (/workspace/filler/STOP.until): restart it (bash /workspace/filler/run.sh) or renew the lease")
    rd = f"{F}/results/{sha}" if sha else ""
    return {"stopped": stopped, "current_sha": sha, "mirror_nifty": tip if rc == 0 else None, "behind_mirror": bool(rc == 0 and tip and tip != sha),
            "workers": workers, "results": len(glob.glob(f"{rd}/*.json")) if rd else 0,
            "failed": len(glob.glob(f"{rd}/failed/*.log")) if rd else 0}


def supervisor(now, problems):
    hb = read(sup.HEARTBEAT).split()
    age = int(now - int(hb[0])) if hb and hb[0].isdigit() else None
    pid = int(hb[1]) if len(hb) > 1 and hb[1].isdigit() else None
    if age is None or age > HEARTBEAT_MAX_S:
        problems.append("box-supervisor heartbeat " + ("missing" if age is None else f"{age}s old") + " (supervisorctl status box-supervisor)")
    st = read_json(sup.STATE) or {}
    for p in st.get("problems", []):   # gate GPU guard (fail closed when nvidia-smi fails), worker restart backoff
        problems.append(f"supervisor: {p}")
    recent = {k: len([t for t in v if now - t < 3600]) for k, v in (st.get("restarts") or {}).items()}
    return {"heartbeat_age_s": age, "pid": pid, "alive": sup.alive(pid), "workers": st.get("workers"), "restarts_1h": recent,
            "backoff": sorted((st.get("backoff") or {}).keys()), "gpu3": st.get("gpu3"), "gate_gpu": st.get("gate_gpu"), "intruders": st.get("intruders"),
            "autosync": st.get("autosync"), "reaped_last": st.get("reaped_last")}


def ccache():
    rc, out = sh(["ccache", "--print-stats"])
    size_kib = None
    for ln in out.splitlines() if rc == 0 else []:
        k, _, v = ln.partition("\t")
        if k == "cache_size_kibibyte" and v.strip().isdigit():
            size_kib = int(v)
    _, mx = sh(["ccache", "-k", "max_size"])
    return {"size_gb": round(size_kib / 2**20, 2) if size_kib is not None else None, "max": mx or None}


def max_gb(s):
    try:
        num, unit = s.split()
        return float(num) * {"KB": 1e-6, "MB": 1e-3, "GB": 1, "TB": 1e3, "KiB": 2**-20, "MiB": 2**-10, "GiB": 1, "TiB": 2**10}[unit]
    except (AttributeError, ValueError, KeyError):
        return None


DISKWATCH_STALE_S = 60


def disk(floor, problems, warnings):
    s = os.statvfs("/")
    free = round(s.f_bavail * s.f_frsize / 2**30, 1)
    used = round(100 * (1 - s.f_bavail / s.f_blocks), 1) if s.f_blocks else None
    dw = read_json(sup.W + "/diskwatch.status") or {}
    st = read_json(sup.STATE) or {}
    cc = ccache()
    if free < floor:
        problems.append(f"disk: {free} GB free < floor {floor} GB")
    elif free < WARN_FREE_GB:
        warnings.append(f"disk: {free} GB free (< {WARN_FREE_GB} GB headroom)")
    try:
        age = time.time() - os.stat(sup.W + "/diskwatch.status").st_mtime
    except OSError:
        age = None
    if dw and age is not None and age > DISKWATCH_STALE_S and used is not None:
        # a status file older than this is not evidence (diskwatch blocked in a cleanup, 2026-12-10): judge by the live df instead
        dw = dict(dw, state=("CRITICAL" if used >= 90 else "PRESSURE" if used >= 80 else "OK"), stale_s=int(age))
        warnings.append(f"diskwatch status stale {int(age)} s; using live df ({used}% used)")
        if used < 85:
            dw["paused"] = 0
    if dw.get("state") not in (None, "OK"):
        warnings.append(f"diskwatch state {dw.get('state')}")
    if dw.get("paused"):
        problems.append(f"diskwatch paused {dw['paused']} lane processes (disk CRITICAL)")
    mx = max_gb(cc["max"])
    if mx and cc["size_gb"] is not None and cc["size_gb"] > 0.95 * mx:
        warnings.append(f"ccache {cc['size_gb']} GB of {cc['max']} (full: evicting)")
    return {"free_gb": free, "used_pct": used, "floor_gb": floor, "headroom_gb": round(free - floor, 1), "diskwatch": dw,
            "lanes_gb": st.get("lanes_gb"), "ccache": cc}


def cores_check(problems, gpu_indices, nproc=None, path=None):
    """cores.env is the one map: every core range must exist (below nproc) and every GPU it names (GPU<n>_CPUS, GATE_GPU) must be listed by nvidia-smi."""
    nproc = nproc or os.cpu_count() or 0
    txt = read(path or f"{sup.LOCKS}/cores.env")
    have = set(gpu_indices)
    for ln in txt.splitlines():
        if "=" not in ln or ln.lstrip().startswith("#"):
            continue
        k, v = (x.strip().strip('"') for x in ln.split("=", 1))
        if k == "BUILD_CPUS" or (k.startswith("GPU") and k.endswith("_CPUS")):
            for part in v.split(","):
                hi = part.split("-")[-1]
                if hi.isdigit() and nproc and int(hi) >= nproc:
                    problems.append(f"cores.env {k}={v}: core {hi} does not exist (nproc {nproc})")
            if k != "BUILD_CPUS" and k[3:-5].isdigit() and int(k[3:-5]) not in have:
                problems.append(f"cores.env names GPU {k[3:-5]} ({k}) but nvidia-smi lists {sorted(have)}")
        elif k == "GATE_GPU" and v.isdigit() and int(v) not in have:
            problems.append(f"cores.env GATE_GPU={v} but nvidia-smi lists {sorted(have)}")
    env = cores_env_map(txt)
    game = {int(k[3:-5]): parse_cpus(v) for k, v in env.items() if k.startswith("GPU") and k.endswith("_CPUS") and k[3:-5].isdigit()}
    build = parse_cpus(env.get("BUILD_CPUS"))
    off = int(env["GAME_SIBLING_OFFSET"]) if env.get("GAME_SIBLING_OFFSET", "").isdigit() else 0
    for g in sorted(have - set(game)):
        problems.append(f"cores.env has no GPU{g}_CPUS for GPU {g} (nvidia-smi lists it): every GPU needs an explicit core set, there is no default")
    gs = sorted(game)
    for i, a in enumerate(gs):
        for b in gs[i + 1:]:
            if game[a] & game[b]:
                problems.append(f"cores.env GPU{a}_CPUS and GPU{b}_CPUS overlap on {sorted(game[a] & game[b])}")
    for g in gs:
        for c in sorted(game[g]):
            sibs, real = thread_siblings(c, off)
            if c in build:
                problems.append(f"cores.env: game core {c} (GPU {g}) is also in BUILD_CPUS")
            elif sibs & build:
                problems.append(f"cores.env: BUILD_CPUS contains {sorted(sibs & build)}, the SMT sibling of game core {c} (GPU {g}): a build shares the game's physical core")
            if real and off and c + off not in sibs:
                problems.append(f"cores.env GAME_SIBLING_OFFSET={off} but the SMT sibling of core {c} is {sorted(sibs - {c})}")


def _cores_env_int(key):
    """An integer key of locks/cores.env (0 when absent or unreadable)."""
    for ln in read(f"{sup.LOCKS}/cores.env").splitlines():
        k, _, v = ln.partition("=")
        if k.strip() == key and v.strip().strip('"').isdigit():
            return int(v.strip().strip('"'))
    return 0


def job_dir(cmdline):
    """The detached-job directory of a box_run job wrapper (`bash -c <JOB> box-job <jobdir> <out> bash <jobdir>/.box_lane_<lane>.sh ...`), else None."""
    m = re.search(r"\bbox-job (\S+)", cmdline)
    return m.group(1) if m else None


def real_orphan(cmdline, now):
    """A `.box_lane_` bash re-parented to init. A DETACHED job is started with `setsid -f`, so every healthy one has ppid 1: it is an orphan only when its job dir
    has no `rc` file AND its run.log was quiet longer than ORPHAN_STALE_S (box-reset plan R9; the PC side polling it cannot be seen from here, so the log is the proxy).
    A blocking run's script (not in a job dir) re-parented to init lost its ssh client: orphan."""
    jd = job_dir(cmdline)
    if jd is None:
        m = re.search(r"(\S*)/\.box_lane_\S*\.sh", cmdline)
        jd = m.group(1) if m and os.path.exists(f"{m.group(1)}/lock") else None
    if jd is None:
        return True
    if os.path.exists(f"{jd}/rc"):
        return False   # finished: the wrapper is only exiting
    try:
        return now - os.stat(f"{jd}/run.log").st_mtime > ORPHAN_STALE_S
    except OSError:
        return False   # no log yet: just launched


def build_queue(now, warnings):
    """The box-wide build semaphore (box_run's bq_acquire): tickets <ns>.<lane>.<pid> in locks/buildq, oldest first. Holders are the first
    `slots` live tickets; orphans are lane scripts (.box_lane_<lane>.sh) reparented to init: their ssh client is gone and nothing is waiting for them."""
    qdir = os.environ.get("MC2_BOX_BUILDQ", sup.LOCKS + "/build.queue")
    tickets = []
    for name in sorted(os.listdir(qdir)) if os.path.isdir(qdir) else []:
        pid = sup.read_pidfile(f"{qdir}/{name}")
        if not sup.alive(pid):
            continue
        try:
            age = int(now - os.stat(f"{qdir}/{name}").st_mtime)
        except OSError:
            age = 0
        tickets.append({"lane": name.split(".")[1] if name.count(".") >= 2 else name, "pid": pid, "age_s": age})
    slots = int(os.environ.get("MC2_BOX_BUILDS") or _cores_env_int("BUILDS") or 1)   # concurrent builds (box_run bq_acquire)
    holders, waiters = tickets[:slots], tickets[slots:]
    orphans = []
    for pid in sup.all_pids():
        cl = sup.cmdline(pid)
        if ".box_lane_" in cl and os.path.basename(cl.split(" ")[0]) == "bash" and sup.ppid(pid) == 1 and real_orphan(cl, now):
            orphans.append({"lane": cl.split(".box_lane_", 1)[1].split(".sh", 1)[0], "pid": pid})
    if len(waiters) and holders and holders[0]["age_s"] > 3600:
        warnings.append(f"build holder {holders[0]['lane']} has held the build slot {holders[0]['age_s'] // 60} min ({len(waiters)} waiting)")
    if orphans:
        warnings.append("orphan lane builds (client gone, still running): " + ", ".join(f"{o['lane']} pid {o['pid']}" for o in orphans))
    return {"slots": slots, "holders": holders, "waiters": waiters, "orphans": orphans}


def psi_some_avg60():
    """avg60 of the `some` line of /proc/pressure/cpu (percent of the last minute something waited for CPU), None when unreadable"""
    m = re.search(r"^some .*\bavg60=([0-9.]+)", read(psi_path()), re.M)
    return float(m.group(1)) if m else None


def psi_path():
    """/proc/pressure/cpu and os.getloadavg() are HOST-wide in this vast.ai container (12-10: other tenants held the host at load 40 / PSI 35 % while our cgroup used 1.4 CPUs and its
    cpu.pressure read 0, and every lane admission was refused as BOX_INFRA). The pressure that matters is the cgroup's own."""
    if PSI:
        return PSI
    return f"{CGROUP}/cpu.pressure" if read(f"{CGROUP}/cpu.pressure").strip() else HOST_PSI


def throttle_trend(now, periods, throttled, path):
    """Share of cgroup periods that were throttled over the last ~10 min (None until a sample at least 60 s old exists). Keeps its samples in a small json file."""
    hist = [h for h in (read_json(path) or []) if isinstance(h, list) and len(h) == 3 and now - h[0] <= TREND_WINDOW_S and h[0] <= now]
    old = hist[0] if hist and now - hist[0][0] >= 60 and periods > hist[0][1] else None
    try:
        with open(path, "w") as f:
            json.dump(hist + [[now, periods, throttled]], f)
    except OSError:
        pass
    return round((throttled - old[2]) / (periods - old[1]), 4) if old else None


def budget_check(problems, warnings, quota):
    """The CPU budget must fit the cgroup quota: BUILD_JOBS + games + CPU-row tokens + infra. A game is counted at 1.0 CPU (one physical core, measured typical) for the
    problem and at 1.25 (worst case, what box_run's bq_j reserves) for the warning. Sized from cpu.max, never from nproc (box-reset plan R3)."""
    env = cores_env_map(read(f"{sup.LOCKS}/cores.env"))
    jobs = int(env["BUILD_JOBS"]) if env.get("BUILD_JOBS", "").isdigit() else None
    if not quota or jobs is None:
        return
    games = int(env.get("GPU_SLOTS") or 1) * sup.gpu_count()
    rows = int(env["CPU_ROW_TOKENS"]) if env.get("CPU_ROW_TOKENS", "").isdigit() else 0
    typical, worst = jobs + games + rows + INFRA_CPUS, jobs + 1.25 * games + rows + INFRA_CPUS
    if typical > quota:
        problems.append(f"cores.env budget {typical:g} CPU (BUILD_JOBS {jobs} + {games} games + {rows} CPU-row tokens + {INFRA_CPUS:g} infra) > cgroup quota {quota} (size the map from cpu.max, not nproc)")
    elif worst > quota:
        warnings.append(f"cores.env worst-case budget {worst:g} CPU (games at 1.25) > cgroup quota {quota}")


def ninja_width(problems):
    """Sum of the -j of every running `ninja -C` must not exceed BUILD_JOBS (the old per-build -j30 x 2 ran 60 compiles on a 30 CPU quota)."""
    jobs = _cores_env_int("BUILD_JOBS")
    if not jobs:
        return None
    total, seen = 0, []
    for pid in sup.all_pids():
        argv = sup.cmdline(pid).split()
        if len(argv) < 3 or os.path.basename(argv[0]) != "ninja" or "-C" not in argv:
            continue
        m = re.search(r"(?:^| )-j\s*(\d+)", " ".join(argv))
        j = int(m.group(1)) if m else (os.cpu_count() or 1) + 2   # ninja's own default
        total += j
        seen.append(f"{pid}:-j{j}")
    if total > jobs:
        problems.append(f"running ninja -j sum {total} > BUILD_JOBS {jobs} ({', '.join(seen)})")
    return total


def _allowed(pid):
    for ln in read(f"{sup.PROC}/{pid}/status").splitlines():
        if ln.startswith("Cpus_allowed_list:"):
            return parse_cpus(ln.split(":", 1)[1])
    return set()


def supervisor_pinning(now=None):
    """True when the supervisor's 5 s game-pin loop is alive (it fixes a wrong game pin within seconds, so a mismatch is a correction in flight, not a fault)"""
    now = time.time() if now is None else now
    st = read_json(sup.STATE) or {}
    return now - max(float(st.get("pin_tick") or 0), float(st.get("tick") or 0)) < 20


def engine_affinity(problems, warnings, pinning=None):
    """Every game engine (mc2 under a live gpu<g>[.s<k>].owner) is pinned inside its own GPU's cores (+ siblings) and to at least one whole physical core (2 threads).
    Headless rows (no owner above them) run on BUILD_CPUS and are skipped. Box-reset plan R4/R7."""
    env = cores_env_map(read(f"{sup.LOCKS}/cores.env"))
    off = int(env["GAME_SIBLING_OFFSET"]) if env.get("GAME_SIBLING_OFFSET", "").isdigit() else 0
    owners = {}
    for f in glob.glob(f"{sup.LOCKS}/gpu*.owner"):
        m = re.match(r"gpu(\d+)(?:\.s\d+)?\.owner$", os.path.basename(f))
        pid = sup.read_pidfile(f)
        if m and sup.alive(pid):
            owners[pid] = int(m.group(1))
    bad = 0
    for pid in sup.all_pids():
        argv = sup.cmdline(pid).split()
        if not argv or os.path.basename(argv[0]) != "mc2":
            continue
        g = next((n for o, n in owners.items() if sup.descends(pid, o)), None)
        got = _allowed(pid)
        if g is None or not got or f"GPU{g}_CPUS" not in env:
            continue
        mine = parse_cpus(env[f"GPU{g}_CPUS"])
        mine |= {c + off for c in mine} if off else set()
        if not got <= mine:
            if supervisor_pinning() if pinning is None else pinning:
                warnings.append(f"engine pid {pid} (GPU {g}) affinity {sorted(got)} is outside GPU {g}'s cores {sorted(mine)}: box-supervisor re-pins it within 10 s")
            else:
                problems.append(f"engine pid {pid} (GPU {g}) affinity {sorted(got)} is not inside GPU {g}'s cores {sorted(mine)} (box-supervisor is not re-pinning)")
                bad += 1
        elif len(got) < 2:
            warnings.append(f"engine pid {pid} (GPU {g}) has {len(got)} thread: a game gets one whole physical core (2 threads)")
    return bad


def game_spread(gpu_docs, warnings):
    """Games spread over the GPUs: a lane GPU with 2+ games while another lane GPU has none is a warning (box-reset plan R5)."""
    gate = sup.gate_gpu()
    held = {e["index"]: sum(1 for s in e.get("slots", []) if s.get("locked") and not s.get("filler")) for e in gpu_docs if e.get("index") != gate}
    if held and max(held.values()) >= 2 and min(held.values()) == 0:
        warnings.append("games are packed: " + ", ".join(f"GPU{g}={n}" for g, n in sorted(held.items())) + " (a lane GPU has 2+ games while another has none)")
    return held


def cores_drift(warnings):
    """The installed locks/cores.env must equal the deployed release copy (the deploy links it; a hand-edited or stale regular file drifts, box-reset plan R12)."""
    def digest(p):
        try:
            with open(p, "rb") as f:
                return hashlib.sha256(f.read()).hexdigest()
        except OSError:
            return None
    a, b = digest(f"{sup.LOCKS}/cores.env"), digest(f"{sup.W}/mc2-box/current/cores.env")
    if a and b and a != b:
        warnings.append("locks/cores.env differs from the deployed release copy mc2-box/current/cores.env (re-run box_run --deploy-box)")
    return a == b


def cpu(warnings, problems=None, now=None, pressure=None):
    n = os.cpu_count() or 0
    mx = read(f"{CGROUP}/cpu.max").split()
    quota = round(int(mx[0]) / int(mx[1]), 1) if len(mx) == 2 and mx[0].isdigit() and mx[1].isdigit() else None
    load = [round(x, 1) for x in os.getloadavg()]
    stat = dict(ln.split() for ln in read(f"{CGROUP}/cpu.stat").splitlines() if len(ln.split()) == 2)
    lvq = round(load[0] / quota, 2) if quota else None
    pressure = warnings if pressure is None else pressure
    own_cgroup_psi = psi_path() == f"{CGROUP}/cpu.pressure"
    if lvq and lvq > 1:   # os.getloadavg() is host-wide: with a cgroup PSI to judge by it is only a warning, never a lane-admission problem
        (warnings if own_cgroup_psi else pressure).append(f"load {load[0]} > cpu quota {quota} (host-wide load average: " + ("other tenants may be the cause, our cgroup PSI decides)" if own_cgroup_psi else "runs are throttled; timings unreliable)"))
    psi = psi_some_avg60()
    share = None
    if problems is not None:
        if psi is not None and psi > PSI_PROBLEM:
            pressure.append(f"cpu pressure: some avg60 {psi:g}% > {PSI_PROBLEM:g}% (something waits for CPU about that much of the time)")
        if stat.get("nr_periods", "").isdigit() and stat.get("nr_throttled", "").isdigit():
            share = throttle_trend(time.time() if now is None else now, int(stat["nr_periods"]), int(stat["nr_throttled"]), sup.W + "/health-cpu-trend.json")
            if share is not None and share > THROTTLE_PROBLEM:
                pressure.append(f"cgroup throttling: {share * 100:.1f}% of periods throttled over the last 10 min (> {THROTTLE_PROBLEM * 100:g}%)")
        budget_check(problems, warnings, quota)
    return {"psi_some_avg60": psi, "throttled_share_10m": share, "nproc": n, "quota_cpus": quota, "load": load, "load_vs_nproc": round(load[0] / n, 2) if n else None, "load_vs_quota": lvq,
            "nr_throttled": int(stat["nr_throttled"]) if stat.get("nr_throttled", "").isdigit() else None}


def toolchain(problems):
    def first(cmd):
        rc, out = sh(cmd)
        return out.splitlines()[0] if rc == 0 and out else None
    t = {"clang": first(["clang-20", "--version"]), "cmake": first(["cmake", "--version"]), "ninja": first(["ninja", "--version"]),
         "driver": first(["nvidia-smi", "--query-gpu=driver_version", "--format=csv,noheader", "-i", "0"]),
         "vvl": os.path.basename(VVL_DIR) if os.path.isdir(VVL_DIR) else None,
         "box_release": os.path.basename(os.path.realpath(sup.W + "/mc2-box/current")) if os.path.islink(sup.W + "/mc2-box/current") else None}
    for k in ("clang", "cmake", "ninja", "vvl"):
        if not t[k]:
            problems.append(f"toolchain: {k} missing")
    return t


def rows(n):
    files = sorted(glob.glob(sup.W + "/lanes/*/out/*/rows.tsv"), key=lambda p: os.path.getmtime(p) if os.path.exists(p) else 0, reverse=True)
    out = []
    for p in files:
        parts = p.split("/")
        lane, sha = parts[-4], parts[-2]
        try:
            with open(p) as f:
                lines = [ln.rstrip("\n").split("\t") for ln in f if ln.strip()]
        except OSError:
            continue
        for r in reversed(lines):
            out.append({"lane": lane, "sha": sha[:8], "row": r[0][:120], "rc": r[1] if len(r) > 1 else None})
            if len(out) >= n:
                return out
    return out


def filler_rows(n):
    sha = read(sup.FILLER + "/current_sha")
    if not sha:
        return {}
    rd = f"{sup.FILLER}/results/{sha}"
    res = sorted(glob.glob(rd + "/*.json"), key=os.path.getmtime, reverse=True)[:n]
    bad = sorted(glob.glob(rd + "/failed/*.log"), key=os.path.getmtime, reverse=True)[:n]
    return {"ok": [os.path.basename(p)[:-5] for p in res], "failed": [os.path.basename(p)[:-4] for p in bad]}


def corrected(now, problems):
    """What the box fixed by itself, for any client version: game pins moved by box-supervisor and ninja builds clamped by the ninja shim (last hour).
    Reported as information (never a problem); a missing shim IS a problem: an old client's -j30 build would run unclamped."""
    st = read_json(sup.STATE) or {}
    pins = [f for f in st.get("pin_fixes", []) if now - f.get("t", 0) < CORRECTED_WINDOW_S]
    clamps = []
    for ln in read(SHIM_LOG).splitlines()[-200:]:
        m = re.match(r"(\S+) lane=(\S+) pid=\d+ asked=(\S+) j=(\d+) ticket=(\S+)", ln)
        if not m:
            continue
        try:
            t = time.mktime(time.strptime(m.group(1), "%Y-%m-%dT%H:%M:%SZ")) - time.timezone
        except ValueError:
            continue
        if now - t < CORRECTED_WINDOW_S:
            clamps.append({"lane": m.group(2), "asked_j": m.group(3), "ran_j": int(m.group(4)), "ticket": m.group(5)})
    shim = os.environ.get("MC2_NINJA_SHIM_PATH", "/usr/local/bin/ninja")
    shim_ok = os.path.isfile(shim) and "Box ninja shim" in read(shim)[:400]
    if not shim_ok:
        problems.append(f"ninja shim missing at {shim}: an old client's -j30 build would run unclamped (deploy: py -3 tools/box_run.py --deploy-box)")
    qc = read_json(os.environ.get("MC2_BOX_QC_JSON", sup.W + "/state/qc.json")) or {}
    ninja_kills = [e for e in qc.get("events", []) if isinstance(e, str) and
                   ("exceeds BUILD_JOBS" in e or "killed ninja" in e)]
    return {"game_pins": pins, "ninja_clamps": clamps, "ninja_shim": shim_ok, "ninja_kills": ninja_kills[-10:],
            "note": "corrected automatically, not problems"}


def starvation(gpu_docs, queued, problems):
    """Lane GPUs idle while lane rows wait for something = wasted box (owner: never idle). Gate GPU excluded."""
    gate = sup.gate_gpu()
    utils = [e["util_pct"] for e in gpu_docs if e.get("index") != gate and e.get("util_pct") is not None]
    if utils and queued > 0:
        avg = sum(utils) / len(utils)
        if avg < STARVE_UTIL_PCT:
            problems.append(f"GPUs {','.join(str(e['index']) for e in gpu_docs if e.get('index') != gate)} average {avg:.0f}% util (< {STARVE_UTIL_PCT}%) while {queued} lane row(s) are queued")
    return queued


def queued_lane_rows(now, bq):
    """lane rows waiting for a GPU (locks/queue tickets touched within 2 min) or a build (waiters in the build queue)"""
    n = 0
    for p in glob.glob(f"{sup.LOCKS}/queue/*"):
        try:
            if now - os.stat(p).st_mtime < 120:
                n += 1
        except OSError:
            pass
    return n + len(bq.get("waiters", []))


def build(floor=15.0, nrows=12, now=None, purpose="merge"):
    now = time.time() if now is None else now
    problems, warnings, pressure = [], [], []
    doc = {"time": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(now))}
    doc["gpus"] = gpus(now, problems)
    cores_check(problems, [g["index"] for g in doc["gpus"]])
    doc["filler"] = filler(problems)
    doc["supervisor"] = supervisor(now, problems)
    doc["disk"] = disk(floor, problems, warnings)
    doc["cpu"] = cpu(warnings, problems, now, pressure)
    doc["ninja_j_sum"] = ninja_width(problems)
    engine_affinity(problems, warnings)
    doc["corrected"] = corrected(now, problems)
    game_spread(doc["gpus"], warnings)
    cores_drift(warnings)
    doc["toolchain"] = toolchain(problems)
    doc["build_queue"] = build_queue(now, warnings)
    if doc["build_queue"]["orphans"]:
        problems.append("orphan lane builds (see build_queue.orphans)")
    doc["queued_lane_rows"] = starvation(doc["gpus"], queued_lane_rows(now, doc["build_queue"]), warnings)   # warning, not admission: build waiters keep GPUs idle by design, and refusing on it deadlocked admission (12-10)
    doc["rows"] = rows(nrows)
    doc["filler_rows"] = filler_rows(nrows)
    doc["pressure"] = pressure
    (problems if purpose == "lane" else warnings).extend(pressure)
    doc["problems"] = list(dict.fromkeys(problems))
    doc["warnings"] = warnings
    doc["ok"] = not doc["problems"]
    return doc


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--floor-gb", type=float, default=15.0, help="free-disk floor; below it the box is unhealthy (box_run's DISK_GUARD is 15)")
    ap.add_argument("--rows", type=int, default=12)
    ap.add_argument("--for", dest="purpose", choices=("merge", "lane"), default="merge")
    a = ap.parse_args(argv)
    doc = build(a.floor_gb, a.rows, purpose=a.purpose)
    if a.purpose == "merge" and not doc["ok"]:
        qc.reap_once()
        doc = build(a.floor_gb, a.rows, purpose=a.purpose)
        if not doc["ok"]:
            explain_processes(doc)
    print(json.dumps(doc, indent=1))
    return 0 if doc["ok"] else 1


def explain_processes(doc):
    now = time.time()
    with qc.lane_lock() as directory:
        plist = qc.procs(qc.PROC)
        stats, tags = qc.process_owners(plist, qc.PROC)
        details = qc.proc_details(plist, stats, tags, directory, now, qc.PROC)
    pids = {p["pid"] for g in doc["gpus"] for p in g["procs"]}
    pids.update(p["pid"] for key in ("holders", "orphans") for p in doc["build_queue"][key])
    pids.update(pid for pid, argv in plist if qc.workload(argv))
    doc["admission_processes"] = []
    for pid in sorted(pids):
        detail = details.get(pid, {"pid": pid, "lane": None, "lease_age_s": None})
        doc["admission_processes"].append(detail)
        age = detail["lease_age_s"]
        doc["problems"].append(f"pid {pid} lane={detail['lane'] or 'unknown'} "
                               f"lease_age={str(age) + 's' if age is not None else 'unknown'}")


if __name__ == "__main__":
    sys.exit(main())
