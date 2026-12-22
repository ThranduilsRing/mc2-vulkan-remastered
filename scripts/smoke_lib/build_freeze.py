# scripts/smoke_lib/build_freeze.py
"""BUILD FREEZE for XTX timing runs (owner 12-12 20:09: "we need a better way to temp pause things for timing runs").

Lane builds (cl.exe on the compile cores, below normal) still spill onto the game cores 0-3 and fail the quiet gate. While a timing run holds the
quiet lease it takes this freeze: every LANE-owned build process tree is suspended (psutil.suspend), the gate is sampled, the capture runs, and
everything is resumed. Bounds, so a freeze can never wedge a lane:

  * try/finally resume in the holder, a timer thread that resumes at the cap, and the record below;
  * HARD CAP: default 180 s, env MC2_BUILD_FREEZE_MAX_S, never more than 240 s;
  * the freeze record A:/Games/mc2-ops/state/build-freeze.json (pids + create times + deadline). ClaudeWatch resumes anything past its deadline on
    every pass (tools/ops/watchdog.py act_build_freeze_resume), also after a crash of the holder or a reboot (pid + create time must still match);
  * A:/Games/mc2-ops/state/FREEZE-REFUSED (or MC2_BUILD_FREEZE=0) disables freezing: callers then run as before;
  * one freeze at a time: a second timing job waits (bounded) for the record to clear instead of freezing again.

Only lane build tools are frozen: cl link lib ninja cmake clang* slangc glslang* dxc rc mt, and python running pytest, and only when the command line
or working directory is under a lane tree (A:/Games/mc2-slot*, A:/Games/mc2-wt-*, the scratch roots, wt-pool*). Never the owner's builds, the game, ClaudeWatch,
git, ssh, Claude/Codex sessions, system processes, merge windows, or this process and its ancestors.

  py -3 scripts/smoke_lib/build_freeze.py scan      # what a freeze would suspend now (nothing is suspended)
  py -3 scripts/smoke_lib/build_freeze.py status
  py -3 scripts/smoke_lib/build_freeze.py resume    # resume the recorded processes now
  py -3 scripts/smoke_lib/build_freeze.py load      # what is loading the game cores right now (report only)
"""
from __future__ import annotations

import json
import os
import sys
import threading
import time
import uuid
from contextlib import contextmanager
from pathlib import Path
from typing import Callable, Iterable, Optional

try:
    from .paths import OLD_SCRATCH_ROOTS, SCRATCH_ROOT
except ImportError:   # run as a script or loaded by path
    sys.path.append(str(Path(__file__).resolve().parents[1]))
    from smoke_lib.paths import OLD_SCRATCH_ROOTS, SCRATCH_ROOT

OPS = Path(os.environ.get("MC2_OPS_DIR") or "A:/Games/mc2-ops")  # drive-path: ok ops dir, same root as quiet_lease / host_lease
STATE = OPS / "state"
RECORD_ENV = "MC2_BUILD_FREEZE_PATH"        # tests only
REFUSED_ENV = "MC2_BUILD_FREEZE_REFUSED"    # tests only
W135_ENV = "MC2_BUILD_FREEZE_W135"          # tests only
DEFAULT_MAX_S = 180.0
ABS_MAX_S = 240.0
SWEEP_S = 2.0                               # re-scan while frozen: a live parent may start a new compiler

BUILD_NAMES = {"cl.exe", "link.exe", "lib.exe", "ninja.exe", "cmake.exe", "slangc.exe", "dxc.exe", "rc.exe", "mt.exe", "glslangvalidator.exe", "msbuild.exe", "tracker.exe"}
BUILD_PREFIXES = ("clang", "glslang")
#: never frozen, whatever their command line says (also stops the descendant walk)
PROTECTED_PREFIXES = ("claudewatch", "git", "ssh", "scp", "claude", "codex", "mc2", "msmpeng", "mpdefender", "system", "svchost", "explorer",
                      "conhost", "csrss", "wininit", "services", "lsass", "winlogon", "dwm", "tracy", "radeon", "rgp", "node", "tailscale")
