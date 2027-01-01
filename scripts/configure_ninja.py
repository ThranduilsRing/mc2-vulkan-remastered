#!/usr/bin/env python3
"""configure_ninja.py -- configure the Ninja single-config dev tree (build64-ninja/).

WHY: the VS-generator tree (build64/) relies on MSBuild's mtime/tracker
heuristics: 1-second timestamp granularity misses same-second edits, building
`--target mc2` skips mclib recompiles, and class-layout changes need a
clean-first. Ninja tracks every header via depfiles and hashes its command
lines, so those stale-binary traps cannot occur. build64/ stays as the
release/fallback tree; build64-ninja/ is the day-to-day dev tree.

The tree is also exported with compile_commands.json for clangd. -D vars come
from bootstrap_worktree_build.cache_args so both trees configure identically.

USAGE:
  py -3 scripts/configure_ninja.py                 # configure build64-ninja/
  py -3 scripts/configure_ninja.py --build         # ... then build mc2
  py -3 scripts/configure_ninja.py --build-dir build-analysis   # configure-only variant
  py -3 scripts/configure_ninja.py             # shared sccache is the DEFAULT; --no-compile-cache (or MC2_COMPILE_CACHE=0) opts out; see compile_cache_env()
Then build with: py -3 scripts/ninja_build.py
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bootstrap_worktree_build import cache_args, find_cmake  # noqa: E402
import console_child  # noqa: E402
import proc  # noqa: E402
import cache_budget  # noqa: E402

VS = "C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools"
VCVARS = VS + "/VC/Auxiliary/Build/vcvars64.bat"
NINJA = VS + "/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe"
DEFAULT_TREE = "build64-ninja"
DEFAULT_TARGETS = ["mc2", "mc2_asset_viewer"] if os.name == "nt" else ["mc2"]


SCCACHE_EXE = os.environ.get("MC2_SCCACHE", "A:/Games/tools/sccache/sccache.exe")
# 12-17: the cache moved from A: to the C: SSD (owner 08:26: reads fine, writes budgeted: scripts/cache_budget.py); older shells and the
# user env still name the A: directory.
_LEGACY_SCCACHE_DIRS = ("e:/mc2-compile-cache", "g:/mc2-build/compile-cache", "a:/mc2-build/compile-cache")  # drive-path: ok legacy values


def _is_legacy_cache_dir(value):
    return value.replace("\\", "/").rstrip("/").lower() in _LEGACY_SCCACHE_DIRS


# 12-16: G: (the old cache SSD) is dead; shells started before the user env moved to A: still carry SCCACHE_DIR=G:/... Every user of
# SCCACHE_DIR (ensure_cache_server compares it with the running server) must see the live directory, not only compile_cache_env.
_DEFAULT_SCCACHE_DIR = cache_budget.CACHE_DIR
SCCACHE_DIR = os.environ.get("SCCACHE_DIR", _DEFAULT_SCCACHE_DIR)
if _is_legacy_cache_dir(SCCACHE_DIR):
    SCCACHE_DIR = _DEFAULT_SCCACHE_DIR
# Every cached compile goes through this wrapper, not sccache directly: see its docstring (replayed /showIncludes paths).
LAUNCHER_SCRIPT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "cc_launcher.py").replace("\\", "/")


# The permanent checkout roots: main, nightly, the lane slot pool and the scratch worktree pool. Nothing else shares the compile cache
# (a root outside this list builds cold: see ensure_cache_server). The list is constant so the cache server never needs a restart while
# lanes build (it used to be rebuilt from every registered worktree: 39 roots wanted, 37 on the server, and a restart only ever happens idle).
SLOT_COUNT = 9                      # tools/lane_slot.py pool: A:/Games/mc2-slot01..09
RETIRING_SLOT_NUMBERS = (11,)       # still on disk, never handed out; tools/lane_slot.py retire removes them
from smoke_lib.paths import INSTALL_ROOT, OLD_SCRATCH_ROOTS, SCRATCH_ROOT  # noqa: E402

WT_POOL_COUNT = 14                  # tools/make_wt.py pool of cache-covered scratch worktrees (12-19: 4 -> 8; 12-23: 8 -> 14, room for five lanes of another host)
WT_POOL_OLD_COUNT = 8               # so many roots each old numbering had
WT_POOL_DIR = SCRATCH_ROOT
WT_POOL_FIRST = 21                  # make_wt looks for this line in a branch: without it the branch refuses builds in these roots
# The pool moves with the scratch root and gets new numbers each time (12-22: 21..28, since 12-23 ..34), so a bare number names one tree. The old ones, 11..18 of
# 12-21 and 01..08 before that, are no longer handed out (11..18 only to a branch from before 21..28, see make_wt.py); each stays known (status,
# release, its own lane's re-entry, cache cover) until `make_wt.py retire-old` removes it.
WT_POOL_ROOTS = [f"{WT_POOL_DIR}/wt-pool-{n:02d}" for n in range(WT_POOL_FIRST, WT_POOL_FIRST + WT_POOL_COUNT)]
WT_POOL_OLD_ROOTS = [f"{old}/wt-pool-{n:02d}" for old, first in zip(OLD_SCRATCH_ROOTS, (11, 1)) for n in range(first, first + WT_POOL_OLD_COUNT)]

SCCACHE_FIXED_ROOTS = (["A:/Games/mc2-main", "A:/Games/mc2-nightly", "A:/Games/mc2-maintools"] + [f"A:/Games/mc2-slot{n:02d}" for n in range(1, SLOT_COUNT + 1)]  # drive-path: ok fixed PC cache identities
                       + [(INSTALL_ROOT + '/_precheck/tree')] + WT_POOL_ROOTS + WT_POOL_OLD_ROOTS
                       + [r for r in os.environ.get("MC2_CACHE_ROOTS", "").split(";") if r])   # the lane places of another host (tools/ops/kate_rows.py of the orch repo)


def _norm_root(p):
    return p.strip().replace("\\", "/").rstrip("/").lower()


def root_in_fixed_list(root, roots=SCCACHE_FIXED_ROOTS):
    r = _norm_root(root)
    return any(r == _norm_root(f) or r.startswith(_norm_root(f) + "/") for f in roots)


def compile_cache_env(root):
    """Share cache keys by stripping each checkout's own root from compiler inputs."""
    roots = list(SCCACHE_FIXED_ROOTS)   # constant, independent of `root` and of the registered worktrees
    # 12-16: G: (the old cache SSD) is dead; shells started before the user env moved to A: still carry SCCACHE_DIR=G:/...
    legacy = _is_legacy_cache_dir(SCCACHE_DIR)
    cache_dir = _DEFAULT_SCCACHE_DIR if legacy else SCCACHE_DIR
    # The C: cache has a hard cap (cache_budget.size_cap); a user-env SCCACHE_CACHE_SIZE never changes it.
    size = cache_budget.size_cap() if cache_budget.applies(cache_dir) else os.environ.get("SCCACHE_CACHE_SIZE", "50G")
    return {"SCCACHE_DIR": cache_dir,
            "SCCACHE_CACHE_SIZE": size,
            "SCCACHE_IDLE_TIMEOUT": "0",  # the server stays up: after an idle end an old tree could start the next one with its old limit
            "SCCACHE_BASEDIRS": ";".join(roots),
            "SCCACHE_DIRECT": "false"}  # direct mode keys on source text and can replay another checkout's stored include list


