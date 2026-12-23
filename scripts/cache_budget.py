#!/usr/bin/env python3
"""cache_budget.py -- daily write budget for the shared compile cache on C: (owner 12-17 08:26).

WHY: the compile cache lives on the C: SSD (C:/mc2-build-cache, capped at 55 GB, 12-22: size_cap) because heavy READS are fine, but the owner does
not want hundreds of GB of WRITES to C: every day. So once the cache has written DAILY_WRITE_BUDGET bytes today, or C: has less than
MIN_C_FREE free, every compile looks the cache up through a second, read-only sccache server (SCCACHE_LOCAL_RW_MODE=READ_ONLY on its
own port): hits still replay, misses compile and store nothing. The switch is per compile (cc_launcher.py asks write_mode()), so it
takes effect at once, with no server restart in the middle of other lanes' builds.

Bytes written today = the sizes of cache files CREATED today, accumulated by a throttled scan (at most every SCAN_EVERY_S, one scanner
at a time) into a seen-set, so a file written and later evicted the same day still counts. Each scan rewrites today's row of
c-cache-writes.csv. Stdlib only: cc_launcher.py runs under `python -S -E`.

  py -3 scripts/cache_budget.py            # scan now, print today's row
"""
import csv
import json
import os
import re
import shutil
import sys
import time

CACHE_DIR = "C:/mc2-build-cache"  # drive-path: ok owner-approved C: compile cache (owner 12-17 08:26), the only thing we write on C:
DEFAULT_SIZE_CAP = "55G"          # sccache's LRU limit for that directory (owner 12-22 22:18, 25G before) when SIZE_CAP_FILE gives none
# The one place for the limit: every checkout reads it, so trees of different ages agree. An sccache server takes its limit when it starts and
# DELETES what is above it at its first lookup, the read-only server too (measured 12-22): one with an old, smaller number costs the cache.
SIZE_CAP_FILE = os.environ.get("MC2_CACHE_CAP_FILE", "A:/Games/mc2-ops/SCCACHE_CAP")
DAILY_WRITE_BUDGET = 30 * 1024 ** 3
MIN_C_FREE = 25 * 1024 ** 3
RO_PORT = "4227"                  # the read-only server; the read-write one keeps sccache's default port (4226)
SCAN_EVERY_S = 60
STATE_DIR = os.environ.get("MC2_CACHE_BUDGET_DIR", "A:/Games/mc2-ops/state")
CSV_FIELDS = ["date", "bytes_written", "gb_written", "entries_written", "cache_gb", "c_free_gb", "mode", "updated"]


def _paths(state_dir):
    return (os.path.join(state_dir, "c-cache-budget.json"), os.path.join(state_dir, "c-cache-seen.json"),
            os.path.join(state_dir, "c-cache-writes.csv"), os.path.join(state_dir, "c-cache-budget.lock"))


def size_bytes(text):
    """Bytes of a size as sccache takes it ("55G") or prints it ("55 GiB"); None when it is not one."""
    m = re.fullmatch(r"(\d+)\s*([kmgt])(?:i?b)?", text.strip().lower())
    return int(m[1]) * 1024 ** ("kmgt".index(m[2]) + 1) if m else None


def is_cap(word):
    """A limit sccache reads and prints back unchanged: whole gigabytes, "55G". It takes "55g" or "55GB" for unreadable and falls back to
    10 GiB, and prints "1500M" rounded, so those are refused here."""
    return re.fullmatch(r"[1-9]\d{0,2}G", word) is not None


def size_cap():
    """The limit for CACHE_DIR: the first word of SIZE_CAP_FILE. A missing or unreadable file never makes the cache smaller."""
    try:
        with open(SIZE_CAP_FILE, encoding="utf-8") as f:
            word = f.read().split()[0]
    except (OSError, ValueError, IndexError):
        return DEFAULT_SIZE_CAP
    return word if is_cap(word) else DEFAULT_SIZE_CAP


def free_bytes(cache_dir=CACHE_DIR):
    try:
        return shutil.disk_usage(os.path.splitdrive(cache_dir)[0] + "/").free
    except OSError:
        return 0


def decide(bytes_today, c_free):
    return "ro" if bytes_today >= DAILY_WRITE_BUDGET or c_free < MIN_C_FREE else "rw"


def _today(now):
    return time.strftime("%Y-%m-%d", time.localtime(now))


def _midnight(now):
    t = time.localtime(now)
    return time.mktime((t.tm_year, t.tm_mon, t.tm_mday, 0, 0, 0, 0, 0, -1))


