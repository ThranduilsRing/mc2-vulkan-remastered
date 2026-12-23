#!/usr/bin/env python3
"""ninja_build.py -- build the Ninja dev tree (build64-ninja/) under the MSVC env.

WHY: ninja needs cl/link on PATH (vcvars64) which a plain shell lacks; this wraps
that so the dev build is one short command. Extra args are passed to ninja
(e.g. -n for a dry run, -j8); non-flag args are targets.

USAGE:
  py -3 scripts/ninja_build.py                       # mc2
  py -3 scripts/ninja_build.py mc2                   # one target
  py -3 scripts/ninja_build.py -n mc2                # dry run: what would rebuild
  py -3 scripts/ninja_build.py --warm --base <ref> -j3   # lane prep: detach HEAD at <ref>, then build this tree in the background
Configure first (once): py -3 scripts/configure_ninja.py (--warm configures a missing tree itself)

One build per tree: a build takes <tree>/.build.lock and a second one waits (MC2_BUILD_LOCK_WAIT seconds, default 3600; 0 = exit
at once with the holder named). lane_slot.py acquire records the warm build's pid in <tree>/warm.pid; --no-warm skips that build.

--warm returns at once; the build runs detached at BelowNormal priority and logs to <tree>/warm.log, whose last line is
"[warm] done rc=<n> elapsed=<s>s". --base needs a clean tracked tree (it runs `git switch --detach <ref>`). No daemon: one build, then it exits.
"""
import os
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_ledger  # noqa: E402
import console_child  # noqa: E402
import deps_guard  # noqa: E402
import ninja_deps_log  # noqa: E402,F401  (gives deps_guard its fast scan)
import object_sources  # noqa: E402
from configure_ninja import (DEFAULT_TARGETS, DEFAULT_TREE, NINJA, compile_cache_env, configure, ensure_cache_server, tree_cache_current,
                             tree_uses_cache, under_vcvars)  # noqa: E402


# PDBs retain obsolete type records across links. Compact before gate copies
# and per-run freshness hashes dominate; the fresh link retains full symbols.
# A fresh link of mc2.pdb is about 240 MB (2026-10-27, /Z7 objects); 1 GB let incremental links drift to 800 MB+ in the installs.
PDB_MAX_BYTES = 512 * 1024 ** 2


def drop_oversize_pdb(root, tree, limit=PDB_MAX_BYTES):
    pdb = os.path.join(root, tree, "mc2.pdb")
    try:
        size = os.path.getsize(pdb)
        if size > limit:
            os.remove(pdb)
            exe = os.path.join(root, tree, "mc2.exe")
            if os.path.isfile(exe):
                os.remove(exe)  # PDB is a linker side effect; force Ninja to regenerate both.
            print(f"[ninja_build] deleted {tree}/mc2.pdb ({size / 1024 ** 2:.0f} MB > {limit / 1024 ** 2:.0f} MB; growth guard)", flush=True)
            return True
    except FileNotFoundError:
        pass
    except OSError as exc:   # an open pdb (a link or the debugger is using it) cannot be deleted: say so, the LNK1318 guard did nothing
        print(f"[ninja_build] WARNING: could not delete oversize {tree}/mc2.pdb ({exc}); the next link/copy retains its excess debug records.",
              file=sys.stderr, flush=True)
    return False


def relinks_mc2(argv):
    """True when this invocation builds mc2 itself: only then may the PDB guard delete mc2.pdb and mc2.exe (ninja rebuilds both)."""
    return any(a in ("mc2", "mc2.exe", "all") for a in argv if not a.startswith("-"))


def ensure_tree(root, tree):
    deps_guard.drop_dead_drive_state(f"{root}/{tree}")   # 12-21: a CMakeCache/.ninja_deps naming a vanished drive (F: -> D:) fails configure/ninja before compiling
    if not all(os.path.isfile(f"{root}/{tree}/{name}") for name in ("build.ninja", "CMakeCache.txt")):
        configure(root, tree)