def server_base_dirs(shown):
    """Parse the 'Base directories' line of `sccache -s` (already lower-cased) into a set of normalised roots."""
    for ln in shown.splitlines():
        if ln.startswith("base directories"):
            return {_norm_root(x) for x in ln[len("base directories"):].split(",") if x.strip()}
    return set()


def wrong_server_size(shown, wanted):
    """The 'Max cache size' of `sccache -s` (already lower-cased) when it is not the wanted limit, else "". A wanted limit
    that sccache cannot read or prints rounded cannot be compared: no restart for it, which would repeat at every idle build."""
    m = re.search(r"^max cache size\s+(.+?)\s*$", shown, re.M)
    return m[1] if m and cache_budget.is_cap(wanted) and cache_budget.size_bytes(m[1]) != cache_budget.size_bytes(wanted) else ""


def ensure_cache_server(root, env_extra):
    """Apply changed cache roots on an idle server; leave active compilers alone."""
    roots = env_extra.get("SCCACHE_BASEDIRS", ";".join(SCCACHE_FIXED_ROOTS)).split(";")
    if not root_in_fixed_list(root, roots):
        # A cold full build is 10-20 h/week of lane time (tooling-robustness-review-1 finding 3): refuse it, do not just warn.
        if os.environ.get("MC2_ALLOW_COLD") != "1":
            sys.exit(f"[sccache] REFUSED: {root} is outside the cache-covered roots, so every compile would be cold (a full rebuild). "
                     "Work in a slot (`py -3 tools/lane_slot.py acquire`) or a pool worktree (`py -3 tools/make_wt.py claim --name <lane>` "
                     f"-> {WT_POOL_DIR}/wt-pool-NN). MC2_ALLOW_COLD=1 overrides this for a one-off cold build.")
        print(f"[sccache] WARNING: MC2_ALLOW_COLD=1: {root} is outside the cache-covered roots; this build is cold.", flush=True)
    env = dict(os.environ, **env_extra)
    shown = subprocess.run([SCCACHE_EXE, "-s"], env=env, capture_output=True, text=True,
                           **console_child.child_kwargs(redirected=True)).stdout.lower()
    wanted_dir = env_extra["SCCACHE_DIR"].replace("\\", "/").lower()
    size = wrong_server_size(shown, env_extra.get("SCCACHE_CACHE_SIZE", ""))
    if size:
        print(f"[sccache] WRONG SIZE: the running cache server keeps {size}, the limit is {env_extra['SCCACHE_CACHE_SIZE']} "
              f"({cache_budget.SIZE_CAP_FILE}). It needs a restart on an idle host: py -3 scripts/configure_ninja.py --restart-cache-server", flush=True)
    # a server that covers more than this tree asks for stays: trees from before a new pool root would else take the root away again
    if size or not {_norm_root(r) for r in roots} <= server_base_dirs(shown) or wanted_dir not in shown.replace("\\", "/"):
        if os.name == "nt":
            try:
                active = proc.names()
            except OSError:
                # An unknown inventory must never authorize a restart while another lane may compile.
                print("[sccache] restart deferred: process inventory unavailable" + _uncovered_note(root, shown), flush=True)
                return
            if active & {"ninja.exe", "cl.exe", "link.exe"}:
                print("[sccache] restart deferred: a ninja/cl/link process is running" + _uncovered_note(root, shown), flush=True)
                return
        stop_read_only_server(env)
        subprocess.run([SCCACHE_EXE, "--stop-server"], env=env, capture_output=True, **console_child.child_kwargs(redirected=True))
        subprocess.run([SCCACHE_EXE, "--start-server"], env=env, capture_output=True, **console_child.child_kwargs(redirected=True))
        pin_cache_server()


