"""Host OS operations for background harnesses; policy stays with the callers."""
from __future__ import annotations

import ctypes
import os
import subprocess
import sys
import time
from pathlib import Path
from typing import List, Optional

_PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
_STILL_ACTIVE = 259
ENGINE_IMAGES = frozenset({"mc2.exe", "mc2-asan.exe", "mc2", "editrel.exe", "mission editor.exe"})

#: Where agents run their own games from (slot scratch, slot worktrees, lane installs). An engine whose image lives here is a LANE's
#: process, never the owner's: classifying a hung lane editor as the owner's game blocked every lane game for an hour (2026-12-08).
LANE_ROOTS = ("d:/mc2-tmp/", "g:/mc2-tmp/", "e:/mc2-tmp/", "a:/games/mc2-slot", "d:/mc2-installs/", "g:/mc2-installs/", "a:/mc2-installs/", "a:/mc2-tmp/", "a:/mc2-seed/")   # 12-16: F: is the lane drive; old G: roots kept for a stray image; 12-17: A: homes off the full F: (pc_run puts new installs next to the seed, A:/mc2-seed/<leaf>)
LANE_ROOTS += ("d:/mc2-seed/",)   # 12-22: where new lane installs go (smoke_lib/paths.py lane_home)
#: The owner's own installs sit under a lane root; they stay the owner's.
OWNER_INSTALL_PREFIXES = ("d:/mc2-seed/owner-test-", "d:/mc2-installs/owner-test-", "g:/mc2-installs/owner-test-", "a:/mc2-installs/owner-test-", "a:/mc2-seed/owner-test-")


def is_lane_image(path: Optional[str]) -> bool:
    """True when `path` (an engine image path, any case or slash style) is under a lane root and not an owner install."""
    if not path:
        return False
    norm = str(path).replace("\\", "/").casefold()
    return norm.startswith(LANE_ROOTS) and not norm.startswith(OWNER_INSTALL_PREFIXES)


_ERROR_INVALID_PARAMETER = 87     # OpenProcess on a pid with no process behind it
_ERROR_NO_MORE_FILES = 18         # Process32NextW at the normal end of the snapshot
_k32 = None


class EnumerationError(OSError):
    """The process inventory could not be read completely: callers must not read the result as "no engine is running"."""


def _kernel32():
    """kernel32 with use_last_error, so the error of a failed call survives until _last_error() reads it."""
    global _k32
    if _k32 is None:
        import ctypes
        _k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    return _k32


def _last_error() -> int:
    import ctypes
    return ctypes.get_last_error()


def _open(pid: int):
    return _kernel32().OpenProcess(_PROCESS_QUERY_LIMITED_INFORMATION, 0, int(pid))


def pid_alive(pid: int) -> bool:
    """True if a process with this pid exists on this host. Never sends a signal."""
    if pid <= 0:
        return False
    if os.name == "nt":
        import ctypes
        k32 = ctypes.windll.kernel32
        h = _open(pid)
        if not h:
            # Only "no such process" is death; access denied (a live runner that refuses the query) and any other error are alive,
            # so an orphan check never authorizes a kill on a process it merely could not open (Astra #66).
            return _last_error() != _ERROR_INVALID_PARAMETER
        try:
            code = ctypes.c_ulong(0)
            if not k32.GetExitCodeProcess(h, ctypes.byref(code)):
                return True
            return code.value == _STILL_ACTIVE
        finally:
            k32.CloseHandle(h)
    if sys.platform == "linux":
        try:
            if Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0] == "Z":
                return False  # Exited children remain in /proc until their parent reaps them.
        except (OSError, IndexError):
            pass
    try:
        os.kill(int(pid), 0)    # POSIX only: signal 0 sends nothing
    except ProcessLookupError:
        return False
    except OSError:
        return True
    return True


def process_create_time(pid: int) -> Optional[int]:
    """Stable start token (Windows FILETIME or Linux boot ticks); None if unknown."""
    if sys.platform == "linux" and pid > 0:
        try:
            # /proc stat field 22: boot-relative start ticks, stable across PID reuse.
            return int(Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[19])
        except (OSError, ValueError, IndexError):
            return None
    if sys.platform == "darwin" and pid > 0:
        import psutil
        try:
            return int(psutil.Process(pid).create_time() * 1_000_000)
        except psutil.Error:
            return None
    if os.name != "nt" or pid <= 0:
        return None
    import ctypes
    from ctypes import wintypes
    k32 = ctypes.windll.kernel32
    h = _open(pid)
    if not h:
        return None
    try:
        c, e, k, u = (wintypes.FILETIME() for _ in range(4))
        if not k32.GetProcessTimes(h, ctypes.byref(c), ctypes.byref(e), ctypes.byref(k), ctypes.byref(u)):
            return None
        return (c.dwHighDateTime << 32) | c.dwLowDateTime
    finally:
        k32.CloseHandle(h)


