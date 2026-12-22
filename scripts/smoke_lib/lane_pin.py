# scripts/smoke_lib/lane_pin.py
"""Every LANE build process runs on the CPU_SPLIT compile cores (never game cores 0-3), from the moment it starts (owner 12-12 20:30), and the
merge window gets the CPU first (owner 12-21 22:41; at 22:46-22:58 it had 2.3 of 32 threads, lanes 6.8, helpers 6.1, all in one class):

  merge window: its builds, checks and games, and its v0.4 deploy;
  a check of main or of a push to main (merges are blocked until then) BELOW_NORMAL
  a game any lane starts, and the harness that drives it              BELOW_NORMAL (nofocus sets the game; host_lease holds the harness)
  lane builds and checks, the hourly board, review test runs, helper
  jobs under our scratch and repo folders                             IDLE
A process that holds a lock the merge may want is not idle while it holds it (console_child.hold_priority).

Two layers:
  * pin_self(): called first thing by the lane build entry points (lane_finish_check, build_variants, pc_run, box_run, deploy_payload, ninja_build).
    Sets this process's class + the compile mask when it runs in a lane tree; every child (cmake, ninja, MSBuild, Tracker, cl, link, pytest, bash)
    inherits both, so nothing is ever born on a game core.
  * repin(): the sweep for strays that were not launched through a pinned entry (a lane typing `cmake`/`ninja` by hand, a cache server, an old
    process, a helper's own script). ClaudeWatch runs `lane_pin.py repin` every pass (tools/ops/watchdog.py act_lane_repin).
Never touches the owner's builds, Defender, firefox, the game, git/ssh/claude/codex or system processes (build_freeze.PROTECTED_PREFIXES).
Off the PC (non-Windows) or under MC2_NO_CPU_PIN everything here is a no-op.

  py -3 scripts/smoke_lib/lane_pin.py scan     # what repin would change (changes nothing)
  py -3 scripts/smoke_lib/lane_pin.py repin    # apply
"""
from __future__ import annotations

import json
import os
import re
import sys
from pathlib import Path
from typing import Callable, Optional

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE.parent.parent / "tools"))
import console_child  # noqa: E402
from smoke_lib import build_freeze as bf  # noqa: E402
from smoke_lib.host_os import ENGINE_IMAGES  # noqa: E402

BELOW_NORMAL = 0x4000
IDLE = 0x40
MERGE_ENV = ("MC2_BOX_MERGE", "MC2_MERGE_PRIORITY")   # merge_run sets the first on every row; post_push the second on the v0.4 deploy


def enabled() -> bool:
    return os.name == "nt" and not os.environ.get("MC2_NO_CPU_PIN") and not os.environ.get("PYTEST_CURRENT_TEST")   # never pin the test runner


def masks() -> tuple[int, int]:
    """(compile mask, game mask) from CPU_SPLIT."""
    import lint_slots
    m = lint_slots.cpu_masks()
    return m["compile"], m["game0"] | m["game1"]


def _bits(mask: int) -> list[int]:
    return [i for i in range(mask.bit_length()) if mask >> i & 1]


#: our repo folders besides the lane trees. Not A:/Games/mc2-main or mc2-opengl-src: a build there is the owner's.
REPO_MARKERS = ("a:/games/mc2-maintools", "a:/games/mc2-orch-src", "a:/games/mc2-nightly")


def in_lane(*paths: str) -> bool:
    """A lane tree, the scratch root or one of our repo folders."""
    blob = bf._norm(" ".join(paths))
    return bf.in_lane_tree(blob, "") or any(m in blob for m in REPO_MARKERS)


CHECK = "check"   # MC2_MERGE_PRIORITY in what a check of main started: merge class, but not beside a live window


def for_merge(env=None, argv=None) -> bool:
    """True in a merge window's own processes: merge_run itself, its rows (env marker) and its deploy; and in a check of main while no window is live."""
    env = os.environ if env is None else env
    argv = sys.argv if argv is None else argv
    if any(env.get(k) == "1" for k in MERGE_ENV) or bool(argv) and str(argv[0]).replace("\\", "/").rsplit("/", 1)[-1] == "merge_run.py":
        return True
    return env.get(MERGE_ENV[1]) == CHECK and not window_live()


