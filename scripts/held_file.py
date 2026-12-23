"""A pdb that a running program holds open must not stop a link: move_aside() frees its name, holders() names who holds it.

WHY: an exe carries the absolute path of the pdb it was linked with. A game that was built in one folder and runs in another opens the pdb in the
build folder for its crash report and keeps it open and mapped. link.exe then ends with LNK1201 (merge-1223-164852, 12-23 16:55). Windows refuses to
delete or overwrite a mapped file but lets it be renamed, and the program goes on reading the renamed file.
Standard library only: link_launcher.py runs under `python -S -E`.
"""
import ctypes
import glob
import os
import time

MARK = ".held-"


def holders(path):
    """['mw4.exe (pid 123)', ...]: the programs that have `path` open (Windows Restart Manager, only asked); [] when none or unknown."""
    if os.name != "nt":
        return []
    from ctypes import wintypes as w

    class Process(ctypes.Structure):
        _fields_ = [("pid", w.DWORD), ("start", w.FILETIME), ("app", w.WCHAR * 256), ("service", w.WCHAR * 64), ("kind", ctypes.c_int),
                    ("status", w.ULONG), ("session", w.DWORD), ("restartable", w.BOOL)]

    try:
        rm = ctypes.WinDLL("rstrtmgr")
        session, key = w.DWORD(), ctypes.create_unicode_buffer(33)
        if rm.RmStartSession(ctypes.byref(session), 0, key):
            return []
        try:
            files = (w.LPCWSTR * 1)(os.path.abspath(path))
            if rm.RmRegisterResources(session, 1, files, 0, None, 0, None):
                return []
            need, got, why = w.UINT(), w.UINT(32), w.DWORD()
            info = (Process * 32)()
            if rm.RmGetList(session, ctypes.byref(need), ctypes.byref(got), info, ctypes.byref(why)):
                return []
            return [f"{p.app} (pid {p.pid})" for p in info[:got.value]]
        finally:
            rm.RmEndSession(session)
    except (OSError, AttributeError):
        return []


def drop_leftovers(path):
    """Delete the copies an earlier link moved aside; one that is still held stays for the next link."""
    for old in glob.glob(glob.escape(path) + MARK + "*"):
        try:
            os.remove(old)
        except OSError:
            pass


def move_aside(path):
    """Free the name `path` when its file cannot be deleted. '' when there was nothing to do, else one line that says what was done."""
    drop_leftovers(path)
    try:
        os.remove(path)
        return ""
    except FileNotFoundError:
        return ""
    except OSError:
        pass
    who = ", ".join(holders(path)) or "an unknown program"
    aside = f"{path}{MARK}{os.getpid()}-{int(time.time())}"
    try:
        os.rename(path, aside)
    except OSError as exc:
        return f"HELD FILE {path} is held by {who} and cannot be moved ({exc.strerror}); the link will fail and is no fault of the code"
    return f"held file {path} (by {who}) moved aside to {os.path.basename(aside)}; the next link deletes it"


if __name__ == "__main__":   # `py -3 scripts/held_file.py <file>`: who holds it (merge_run asks this after a link that could not write)
    import sys
    print(", ".join(holders(sys.argv[1])))