#: lowercase path fragments of lane trees
LANE_MARKERS = ("a:/games/mc2-slot", "a:/games/mc2-wt-", SCRATCH_ROOT.lower(), *(r.lower() for r in OLD_SCRATCH_ROOTS), "/wt-pool", "/mc2-wt-pool")
#: command lines of timing tools themselves (a pytest run of them is still left alone)
SELF_TOOLS = ("profile_4k", "timing_ab", "build_freeze", "quiet_lease", "claudewatch")


def record_path() -> Path:
    return Path(os.environ.get(RECORD_ENV) or STATE / "build-freeze.json")


def refused_path() -> Path:
    return Path(os.environ.get(REFUSED_ENV) or STATE / "FREEZE-REFUSED")


def w135_path() -> Path:
    return Path(os.environ.get(W135_ENV) or OPS / "W135-queue.txt")


def max_s(value: Optional[float] = None) -> float:
    v = value if value is not None else float(os.environ.get("MC2_BUILD_FREEZE_MAX_S") or DEFAULT_MAX_S)
    return max(1.0, min(float(v), ABS_MAX_S))


def disabled_reason() -> Optional[str]:
    if os.environ.get("MC2_BUILD_FREEZE", "1").strip() in ("0", "off", "false"):
        return "MC2_BUILD_FREEZE=0"
    if refused_path().exists():
        return f"{refused_path()} exists (FREEZE-REFUSED)"
    if sys.platform != "win32" and not os.environ.get(RECORD_ENV):
        return "not a Windows host"
    return None


# ------------------------------------------------------------------------------------------------ classification (pure)
def _norm(s: str) -> str:
    return (s or "").replace("\\", "/").lower()


def is_protected(name: str) -> bool:
    n = _norm(name)
    return n.startswith(PROTECTED_PREFIXES)


def is_build_tool(name: str, cmdline: str) -> bool:
    n, c = _norm(name), _norm(cmdline)
    if n in BUILD_NAMES or (n.endswith(".exe") and n.startswith(BUILD_PREFIXES)):
        return True
    if n.startswith(("python", "py.exe", "pytest")) and "pytest" in c:
        return not any(t in c for t in SELF_TOOLS)
    return False


def in_lane_tree(cmdline: str, cwd: str, exe: str = "") -> bool:
    blob = " ".join((_norm(cmdline), _norm(cwd), _norm(exe)))
    return any(m in blob for m in LANE_MARKERS)


def is_lane_build_root(name: str, cmdline: str, cwd: str, exe: str = "") -> bool:
    return not is_protected(name) and is_build_tool(name, cmdline) and in_lane_tree(cmdline, cwd, exe)


# ------------------------------------------------------------------------------------------------ process access
class Proc:
    """One process as seen by a scan. `handle` is the psutil.Process (or a fake with suspend/resume)."""
    def __init__(self, pid, ppid, name, cmdline, cwd, created, handle=None):
        self.pid, self.ppid, self.name, self.cmdline, self.cwd, self.created, self.handle = pid, ppid, name or "", cmdline or "", cwd or "", created, handle


def _ppid_snapshot():
    """pid->ppid for every process in ONE snapshot. On Windows psutil's Process.ppid() rebuilds a full
    Toolhelp snapshot per call (~34-55 s for ~950 procs); ppid_map() is that same snapshot, taken once."""
    try:
        from psutil import _pswindows
        return _pswindows.ppid_map()
    except Exception:  # noqa: BLE001 non-Windows or psutil internals moved
        return None