def boot_clock() -> float:
    """Seconds this PC has run since it started: the same number in every process, moved neither by a change of the wall clock nor by sleep. Not
    time.monotonic(): its origin depends on the Python version (3.13 changed it), and two lanes need not run the same one."""
    if sys.platform == "win32":
        ticks = ctypes.c_ulonglong()                       # 100 ns
        _kernel32().QueryUnbiasedInterruptTime(ctypes.byref(ticks))
        return ticks.value / 1e7
    return time.clock_gettime(time.CLOCK_MONOTONIC)


# ---------------------------------------------------------------- a game ends with its runner
# WHY: Windows does not end a child with its parent. A runner that was killed left its game playing on the graphics card, and the next run started
# beside it (launch queue slice 4, 12-22). A job object with KILL_ON_JOB_CLOSE ends what is in it when its last handle goes, and the kernel closes
# the handles of a process however that process ends. Only a game this process has just created is put in: no other process can end up there.
CREATE_SUSPENDED = 0x00000004
_KILL_ON_JOB_CLOSE = 0x00002000
_JOB_EXTENDED_LIMITS = 9
_game_job = None          # this process's job; the handle is not inheritable, so no child keeps it open


def _make_game_job() -> int:
    """A job whose members end when this process ends. Raises OSError."""
    from ctypes import wintypes

    class Basic(ctypes.Structure):
        _fields_ = [("PerProcessUserTimeLimit", ctypes.c_longlong), ("PerJobUserTimeLimit", ctypes.c_longlong), ("LimitFlags", wintypes.DWORD),
                    ("MinimumWorkingSetSize", ctypes.c_size_t), ("MaximumWorkingSetSize", ctypes.c_size_t), ("ActiveProcessLimit", wintypes.DWORD),
                    ("Affinity", ctypes.c_size_t), ("PriorityClass", wintypes.DWORD), ("SchedulingClass", wintypes.DWORD)]

    class Extended(ctypes.Structure):
        _fields_ = [("Basic", Basic), ("IoInfo", ctypes.c_ulonglong * 6), ("ProcessMemoryLimit", ctypes.c_size_t), ("JobMemoryLimit", ctypes.c_size_t),
                    ("PeakProcessMemoryUsed", ctypes.c_size_t), ("PeakJobMemoryUsed", ctypes.c_size_t)]
    k32 = _kernel32()
    k32.CreateJobObjectW.argtypes, k32.CreateJobObjectW.restype = [ctypes.c_void_p, wintypes.LPCWSTR], wintypes.HANDLE
    k32.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    job = k32.CreateJobObjectW(None, None)
    if not job:
        raise ctypes.WinError(_last_error())
    limits = Extended()
    limits.Basic.LimitFlags = _KILL_ON_JOB_CLOSE
    if not k32.SetInformationJobObject(job, _JOB_EXTENDED_LIMITS, ctypes.byref(limits), ctypes.sizeof(limits)):
        error = ctypes.WinError(_last_error())
        k32.CloseHandle(wintypes.HANDLE(job))
        raise error
    return job


def end_with_this_process(proc: "subprocess.Popen") -> str:
    """Tie a child this process has just created (CREATE_SUSPENDED: it has not run yet) to the life of this process, then let it run. -> '' or why it
    is not tied: it runs all the same, and the queue counts it as using the card after its runner's death (host_lease._in_the_way). A job inside the
    lane's own job is allowed since Windows 8. A child that cannot be started is ended and raises."""
    global _game_job
    from ctypes import wintypes
    k32, why = _kernel32(), ""
    try:
        try:
            _game_job = _game_job or _make_game_job()
            k32.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
            if not k32.AssignProcessToJobObject(_game_job, int(proc._handle)):
                raise ctypes.WinError(_last_error())
        except OSError as exc:
            why = str(exc)
        resume = ctypes.WinDLL("ntdll").NtResumeProcess      # subprocess closes the thread handle ResumeThread would need
        resume.argtypes, resume.restype = [wintypes.HANDLE], ctypes.c_long
        status = resume(int(proc._handle))
        if status < 0:
            raise OSError(f"the game (pid {proc.pid}) could not be started: NtResumeProcess {status & 0xFFFFFFFF:#x}")
    except BaseException:
        proc.kill()
        raise
    return why


