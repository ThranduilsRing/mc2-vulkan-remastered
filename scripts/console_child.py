"""Spawn console children without a window AND without losing their output.

WHY THIS EXISTS
---------------
The console-spawn burn-down put `creationflags=CREATE_NO_WINDOW` on every
helper child so none pops a console window. For a child that INHERITS stdio
(no capture_output / stdout=), that flag silently breaks output:

  * Popen with stdin/stdout/stderr all None passes the child NO handles
    (no STARTF_USESTDHANDLES). The child's std handles then come from its
    console.
  * Without the flag the child shares the parent's console, so it ends up on
    the parent's stdout/stderr (a tty, or the agent's pipe behind the parent's
    ConPTY).
  * With CREATE_NO_WINDOW the child gets a brand-new hidden console and its
    std handles are that console's. Everything it prints goes nowhere; the
    parent's pipe never sees a byte. (Exit codes still propagate, which is why
    the symptom was "empty output" rather than a crash.)

The old guard `if not sys.stdout.isatty()` did not separate the cases that
matter: an agent's stdout is a pipe but its process still HAS a console, so the
flag was applied and the output was lost.

THE RULE
--------
A window can only appear when the spawning process has NO console (an MCP
server, a hook, a GUI-launched or DETACHED_PROCESS parent). So:

  * parent has a console (terminal, ConPTY, agent shell) -> no flag; the child
    shares the console and inherits stdio exactly as before.
  * parent has no console -> CREATE_NO_WINDOW, and the parent's own std handles
    are passed EXPLICITLY (stdin/stdout/stderr), which restores STARTF_USESTDHANDLES
    so the child writes to the parent's pipe/file instead of its hidden console.

Use `child_kwargs()` for EVERY console-child spawn. Spawns that redirect any
std stream (capture_output / stdout=PIPE / stdin=DEVNULL / check_output) pass
`child_kwargs(redirected=True)`: they never lose output, so only the flag is added.

WHY NOT A BARE `creationflags=CREATE_NO_WINDOW`
-----------------------------------------------
Every child spawned with the flag from a parent that already has a console
allocates ITS OWN hidden console, i.e. one `conhost.exe` per child. A
check-contracts run spawns hundreds; enough of them crashed the owner's VPN
split-tunnel process monitor (Private Internet Access, 2026-10-09). A consoled
parent's children share its console, so no window can appear and no conhost is
created -- the flag is only ever needed when the parent has no console.
"""
from __future__ import annotations

import contextlib
import os
import subprocess
import sys
import threading

CREATE_NO_WINDOW = 0x08000000


def _tolerate_unencodable_output() -> None:
    """Make this process's stdout/stderr print any character instead of raising.

    WHY: every tool imports this module, and a tool that prints an arrow or an em dash must not crash under a cp1252 console. The
    streams are reconfigured once, to UTF-8 with replacement, and left alone when they are not text streams (a captured pipe object).
    """
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8", errors="replace")
        except (AttributeError, ValueError, OSError):
            pass


_tolerate_unencodable_output()


