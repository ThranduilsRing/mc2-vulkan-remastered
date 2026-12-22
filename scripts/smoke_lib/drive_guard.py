"""drive_guard.py -- refuse PC write roots on drives that are no longer what the tooling assumes (owner 12-16 22:44: "guards around G:").

WHY: 12-16 the G: scratch SSD died (SATA port 5, size 0). Windows then handed letters around: the 16 TB WD Ultrastar archive HDD came up as
G: for a while, then E: again. Every tool that writes G:/mc2-tmp, G:/mc2-proofs, G:/mc2-installs ... would have silently landed on the owner's
HDD (Movies/TV/Backups live there) or failed deep inside a lane. This module is the one check every scratch/proof/crash/install/ember root
resolver calls before it creates or writes anything.

Rules (Windows only; other hosts are never refused):
  * G:  refused unless the marker file G:/.mc2-scratch-ssd exists AND the volume is under 4 TiB AND not reported as an HDD.
  * E:  the archive HDD: refused for FAST roots (scratch, worktrees, installs, build caches, ember queue); BULK roots (proofs, crash
        dumps) only under E:/mc2-live/.
  * any drive: FAST roots refused on a network drive (N: pool share, ~63 MB/s) or on a volume of 4 TiB or more (a spinning archive).

  from smoke_lib import drive_guard
  drive_guard.check(path, drive_guard.FAST)      # returns str(path) or raises DriveRefused (an OSError, so launch error paths handle it)
  py -3 scripts/smoke_lib/drive_guard.py <path> [fast|bulk]    # exit 0 ok, 2 refused (prints why)
"""
from __future__ import annotations

import ctypes
import os
import shutil
import subprocess
import sys

try:
    from .paths import SCRATCH_ROOT
except ImportError:   # run as a script or loaded by path
    sys.path.append(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    from smoke_lib.paths import SCRATCH_ROOT

FAST, BULK = "fast", "bulk"
MARKER = ".mc2-scratch-ssd"
BULK_HOME_E = "E:/mc2-live"  # drive-path: ok the guard names the PC drives it polices
HUGE_BYTES = 4 * 2**40
NEW_HOMES = ("new homes: fast scratch/worktrees -> " + SCRATCH_ROOT + "; bulk proofs/crash dumps -> E:/mc2-live/ (HDD). "  # drive-path: ok user-facing new-home hint
             "Set MC2_SCRATCH_ROOT (scratch, worktree pool), MC2_WRITE_DRIVE (installs) or the tool's own override env ( MC2_INSTALL_ROOT, MC2_PC_RUN_PROOFS, MC2_MERGE_PROOFS, MC2_DISPATCH_LOGS, "
             "MC2_EMBER_ROOT ...) at a new home; a replacement G: SSD needs the marker file G:/.mc2-scratch-ssd")


class DriveRefused(OSError):
    pass


def _drive(path) -> str:
    d = os.path.splitdrive(os.fspath(path).replace("\\", "/"))[0].upper()
    return d if len(d) == 2 and d[1] == ":" else ""


def _drive_type(drive: str) -> int:
    """GetDriveTypeW: 0 unknown, 1 no root (letter unassigned), 2 removable, 3 fixed, 4 remote, 5 cdrom, 6 ramdisk."""
    try:
        return int(ctypes.windll.kernel32.GetDriveTypeW(drive + "\\"))
    except (AttributeError, OSError):
        return 0


def _total_bytes(drive: str):
    try:
        return shutil.disk_usage(drive + "/").total
    except OSError:
        return None


_MEDIA: dict = {}


def _media_type(drive: str) -> str:
    """'SSD' | 'HDD' | '' (unknown) for the physical disk behind a drive letter; cached per process (one PowerShell call)."""
    if drive not in _MEDIA:
        ps = (f"$p=Get-Partition -DriveLetter {drive[0]} -ErrorAction Stop; "
              "(Get-PhysicalDisk | Where-Object DeviceId -eq ([string]$p.DiskNumber)).MediaType")
        try:
            r = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True, timeout=30,
                               stdin=subprocess.DEVNULL, creationflags=0x08000000 if os.name == "nt" else 0)  # background-launch: allow console-less powershell disk probe, never the game
            _MEDIA[drive] = (r.stdout or "").strip().upper() if r.returncode == 0 else ""
        except (OSError, subprocess.TimeoutExpired):
            _MEDIA[drive] = ""
    return _MEDIA[drive]


def refusal(path, kind: str = FAST, *, is_windows=None, drive_type=_drive_type, total_bytes=_total_bytes, media_type=_media_type,
            exists=os.path.exists) -> str | None:
    """Why `path` may not be used as a `kind` root, or None when it may. Pure apart from the injectable probes."""
    if kind not in (FAST, BULK):
        raise ValueError(f"drive_guard: kind must be {FAST!r} or {BULK!r}, not {kind!r}")
    if is_windows is None and os.environ.get("PYTEST_CURRENT_TEST") and not os.environ.get("MC2_DRIVE_GUARD_LIVE"):
        return None   # unit tests of the wired tools never probe the live PC drives (this module's own tests inject the probes)
    if not (os.name == "nt" if is_windows is None else is_windows):
        return None
    drive = _drive(path)
    if not drive:
        return None
    norm = os.fspath(path).replace("\\", "/")
    if drive == "G:":
        if drive_type(drive) == 1:
            return "G: is not mounted (the scratch SSD died 12-16)"
        if not exists(f"G:/{MARKER}"):  # drive-path: ok the G: SSD marker
            return f"G: has no {MARKER} marker, so it is not the scratch SSD (12-16: the archive HDD was briefly lettered G:)"
        total = total_bytes(drive)
        if total is None or total >= HUGE_BYTES:
            return f"G: is {'unreadable' if total is None else f'{total / 2**40:.1f} TiB'}: not the scratch SSD"
        if media_type(drive) == "HDD":
            return "G: is an HDD: not the scratch SSD"
    if drive == "E:":
        if kind == FAST:
            return "E: is the archive HDD: no fast scratch, worktrees, installs or caches there"
        if not (norm.upper() + "/").startswith(BULK_HOME_E.upper() + "/"):
            return f"E: is the owner's archive HDD: bulk output goes only under {BULK_HOME_E}/"
    if kind == FAST:
        if drive_type(drive) == 4:
            return f"{drive} is a network drive: too slow for fast scratch"
        total = total_bytes(drive)
        if total is not None and total >= HUGE_BYTES:
            return f"{drive} is {total / 2**40:.1f} TiB (an archive HDD): too slow for fast scratch"
    return None


def check(path, kind: str = FAST, **probes) -> str:
    """str(path) when allowed, else raise DriveRefused naming the new homes."""
    why = refusal(path, kind, **probes)
    if why:
        raise DriveRefused(f"drive_guard: refusing {kind} path {os.fspath(path)}: {why}. {NEW_HOMES}")
    return os.fspath(path)


def main(argv=None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    if not argv or len(argv) > 2 or (len(argv) == 2 and argv[1] not in (FAST, BULK)):
        print(__doc__)
        return 64
    try:
        print(check(argv[0], argv[1] if len(argv) == 2 else FAST))
        return 0
    except DriveRefused as ex:
        print(ex)
        return 2


if __name__ == "__main__":
    sys.exit(main())