def warm(root, argv, tree):
    """Start `ninja_build.py <argv> --warm-run` detached (log in the tree) and return."""
    base = None
    if "--base" in argv:
        i = argv.index("--base")
        base = argv[i + 1]
        del argv[i:i + 2]
    lock = None
    if base:   # take the tree lock BEFORE the checkout moves: a build running in this tree must not have its sources switched under it
        lock = TreeLock(root, tree)
        if not lock.acquire(float(os.environ.get("MC2_BUILD_LOCK_WAIT", "3600"))):
            sys.exit(f"warm: {tree} is being built by another process ({lock.holder()}); not switching the base under it")
    try:
        _warm_locked(root, argv, tree, base)
    finally:
        if lock is not None:
            lock.close()


def _warm_locked(root, argv, tree, base):
    if warm_should_yield():
        if base:
            sys.exit('warm: host busy; --base was not switched and no build was started; retry when idle')
        print('warm: skipped for foreground build or gate', flush=True)
        return
    import build_borrow
    build_borrow.sweep()   # before the switch: a step still at work must not read sources while they change
    if base:
        dirty = console_child.run_console(subprocess.run, ["git", "-C", root, "status", "--porcelain", "--untracked-files=no"], capture_output=True, text=True).stdout.strip()
        if dirty:
            sys.exit("warm: tracked changes present, refusing to switch the base:\n" + dirty)
        import slot_lock  # noqa: PLC0415 -- 12-17: never switch a live lane's slot (refresh-free read it free 3 min after a launch)
        slot_lock.check(root, None, f"warm --base {base}")
        slot_lock.refuse_live_from_test(root, ["switch", "--detach", base], "ninja_build warm")
        switched =console_child.run_console(subprocess.run, ["git", "-C", root, "switch", "--detach", base], capture_output=True, text=True)
        if switched.returncode:
            sys.exit("warm: git switch --detach failed: " + switched.stderr.strip())
    ensure_tree(root, tree)
    log = f"{root}/{tree}/warm.log"
    env = dict(os.environ, _MSPDBSRV_ENDPOINT_=f"warm-{os.getpid()}")
    flags = 0x00000008 | 0x00000200 | 0x00000040          # DETACHED_PROCESS | NEW_PROCESS_GROUP | IDLE_PRIORITY_CLASS
    with open(log, "w") as out:
        # background-launch: allow detached console build (ninja), not the game; DETACHED_PROCESS is in `flags`
        child = subprocess.Popen([sys.executable, os.path.abspath(__file__), *argv, "--warm-run"], cwd=root, env=env, stdin=subprocess.DEVNULL,
                                 stdout=out, stderr=subprocess.STDOUT, creationflags=flags if os.name == "nt" else 0)
    print(f"warm: pid {child.pid} building {tree} at {base or 'HEAD'}; log {log}")


def lock_disabled_for_tests():
    """MC2_TEST_NO_TREELOCK=1 turns the tree locks into no-ops for pytest children only (PYTEST_CURRENT_TEST is set by pytest and inherited);
    the gate never sets both, so it always locks."""
    return os.environ.get("MC2_TEST_NO_TREELOCK") == "1" and bool(os.environ.get("PYTEST_CURRENT_TEST"))


def lift_for_merge(holder):
    """A merge build waits for the build that holds its tree (a warm build): that build leaves idle priority."""
    pid = holder.split()[1] if holder.startswith("pid ") else ""
    if os.environ.get("MC2_BOX_MERGE") == "1" and pid.isdigit():
        from smoke_lib import lane_pin
        lane_pin.lift(int(pid))