def list_procs() -> list[Proc]:
    import psutil
    out = []
    ppids = _ppid_snapshot()
    attrs = ["pid", "name", "cmdline", "create_time"] + ([] if ppids is not None else ["ppid"])
    for p in psutil.process_iter(attrs):
        try:
            info = p.info
            try:
                cwd = p.cwd()
            except Exception:  # noqa: BLE001
                cwd = ""
            ppid = ppids.get(info["pid"]) if ppids is not None else info["ppid"]
            if ppid is None:
                # Started after the snapshot (a merge's pytest child, Astra #63): ask this one process for its parent; when that fails
                # too the parent stays unknown (None) and select_targets leaves the process alone until a later consistent scan.
                try:
                    ppid = p.ppid()
                except Exception:  # noqa: BLE001
                    ppid = None
            out.append(Proc(info["pid"], ppid, info["name"], " ".join(info["cmdline"] or []), cwd, info["create_time"], p))
        except Exception:  # noqa: BLE001 NoSuchProcess / AccessDenied
            continue
    return out


def _ancestors(procs: dict[int, Proc], pid: int) -> set[int]:
    seen = set()
    while pid in procs and pid not in seen:
        seen.add(pid)
        pid = procs[pid].ppid
    return seen


def _is_merge_driver(proc: Proc) -> bool:
    if not _norm(proc.name).startswith(("python", "py.exe")):
        return False
    args = _norm(proc.cmdline).split()
    return "--window" in args and any(arg.strip('"').rsplit("/", 1)[-1] == "merge_run.py" for arg in args[1:])


def select_targets(procs: Iterable[Proc], me: Optional[int] = None, *, protect_merges: bool = False) -> list[Proc]:
    """Lane build roots and their unprotected descendants, excluding this process tree and its ancestors."""
    by_pid = {p.pid: p for p in procs}
    me = os.getpid() if me is None else me
    skip = _ancestors(by_pid, me)
    children: dict[int, list[Proc]] = {}
    for p in by_pid.values():
        children.setdefault(p.ppid, []).append(p)
    # Merge contracts use the same slot paths as lane pytest. A timing freeze must
    # spare the merge tree so its wall-clock watchdogs can keep running.
    protected_roots = {p.pid for p in by_pid.values() if _is_merge_driver(p)} if protect_merges else set()
    skip.update(protected_roots)
    stack, descendants = [me, *protected_roots], set()
    while stack:
        for c in children.get(stack.pop(), []):
            if c.pid not in descendants:
                descendants.add(c.pid)
                stack.append(c.pid)
    skip |= descendants
    chosen: dict[int, Proc] = {}
    for p in by_pid.values():
        if p.pid in skip or p.pid in chosen or p.ppid is None or not is_lane_build_root(p.name, p.cmdline, p.cwd):
            continue
        stack = [p]
        while stack:
            q = stack.pop()
            if q.pid in chosen or q.pid in skip or q.ppid is None or is_protected(q.name) or q.pid <= 4:
                continue
            chosen[q.pid] = q
            stack.extend(children.get(q.pid, []))
    return sorted(chosen.values(), key=lambda q: q.pid)


# ------------------------------------------------------------------------------------------------ record
def _write_record(rec: dict) -> None:
    p = record_path()
    p.parent.mkdir(parents=True, exist_ok=True)
    tmp = p.with_suffix(f".{os.getpid()}.tmp")
    tmp.write_text(json.dumps(rec, indent=1), encoding="utf-8")
    os.replace(tmp, p)