def window_live() -> bool:
    """A merge window runs now: its lease (merge_lease.py in the orchestration repo) names a live process. A tooling push holds the same lease and is
    no window. Not certain = False: a check of main then keeps the class it always had."""
    from smoke_lib import child_registry
    try:
        lease = json.loads((Path(os.environ.get("MC2_OPS_DIR") or "A:/Games/mc2-ops") / "state" / "merge.lease").read_text(encoding="utf-8"))  # drive-path: ok
        start = child_registry.process_create_time(int(lease["pid"]))
        return bool(start) and start == lease.get("pid_start") and lease.get("window") not in (None, "", "tooling-push")
    except (OSError, ValueError, TypeError, KeyError, AttributeError):
        return False


def main_check(cmdline: str) -> Optional[bool]:
    """True: a main_red_alarm.py run that merges wait for: a push to main, and a check of main (verify, user-run) while no window is live. Beside a window
    a check is idle work: since 12-22 (orch dbdaa34) no merge waits for it, and it took CPU from the window's own build. False: such a check, or the
    hourly full board. None: anything else."""
    m = re.search(r'main_red_alarm\.py"?\s+(.*)', cmdline or "", re.S)
    words = set(m.group(1).split()) if m else set()
    if words & {"suites", "full-board"}:
        return False
    if words & {"verify", "user-run"}:
        return not window_live()
    return True if "push" in words else None


def _in_main_check() -> bool:
    """This process was started by a check of main that has the merge's class (12-22: at idle priority such a check kept merges blocked)."""
    try:
        import psutil
        for q in psutil.Process().parents():
            try:
                kind = main_check(" ".join(q.cmdline()))
            except psutil.Error:
                continue
            if kind is not None:
                return kind
    except Exception:  # noqa: BLE001 unknown: the sweep corrects it
        pass
    return False


def set_class() -> int:
    """This process's class: BELOW_NORMAL in a merge window or a check merges wait for, else IDLE unless it holds a lock the merge may want.
    -> the class wanted."""
    if not for_merge() and _in_main_check():
        os.environ["MC2_MERGE_PRIORITY"] = CHECK   # its children need not look for it again, only whether a window is live
    want = BELOW_NORMAL if for_merge() or console_child.holds_priority(os.getpid()) else IDLE
    if console_child.own_class() != want:
        console_child.set_own_class(want)
    return want


def lowest_disk(env=None, set_it=None) -> bool:
    """A lane's deploy or install gives way on the disk to everything else (DRIVE-A 12-22: one lane install read 10 to 21 GB beside a merge's games).
    Only the disk priority; the children inherit it. Never in a merge window, its gate or its publish. A lock that merges want lifts it
    (console_child.take_hold). -> set."""
    env = os.environ if env is None else env
    if for_merge(env) or env.get("MC2_IN_GATE") == "1" or (set_it is None and os.environ.get("PYTEST_CURRENT_TEST")):
        return False
    try:
        (set_it or console_child.set_own_disk)(console_child.DISK_VERY_LOW)
        return True
    except Exception as e:  # noqa: BLE001 a priority never fails a deploy
        print(f"[lane_pin] disk priority unchanged ({e})", file=sys.stderr)
        return False


def pin_self(*hints: str) -> int:
    """The class above + compile affinity for THIS process when it runs in a lane tree (cwd, argv[0] or a hint path). Returns the mask applied, 0 if
    none. Never raises: a pin failure must never fail a build."""
    try:
        if not enabled() or not in_lane(os.getcwd(), sys.argv[0] if sys.argv else "", *hints):
            return 0
        set_class()
        import lint_slots
        return lint_slots.pin_cpus("compile")
    except Exception:  # noqa: BLE001
        return 0


def plan(procs, compile_mask: int, game_mask: int):
    """Pure: [(Proc, new cores)] for every selected lane build process that may run on a game core: its affinity minus the game cores, or the whole
    compile mask if that leaves nothing. Its class is class_plan's business."""
    out = []
    game = set(_bits(game_mask))
    for q in bf.select_targets(procs):
        try:
            aff = set(q.handle.cpu_affinity())
        except Exception:  # noqa: BLE001 gone or access denied
            continue
        if aff & game:
            out.append((q, sorted(aff - game) or _bits(compile_mask)))
    return out


# ------------------------------------------------------------------------------------------------ who gets which class
#: python scripts that are builds, checks or cooks wherever they are started from (their children count with them)
WORK_SCRIPTS = frozenset("""pc_run.py lane_merge.py lane_precheck.py lane_finish_check.py run_tools_tests.py run_scripts_tests.py contracts_cache.py
    build_contract_harnesses.py ninja_build.py configure_ninja.py build_variants.py build_all_targets.py deploy_payload.py kit_payload.py merge_gate.py
    mod_smoke.py main_red_alarm.py board.py pre_ready.py nightly_gate.py""".split())