def _scratch_paths():
    """scripts/smoke_lib/paths.py, by file: this module is loaded by path from places that do not have scripts/ on sys.path."""
    if "smoke_lib.paths" in sys.modules:
        return sys.modules["smoke_lib.paths"]
    import importlib.util
    spec = importlib.util.spec_from_file_location("_mc2_scratch_paths", os.path.join(os.path.dirname(os.path.abspath(__file__)), "smoke_lib", "paths.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def scratch_env(env=None) -> dict:
    """Child env whose TEMP/TMP/TMPDIR never point at C: (owner rule: nothing of ours on C:).

    WHY: a lane/dispatch/service parent often carries %TEMP% under the user profile; every cl/link/pytest/codex/node child then
    writes its scratch there (C: swung 39 -> 28 GB in 30 min, 2026-12-16). Redirect any C:-rooted (or unset) value to MC2_TMP (default
    smoke_lib/paths.py SCRATCH_ROOT); so does a value that IS an old scratch root (a long-lived parent started before the move). Other values
    off C: are kept. MC2_KEEP_TEMP=1 opts out; an unmakeable scratch dir leaves the env untouched.
    """
    out = dict(os.environ if env is None else env)
    if sys.platform != "win32" or out.get("MC2_KEEP_TEMP") == "1":
        return out
    try:
        home = _scratch_paths()
    except (ImportError, OSError):   # copied alone to a farm host (laptop_gate HELPERS): no PC scratch root there
        return out
    root = out.get("MC2_TMP") or home.SCRATCH_ROOT
    old = {r.replace("/", "\\").lower() for r in home.OLD_SCRATCH_ROOTS}
    for key in ("TEMP", "TMP", "TMPDIR"):
        cur = (out.get(key) or "").replace("/", "\\").rstrip("\\").lower()
        if not cur or cur[:2] == "c:" or cur in old:
            try:
                os.makedirs(root, exist_ok=True)
            except OSError:
                return out
            out[key] = root
    return out


def has_console() -> bool:
    """True when this process is attached to a console (visible or hidden).

    GetConsoleProcessList returns 0 when there is no console; ConPTY and hidden
    consoles still report their attached processes, which is what we want: a
    child spawned from them shares that console and can never open a window.
    """
    if sys.platform != "win32":
        return True
    try:
        import ctypes
        buf = (ctypes.c_uint * 2)()
        return ctypes.windll.kernel32.GetConsoleProcessList(buf, 2) > 0
    except Exception:
        # Unknown -> assume headless: the flag is the safe side (no stray window).
        return False


def _std_arg(fd: int):
    """The Popen argument that forwards our own std fd, or DEVNULL if it is dead."""
    try:
        os.fstat(fd)
        return fd
    except OSError:
        return subprocess.DEVNULL


# Parent-with-no-console support. Codex-style agents run every command from a
# parent with NO console; giving each child CREATE_NO_WINDOW then makes one
# hidden conhost.exe per child (hundreds per build/contracts run), which crashed
# the owner's PIA VPN daemon again on 2026-10-17. Instead the parent adopts ONE
# hidden console, owned by a tiny helper process, and all children share it.
_SHARED_CONSOLE = False
_SHARED_TRIED = False

# The helper only holds its console open and exits when the parent process does.
_HELPER_CODE = (
    "import ctypes,sys;k=ctypes.windll.kernel32;k.OpenProcess.restype=ctypes.c_void_p;"
    "h=k.OpenProcess(0x00100000,False,int(sys.argv[1]));"
    "k.WaitForSingleObject(ctypes.c_void_p(h),0xFFFFFFFF) if h else None"
)


def helper_argv() -> list:
    """argv of the shared-console helper: the console python.exe (python_exe()), never pythonw (no console to attach to)."""
    return python_exe()[:1] + ["-I", "-S", "-c", _HELPER_CODE, str(os.getpid())]


def _adopt_shared_console() -> bool:
    """Give THIS process one hidden console (once). False -> caller keeps the old flag path.

    A helper is spawned with CREATE_NO_WINDOW (its own single hidden console, never visible, never focused); we AttachConsole to it.
    The helper waits on our process handle, so it dies with us. Any failure leaves the process console-less.
    The helper is python_exe() (the console python.exe), NEVER sys.executable: under pythonw (the mc2-dispatch scheduled task runs
    pyw -> pythonw) a pythonw helper is a GUI-subsystem process with no console, AttachConsole failed for 5 s and every child fell back to
    its OWN hidden console (12-18 21:26 owner: "python flashes ... 3-4x in a row ... take the keyboard/mouse focus"; measured 21:36:35:
    the dispatch's `git merge-base` hidden console took EVENT_SYSTEM_FOREGROUND). One shared console = one creation per process, not per child.
    """
    global _SHARED_CONSOLE, _SHARED_TRIED
    if _SHARED_TRIED:
        return _SHARED_CONSOLE
    _SHARED_TRIED = True
    if os.environ.get("MC2_NO_SHARED_CONSOLE"):
        return False
    try:
        import ctypes
        import time
        k32 = ctypes.windll.kernel32
        helper = subprocess.Popen(  # background-launch: allow single helper owning the shared hidden console
            helper_argv(),  # background-launch: allow the shared-console helper is python.exe waiting on our pid, never the game
            creationflags=CREATE_NO_WINDOW, stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, close_fds=True)
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            if helper.poll() is not None:
                return False
            if k32.AttachConsole(helper.pid):
                _SHARED_CONSOLE = True
                return True
            time.sleep(0.02)
        helper.kill()
    except Exception:
        pass
    return False


_PY_EXE: list = []


def python_exe() -> list:
    """[the real python.exe] for spawning python children: NEVER the py.exe launcher (12-17 12:38: the watchdog's farm pass started
    `py -3 farm_feeder.py mac-start` with CREATE_NO_WINDOW|NEW_PROCESS_GROUP from ClaudeWatch and a visible console titled ...\\py.exe opened on
    the owner's desktop). sys.executable when it is a python (pythonw -> its python.exe: a console child of a console-less pythonw would
    open one per grandchild); a frozen exe resolves the launcher's python ONCE, hidden and captured. Lint: test_no_detached_no_window.py."""
    if _PY_EXE:
        return list(_PY_EXE)
    exe = sys.executable or ""
    cand = None
    if exe and not getattr(sys, "frozen", False) and os.path.basename(exe).lower().startswith("python"):
        sib = os.path.join(os.path.dirname(exe), "python.exe")
        cand = sib if os.path.basename(exe).lower() == "pythonw.exe" and os.path.isfile(sib) else exe
    if cand is None and sys.platform == "win32":
        try:
            r = subprocess.run(["py", "-3", "-c", "import sys; print(sys.executable)"], capture_output=True, text=True, timeout=30,  # background-launch: allow one hidden, captured launcher lookup
                               stdin=subprocess.DEVNULL, creationflags=CREATE_NO_WINDOW)
            p = (r.stdout or "").strip()
            if r.returncode == 0 and os.path.isfile(p):
                cand = p
        except (OSError, subprocess.SubprocessError):
            pass
    _PY_EXE[:] = [cand or exe or "python"]
    return list(_PY_EXE)


# ---------------------------------------------------------------------------------------------------------------- priority (owner 12-21 22:41)
# A merge window runs BELOW_NORMAL, lane and helper work IDLE (smoke_lib/lane_pin.py decides which). A lock both can want would let an idle
# holder, starved by the merge, stall the merge: hold_priority() keeps the holder BELOW_NORMAL until it lets go.
IDLE_CLASS, BELOW_CLASS = 0x40, 0x4000


def _k32():
    import ctypes
    from ctypes import wintypes
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.GetCurrentProcess.restype = wintypes.HANDLE
    k.GetPriorityClass.argtypes, k.GetPriorityClass.restype = [wintypes.HANDLE], wintypes.DWORD
    k.SetPriorityClass.argtypes, k.SetPriorityClass.restype = [wintypes.HANDLE, wintypes.DWORD], wintypes.BOOL
    k.CreateMutexW.argtypes, k.CreateMutexW.restype = [ctypes.c_void_p, wintypes.BOOL, wintypes.LPCWSTR], wintypes.HANDLE
    k.OpenMutexW.argtypes, k.OpenMutexW.restype = [wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR], wintypes.HANDLE
    k.CloseHandle.argtypes = [wintypes.HANDLE]
    return k


def own_class() -> int:
    """This process's Windows priority class; 0 elsewhere or when it cannot be read."""
    if sys.platform != "win32":
        return 0
    try:
        k = _k32()
        return int(k.GetPriorityClass(k.GetCurrentProcess()))
    except Exception:  # noqa: BLE001 a priority query never fails the caller
        return 0


def set_own_class(cls: int) -> bool:
    try:
        k = _k32()
        return bool(k.SetPriorityClass(k.GetCurrentProcess(), cls))
    except Exception:  # noqa: BLE001
        return False


DISK_VERY_LOW, DISK_NORMAL = 0, 2   # psutil.IOPRIO_VERYLOW, IOPRIO_NORMAL; read and set as psutil does it: this file ships with the mod kit, psutil does not
_IO_PRIORITY = 33                   # PROCESSINFOCLASS ProcessIoPriority


def own_disk() -> int:
    """This process's disk priority; DISK_NORMAL when it cannot be read."""
    if sys.platform != "win32":
        return DISK_NORMAL
    import ctypes
    value = ctypes.c_ulong(DISK_NORMAL)
    me = ctypes.c_void_p(-1)        # the pseudo handle of this process
    ok = ctypes.WinDLL("ntdll").NtQueryInformationProcess(me, _IO_PRIORITY, ctypes.byref(value), ctypes.c_ulong(4), None) == 0
    return int(value.value) if ok else DISK_NORMAL


def set_own_disk(value: int) -> None:
    if sys.platform != "win32":
        return
    import ctypes
    wanted = ctypes.c_ulong(value)
    status = ctypes.WinDLL("ntdll").NtSetInformationProcess(ctypes.c_void_p(-1), _IO_PRIORITY, ctypes.byref(wanted), ctypes.c_ulong(4))
    if status:
        raise OSError(f"NtSetInformationProcess(ProcessIoPriority): {status & 0xFFFFFFFF:#x}")


def child_class() -> int:
    """IDLE for the children of an idle process, else BELOW_NORMAL."""
    return IDLE_CLASS if own_class() == IDLE_CLASS else BELOW_CLASS


# On sys, not in this module: one process can load this file twice (`import console_child`, `from scripts import console_child`).
_HOLD = sys.__dict__.setdefault("_mc2_priority_hold", {"n": 0, "mutex": None, "raised": False, "lock": threading.Lock()})


def _hold_name(pid: int) -> str:
    return f"Global\\mc2-hold-priority-{pid}"


def take_hold() -> None:
    """Never idle from here to drop_hold(). A named mutex says so to the 30 s sweep (lane_pin.repin); Windows removes it when we die."""
    if sys.platform != "win32":
        return
    with _HOLD["lock"]:
        _HOLD["n"] += 1
        if _HOLD["n"] > 1:
            return
        try:
            _HOLD["mutex"] = _k32().CreateMutexW(None, False, _hold_name(os.getpid()))   # before the raise: the sweep looks again after it lowers
            _HOLD["raised"] = own_class() == IDLE_CLASS and set_own_class(BELOW_CLASS)
            if own_disk() == DISK_VERY_LOW:   # a lane's deploy (lane_pin.lowest_disk): the same for the disk
                set_own_disk(DISK_NORMAL)
                _HOLD["disk"] = True
        except Exception:  # noqa: BLE001 a failed raise never fails a lock
            pass


def drop_hold() -> None:
    with _HOLD["lock"]:
        if _HOLD["n"] == 0:
            return
        _HOLD["n"] -= 1
        if _HOLD["n"]:
            return
        if _HOLD["raised"]:
            set_own_class(IDLE_CLASS)
        if _HOLD.pop("disk", False):
            with contextlib.suppress(Exception):
                set_own_disk(DISK_VERY_LOW)
        if _HOLD["mutex"]:
            with contextlib.suppress(Exception):
                _k32().CloseHandle(_HOLD["mutex"])
        _HOLD.update(mutex=None, raised=False)


@contextlib.contextmanager
def hold_priority():
    """Body = holding (or taking) a lock a merge window may wait on."""
    take_hold()
    try:
        yield
    finally:
        drop_hold()


def holds_priority(pid: int) -> bool:
    """True while process `pid` is between take_hold() and drop_hold()."""
    if sys.platform != "win32":
        return False
    import ctypes
    k = _k32()
    h = k.OpenMutexW(0x00100000, False, _hold_name(pid))   # SYNCHRONIZE
    if h:
        k.CloseHandle(h)
        return True
    return ctypes.get_last_error() == 5   # access denied: it exists, another account made it


# Commands that lock refs, packs or worktree records of the repository every lane and the merge share.
GIT_SHARED_WRITES = frozenset({"fetch", "pull", "push", "worktree", "gc", "maintenance", "pack-refs", "update-ref", "branch", "remote", "tag",
                               "commit", "merge", "rebase", "cherry-pick", "am"})


def _is_git(argv) -> bool:
    return isinstance(argv, (list, tuple)) and bool(argv) and argv[0] in ("git", "git.exe")


def _git_args(argv) -> list:
    """The command and its arguments, without git's own options."""
    skip = False
    for i, a in enumerate(argv[1:], 1):
        if skip:
            skip = False
        elif a in ("-C", "-c", "--git-dir", "--work-tree"):
            skip = True
        elif not str(a).startswith("-"):
            return [str(x) for x in argv[i:]]
    return []


def _git_command(argv) -> str:
    return (_git_args(argv) or [""])[0]


def drop_links(tree) -> list:
    """Remove every junction and symlink inside `tree` (the link itself; what it points at is never opened). -> their paths.
    `git worktree remove` and other tree deletes walk INTO a junction and empty the folder behind it (12-21: a lane's link into shared data)."""
    if sys.platform != "win32":
        return []   # git and shutil unlink symlinks there; only Windows junctions read as folders
    dropped, stack = [], [os.fspath(tree)]
    while stack:
        with os.scandir(stack.pop()) as entries:
            for e in entries:
                st = e.stat(follow_symlinks=False)
                if st.st_file_attributes & 0x400 and st.st_reparse_tag in (0xA0000003, 0xA000000C):   # mount point (junction), symlink
                    (os.rmdir if st.st_file_attributes & 0x10 else os.unlink)(e.path)
                    dropped.append(e.path)
                elif st.st_file_attributes & 0x10:
                    stack.append(e.path)
    return dropped


def _before_worktree_remove(argv, cwd) -> None:
    """`git worktree remove`: first take the links out of the tree. Raises when one cannot be removed: git must not run then."""
    args = _git_args(argv)
    if args[:2] != ["worktree", "remove"]:
        return
    base = argv[argv.index("-C") + 1] if "-C" in argv[:-1] else cwd or os.getcwd()
    for a in args[2:]:
        tree = os.path.join(os.fspath(base), a)
        if not a.startswith("-") and os.path.isdir(tree):
            for link in drop_links(tree):
                print(f"[worktree remove] took out the folder link {link}; what it points at is untouched", file=sys.stderr)


_GIT_EXE: dict = {}


def git_exe():
    """The git.exe that does the work, or None to let Windows search PATH. Git for Windows puts <git>/cmd/git.exe on PATH: a wrapper that only
    starts <git>/mingw64/bin/git.exe, so every call from a tool was two process starts (12-22: 27 of 110 git starts a second). git sets up its
    own PATH and MSYSTEM when started directly."""
    path = os.environ.get("PATH", "")
    if path not in _GIT_EXE:
        import shutil
        found = (shutil.which("git.exe") or "").replace("\\", "/")
        real = found[:-len("/cmd/git.exe")] + "/mingw64/bin/git.exe" if found.lower().endswith("/cmd/git.exe") else ""
        _GIT_EXE[path] = real if real and os.path.isfile(real) else None
    return _GIT_EXE[path]


def quiet_test_git(env=os.environ) -> None:
    """For a conftest.py: one process per git call in test repos. Puts the real git.exe before its wrapper on PATH, and stops the `git maintenance`
    process git starts after every commit, merge and fetch (12-22: 3 of those a second during a board)."""
    real = git_exe()
    if real:
        env["PATH"] = os.path.dirname(real) + os.pathsep + env.get("PATH", "")
    n = int(env.get("GIT_CONFIG_COUNT") or 0)
    if "maintenance.auto" in (env.get(f"GIT_CONFIG_KEY_{i}") for i in range(n)):
        return   # a pytest worker inherits the controller's
    env.update({f"GIT_CONFIG_KEY_{n}": "maintenance.auto", f"GIT_CONFIG_VALUE_{n}": "false", "GIT_CONFIG_COUNT": str(n + 1)})


def run_console(launch, argv, /, **kwargs):
    """Run Git or another console tool with the caller's subprocess API."""
    redirected = launch is subprocess.check_output or bool(
        {"capture_output", "input", "stdin", "stdout", "stderr"} & kwargs.keys()
    )
    if sys.platform == "win32" and _is_git(argv):
        _before_worktree_remove(argv, kwargs.get("cwd"))
        if not kwargs.get("creationflags", 0) & _PRIORITY_CLASSES and _git_command(argv) in GIT_SHARED_WRITES:
            kwargs["creationflags"] = kwargs.get("creationflags", 0) | BELOW_CLASS   # an idle ref-lock holder would stall the merge's own fetch or push
        exe = None if "executable" in kwargs or kwargs.get("shell") else git_exe()
        if exe:
            kwargs["executable"] = exe
    return launch(argv, **child_kwargs(redirected=redirected, **kwargs))


_PRIORITY_CLASSES = 0x20 | 0x40 | 0x80 | 0x100 | 0x4000 | 0x8000   # NORMAL, IDLE, HIGH, REALTIME, BELOW_NORMAL, ABOVE_NORMAL


def child_kwargs(*, redirected: bool = False, **extra) -> dict:
    """Kwargs to splat into a console-child subprocess call.

    `subprocess.run(cmd, **console_child.child_kwargs())`. Returns `extra`
    unchanged off Windows; on Windows adds BELOW_NORMAL priority (IDLE when this process is idle) and, if needed,
    CREATE_NO_WINDOW plus explicit stdin/stdout/stderr forwarding so the child's
    output and exit code reach the caller. Keys already in `extra` win.

    `redirected=True` says the call itself redirects at least one std stream
    (capture_output, stdout=, stderr=, stdin=, input=, check_output): Popen then
    already hands the child explicit handles, so forwarding ours would clash with
    the call's own arguments and only the flag is added.
    """
    kw = dict(extra)
    # Our own buffered text must land before the child's, or the two interleave
    # out of order on a shared pipe (a pipe-attached Python buffers in blocks, so
    # "running suite..." would otherwise surface AFTER the suite's output).
    for s in (sys.stdout, sys.stderr):
        try:
            s.flush()
        except Exception:
            pass
    if sys.platform != "win32":
        return kw
    if not kw.get("creationflags", 0) & _PRIORITY_CLASSES:   # a caller that names a priority class keeps it (status checks must not starve)
        kw["creationflags"] = kw.get("creationflags", 0) | child_class()
    if not _SHARED_CONSOLE:
        if has_console():
            return kw
        if not _adopt_shared_console():
            pass  # fall back: CREATE_NO_WINDOW per child
    if _SHARED_CONSOLE:
        # Shared hidden console: no flag (no new conhost), but our std handles
        # are not that console's, so forward them explicitly as before.
        if redirected:
            return kw
        for name, fd in (("stdin", 0), ("stdout", 1), ("stderr", 2)):
            kw.setdefault(name, _std_arg(fd))
        return kw
    kw["creationflags"] = kw.get("creationflags", 0) | CREATE_NO_WINDOW
    if redirected:
        return kw
    for name, fd in (("stdin", 0), ("stdout", 1), ("stderr", 2)):
        kw.setdefault(name, _std_arg(fd))
    return kw


def test_release_text_contracts():
    """Release templates remain usable and do not advertise the retired launcher."""
    import re
    from pathlib import Path
    root = Path(__file__).resolve().parents[1]
    readme = (root / "README.md").read_text(encoding="utf-8")
    assert "mc2-launcher.exe" not in readme
    install = (root / "release/INSTALL.txt").read_text(encoding="ascii")
    assert "both campaign zips or none" in install
    assert "copy your own campaigns from the old mods folder" in install
    import release_update
    assert len(release_update.INSTALL_SPAN.findall(install)) == 1
    release = (root / "release/RELEASE_README.md").read_text(encoding="utf-8")
    assert len(release_update.README_SPAN.findall(release)) == 1
    for name in ("tools/farm/mac_perf.py", "tools/ops/farm_feeder.py"):
        source = (root / name).read_text(encoding="utf-8")
        assert not re.search(r"(?:192\.168|100\.\d+\.\d+\.\d+)", source)
        assert "Set MC2_FARM_MAC" in source
