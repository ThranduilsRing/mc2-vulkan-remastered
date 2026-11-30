"""One portable process layer for the Python tools and tests.

Every tool used to shell out to tasklist / taskkill / wmic / PowerShell for its process needs, which tied the harness
to Windows (wmic is removed from current Windows 11 builds, so those sites were already a latent break). This module is
the one place that knows how:

  * spawn() / run() start a CONSOLE TOOL. On Windows they go through console_child.child_kwargs() and nothing else
    (no window, no conhost storm: read that module before touching the flags); off Windows they are plain subprocess
    calls. The game is never started here -- that goes through smoke_lib.nofocus.spawn.
  * find(), names(), pid_alive(), pid_name(), exe_path(), command_line() read the process inventory through psutil.
  * kill() ends one pid; kill_tree() also the descendants it had when called. Neither takes an image name: a
    name-wide kill would end the owner's own game or another lane's run (check-background-launch RULE 13b).
  * wait() blocks for processes to end.

A value that cannot be read for ONE process (another user's process, one that is exiting) is reported as absent or
empty, as the console tools did. An inventory that cannot be read AT ALL raises InventoryUnavailable (an OSError), so
a safety check stays fail-closed and a caller that used to treat a failed console tool as "unknown" still can.
"""
from __future__ import annotations

import os
import signal
import subprocess
import sys

try:
    import psutil
except ImportError:  # spawn/kill of a pid we hold still work; the inventory raises InventoryUnavailable
    psutil = None

try:
    from . import console_child
except ImportError:  # scripts/ itself on sys.path
    import console_child


class InventoryUnavailable(OSError):
    """The process inventory could not be read (psutil missing, or its query failed)."""


def _psutil():
    if psutil is None:
        raise InventoryUnavailable("psutil is not installed")
    return psutil


def _is_windows() -> bool:
    return sys.platform == "win32"


def _pid(pid) -> int:
    """The pid of an int or of a Popen. Anything else (an image name) is refused: kills are per pid, never per name."""
    pid = getattr(pid, "pid", pid)
    if isinstance(pid, bool) or not isinstance(pid, int):
        raise TypeError(f"expected a pid, got {pid!r} (a kill by image name would end every lane's process)")
    return pid


def spawn(cmd, *, redirected: bool = False, **kw) -> subprocess.Popen:
    """Start a console tool. `redirected` is console_child.child_kwargs' (True when a std stream is captured or piped)."""
    if _is_windows():
        return subprocess.Popen(cmd, **console_child.child_kwargs(redirected=redirected, **kw))
    # background-launch: allow POSIX branch: a plain spawn, there is no console window to hide
    return subprocess.Popen(cmd, **kw)


def run(cmd, *, redirected: bool = False, timeout: float | None = None, **kw) -> subprocess.CompletedProcess:
    """spawn() and wait for it; `timeout` kills and reaps the child when it passes."""
    if _is_windows():
        return subprocess.run(cmd, timeout=timeout, **console_child.child_kwargs(redirected=redirected, **kw))
    # background-launch: allow POSIX branch: a plain spawn, there is no console window to hide
    return subprocess.run(cmd, timeout=timeout, **kw)


def _processes() -> list:
    ps = _psutil()
    try:
        return list(ps.process_iter(["pid", "name"]))
    except (ps.Error, OSError) as exc:
        raise InventoryUnavailable(str(exc)) from exc


def names() -> set[str]:
    """Lower-cased image name of every running process (for an inventory-wide check such as "is any cl.exe running")."""
    return {(p.info.get("name") or "").casefold() for p in _processes()}


def find(*, name=None, pid=None, cmdline=None) -> list:
    """Running processes that match every given test: image `name` (a str or an iterable of them, case-insensitive),
    `pid`, and `cmdline` (a case-insensitive substring of the command line, see command_line())."""
    wanted = None if name is None else {n.casefold() for n in ([name] if isinstance(name, str) else name)}
    needle = None if cmdline is None else cmdline.casefold()
    out = []
    for p in _processes():
        info = p.info
        if wanted is not None and (info.get("name") or "").casefold() not in wanted:
            continue
        if pid is not None and info.get("pid") != pid:
            continue
        if needle is not None and needle not in command_line(p).casefold():
            continue
        out.append(p)
    return out


def pid_alive(pid: int) -> bool:
    """True while `pid` exists."""
    return _psutil().pid_exists(_pid(pid))


def pid_name(pid: int) -> str:
    """Image name of `pid`, '' when it is gone or cannot be read."""
    ps = _psutil()
    try:
        return ps.Process(_pid(pid)).name() or ""
    except (ps.Error, OSError):
        return ""


def exe_path(p) -> str:
    """Full image path of a process, '' when it cannot be read (another user's process, one that is exiting)."""
    try:
        return p.exe() or ""
    except (psutil.Error, OSError):
        return ""


def command_line(p) -> str:
    """The command line of a process as one text line, an argument with a space in it quoted; '' when it cannot be read."""
    try:
        args = p.cmdline()
    except (psutil.Error, OSError):
        return ""
    return " ".join(f'"{a}"' if " " in a and not a.startswith('"') else a for a in args)


def kill(pid, *, timeout: float = 5.0) -> bool:
    """End ONE pid with force, not its children. False when it was already gone."""
    ps = _psutil()
    try:
        target = ps.Process(_pid(pid))
    except ps.NoSuchProcess:
        return False
    try:
        target.kill()
        target.wait(timeout=timeout)
    except ps.TimeoutExpired:
        pass
    except ps.NoSuchProcess:
        return False
    return True


def kill_tree(pid, *, timeout: float = 5.0) -> bool:
    """End `pid` and every descendant it has now (what `taskkill /T` and killpg did). False when it was already gone.

    Off Windows a pid that leads its own process group (a start_new_session child) takes its whole group, so a
    descendant that was reparented on the way down goes too."""
    ps = _psutil()
    pid = _pid(pid)
    try:
        root = ps.Process(pid)
        family = [root, *root.children(recursive=True)]
    except ps.NoSuchProcess:
        return False
    if not _is_windows() and _leads_group(pid):
        try:
            os.killpg(pid, signal.SIGKILL)
        except ProcessLookupError:
            return False
    else:
        for p in family:
            try:
                p.kill()
            except ps.Error:
                pass
    ps.wait_procs(family, timeout=timeout)
    return True


def _leads_group(pid: int) -> bool:
    try:
        return os.getpgid(pid) == pid
    except OSError:
        return False


def wait(procs, timeout: float | None = None):
    """Block until every process (a pid, a Popen or a psutil.Process) has ended -> (gone, still_alive)."""
    ps = _psutil()
    targets = []
    for p in procs:
        try:
            targets.append(p if isinstance(p, ps.Process) else ps.Process(_pid(p)))
        except ps.NoSuchProcess:
            pass
    return ps.wait_procs(targets, timeout=timeout)