class TreeLock:
    """One build per tree: an OS byte-range lock on <tree>/.build.lock (released when the holder exits, even if killed).
    The holder's pid/command is written at offset 16 so a waiter can name it. Two ninjas in one tree race sccache/LNK1104."""

    def __init__(self, root, tree):
        self.path = f"{root}/{tree}/.build.lock"
        self.fh = None

    def _try(self):
        if os.name == "nt":
            import msvcrt
            self.fh.seek(0)
            msvcrt.locking(self.fh.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(self.fh.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)

    def holder(self):
        try:
            with open(self.path, "rb") as f:
                f.seek(16)
                return f.read(200).split(b"\0")[0].decode("utf-8", "replace").strip() or "unknown"
        except OSError:
            return "unknown"

    def acquire(self, wait_s):
        """True when held. Waits up to wait_s (0 = fail at once), saying who holds it every 60 s."""
        if lock_disabled_for_tests():
            return True
        os.makedirs(os.path.dirname(self.path), exist_ok=True)
        self.fh = open(self.path, "a+b")
        deadline = time.monotonic() + wait_s
        last = 0.0
        while True:
            try:
                self._try()
                break
            except OSError:
                now = time.monotonic()
                if now >= deadline:
                    self.fh.close()
                    self.fh = None
                    return False
                lift_for_merge(self.holder())
                if now - last >= 60 or last == 0.0:
                    print(f"[ninja_build] another build holds this tree ({self.holder()}); waiting (set MC2_BUILD_LOCK_WAIT=0 to fail instead)",
                          flush=True)
                    last = now
                time.sleep(2)
        self.fh.seek(16)
        self.fh.truncate(16)
        self.fh.write(f"pid {os.getpid()} {' '.join(sys.argv[1:])[:120]}".encode())
        self.fh.flush()
        return True

    def close(self):
        if self.fh:
            try:
                if os.name == "nt":
                    import msvcrt
                    self.fh.seek(0)
                    msvcrt.locking(self.fh.fileno(), msvcrt.LK_UNLCK, 1)
            except OSError:
                pass
            self.fh.close()
            self.fh = None


def normalize_jobs(argv):
    """`-j 4` (ninja's space form) becomes `-j4`, so the width is not read as -j2 with "4" as a target."""
    out, i = [], 0
    while i < len(argv):
        if argv[i] == "-j" and i + 1 < len(argv) and argv[i + 1].isdigit():
            out.append("-j" + argv[i + 1])
            i += 2
        else:
            out.append(argv[i])
            i += 1
    return out


def default_jobs(owner=False, warm=False):
    """The -j of a build that names none: MC2_BUILD_JOBS; an owner build OWNER_TOKENS; a pre-warm 2 (it must not hold a lane's tokens); a lane
    build A:/Games/mc2-ops/JOBS, the per-lane width pc_profile.py --apply writes together with BUILD_POOL and CPU_SPLIT. No readable JOBS file
    (laptop, Mac, box): 2. Until 12-21 a lane build was always -j2, the 10-15 rule for the 8-core PC. The token pool still caps all lane builds
    together (BUILD_POOL minus the merge reserve)."""
    from build_tokens import OWNER_TOKENS
    if os.environ.get("MC2_BUILD_JOBS"):
        return os.environ["MC2_BUILD_JOBS"]
    if owner:
        return str(OWNER_TOKENS)
    if warm:
        return "2"
    try:
        n = int(Path(os.environ.get("MC2_JOBS_FILE") or "A:/Games/mc2-ops/JOBS").read_text(encoding="utf-8").split()[0])   # drive-path: ok PC-only ops file; absent = 2
    except (OSError, ValueError, IndexError):
        return "2"
    return str(n) if 1 <= n <= 16 else "2"


def job_width(argv):
    """(index, requested width) of the -jN argument; a bare -j means the default 2."""
    idx = next(i for i, a in enumerate(argv) if a.startswith("-j"))
    digits = argv[idx][2:]
    if digits and not digits.isdigit():
        sys.exit(f"ninja_build: cannot read the job count in {argv[idx]!r}; use -jN or -j N")
    return idx, int(digits or "2")


def pool_for_build(root, tree, argv, owner, edges=None):
    """(argv, tokens) for a build in <root>/<tree>: sized by the real edge count; a no-op build runs without tokens; under a parent's
    grant (build_tokens.pooled_grant) only the width is capped."""
    import build_tokens
    held = os.environ.get(build_tokens.GRANT_ENV, "")
    if held.isdigit():
        idx, want = job_width(argv)
        argv = list(argv)
        argv[idx] = "-j" + str(max(1, min(want, int(held))))
        return argv, None
    if edges is None:   # the build ledger's `ninja -n -d explain` already counted them
        edges = build_tokens.count_edges(f"{root}/{tree}", [a for a in argv if not a.startswith("-")])
    if edges == 0:
        print("[build-tokens] ninja -n: nothing to build, running without tokens", flush=True)
        return argv, None
    return pool_jobs(argv, owner=owner, edges=edges, tree=f"{root}/{tree}")


def warm_queue_wait_s():
    """How long a pre-warm waits in the pool as the lowest-priority waiter before it gives up."""
    try:
        return float(os.environ.get("MC2_WARM_QUEUE_WAIT", "1800"))
    except ValueError:
        return 1800.0


def pool_jobs(argv, owner=False, edges=None, tree=None):
    """Take build tokens from the host-wide pool (scripts/build_tokens.py) and rewrite -jN to the width obtained."""
    import build_borrow
    import build_tokens
    idx, want = job_width(argv)
    warm_run =os.environ.get("_MC2_WARM_BUILD") == "1"
    # Keep one ticket for the entire wait; retrying timed-out acquisitions would lose FIFO position.
    def warm_wait(poll_s):   # a warm holds its tree lock while queued: give the tree back when a foreground build wants it
        time.sleep(poll_s)
        if any(d.get("tree") == tree and d["pid"] != os.getpid() for d in build_tokens.status().get("demand", [])):
            sys.exit("warm: yielded the tree to a foreground build")

    tokens = build_tokens.acquire(
        want, owner=owner, timeout_s=warm_queue_wait_s() if warm_run else None, edges=edges, tree=tree, elastic=not (owner or warm_run),
        **({"sleep": warm_wait} if warm_run else {} if owner else {"borrow": build_borrow.host_free}),
        on_still_waiting=lambda total, busy, waited: print(f"[build-tokens] still queued ({busy}/{total} busy, waited {waited:.0f}s)", flush=True),
        on_wait=lambda total: print(f"[build-tokens] host pool of {total} jobs is busy; "
                                    f"queued ({'warm' if warm_run else 'owner' if owner else 'lane'})", flush=True))
    if not len(tokens):
        sys.exit('warm: skipped because build pool stayed busy')
    width = max(1, len(tokens) if getattr(tokens, "burst", False) else min(want, len(tokens)))   # a burst (alone elastic lane build) keeps the wider grant
    if tokens.waited_s >= 1:
        print(f"[build-tokens] waited {tokens.waited_s:.0f}s, running -j{width}", flush=True)
    argv = list(argv)
    argv[idx] = "-j" + str(width)
    return argv, tokens


def warm_should_yield(start=False):
    """True when a pre-warm must not run: a gate window, or (while it runs) a foreground build waiting for tokens or its tree.
    At start only the gate window counts: the warm queues in the pool behind foreground waiters instead of skipping."""
    from smoke_lib import host_lease
    import build_tokens
    if host_lease.gate_window_blocks():
        return True
    if start:
        return False
    snapshot = build_tokens.status()
    return any(row['pid'] != os.getpid() and not row.get('warm')
               for row in snapshot['waiters'] + snapshot.get('demand', []))


def build_warning(root, tree):
    """One line, or "": uncommitted tracked changes (the exe will fingerprint dirty and deploy --require-clean refuses it) and/or
    HEAD newer than the sha embedded in the last-built exe. Never raises: a warning must not block a build."""
    try:
        def git(*a):
            return console_child.run_console(subprocess.run, ["git", "-C", root, *a], capture_output=True, text=True, timeout=30).stdout.strip()
        notes = []
        dirty = [x for x in git("status", "--porcelain", "--untracked-files=no").splitlines() if x]
        if dirty:
            notes.append(f"{len(dirty)} uncommitted tracked change(s): this exe will fingerprint dirty and "
                         "deploy_payload --require-clean will refuse it (commit before building the exe you deploy)")
        exe = f"{root}/{tree}/mc2.exe"
        head = git("rev-parse", "HEAD")
        if head and os.path.exists(exe):
            from exe_fingerprint import extract, sha_agrees
            fp = extract(exe)
            if fp.get("present") and sha_agrees(fp.get("sha"), head) is not True:
                notes.append(f"HEAD {head[:9]} is newer than the last build ({str(fp.get('sha'))[:9]}); rebuilding")
        return "[ninja_build] WARNING: " + "; ".join(notes) if notes else ""
    except Exception:
        return ""


def pin_compile_cores(root, owner=False):
    """Pin this process (and every compiler it spawns) to the CPU_SPLIT compile mask; no-op off the PC or under MC2_NO_CPU_PIN. A lane build also
    runs at idle priority, a merge build below normal (smoke_lib/lane_pin.py); an owner build keeps its class."""
    sys.path.insert(0, os.path.join(root, "tools"))
    if not owner:
        from smoke_lib import lane_pin
        lane_pin.pin_self(root)
    try:
        from lint_slots import pin_cpus, pin_sccache_servers
        pin_sccache_servers("compile")   # a cache server started outside a pinned build would run cl.exe on game cores
        return pin_cpus("compile")
    except Exception as exc:   # a pin failure must never fail a build
        print(f"[ninja_build] compile-core pin skipped: {exc}", flush=True)
        return 0


def prune_orphan_spv(root, tree, known_outputs):
    """Delete <tree>/shaders/**/*.spv that no build edge produces any more (a shader source deleted from the tree leaves its old
    .spv behind and the deploy SPIR-V audit then fails). `known_outputs` is the set of output paths ninja knows, relative to the
    tree or absolute. Only files under <tree>/shaders are ever touched. Returns the removed paths."""
    base = os.path.realpath(os.path.join(root, tree))
    shaders = os.path.join(base, "shaders")
    if not os.path.isdir(shaders) or not known_outputs:
        return []
    known = {os.path.normcase(os.path.realpath(o if os.path.isabs(o) else os.path.join(base, o))) for o in known_outputs}
    removed = []
    for dirpath, _dirs, files in os.walk(shaders):
        for name in files:
            path = os.path.join(dirpath, name)
            if name.endswith(".spv") and not os.path.islink(path) and os.path.normcase(os.path.realpath(path)) not in known:
                os.remove(path)
                removed.append(path)
                print(f"[ninja_build] pruned orphan shader output (no build edge makes it): {os.path.relpath(path, base)}", flush=True)
    return removed


def ninja_outputs(root, tree):
    """Every output path of the tree's build graph (`ninja -t targets all`), or an empty set when ninja cannot say."""
    try:
        out = subprocess.run([NINJA, "-C", f"{root}/{tree}", "-t", "targets", "all"], capture_output=True, text=True, timeout=120,
                             **console_child.child_kwargs(redirected=True))
    except (OSError, subprocess.SubprocessError):
        return set()
    if out.returncode != 0:
        return set()
    return {line.rsplit(": ", 1)[0] for line in out.stdout.splitlines() if ": " in line}


def ledger_begin(root, tree, t_main):
    """Snapshot the tree for the build ledger (after the tree lock, before configure); None when the ledger is off (MC2_BUILD_LEDGER=0)."""
    if os.environ.get("MC2_BUILD_LEDGER") == "0":
        return None
    try:
        snap = build_ledger.snapshot(f"{root}/{tree}")
        snap["t0"] = t_main
        return {"snap": snap, "explain": {}, "notes": [], "stats0": None, "configured": False}
    except Exception as exc:   # noqa: BLE001 -- the ledger never fails a build
        print(f"[build-ledger] snapshot skipped: {exc}", flush=True)
        return None


def ledger_end(root, tree, ledger, rc, argv, tokens, lock_wait, env, note=""):
    if ledger is None:
        return
    jobs = next((a[2:] for a in argv if a.startswith("-j")), "")
    build_ledger.finish_ninja(root, tree, ledger["snap"], ledger["explain"], rc, jobs, lock_wait,
                              getattr(tokens, "waited_s", 0.0) if tokens is not None else 0.0, ledger["stats0"],
                              build_ledger.sccache_stats(env) if ledger["stats0"] else None, ledger["configured"], ledger["notes"] + [note])


def main():
    from build_tokens import OWNER_WORKTREE
    t_main = time.time()   # build-ledger wall clock: includes the tree-lock and token waits
    os.environ.update(console_child.scratch_env())   # every child (ninja, cl, link, the sccache server, the warm re-launch) inherits TEMP/TMP off C: (a stripped parent env falls back to C:\WINDOWS\TEMP)

    if "-n" not in sys.argv:
        from provision_deps import provision
        provision()
    root =os.path.dirname(os.path.dirname(os.path.abspath(__file__))).replace("\\", "/")
    argv = sys.argv[1:]
    owner = Path(root).resolve() == OWNER_WORKTREE.resolve()
    if "--priority" in argv:
        index = argv.index("--priority")
        if argv[index + 1:index + 2] != ["owner"]:
            sys.exit("usage: ninja_build.py [--priority owner] [ninja arguments]")
        del argv[index:index + 2]
        owner = True
    tree = os.environ.get("MC2_NINJA_TREE") or DEFAULT_TREE
    pin_compile_cores(root, owner)   # cl/link children inherit the affinity: a build never steals a game core (A:/Games/mc2-ops/CPU_SPLIT)
    if "--warm" in argv:
        argv.remove("--warm")
        return warm(root, argv, tree)
    started = None
    if "--warm-run" in argv:
        argv.remove("--warm-run")
        os.environ['_MC2_WARM_BUILD'] = '1'
        if warm_should_yield(start=True):
            print('warm: skipped for gate window', flush=True)
            return
        started = time.monotonic()
    argv = normalize_jobs(argv)
    if not any(not a.startswith("-") for a in argv):
        argv += DEFAULT_TARGETS
    if not any(a.startswith("-j") for a in argv):
        argv.insert(0, "-j" + default_jobs(owner, warm=started is not None))
    # MC2_NINJA_TREE names another tree under the repo root (merge verification deliberately uses build64-ninja/ so deploy reuses the verified
    # build); it is configured on first use.
    dry_run = "-n" in argv
    use_pool = not dry_run and os.environ.get("MC2_BUILD_TOKENS", "1") != "0"
    tokens = None
    lock = None
    ledger = None   # (snapshot, explain, notes, sccache stats before, lock wait s): scripts/build_ledger.py, one row per build
    lock_wait = 0.0
    if not dry_run:   # one build per tree: a lane's own build waits for the slot's warm build instead of racing it (sccache / LNK1104)
        # The tree lock comes BEFORE tokens: waiting for a tree must never sit on pool tokens. While it waits, a foreground build
        # registers demand so a warm build holding the tree yields to it (the token ticket used to be that signal).
        import build_tokens
        demand = build_tokens.register_demand(tree=f"{root}/{tree}") if use_pool and started is None else None
        try:
            lock = TreeLock(root, tree)
            t_lock = time.time()
            got = lock.acquire(float(os.environ.get("MC2_BUILD_LOCK_WAIT", "3600")))
            lock_wait = time.time() - t_lock
            if not got:
                sys.exit(f"[ninja_build] {tree} is being built by another process ({lock.holder()}); not starting a second build in the same tree")
        finally:
            if demand is not None:
                demand.close()
        import build_borrow
        build_borrow.sweep()   # before anything opens or removes a file of the tree
        ledger = ledger_begin(root, tree, t_main)
        ensure_tree(root, tree)
        if ledger is not None:
            ledger["explain"] = build_ledger.explain(f"{root}/{tree}", [a for a in argv if not a.startswith("-")])
    if use_pool:
        planned = (ledger or {}).get("explain", {}).get("edges")
        argv, tokens = pool_for_build(root, tree, argv, owner, **({} if planned is None else {"edges": planned}))
    if not dry_run:
        warning = build_warning(root, tree)
        if warning:
            print(warning, flush=True)
        if relinks_mc2(argv) and drop_oversize_pdb(root, tree) and ledger is not None:
            ledger["notes"].append("pdb growth guard relink")
        if tree_uses_cache(root, tree) and not tree_cache_current(root, tree):   # configured under an older cc_launcher: its deps records cannot be trusted
            print("[DEPS_GUARD] cc_launcher revision changed: reconfiguring and dropping .ninja_deps", flush=True)
            configure(root, tree)
            if ledger is not None:
                ledger["notes"].append("cc_launcher revision changed (reconfigure, .ninja_deps dropped)")
                ledger["configured"] = True
            try:
                os.remove(f"{root}/{tree}/.ninja_deps")
            except FileNotFoundError:
                pass
        dropped = deps_guard.guard_before(f"{root}/{tree}", root)
        if dropped and ledger is not None:
            ledger["notes"].append(f"deps guard deleted {dropped} object(s) with foreign header deps")
        if tree_uses_cache(root, tree):
            dropped = object_sources.guard_before(f"{root}/{tree}", root)
            if dropped and ledger is not None:
                ledger["notes"].append(f"deleted {dropped} object(s) not compiled from the files on disk")
    env = compile_cache_env(root) if tree_uses_cache(root, tree) else None  # sccache tree (the default; configure_ninja.py --no-compile-cache opts out)
    merge = os.environ.get("MC2_BOX_MERGE") == "1" and not dry_run
    if merge:   # link.exe shares one mspdbsrv.exe per endpoint: a merge never waits on the one an idle lane link started
        os.environ.setdefault("_MSPDBSRV_ENDPOINT_", f"merge-{os.getpid()}")
    if env:
        ensure_cache_server(root, env)
        if merge:   # the shared server runs every cl.exe. lane_pin's sweep puts it back to idle when no merge compiles (a merge runs builds side by side)
            from smoke_lib import lane_pin
            lane_pin.set_cache_servers(lane_pin.BELOW_NORMAL)
    if ledger is not None:
        ledger["stats0"] = build_ledger.sccache_stats(env)
    command = subprocess.list2cmdline([NINJA, "-C", f"{root}/{tree}"] + argv)
    import build_borrow
    keeper = build_borrow.start(tokens)
    rc = under_vcvars(command, env, stop_when=warm_should_yield) if started is not None else under_vcvars(command, env)
    if started is not None and rc == 75:
        ledger_end(root, tree, ledger, rc, argv, tokens, lock_wait, env, note="warm yielded to a foreground build")
        if keeper is not None:
            keeper.close()
        if tokens is not None:
            tokens.close()
        if lock is not None:
            lock.close()
        return 0
    if rc == 0 and not dry_run and relinks_mc2(argv) and drop_oversize_pdb(root, tree):
        rc = under_vcvars(command, env)  # Fresh full symbols from the same objects; no second compile.
    if keeper is not None:
        keeper.close()
    if rc == 0 and not dry_run:   # fresh build.ninja (cmake regenerated it): drop shader outputs whose source is gone
        prune_orphan_spv(root, tree, ninja_outputs(root, tree))
    if rc == 0 and not dry_run:   # an object whose deps still name another checkout would never rebuild on a header edit here
        refusal = deps_guard.refusal_after(f"{root}/{tree}", root)
        if refusal:
            print(refusal, file=sys.stderr, flush=True)
            rc = 1
    ledger_end(root, tree, ledger, rc, argv, tokens, lock_wait, env)
    if started is not None:
        print(f"[warm] done rc={rc} elapsed={time.monotonic() - started:.0f}s", flush=True)
    if tokens is not None:
        tokens.close()
    if lock is not None:
        lock.close()
    sys.exit(rc)


if __name__ == "__main__":
    main()