def stop_read_only_server(env):
    """The read-only server (cache_budget.RO_PORT: lookups once the C: write budget is spent) is started by cc_launcher on demand with
    the same roots; a restart of the main server stops it too, so it never keeps old base dirs."""
    subprocess.run([SCCACHE_EXE, "--stop-server"], env=dict(env, SCCACHE_SERVER_PORT=cache_budget.RO_PORT), capture_output=True,
                   **console_child.child_kwargs(redirected=True))


def _uncovered_note(root, shown):
    """When the restart is deferred, say if the RUNNING server still lacks this root (the build is then cold despite the fixed list)."""
    if root_in_fixed_list(root, server_base_dirs(shown)):
        return ""
    return (f"; WARNING the running cache server does not cover {root}, so this build is cold until it is restarted on an idle host "
            "(orchestrator: `py -3 scripts/configure_ninja.py --restart-cache-server`)")


def restart_cache_server(force=False):
    """Orchestrator tool: restart the cache server with the current fixed roots. Refuses while ninja/cl/link run unless force (a restart
    during a compile fails the in-flight wrapper calls). -> process exit code."""
    env = dict(os.environ, **compile_cache_env(os.getcwd()))
    if os.name == "nt" and not force:
        try:
            active = proc.names()
        except OSError:
            print("[sccache] not restarted: process inventory unavailable (--force overrides)")
            return 2
        if active & {"ninja.exe", "cl.exe", "link.exe"}:
            print("[sccache] not restarted: a ninja/cl/link process is running (retry when idle, or --force)")
            return 2
    stop_read_only_server(env)
    subprocess.run([SCCACHE_EXE, "--stop-server"], env=env, capture_output=True, **console_child.child_kwargs(redirected=True))
    subprocess.run([SCCACHE_EXE, "--start-server"], env=env, capture_output=True, **console_child.child_kwargs(redirected=True))
    pin_cache_server()
    shown = subprocess.run([SCCACHE_EXE, "-s"], env=env, capture_output=True, text=True,
                           **console_child.child_kwargs(redirected=True)).stdout.lower()
    ok = server_base_dirs(shown) == {_norm_root(r) for r in SCCACHE_FIXED_ROOTS}
    size = wrong_server_size(shown, env["SCCACHE_CACHE_SIZE"])
    print(f"[sccache] restarted; server base dirs {'match' if ok else 'DO NOT match'} the {len(SCCACHE_FIXED_ROOTS)} fixed roots; "
          f"limit {env['SCCACHE_CACHE_SIZE']}" + (f" NOT taken, the server says {size}" if size else ""))
    return 0 if ok and not size else 1


