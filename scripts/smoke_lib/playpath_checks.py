"""Play-path gate checks: what a hung, ghosted or silently dying game leaves behind, and window-message focus changes.

Used by scripts/run_player_path.py for scenarios that declare `#! watch`. Nothing here takes the owner's focus or mouse: focus
changes are window messages and ShowWindow calls with the no-activate flags, sent to the engine's own (off-screen) window.
"""
from __future__ import annotations

import ctypes
import json
import os
import re
import time
from ctypes import wintypes
from pathlib import Path

HITCH_LIMIT_MS = 250.0      # a frame this long after the load is a hang the player feels
LOADED_LIMIT_MS = 10000.0   # owner 12-17: the merge gate shares a loaded PC, so load/stall/hitch limits relax to 10 s there;
                            # a real hang still fails (MAIN_STALL begin with no end = hang-kill -> no EXIT_REASON, crash bundle)
SLOW_LOAD_WARN_ONLY = False  # strict again: mission-load-stalls-1 landed (the owner 12-01 warn-only window is closed)
BLANK_MIN_DISTINCT = 12     # sampled byte values in a drawn screen; a blank clear colour has 1-3
WM_NULL, WM_ACTIVATE, WM_CLOSE = 0x0000, 0x0006, 0x0010
SW_SHOWNOACTIVATE, SW_SHOWMINNOACTIVE = 4, 7
SMTO_ABORTIFHUNG = 0x0002
PROCESS_TERMINATE, SYNCHRONIZE, QUERY_LIMITED = 0x0001, 0x00100000, 0x1000
STILL_ACTIVE = 259
RESPOND_MS = 4000           # SendMessageTimeout: a window thread silent this long is hung

if os.name == "nt":
    _k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _u32 = ctypes.WinDLL("user32", use_last_error=True)
    _k32.OpenProcess.restype = wintypes.HANDLE
    _k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    _k32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
    _k32.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
    _k32.CloseHandle.argtypes = [wintypes.HANDLE]
    _u32.ShowWindow.argtypes = [wintypes.HWND, ctypes.c_int]
    _u32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    _u32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    _u32.SendMessageTimeoutW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM, wintypes.UINT, wintypes.UINT,
                                         ctypes.POINTER(ctypes.c_size_t)]
    _u32.SendMessageTimeoutW.restype = wintypes.LPARAM
    _u32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]


class Proc:
    """A process the harness started or was told about (the relaunched child): liveness and exit code from a held handle."""

    def __init__(self, pid: int):
        self.pid = pid
        self.handle = _k32.OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | QUERY_LIMITED, False, pid)

    def code(self):
        """Exit code, or None while running (or when the handle could not be opened)."""
        if not self.handle:
            return None
        c = wintypes.DWORD()
        if not _k32.GetExitCodeProcess(self.handle, ctypes.byref(c)):
            return None
        return None if c.value == STILL_ACTIVE else c.value

    def alive(self) -> bool:
        return bool(self.handle) and self.code() is None

    def terminate(self) -> None:
        if self.handle and self.alive():
            _k32.TerminateProcess(self.handle, 1)

    def close(self) -> None:
        if self.handle:
            _k32.CloseHandle(self.handle)
            self.handle = None


class _ProcessEntry(ctypes.Structure):
    _fields_ = [("dwSize", wintypes.DWORD), ("cntUsage", wintypes.DWORD), ("th32ProcessID", wintypes.DWORD),
                ("th32DefaultHeapID", ctypes.c_size_t), ("th32ModuleID", wintypes.DWORD), ("cntThreads", wintypes.DWORD),
                ("th32ParentProcessID", wintypes.DWORD), ("pcPriClassBase", ctypes.c_long), ("dwFlags", wintypes.DWORD),
                ("szExeFile", wintypes.WCHAR * 260)]


if os.name == "nt":
    _k32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    _k32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    _k32.Process32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(_ProcessEntry)]
    _k32.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(_ProcessEntry)]


