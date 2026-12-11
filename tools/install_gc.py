"""Install GC policy for G:/mc2-installs (DISK-G-RCA-1211 fix 1): TTL classes, live-process check, scan/size helpers.

Pure policy + read-only helpers; lane_slot._gc does the (archive-then-rmtree) deletion. Nothing here deletes.

  TTL classes (hours since the newest file/dir mtime in the install):
    transient  2 h : detached-*, merge-* (not merge-gate), *-abbefore, A/B arms (*-tip, *-ctrl*, *-arm*, *-before, *-after, *-base), *.partial*
    lane       6 h : every other released lane install (default `lane_slot.py gc --hours`)
  Never: the shared protected list (scripts/smoke_lib/paths.py: owner-test-*, merge-gate, mod_smoke-stage, seeds, golden, mods),
         an install of an acquired slot / registered lane (lane_slot), or an install any live process uses (exe, cwd or command line).
"""
from __future__ import annotations

import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "scripts"))
from smoke_lib.paths import is_protected_install  # noqa: E402,F401  (re-exported: the one protected list)

TRANSIENT_TTL_H = 2.0
LANE_TTL_H = 6.0
PRESSURE_FREE_GB = 80      # claudewatch runs gc at once under this; released pc-lane-NN installs go too (aged >= lane TTL)
TRANSIENT = re.compile(r"^(detached-|merge-)|(-abbefore|-(tip|ctrl[a-z0-9]?|arm[a-z0-9]?|before|after|base))$|\.partial", re.I)


def is_transient(name: str) -> bool:
    n = str(name).replace("\\", "/").rstrip("/").rsplit("/", 1)[-1]
    return not is_protected_install(n) and bool(TRANSIENT.search(n))


def ttl_hours(name: str, default: float = LANE_TTL_H) -> float:
    """TTL for an install name: transient installs expire after min(2 h, default), the rest after `default`."""
    return min(TRANSIENT_TTL_H, default) if is_transient(name) else default


def _norm(s: str) -> str:
    return str(s).replace("\\", "/").rstrip("/").casefold()


class InventoryUnavailable(OSError):
    """The process list could not be read: callers must treat every install as in use (fail closed)."""


def process_inventory():
    """-> list of (pid, [strings]) with each process's exe, cwd and command line (strings it cannot read are omitted)."""
    try:
        import psutil  # noqa: PLC0415
    except ImportError as exc:
        raise InventoryUnavailable("psutil missing") from exc
    out = []
    me = os.getpid()
    try:
        for p in psutil.process_iter():
            if p.pid == me:
                continue
            strs = []
            for fn in (p.exe, p.cwd, p.cmdline):
                try:
                    v = fn()
                except (psutil.Error, OSError):
                    continue
                strs.extend(v if isinstance(v, list) else [v])
            out.append((p.pid, [s for s in strs if s]))
    except (psutil.Error, OSError) as exc:
        raise InventoryUnavailable(str(exc)) from exc
    return out


def holders(path, inventory) -> list:
    """pids whose exe/cwd/command line sits inside `path` (the install dir). `inventory` as process_inventory()."""
    base = _norm(path)
    pat = re.compile(re.escape(base) + r"(?=$|[/\"'\s;,])")
    hit = []
    for pid, strs in inventory:
        if any(pat.search(_norm(s).replace("\\", "/")) for s in strs):
            hit.append(pid)
    return hit


def tree_stats(path):
    """-> (newest_mtime, private_bytes, linked_symlink). private_bytes counts only files with one link (what an rmtree really frees)."""
    newest, private, linked = 0.0, 0, False
    stack = [str(path)]
    while stack:
        d = stack.pop()
        try:
            st = os.lstat(d)
        except OSError:
            continue
        newest = max(newest, st.st_mtime)
        with os.scandir(d) as it:
            for e in it:
                try:
                    if e.is_symlink() or getattr(e, "is_junction", lambda: False)():
                        linked = True
                        continue
                    if e.is_dir(follow_symlinks=False):
                        stack.append(e.path)
                    else:
                        s = e.stat(follow_symlinks=False)
                        newest = max(newest, s.st_mtime)
                        if s.st_nlink <= 1:
                            private += s.st_size
                except OSError:
                    continue
    return newest, private, linked


def gb(n: int) -> str:
    return f"{n / 2**30:.2f} GB"