def read_record() -> Optional[dict]:
    try:
        rec = json.loads(record_path().read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    return rec if isinstance(rec, dict) else None


def _pid_matches(pid: int, created: Optional[float]):
    """psutil.Process when pid is alive and still the process we recorded (create time within 2 s), else None."""
    try:
        import psutil
        p = psutil.Process(pid)
        if created is not None and abs(p.create_time() - float(created)) > 2.0:
            return None
        return p
    except Exception:  # noqa: BLE001
        return None


def _gone(ex: BaseException) -> bool:
    """True when a resume failed because the process no longer exists (nothing is left suspended)."""
    try:
        import psutil
        return isinstance(ex, psutil.NoSuchProcess)
    except ImportError:
        return False


def resume_entries(rec: dict, *, finder: Optional[Callable] = None) -> tuple[int, list]:
    """Resume every recorded process that is still the same process. -> (resumed, entries whose live process could not be resumed).
    Never raises. A process that is gone or replaced is done; a failed resume of a live one stays for a retry (Astra #64)."""
    finder = finder or _pid_matches
    n, failed = 0, []
    for e in rec.get("procs", []):
        try:
            p = finder(int(e["pid"]), e.get("created"))
        except Exception:  # noqa: BLE001 malformed entry: nothing can be resumed from it
            continue
        if p is None:
            continue
        try:
            p.resume()
            n += 1
        except Exception as ex:  # noqa: BLE001
            if not _gone(ex):
                failed.append(e)
    return n, failed


def resume_record(rec: dict, *, finder: Optional[Callable] = None) -> int:
    """Resume every recorded process that is still the same process. -> how many were resumed. Never raises."""
    return resume_entries(rec, finder=finder)[0]


def _keep_unresumed(rec: dict, failed: list, now: float) -> None:
    """Rewrite the record to name only the processes still suspended, already past its deadline, so ClaudeWatch and the next
    resume_stale retry them instead of finding no record."""
    try:
        deadline = min(float(rec.get("deadline")), now)
    except (TypeError, ValueError):
        deadline = now
    _write_record(dict(rec, procs=failed, deadline=deadline))


def _holder_alive(rec: dict) -> bool:
    return _pid_matches(int(rec.get("owner_pid", 0) or 0), rec.get("owner_created")) is not None


def active_record(now: Optional[float] = None) -> Optional[dict]:
    """The live freeze record: unexpired and its holder still running."""
    now = time.time() if now is None else now
    rec = read_record()
    if not rec:
        return None
    try:
        return rec if now < float(rec["deadline"]) and _holder_alive(rec) else None
    except (KeyError, TypeError, ValueError):
        return None


def resume_stale(now: Optional[float] = None) -> Optional[str]:
    """Resume + clear a record that is past its deadline or whose holder is gone (crash, reboot). -> summary text or None. (ClaudeWatch has its own ctypes copy.)"""
    now = time.time() if now is None else now
    rec = read_record()
    if not rec or active_record(now):
        return None
    n, failed = resume_entries(rec)
    if failed:
        _keep_unresumed(rec, failed, now)
        return (f"resumed {n}/{len(rec.get('procs', []))} stale-frozen pids of '{rec.get('tag')}'; resume FAILED for pids "
                f"{[e.get('pid') for e in failed]}: record kept for a retry")
    try:
        record_path().unlink()
    except OSError:
        pass
    return f"resumed {n}/{len(rec.get('procs', []))} stale-frozen pids of '{rec.get('tag')}' (deadline passed or holder gone)"


# ------------------------------------------------------------------------------------------------ the freeze
class BuildFreeze:
    """Suspend lane build trees until stop(); one instance per freeze."""
    def __init__(self, tag: str, cap_s: float, *, lister: Callable[[], list] = list_procs, clock: Callable[[], float] = time.time,
                 log: Callable[[str], None] = print, sweep_s: float = SWEEP_S):
        self.tag, self.cap_s, self.lister, self.clock, self.log, self.sweep_s = tag, cap_s, lister, clock, log, sweep_s
        self.id = uuid.uuid4().hex
        self.t0 = clock()
        self.deadline = self.t0 + cap_s
        self.frozen: dict[int, Proc] = {}
        self.expired = False
        self._lock = threading.RLock()
        self._stop = threading.Event()
        self._thread: Optional[threading.Thread] = None
        self.resumed = 0
        self.unresumed: dict[int, Proc] = {}     # live processes whose resume failed: stop() retries them

    def _record(self, procs: Optional[dict] = None) -> dict:
        me = os.getpid()
        created = None
        try:
            import psutil
            created = psutil.Process(me).create_time()
        except Exception:  # noqa: BLE001
            pass
        return {"id": self.id, "tag": self.tag, "owner_pid": me, "owner_created": created, "started": self.t0, "deadline": self.deadline,
                "procs": [{"pid": q.pid, "created": q.created, "name": q.name} for q in (self.frozen if procs is None else procs).values()]}

    def sweep(self) -> int:
        """Suspend any not-yet-frozen lane build process (record first, then suspend). -> newly frozen count."""
        with self._lock:
            if self._stop.is_set() or self.clock() >= self.deadline:
                return 0
            new = [q for q in select_targets(self.lister(), protect_merges=True) if q.pid not in self.frozen]
            for q in new:
                self.frozen[q.pid] = q
            if new:
                _write_record(self._record())    # the record names them BEFORE any suspend, so a crash mid-way is still recoverable
            done = 0
            for q in new:
                try:
                    q.handle.suspend()
                    done += 1
                except Exception:  # noqa: BLE001 gone already or access denied: keep it recorded, resume tolerates it
                    pass
            return done

    def _timer(self):
        while not self._stop.wait(self.sweep_s):
            if self.clock() >= self.deadline:
                self.log(f"[build-freeze] cap {self.cap_s:.0f}s reached: resuming")
                self.expired = True
                self.stop()
                return
            try:
                self.sweep()
            except Exception as ex:  # noqa: BLE001
                self.log(f"[build-freeze] sweep failed: {ex}")

    def start(self) -> "BuildFreeze":
        _write_record(self._record())
        self.sweep()
        self._thread = threading.Thread(target=self._timer, name="build-freeze-timer", daemon=True)
        self._thread.start()
        return self

    def stop(self) -> bool:
        """Resume everything frozen. -> True when nothing is left suspended. A live process whose resume failed stays in the record
        (already past its deadline, so ClaudeWatch retries it) and a later stop() retries it here (Astra #64)."""
        with self._lock:
            first = not self._stop.is_set()
            if not first and not self.unresumed:
                return True
            self._stop.set()
            failed: dict[int, Proc] = {}
            for q in (self.frozen if first else self.unresumed).values():
                try:
                    q.handle.resume()
                    self.resumed += 1
                except Exception as ex:  # noqa: BLE001
                    if not _gone(ex):
                        failed[q.pid] = q
            self.unresumed = failed
            rec = read_record()
            if not rec or rec.get("id") == self.id:
                if failed:
                    _write_record(dict(self._record(failed), deadline=min(self.deadline, self.clock())))
                else:
                    try:
                        record_path().unlink()
                    except OSError:
                        pass
            if failed:
                self.log(f"[build-freeze] resume FAILED for pids {sorted(failed)}: kept in {record_path()} for a retry")
            if first:
                self.log_w135(self.clock() - self.t0)
            return not failed

    def log_w135(self, dur: float) -> None:
        line = (f"{time.strftime('%H:%M')} BUILD-FREEZE '{self.tag}' {dur:.0f}s cap {self.cap_s:.0f}s pids {len(self.frozen)} resumed {self.resumed}"
                f"{' CAP-HIT' if self.expired else ''}\n")
        try:
            with w135_path().open("ab") as f:
                f.write(line.encode("utf-8"))
        except OSError:
            pass
        self.log(line.strip())


@contextmanager
def build_freeze(tag: str, *, cap_s: Optional[float] = None, wait_s: float = 0.0, lister: Callable[[], list] = list_procs,
                 clock: Callable[[], float] = time.time, sleep: Callable[[float], None] = time.sleep, log: Callable[[str], None] = print):
    """Freeze lane builds for the body. Yields the BuildFreeze, or None when freezing is refused/disabled or another freeze held the record for
    longer than wait_s (a second timing job queues behind the first, it never freezes again at the same time)."""
    why = disabled_reason()
    if why:
        log(f"[build-freeze] disabled: {why}")
        yield None
        return
    cap = max_s(cap_s)
    t0 = clock()
    while active_record(clock()):
        if clock() - t0 >= wait_s:
            log("[build-freeze] another freeze is live; not freezing again")
            yield None
            return
        sleep(2.0)
    resume_stale(clock())
    left = read_record()
    if left and left.get("procs"):
        # A stale record whose processes could not all be resumed: freezing again would overwrite it and lose them.
        log(f"[build-freeze] {len(left['procs'])} pids of '{left.get('tag')}' are still suspended after a failed resume; not freezing")
        yield None
        return
    fz = BuildFreeze(tag, cap, lister=lister, clock=clock, log=log)
    try:
        fz.start()
        yield fz
    finally:
        fz.stop()


# ------------------------------------------------------------------------------------------------ what still loads the game cores
def loading_report(cores: list[int], *, window_s: float = 1.0, top: int = 6) -> str:
    """Report only: the processes using the most CPU over window_s, whether their affinity reaches the game cores, plus any lane build process whose
    affinity includes a game core (affinity not applied). Defender (MsMpEng) shows up here and is never touched."""
    import psutil
    gset = set(cores)
    ps = []
    for p in psutil.process_iter():
        try:
            p.cpu_percent(None)
            ps.append(p)
        except Exception:  # noqa: BLE001
            pass
    time.sleep(window_s)
    rows = []
    for p in ps:
        try:
            pct = p.cpu_percent(None)
            if pct < 3.0:
                continue
            try:
                aff = set(p.cpu_affinity())
            except Exception:  # noqa: BLE001
                aff = set()
            rows.append((pct, p.pid, p.name(), bool(aff & gset), p.nice() if hasattr(p, "nice") else None))
        except Exception:  # noqa: BLE001
            pass
    rows.sort(reverse=True)
    parts = [f"{n}[{pid}] {pct:.0f}% {'CAN-RUN-ON-GAME-CORES' if on else 'off game cores'}" for pct, pid, n, on, _ in rows[:top]]
    bad = []
    for q in select_targets(list_procs()):
        try:
            if q.handle is not None and is_build_tool(q.name, q.cmdline) and set(q.handle.cpu_affinity()) & gset:
                bad.append(f"{q.name}[{q.pid}]")
        except Exception:  # noqa: BLE001
            pass
    msg = "top CPU: " + ("; ".join(parts) if parts else "nothing above 3%")
    msg += f" | lane build procs with affinity reaching game cores {sorted(gset)}: " + (", ".join(bad[:10]) if bad else "none (affinity applied)")
    return msg


def main(argv=None) -> int:
    cmd = (argv if argv is not None else sys.argv[1:]) or ["status"]
    if cmd[0] == "scan":
        for q in select_targets(list_procs(), protect_merges=True):
            print(q.pid, q.name, q.cmdline[:140])
        return 0
    if cmd[0] == "status":
        rec = read_record()
        print(json.dumps(rec) if rec else "no freeze record", "| disabled:", disabled_reason())
        return 0
    if cmd[0] == "resume":
        rec = read_record()
        if rec:
            n, failed = resume_entries(rec)
            print(f"resumed {n}/{len(rec.get('procs', []))}")
            if failed:
                _keep_unresumed(rec, failed, time.time())
                print(f"resume FAILED for pids {[e.get('pid') for e in failed]}: record kept for a retry")
                return 1
            record_path().unlink(missing_ok=True)
        else:
            print("no freeze record")
        return 0
    if cmd[0] == "load":
        try:
            sys.path.insert(0, str(Path(__file__).resolve().parent))
            import host_lease
            cores = host_lease.game_cores()
        except Exception:  # noqa: BLE001
            cores = [0, 1, 2, 3]
        print(loading_report(cores))
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