def pin_cache_server():
    """The persistent cache server spawns cl/link itself, so it must carry the compile mask (CPU_SPLIT); never fails a build."""
    try:
        tools = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools")
        if tools not in sys.path:
            sys.path.append(tools)
        from lint_slots import pin_sccache_servers
        return pin_sccache_servers("compile")
    except Exception as exc:
        print(f"[sccache] server pin skipped: {exc}", flush=True)
        return []


def cache_cmake_args(root):
    """(cmake -D args, env) that put a tree behind the shared compile cache; the caller still decides PCH (the cache needs it off).
    Single-sourced for every tree that wants the cache: the dev tree, tools/build_all_targets.py and the harness corpus."""
    env = compile_cache_env(root)
    ensure_cache_server(root.replace("\\", "/"), env)
    # python.exe, also when a scheduled task runs us under pythonw.exe: a pythonw launcher has no console, so every compile started a console helper
    # process and a conhost of its own (12-22: 9.7 of 217 process starts a second during one board).
    launcher = ";".join([console_child.python_exe()[0].replace("\\", "/"), "-S", "-E", LAUNCHER_SCRIPT, root.replace("\\", "/"), SCCACHE_EXE])
    return ["-DMC2_COMPILE_CACHE=ON", f"-DMC2_CC_LAUNCHER_REV:STRING={launcher_rev()}", f"-DCMAKE_C_COMPILER_LAUNCHER={launcher}",
            f"-DCMAKE_CXX_COMPILER_LAUNCHER={launcher}"], env


# Names how cc_launcher.py writes header paths into a tree's .ninja_deps. A new value makes every tree configure again and drop its records, so
# all of its compiles run once more (12-22: 1456 steps, 127 s from the cache, per tree). Change it only when the path rewriting changes:
# test_object_sources.py holds the hash of that code. Objects are checked one by one (object_sources.py) and need no new value.
LAUNCHER_REV = "9e0769038638a8f6"


def launcher_rev():
    return LAUNCHER_REV


def tree_cache_current(root, tree):
    """True when the tree was configured with the CURRENT include-path-rewriting launcher (revision stamp matches). A mismatch
    means a reconfigure and a dropped .ninja_deps (ninja_build.py does both)."""
    try:
        with open(f"{root}/{tree}/CMakeCache.txt", encoding="utf-8", errors="replace") as f:
            return f"MC2_CC_LAUNCHER_REV:STRING={launcher_rev()}" in f.read()
    except OSError:
        return False


def tree_uses_cache(root, tree):
    try:
        with open(f"{root}/{tree}/CMakeCache.txt", encoding="utf-8", errors="replace") as f:
            return "MC2_COMPILE_CACHE:BOOL=ON" in f.read()
    except OSError:
        return False


def _toolchain_id():
    """Everything vcvars64.bat chooses from: itself, the default compiler version, the installed compilers and SDKs. A change makes a new file name."""
    seen = ["1", VCVARS]
    for path in (VCVARS, os.path.dirname(VCVARS) + "/Microsoft.VCToolsVersion.default.txt"):
        st = os.stat(path)
        seen.append(f"{st.st_mtime_ns} {st.st_size}")
    for folder in (VS + "/VC/Tools/MSVC", "C:/Program Files (x86)/Windows Kits/10/Include"):
        seen += [folder, *sorted(os.listdir(folder))]
    return hashlib.sha256("\n".join(seen).encode()).hexdigest()[:16]