#: python scripts that steer or wait: never touched, also when their command line names one of our folders
CONTROL_SCRIPTS = frozenset("""dispatch.py watchdog.py claudewatch.py merge_queue.py merge_lease.py lane_slot.py lane_wait.py wait_job.py openrouterfree_runner.py
    farm_feeder.py glm_feeder.py orch_launch.py post_push.py astra_tip_review.py queue_append.py detached_job.py""".split())
REVIEW_SCRIPTS = ("astra_tip_review.py",)   # merge_run starts the review scan: a child of the window, but not the window's own work


def _scripts(cmdline: str) -> list[str]:
    return [m.replace("\\", "/").lower() for m in re.findall(r'[^\s"]+\.(?:py|sh)(?=["\s]|$)', cmdline)]


def is_engine(name: str) -> bool:
    return (name or "").lower() in ENGINE_IMAGES


def is_work(p) -> bool:
    """The head of a build, check or helper job of ours (pure)."""
    if bf.is_protected(p.name) or is_engine(p.name):
        return False
    if not in_lane(p.cmdline, p.cwd):
        return False
    if bf.is_build_tool(p.name, p.cmdline):
        return True
    name, scripts = bf._norm(p.name), _scripts(p.cmdline)
    base = scripts[0].rsplit("/", 1)[-1] if scripts else ""
    if name in ("bash.exe", "sh.exe"):
        return base == "check-contracts.sh"
    if not name.startswith(("python", "py.exe")) or not base:
        return False
    if base == "detached_job.py":
        return " _run " in p.cmdline
    if base in WORK_SCRIPTS:
        return True
    if base in CONTROL_SCRIPTS or "/mc2-orch/" in scripts[0]:
        return False
    return any((scripts[0] if ":" in scripts[0] else bf._norm(p.cwd) + "/").startswith(r.lower() + "/") for r in (bf.SCRATCH_ROOT, *bf.OLD_SCRATCH_ROOTS))


def _merge_roots(drivers) -> list[str]:
    """The slot trees the live windows work in: --repo, else the driver's folder. The cache server's cl.exe is no child of the window."""
    out = []
    for d in drivers:
        m = re.search(r"--repo[= ]\"?([^\s\"]+)", d.cmdline)
        root = bf._norm(m.group(1) if m else d.cwd).rstrip("/")
        if root and bf.in_lane_tree(root, ""):
            out.append(root)
    return out


def _env_marks_merge(p) -> bool:
    try:
        return for_merge(p.handle.environ(), [])
    except Exception:  # noqa: BLE001 gone, access denied or a test double: no marker
        return False


def classes(procs, *, me: Optional[int] = None, env_marks: Callable = _env_marks_merge) -> dict:
    """{pid: (Proc, "merge" | "game" | "idle")} for every process whose class is ours to set. "game" = drives a running game: at most BELOW_NORMAL."""
    by_pid = {p.pid: p for p in procs}
    skip = bf._ancestors(by_pid, os.getpid() if me is None else me)
    children: dict = {}
    for p in by_pid.values():
        children.setdefault(p.ppid, []).append(p)

    def below(p, stop=lambda q: False):
        out, stack = {}, [p]
        while stack:
            q = stack.pop()
            if q.pid in out or q.pid in skip or q.pid <= 4 or stop(q):
                continue
            out[q.pid] = q
            stack.extend(c for c in children.get(q.pid, []) if (c.created or 0) >= (q.created or 0))   # older than its "parent": that pid is a reused one
        return out

    drivers = [p for p in by_pid.values() if bf._is_merge_driver(p)]
    roots = _merge_roots(drivers)
    review = lambda q: any(s in q.cmdline for s in REVIEW_SCRIPTS)   # noqa: E731
    merge = {}
    for d in drivers:
        merge.update(below(d, review))
    for p in by_pid.values():
        if main_check(p.cmdline):
            merge.update(below(p, lambda q: review(q) or main_check(q.cmdline) is False))
    drives = set()
    for p in by_pid.values():
        if is_engine(p.name):
            drives |= bf._ancestors(by_pid, p.pid)
    untouched = lambda q: bf.is_protected(q.name) or is_engine(q.name)   # noqa: E731
    out: dict = {pid: (q, "merge") for pid, q in merge.items() if not untouched(q)}
    for p in by_pid.values():
        if p.pid in out or p.pid in skip or p.ppid is None or not is_work(p):
            continue
        blob = " ".join((bf._norm(p.cmdline), bf._norm(p.cwd))) + "/"
        kind = "merge" if any(r + "/" in blob for r in roots) or env_marks(p) else "idle"
        for pid, q in below(p, untouched).items():
            if kind == "merge" or pid not in out:
                out[pid] = (q, "merge" if kind == "merge" else "game" if pid in drives else "idle")
    return out