def child_pids(parent: int, image: str = "mc2.exe") -> list:
    """Live processes whose parent is `parent`: a relaunched game the harness never saw a pid line for (11-28 orphan, PID 15988)."""
    snap = _k32.CreateToolhelp32Snapshot(0x2, 0)   # TH32CS_SNAPPROCESS
    if not snap or snap == wintypes.HANDLE(-1).value:
        return []
    out, entry = [], _ProcessEntry()
    entry.dwSize = ctypes.sizeof(_ProcessEntry)
    ok = _k32.Process32FirstW(snap, ctypes.byref(entry))
    while ok:
        if entry.th32ParentProcessID == parent and entry.th32ProcessID != parent and entry.szExeFile.lower() == image:
            out.append(int(entry.th32ProcessID))
        ok = _k32.Process32NextW(snap, ctypes.byref(entry))
    _k32.CloseHandle(snap)
    return out


def find_window(pid: int):
    """The engine's top-level SDL window of `pid`, or None."""
    found = []

    @ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)
    def cb(hwnd, _lp):
        owner = wintypes.DWORD()
        _u32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid:
            name = ctypes.create_unicode_buffer(64)
            _u32.GetClassNameW(hwnd, name, 64)
            if name.value.startswith("SDL_app"):
                found.append(hwnd)
        return True

    _u32.EnumWindows(cb, 0)
    return found[0] if found else None


def responds(hwnd, ms: int = RESPOND_MS) -> bool:
    """True when the window thread answers a message within `ms` (a ghosted / hung window never does)."""
    res = ctypes.c_size_t()
    return bool(_u32.SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, ms, ctypes.byref(res)))


def focus_cycle(pid: int, cycles: int, hold_s: float = 2.0) -> list:
    """Alt-tab as window messages: minimise without activating + WM_ACTIVATE inactive, hold, restore without activating + WM_ACTIVATE
    active. Returns a list of problems (empty = the window answered after every step)."""
    hwnd = find_window(pid)
    if not hwnd:
        return [f"focus cycle: no engine window for pid {pid}"]
    problems = []
    res = ctypes.c_size_t()
    for i in range(1, cycles + 1):
        _u32.ShowWindow(hwnd, SW_SHOWMINNOACTIVE)
        _u32.SendMessageTimeoutW(hwnd, WM_ACTIVATE, 0, 0, SMTO_ABORTIFHUNG, RESPOND_MS, ctypes.byref(res))
        time.sleep(hold_s)
        if not responds(hwnd):
            problems.append(f"focus cycle {i}: window not responding while minimised/unfocused")
            break
        _u32.ShowWindow(hwnd, SW_SHOWNOACTIVATE)
        _u32.SendMessageTimeoutW(hwnd, WM_ACTIVATE, 1, 0, SMTO_ABORTIFHUNG, RESPOND_MS, ctypes.byref(res))
        time.sleep(hold_s)
        if not responds(hwnd):
            problems.append(f"focus cycle {i}: window not responding after restore (present hang)")
            break
    return problems


def close_window(pid: int) -> bool:
    """Post WM_CLOSE, the way the title-bar X or a task-manager 'end task' asks the game to quit."""
    hwnd = find_window(pid)
    return bool(hwnd and _u32.PostMessageW(hwnd, WM_CLOSE, 0, 0))


def trace_events(path: Path, offset: int) -> list:
    """diagnostic_trace.jsonl events appended since `offset` (the whole file when it was truncated)."""
    try:
        data = path.read_bytes()
    except OSError:
        return []
    if offset > len(data):
        offset = 0
    out = []
    for line in data[offset:].decode("utf-8", "replace").splitlines():
        try:
            out.append(json.loads(line))
        except ValueError:
            pass
    return out


def trace_size(path: Path) -> int:
    try:
        return path.stat().st_size
    except OSError:
        return 0


