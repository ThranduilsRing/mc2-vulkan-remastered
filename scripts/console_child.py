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

import os
import subprocess
import sys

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

    WHY: a lane/dispatch/service parent often carries %TEMP% = C:\\Users\\user\\AppData\\Local\\Temp; every cl/link/pytest/codex/node child then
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


def run_console(launch, argv, /, **kwargs):
    """Run Git or another console tool with the caller's subprocess API."""
    redirected = launch is subprocess.check_output or bool(
        {"capture_output", "input", "stdin", "stdout", "stderr"} & kwargs.keys()
    )
    return launch(argv, **child_kwargs(redirected=redirected, **kwargs))


_PRIORITY_CLASSES = 0x20 | 0x40 | 0x80 | 0x100 | 0x4000 | 0x8000   # NORMAL, IDLE, HIGH, REALTIME, BELOW_NORMAL, ABOVE_NORMAL


def child_kwargs(*, redirected: bool = False, **extra) -> dict:
    """Kwargs to splat into a console-child subprocess call.

    `subprocess.run(cmd, **console_child.child_kwargs())`. Returns `extra`
    unchanged off Windows; on Windows adds BELOW_NORMAL priority and, if needed,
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
        kw["creationflags"] = kw.get("creationflags", 0) | subprocess.BELOW_NORMAL_PRIORITY_CLASS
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