def class_plan(procs, *, me: Optional[int] = None, env_marks: Callable = _env_marks_merge, held: Callable = console_child.holds_priority) -> list:
    """Pure: [(Proc, new class)] for every process of ours that runs in the wrong one. What a lock holder started counts with it: the merge waits
    for a tooling push's own check, or a pak being packed, as long as for the holder."""
    out = []
    by_pid = {p.pid: p for p in procs}
    holding = {pid for pid in by_pid if held(pid)}
    for pid, (q, kind) in sorted(classes(procs, me=me, env_marks=env_marks).items()):
        try:
            now = q.handle.nice()
        except Exception:  # noqa: BLE001 gone or access denied
            continue
        if kind == "merge" or holding & bf._ancestors(by_pid, pid):
            want = BELOW_NORMAL
        elif kind == "game":
            want = now if now in (BELOW_NORMAL, IDLE) else BELOW_NORMAL
        else:
            want = IDLE
        if int(now) != want:
            out.append((q, want))
    return out


def merge_builds(procs) -> bool:
    """A live merge window is compiling."""
    return any(kind == "merge" and q.name.lower() == "ninja.exe" for q, kind in classes(procs, env_marks=lambda p: False).values())


def set_cache_servers(cls: int, procs=None) -> int:
    """The compile cache server starts cl.exe itself, so every cl.exe has the SERVER's class, whoever asked for it. One server serves all (a second
    one would not see the first one's new entries), so it is BELOW_NORMAL while a merge compiles and IDLE otherwise. -> servers changed."""
    n = 0
    try:
        import lint_slots
        import psutil
        pids = lint_slots.sccache_server_pids() if procs is None else [q.pid for q in procs if q.name.lower() == "sccache.exe"]
        for pid in pids:
            try:
                p = psutil.Process(pid)
                if p.nice() != cls:
                    p.nice(cls)
                    n += 1
            except psutil.Error:
                continue
    except Exception:  # noqa: BLE001 never fails a build
        pass
    return n


def lift(pid: int) -> int:
    """A merge waits for a lock process `pid` holds: that process and its children leave IDLE. Only processes that pid started. -> how many."""
    n = 0
    try:
        import psutil
        root = psutil.Process(pid)
        for p in [root, *root.children(recursive=True)]:
            if p.nice() == IDLE and not bf.is_protected(p.name()):
                p.nice(BELOW_NORMAL)
                n += 1
    except Exception:  # noqa: BLE001 gone, or not ours to change
        pass
    return n


def repin(lister: Callable = bf.list_procs, apply: bool = True, masks_fn: Callable = masks, summary: Optional[list] = None) -> list[str]:
    """Move strays off the game cores (one line per process returned) and set every class (counts only, in `summary`). apply=False only reports."""
    if not enabled():
        return []
    cm, gm = masks_fn()
    lines, procs = [], lister()
    for q, cores in plan(procs, cm, gm):
        what = [f"affinity->{cores[0]}-{cores[-1]}"]
        if apply:
            try:
                q.handle.cpu_affinity(cores)
            except Exception as ex:  # noqa: BLE001
                what.append(f"FAILED {type(ex).__name__}")
        lines.append(f"{q.name}[{q.pid}] " + " ".join(what))
    lowered = raised = failed = 0
    for q, cls in class_plan(procs):
        try:
            if apply:
                q.handle.nice(cls)
                if cls == IDLE and console_child.holds_priority(q.pid):   # it took a shared lock between our look and the change
                    q.handle.nice(BELOW_NORMAL)
                    continue
            lowered, raised = lowered + (cls == IDLE), raised + (cls != IDLE)
        except Exception:  # noqa: BLE001 gone or access denied
            failed += 1
    servers = set_cache_servers(BELOW_NORMAL if merge_builds(procs) else IDLE, procs) if apply else 0
    if summary is not None:
        summary.append(f"class: {lowered} to idle, {raised} to below-normal, {servers} cache server(s)" + (f", {failed} FAILED" if failed else ""))
    return lines


def main(argv: Optional[list] = None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    cmd = argv[0] if argv else "scan"
    if cmd not in ("scan", "repin"):
        print(__doc__)
        return 2
    summary: list = []
    lines = repin(apply=cmd == "repin", summary=summary)
    print(f"lane_pin {cmd}: {len(lines)} process(es)" + "".join("; " + s for s in summary) + "".join("\n  " + s for s in lines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