def vcvars_env():
    """What vcvars64.bat sets, as {name: value} for this process, or None: then the caller runs the bat itself.
    The bat takes 3 s, so its answer is kept: only the variables it changes, and of a list like PATH only what it puts around the old value.
    MC2_VCVARS_CACHE=0 turns this off."""
    if os.name != "nt" or os.environ.get("MC2_VCVARS_CACHE") == "0" or "VSCMD_VER" in os.environ:
        return None
    try:
        store = os.path.join(tempfile.gettempdir(), f"mc2-vcvars-{_toolchain_id()}.json")
        try:
            with open(store, encoding="utf-8") as f:
                rows = json.load(f)
        except (OSError, ValueError):
            shown = subprocess.run(f'call "{VCVARS}" >nul 2>&1 && set', shell=True, capture_output=True, text=True,
                                   **console_child.child_kwargs(redirected=True))
            after = {k.upper(): v for k, _, v in (ln.partition("=") for ln in shown.stdout.splitlines())}
            if shown.returncode or "VSCMD_VER" not in after:
                return None
            rows = {}
            for name, value in after.items():
                old = os.environ.get(name, "")
                if value != old and name != "PROMPT" and not name.startswith("__VSCMD"):
                    rows[name] = value.split(old, 1) if old and old in value else [value]
            if len(rows.get("PATH", ())) != 2:
                return None
            with open(f"{store}.{os.getpid()}", "w", encoding="utf-8") as f:
                json.dump(rows, f)
            os.replace(f"{store}.{os.getpid()}", store)
        return {name: os.environ.get(name, "").join(parts) if len(parts) == 2 else parts[0] for name, parts in rows.items()}
    except (OSError, ValueError, AttributeError):
        return None


def under_vcvars(cmdline, env_extra=None, stop_when=None):
    """Run a command line inside the MSVC x64 environment (cl/link on PATH)."""
    known = vcvars_env()
    env = {**os.environ, **(known or {}), **(env_extra or {})}
    command = cmdline if known else f'call "{VCVARS}" >nul 2>&1 && {cmdline}'
    if stop_when is None:
        return subprocess.run(command, shell=True, env=env, **console_child.child_kwargs()).returncode
    # This child and its compiler/linker descendants belong to this warm build.
    with subprocess.Popen(command, shell=True, env=env, **console_child.child_kwargs()) as child:
        while True:
            try:
                return child.wait(timeout=2)
            except subprocess.TimeoutExpired:
                if stop_when():
                    subprocess.run(['taskkill', '/PID', str(child.pid), '/T', '/F'],
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                   **console_child.child_kwargs(redirected=True))
                    child.wait()
                    print('[warm] yielded to foreground build or gate', flush=True)
                    return 75  # cooperative yield; callers must not run post-build repairs


def compress_new_files(tree):
    """From now on every file written in build tree `tree` is stored compressed by NTFS; files already there stay as they are. -> folders changed.
    The objects of one mc2 carry their debug info (/Z7) and shrink from 2.3 to 1.1 GB, which is what each full build writes to the SSD; mc2 links as
    fast from them (12-31: median of 5 links 16 s, 19 s from plain ones on the same busy PC). New folders inherit it. Never an error: a drive
    without NTFS compression builds as before. MC2_BUILD_COMPRESS=0 turns it off."""
    if os.name != "nt" or os.environ.get("MC2_BUILD_COMPRESS") == "0":
        return 0
    import ctypes
    compressed, changed = 0x800, 0   # FILE_ATTRIBUTE_COMPRESSED
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateFileW.restype = ctypes.c_void_p
    k.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_void_p]
    k.DeviceIoControl.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_void_p, ctypes.c_ulong, ctypes.c_void_p, ctypes.c_ulong, ctypes.c_void_p, ctypes.c_void_p]
    k.CloseHandle.argtypes = [ctypes.c_void_p]
    os.makedirs(tree, exist_ok=True)
    if os.stat(tree).st_file_attributes & compressed:
        return 0
    for folder, _dirs, _files in os.walk(tree, topdown=False):   # the tree itself last: a run that was stopped is done again
        if os.stat(folder).st_file_attributes & compressed:
            continue
        h = k.CreateFileW(folder, 0xC0000000, 7, None, 3, 0x02000000, None)   # read and write, shared with everybody, a folder
        if h in (None, ctypes.c_void_p(-1).value):
            continue
        try:
            changed += bool(k.DeviceIoControl(h, 0x9C040, ctypes.byref(ctypes.c_ushort(1)), 2, None, 0, ctypes.byref(ctypes.c_ulong()), None))   # FSCTL_SET_COMPRESSION
        finally:
            k.CloseHandle(h)
    return changed