class _PROCESSENTRY32W:
    """Built lazily: ctypes structures are only needed on Windows."""
    _cls = None

    @classmethod
    def get(cls):
        if cls._cls is None:
            import ctypes

            class PROCESSENTRY32W(ctypes.Structure):
                _fields_ = [("dwSize", ctypes.c_ulong), ("cntUsage", ctypes.c_ulong), ("th32ProcessID", ctypes.c_ulong),
                            ("th32DefaultHeapID", ctypes.POINTER(ctypes.c_ulong)), ("th32ModuleID", ctypes.c_ulong),
                            ("cntThreads", ctypes.c_ulong), ("th32ParentProcessID", ctypes.c_ulong),
                            ("pcPriClassBase", ctypes.c_long), ("dwFlags", ctypes.c_ulong), ("szExeFile", ctypes.c_wchar * 260)]
            cls._cls = PROCESSENTRY32W
        return cls._cls


def engine_processes(images=ENGINE_IMAGES, exclude: Optional[set] = None, *, strict: bool = False) -> List[tuple]:
    """Running engine processes as (pid, image name), read from a Toolhelp snapshot: no subprocess, no desktop call, never kills.
    WHY here and not behind the cursor-guard switch: whether another lane's engine is running is a fact the lease needs in every
    environment, including one that has the test switch set.
    strict=True raises EnumerationError when the snapshot could not be read completely, instead of returning what was read: a safety
    check (the host lease) must not read a failed scan as "no engine is running" (Astra #67)."""
    if sys.platform == "linux":
        out = []
        for entry in Path("/proc").glob("[0-9]*"):
            try:
                pid = int(entry.name)
                name = (entry / "comm").read_text().strip()
                if name in images and pid not in (exclude or set()):
                    out.append((pid, name))
            except (OSError, ValueError):
                continue
        return out
    if sys.platform == "darwin":
        import psutil
        return [(p.pid, p.info["name"]) for p in psutil.process_iter(["name"])
                if p.info["name"] in images and p.pid not in (exclude or set())]
    if os.name != "nt":
        return []
    import ctypes
    exclude = exclude or set()
    out: List[tuple] = []
    failed = None
    try:
        k32 = _kernel32()
        k32.CreateToolhelp32Snapshot.restype = ctypes.c_void_p
        snap = k32.CreateToolhelp32Snapshot(0x00000002, 0)            # TH32CS_SNAPPROCESS
        if not snap or snap == ctypes.c_void_p(-1).value:
            failed = f"CreateToolhelp32Snapshot failed (error {_last_error()})"
        else:
            try:
                entry = _PROCESSENTRY32W.get()()
                entry.dwSize = ctypes.sizeof(entry)
                ok = k32.Process32FirstW(ctypes.c_void_p(snap), ctypes.byref(entry))
                if not ok:
                    failed = f"Process32FirstW failed (error {_last_error()})"
                while ok:
                    name = entry.szExeFile
                    if name.lower() in images and entry.th32ProcessID not in exclude:
                        out.append((int(entry.th32ProcessID), name))
                    ok = k32.Process32NextW(ctypes.c_void_p(snap), ctypes.byref(entry))
                    if not ok and _last_error() != _ERROR_NO_MORE_FILES:
                        failed = f"Process32NextW stopped early (error {_last_error()})"
            finally:
                k32.CloseHandle(ctypes.c_void_p(snap))
    except Exception as ex:  # noqa: BLE001
        failed = f"{type(ex).__name__}: {ex}"
    if failed and strict:
        raise EnumerationError(f"engine process enumeration incomplete: {failed}")
    return out


def image_path(pid: int) -> Optional[str]:
    """Full path of the process image, lower-cased with forward slashes; None if unknown."""
    if sys.platform == "linux" and pid > 0:
        try:
            return _norm(os.readlink(f"/proc/{pid}/exe"))
        except OSError:
            return None
    if sys.platform == "darwin" and pid > 0:
        import psutil
        try:
            return _norm(psutil.Process(pid).exe())
        except psutil.Error:
            return None
    if os.name != "nt" or pid <= 0:
        return None
    import ctypes
    from ctypes import wintypes
    k32 = ctypes.windll.kernel32
    h = _open(pid)
    if not h:
        return None
    try:
        buf = ctypes.create_unicode_buffer(1024)
        n = wintypes.DWORD(len(buf))
        if not k32.QueryFullProcessImageNameW(h, 0, buf, ctypes.byref(n)):
            return None
        return _norm(buf.value)
    finally:
        k32.CloseHandle(h)