def scan(cache_dir=CACHE_DIR, state_dir=STATE_DIR, now=None):
    """Add today's newly created cache files to the seen-set; write the status file and today's CSV row. -> status dict."""
    now = time.time() if now is None else now
    status_p, seen_p, csv_p, _ = _paths(state_dir)
    day = _today(now)
    try:
        with open(seen_p, encoding="utf-8") as f:
            seen = json.load(f)
        if seen.get("date") != day:
            seen = None
    except (OSError, ValueError):
        seen = None
    seen = seen or {"date": day, "files": {}}
    files = seen["files"]
    since, total = _midnight(now), 0
    for dirpath, _dirs, names in os.walk(cache_dir):
        for name in names:
            try:
                st = os.stat(os.path.join(dirpath, name))
            except OSError:
                continue
            total += st.st_size
            born = getattr(st, "st_birthtime", st.st_ctime)
            key = os.path.relpath(os.path.join(dirpath, name), cache_dir).replace("\\", "/")
            if born >= since and key not in files:
                files[key] = st.st_size
    written = sum(files.values())
    c_free = free_bytes(cache_dir)
    status = {"date": day, "bytes_written": written, "entries_written": len(files), "cache_bytes": total, "c_free": c_free,
              "mode": decide(written, c_free), "scanned_at": now}
    os.makedirs(state_dir, exist_ok=True)
    _atomic_json(seen_p, seen)
    _atomic_json(status_p, status)
    _write_csv_row(csv_p, status)
    return status


def _atomic_json(path, obj):
    tmp = f"{path}.{os.getpid()}.tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(obj, f)
    os.replace(tmp, path)


def _write_csv_row(path, s):
    row = {"date": s["date"], "bytes_written": s["bytes_written"], "gb_written": f"{s['bytes_written'] / 1024 ** 3:.2f}",
           "entries_written": s["entries_written"], "cache_gb": f"{s['cache_bytes'] / 1024 ** 3:.2f}",
           "c_free_gb": f"{s['c_free'] / 1024 ** 3:.1f}", "mode": s["mode"],
           "updated": time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(s["scanned_at"]))}
    rows = []
    try:
        with open(path, newline="", encoding="utf-8") as f:
            rows = [r for r in csv.DictReader(f) if r.get("date") != s["date"]]
    except OSError:
        pass
    rows.append(row)
    tmp = f"{path}.{os.getpid()}.tmp"
    with open(tmp, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=CSV_FIELDS)
        w.writeheader()
        w.writerows(rows)
    os.replace(tmp, path)


def _try_lock(lock_p, now):
    """One scanner at a time; a lock older than 10 minutes is a dead scanner's and is taken over."""
    try:
        os.makedirs(os.path.dirname(lock_p), exist_ok=True)
        fd = os.open(lock_p, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
        os.close(fd)
        return True
    except FileExistsError:
        try:
            if now - os.path.getmtime(lock_p) > 600:
                os.remove(lock_p)
                return _try_lock(lock_p, now)
        except OSError:
            pass
        return False
    except OSError:
        return False


def write_mode(cache_dir=CACHE_DIR, state_dir=STATE_DIR, now=None):
    """"rw" or "ro" for this compile. Fails closed: when the budget cannot be read, the cache is read-only (lookups still work)."""
    now = time.time() if now is None else now
    status_p, _, _, lock_p = _paths(state_dir)
    try:
        with open(status_p, encoding="utf-8") as f:
            status = json.load(f)
    except (OSError, ValueError):
        status = None
    if status is None or status.get("date") != _today(now) or now - status.get("scanned_at", 0) >= SCAN_EVERY_S:
        if _try_lock(lock_p, now):
            try:
                status = scan(cache_dir, state_dir, now)
            except OSError:
                pass
            finally:
                try:
                    os.remove(lock_p)
                except OSError:
                    pass
    if status is None or status.get("date") != _today(now):
        return "ro"
    return decide(status.get("bytes_written", DAILY_WRITE_BUDGET), free_bytes(cache_dir))


def sccache_env(base, mode):
    """The environment for one sccache client call: the read-only mode talks to (and auto-starts) the read-only server."""
    if mode == "rw":
        return None
    # This server must end when idle (the main one stays): it never sees entries written after it started.
    return dict(base, SCCACHE_SERVER_PORT=RO_PORT, SCCACHE_LOCAL_RW_MODE="READ_ONLY", SCCACHE_IDLE_TIMEOUT="600")


def applies(cache_dir):
    """The budget guards only the C: cache directory."""
    return os.path.normcase(os.path.normpath(cache_dir)) == os.path.normcase(os.path.normpath(CACHE_DIR))


if __name__ == "__main__":
    print(json.dumps(scan(), indent=1))
    sys.exit(0)