def exit_problems(events: list, pids: set, hitch_ms: list, crash_dirs: list, gate_load=False, check_exit=True) -> list:
    """Verdict on a play-path run from the diagnostic trace of its processes (parent and relaunched children)."""
    mine = [e for e in events if e.get("pid") in pids]
    problems = []
    nightly = os.environ.get("MC2_GATE_NIGHTLY") == "1"
    for e in mine:
        if e.get("tag") == "SLOW_LOAD":
            data = e.get("data") or {}
            gap = max(data.get("gap_ms", 0), data.get("real_pump_gap_ms", 0), data.get("watchdog_late_ms", 0))
            limit = LOADED_LIMIT_MS if gate_load else 2000
            if gap > 2000:
                message = f"SLOW_LOAD {gap} ms > {limit:.0f} ms pid={e.get('pid')} frame={e.get('frame')}"
                if gap <= limit:
                    print(f"WARN: SLOW_LOAD {gap} ms > 2000 ms pid={e.get('pid')} frame={e.get('frame')} (loaded merge host: limit {limit:.0f} ms)", flush=True)
                elif SLOW_LOAD_WARN_ONLY:
                    print(f"WARN: {message} (warn-only until mission-load-stalls-1)", flush=True)
                else:
                    problems.append(message)
        if e.get("tag") == "MAIN_STALL" and (e.get("data") or {}).get("event") == "begin":
            message = f"MAIN_STALL begin gap_ms={(e.get('data') or {}).get('gap_ms')} pid={e.get('pid')} frame={e.get('frame')}"
            stall = max(((x.get("data") or {}).get("gap_ms") or 0 for x in mine
                         if x.get("tag") == "MAIN_STALL" and x.get("pid") == e.get("pid")), default=0)
            if not nightly and e.get("frame") == 0:
                print(f"WARN: {message} (startup)", flush=True)
            elif gate_load and stall <= LOADED_LIMIT_MS:
                print(f"WARN: {message} (loaded merge host: longest stall {stall} ms <= {LOADED_LIMIT_MS:.0f} ms)", flush=True)
            else:
                problems.append(message)
    reasons = {e.get("pid"): (e.get("data") or {}).get("reason") for e in mine if e.get("tag") == "EXIT_REASON"}
    for pid in sorted(pids) if check_exit else ():
        if pid not in reasons:
            problems.append(f"no EXIT_REASON record for pid {pid} (hard exit, hang-kill or crash)")
    for ms in hitch_ms:
        if ms <= HITCH_LIMIT_MS:
            continue
        message = f"frame {ms:.0f} ms > {HITCH_LIMIT_MS:.0f} ms after load"
        if gate_load and ms <= LOADED_LIMIT_MS:
            print(f"WARN: {message} (loaded merge host: limit {LOADED_LIMIT_MS:.0f} ms)", flush=True)
        else:
            problems.append(message)
    problems += [f"crash bundle {d}" for d in crash_dirs]
    return problems


HITCH_RE = re.compile(r"\[HITCH v2\] frame=(\d+) ms=([0-9.]+)")


def hitch_ms(text: str) -> list:
    """Frame times of every [HITCH v2] line except the frames that carry a mission load (the first one, and the first after each
    save load or save write), and screenshot readbacks requested by the harness. Gameplay frames keep the hard ceiling."""
    out, skip = [], True
    shot_frame = -2
    for line in text.splitlines():
        if "[SCREENSHOT v1] wrote " in line:
            frame = re.search(r"\bframe (\d+)\)", line)
            shot_frame = int(frame.group(1)) if frame else -2
            continue
        if "[SAVELOAD] op=load_begin" in line or "[SAVELOAD] op=save" in line:
            skip = True
            continue
        m = HITCH_RE.search(line)
        if not m:
            continue
        if skip:
            skip = False
            continue
        if int(m.group(1)) <= shot_frame + 1:
            continue
        out.append(float(m.group(2)))
    return out


def blank_problem(path: Path) -> str:
    """'' when the TGA looks drawn; else why not (missing, one flat colour, white/black wash)."""
    try:
        raw = path.read_bytes()
    except OSError:
        return "capture missing"
    pix = raw[18:]
    if len(pix) < 4096:
        return "capture empty"
    sample = pix[::61]
    distinct = len(set(sample))
    white = sum(1 for b in sample if b >= 245) / len(sample)
    black = sum(1 for b in sample if b <= 8) / len(sample)
    if distinct < BLANK_MIN_DISTINCT:
        return f"flat frame ({distinct} distinct byte values)"
    if white > 0.97 or black > 0.97:
        return f"{'white' if white > black else 'black'} wash ({max(white, black):.0%})"
    return ""