def configure(root, tree=DEFAULT_TREE, compile_cache=True, cache_pch=False):
    from provision_deps import provision
    provision()
    root = root.replace("\\", "/")
    source = root
    cache = f"{root}/{tree}/CMakeCache.txt"
    if os.path.isfile(cache):
        with open(cache, encoding="utf-8", errors="replace") as f:
            source = next((line.strip().split("=", 1)[1] for line in f
                           if line.startswith("CMAKE_HOME_DIRECTORY:INTERNAL=")), root)
    wanted = compile_cache and os.environ.get("MC2_COMPILE_CACHE") != "0"  # default ON; opt out with --no-compile-cache / MC2_COMPILE_CACHE=0
    compile_cache = wanted and os.path.exists(SCCACHE_EXE)
    if wanted and not compile_cache:
        print(f"[configure_ninja] WARNING: compile cache OFF, sccache.exe not found at {SCCACHE_EXE} (set MC2_SCCACHE); this tree builds uncached and slower")
    elif compile_cache and not os.path.isfile(LAUNCHER_SCRIPT):
        compile_cache = False   # a clean clone has sccache on the PATH but not the launcher script (maintainers' tools)
        print(f"[configure_ninja] WARNING: compile cache OFF, {LAUNCHER_SCRIPT} not found; this tree builds uncached and slower")
    args = [find_cmake(), "-S", source, "-B", f"{root}/{tree}", "-G", "Ninja",
            f"-DCMAKE_MAKE_PROGRAM={NINJA}", "-DCMAKE_BUILD_TYPE=RelWithDebInfo",
            "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
            # cmake/Mc2Vcpkg.cmake needs a Python3 interpreter. Name this one: under the ClaudeWatch service (LocalSystem) the per-user
            # python is neither on PATH nor in HKLM, so FindPython3 failed and main 70ebdaeac2's verify read as a RED build.
            f"-DPython3_EXECUTABLE={sys.executable}",
            # Precompiled std-library header (cmake/pch/): about 30 % less compile time for gameos, mclib and mc2. Only this dev tree
            # turns it on; the clang-tidy / proof tree (tools/build_all_targets.py) keeps it off because clang cannot read an MSVC .pch.
            ] + (["-DMC2_PCH=ON", "-DENABLE_MC2FX=ON", "-DENABLE_MC2FX_PREVIEW=ON"]
                 if source == root else []) + cache_args(root)
    env = None
    if compile_cache:
        # sccache does not cache precompiled-header users (/Yu), so the cached tree defaults to PCH off (--cache-pch keeps it).
        if not cache_pch and "-DMC2_PCH=ON" in args:
            args[args.index("-DMC2_PCH=ON")] = "-DMC2_PCH=OFF"
        cache_flags, env = cache_cmake_args(root)
        args += cache_flags
        compress_new_files(f"{root}/{tree}")
    rc = under_vcvars(subprocess.list2cmdline(args), env)
    if rc:
        sys.exit(f"configure_ninja: cmake configure failed (rc={rc})")
    return f"{root}/{tree}"


def build(tree_path, targets=DEFAULT_TARGETS):
    root, tree = os.path.dirname(tree_path), os.path.basename(tree_path)
    env = compile_cache_env(root) if tree_uses_cache(root, tree) else None
    if env:
        ensure_cache_server(root, env)
    rc = under_vcvars(subprocess.list2cmdline([NINJA, "-C", tree_path] + targets), env)
    if rc:
        sys.exit(f"configure_ninja: ninja build failed (rc={rc})")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", default=DEFAULT_TREE,
                    help="tree dir name under the repo root (default: %(default)s)")
    ap.add_argument("--build", action="store_true",
                    help="also build mc2 after configuring")
    ap.add_argument("--no-compile-cache", action="store_true",
                    help="opt out of the default: build through sccache (shared C:/mc2-build-cache, 55 GB cap, daily C: write budget: scripts/cache_budget.py), /Zi -> /Z7, PCH off")
    ap.add_argument("--cache-pch", action="store_true", help="keep the precompiled header on (the cached tree defaults to PCH off)")
    ap.add_argument("--restart-cache-server", action="store_true",
                    help="orchestrator, idle host only: restart the sccache server so it covers every fixed root (slots, the worktree pool)")
    ap.add_argument("--force", action="store_true", help="with --restart-cache-server: restart even while ninja/cl/link run")
    ap.add_argument("--compress", nargs="+", metavar="TREE", help="only make NTFS compress what is written in these build trees from now on")
    a = ap.parse_args()
    if a.compress:
        for tree in a.compress:
            print(f"[configure_ninja] {tree}: {compress_new_files(tree) if os.path.isdir(tree) else 'no such'} folder(s) marked")
        return
    if a.restart_cache_server:
        sys.exit(restart_cache_server(a.force))
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    tree = configure(root, a.build_dir, not a.no_compile_cache, a.cache_pch)
    print(f"[configure_ninja] configured -> {tree}")
    if a.build:
        build(tree)


if __name__ == "__main__":
    main()