def end_process(pid: int, created: Optional[int], image: Optional[str]) -> bool:
    """End the process `pid` (Windows) when it is still the one that started at `created` from `image`. One handle for the look and the kill: the
    number cannot pass to another process in between. False: it is another one, it is gone, or Windows refused. Does not wait for its end."""
    from ctypes import wintypes
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)      # an instance of its own: the types below are not for the other callers
    k32.OpenProcess.argtypes, k32.OpenProcess.restype = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD], wintypes.HANDLE
    k32.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
    k32.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]
    k32.TerminateProcess.argtypes, k32.CloseHandle.argtypes = [wintypes.HANDLE, wintypes.UINT], [wintypes.HANDLE]
    if not created or not image or pid <= 0:
        return False
    handle = k32.OpenProcess(_PROCESS_QUERY_LIMITED_INFORMATION | 0x0001, False, int(pid))      # PROCESS_TERMINATE
    if not handle:
        return False
    try:
        times = [wintypes.FILETIME() for _ in range(4)]
        name, size = ctypes.create_unicode_buffer(1024), wintypes.DWORD(1024)
        if not k32.GetProcessTimes(handle, *map(ctypes.byref, times)) or not k32.QueryFullProcessImageNameW(handle, 0, name, ctypes.byref(size)):
            return False
        same = (times[0].dwHighDateTime << 32 | times[0].dwLowDateTime) == created and _norm(name.value) == image
        return bool(same and k32.TerminateProcess(handle, 1))
    finally:
        k32.CloseHandle(handle)


def _norm(p: str) -> str:
    path = str(p).replace("\\", "/")
    return path.casefold() if os.name == "nt" else path



from contextlib import contextmanager


def _console_child():
    """scripts/console_child.py, or None where only smoke_lib was copied (a farm host)."""
    scripts = str(Path(__file__).resolve().parents[1])
    if scripts not in sys.path:
        sys.path.append(scripts)
    try:
        import console_child
        return console_child
    except ImportError:
        return None


def keep_priority(on: bool) -> None:
    """From keep_priority(True) to keep_priority(False) this process is not idle: a merge window waits for what it holds."""
    cc = _console_child()
    if cc:
        (cc.take_hold if on else cc.drop_hold)()


@contextmanager
def _hold_priority():
    keep_priority(True)
    try:
        yield
    finally:
        keep_priority(False)


FILE_LOCK_REPORT_S = 30.0
FILE_LOCK_BOUND_S = 600.0


@contextmanager
def file_lock(fh, what: str = "queue lock", bound_s: float = FILE_LOCK_BOUND_S):
    """Exclusive lock on `fh`. While it waits (Windows) it prints a bounded_wait countdown line every 30 s and raises TimeoutError after `bound_s`.
    The holder is never Idle (console_child.hold_priority): a merge window takes the same locks."""
    with _hold_priority():
        with _file_lock(fh, what, bound_s):
            yield


@contextmanager
def _file_lock(fh, what: str, bound_s: float):
    if sys.platform == "win32":
        import msvcrt
        try:
            from . import bounded_wait
        except ImportError:
            import bounded_wait                   # type: ignore
        if fh.tell() == 0:
            fh.write(b"0")
            fh.flush()
        start = last = time.monotonic()
        while True:
            fh.seek(0)
            try:
                msvcrt.locking(fh.fileno(), msvcrt.LK_NBLCK, 1)
                break
            except OSError:
                now = time.monotonic()
                left = bound_s - (now - start)
                if left <= 0:
                    raise TimeoutError(f"{what}: still held by another process after {bound_s:.0f} s")
                if now - last >= FILE_LOCK_REPORT_S:
                    last = now
                    print(bounded_wait.countdown_line(what, "held by another process", left, bound_s), file=sys.stderr, flush=True)
                time.sleep(0.02)
    else:
        import fcntl
        fcntl.flock(fh, fcntl.LOCK_EX)
    try:
        yield
    finally:
        if sys.platform == "win32":
            fh.seek(0)
            msvcrt.locking(fh.fileno(), msvcrt.LK_UNLCK, 1)
        else:
            fcntl.flock(fh, fcntl.LOCK_UN)


def keep_display_on() -> bool:
    if sys.platform != "win32":
        return False
    try:
        import ctypes
        prev = ctypes.windll.kernel32.SetThreadExecutionState(0x80000003)
        return prev != 0
    except Exception:
        return False


def startupinfo(show_window: bool = False):
    """Nonactivating Windows startup info; no desktop calls on POSIX."""
    if sys.platform != "win32":
        return None
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 4 if show_window else 7
    return si


def user32():
    """No-op on hosts without the Windows desktop API."""
    if sys.platform != "win32":
        return None
    try:
        return ctypes.windll.user32
    except Exception:
        return None
