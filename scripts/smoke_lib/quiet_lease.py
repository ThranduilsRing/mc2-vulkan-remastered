# scripts/smoke_lib/quiet_lease.py
"""PERF-40: the quiet-XTX timing lease.

An XTX timing run (scripts/profile_4k.py) needs game CPUs 0-3 quiet for one capture, but other lanes keep building and
deploying (file churn wakes Windows Defender, WMI, deploy copies: all unpinned, so they spill onto the game CPUs). While this
lease is live, `host_lease.acquire` (every lane game launch) waits. Builds and deploys do NOT wait (owner 12-11 22:50: builds run
BELOW_NORMAL on the CPU_SPLIT compile cores 4-15, never on the game cores 0-3, so they cannot disturb a capture).

Owner rule 12-11: nothing holds the GPU/host more than a couple of minutes at a time. So the lease is per CAPTURE (profile_4k
takes and releases it around each pose/arm/pair, letting queued builds and launches through in between), never per run.

Bounds, so a stale lease can never wedge the host:
  * it expires TTL_S after the last renew (the holder renews per scene);
  * HARD CAP: it never outlives MAX_HOLD_S (180 s, env MC2_QUIET_LEASE_MAX_S) after acquisition whatever the renewals;
    renew() past the cap refuses (returns None) and logs loudly;
  * waiters treat a lease older than MAX_HOLD_S + GRACE_S as stale whatever its recorded deadline (old/foreign records too);
  * a holder whose process is gone drops the lease at once.
It never gates the owner: owner games do not go through host_lease or build_tokens, owner builds (owner=True) are not
gated, and the OFF switch of host_lease (owner only) bypasses it. The holder and its children pass through (MC2_QUIET_LEASE_ID).

  py -3 scripts/smoke_lib/quiet_lease.py status
  py -3 scripts/smoke_lib/quiet_lease.py release        # drop a lease you own or a stale one
"""
from __future__ import annotations

import json
import os
import sys
import time
import uuid
from contextlib import contextmanager
from pathlib import Path
from typing import Callable, Optional

try:
    from . import host_os
except ImportError:                       # imported as a top-level module from scripts/
    import host_os                        # type: ignore

PATH = Path("A:/Games/mc2-ops/quiet_xtx_lease.json")  # drive-path: ok ops-dir lease file, same root as host_lease GATE_QUIET/CPU_SPLIT
if sys.platform != "win32":
    PATH = Path.home() / ".cache/mc2/quiet_xtx_lease.json"
PATH_ENV = "MC2_QUIET_LEASE_PATH"         # tests only: a private lease file
ID_ENV = "MC2_QUIET_LEASE_ID"             # set in the holder; children inherit it and pass the lease
TTL_S = float(os.environ.get("MC2_QUIET_LEASE_TTL_S") or 900)            # lifetime after the last renew
MAX_HOLD_S = float(os.environ.get("MC2_QUIET_LEASE_MAX_S") or 180)       # hard cap on one acquisition
MAX_TOTAL_S = MAX_HOLD_S                                                 # old name
GRACE_S = 15.0                                                           # waiters wait this much past the cap before calling a lease stale
POLL_S = 5.0
REPORT_EVERY_S = 60.0


class QuietLeaseBusy(RuntimeError):
    pass


def path() -> Path:
    return Path(os.environ.get(PATH_ENV) or PATH)


def _alive(pid: int, created: Optional[float]) -> bool:
    try:
        import psutil
        p = psutil.Process(pid)
        return p.is_running() and (created is None or abs(p.create_time() - created) < 2.0)
    except Exception:  # noqa: BLE001 NoSuchProcess, AccessDenied, no psutil
        return host_os.pid_alive(pid)


def _created(pid: int) -> Optional[float]:
    try:
        import psutil
        return psutil.Process(pid).create_time()
    except Exception:  # noqa: BLE001
        return None


def _read() -> Optional[dict]:
    try:
        rec = json.loads(path().read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    return rec if isinstance(rec, dict) else None


def _live(rec: Optional[dict], now: float) -> bool:
    if not rec:
        return False
    try:
        if now >= float(rec["acquired"]) + MAX_HOLD_S + GRACE_S:     # stale-after-cap, whatever deadline the record claims
            return False
        return now < float(rec["expires"]) and now < float(rec["deadline"]) and _alive(int(rec["pid"]), rec.get("created"))
    except (KeyError, TypeError, ValueError):
        return False


@contextmanager
def _lock():
    p = path().with_suffix(".lock")
    p.parent.mkdir(parents=True, exist_ok=True)
    with p.open("a+b") as fh:
        with host_os.file_lock(fh):
            yield


def _write(rec: dict) -> None:
    tmp = path().with_suffix(f".{os.getpid()}.tmp")
    tmp.write_text(json.dumps(rec, indent=1), encoding="utf-8")
    os.replace(tmp, path())


def active(now: Optional[float] = None) -> Optional[dict]:
    """The live lease record, or None (absent, expired, past its deadline, holder dead)."""
    now = time.time() if now is None else now
    rec = _read()
    return rec if _live(rec, now) else None


def is_holder(rec: Optional[dict] = None) -> bool:
    """True in the holder process and in any child that inherited its id."""
    rec = rec if rec is not None else active()
    return bool(rec) and (rec.get("pid") == os.getpid() or (os.environ.get(ID_ENV) and rec.get("id") == os.environ[ID_ENV]))


def acquire(tag: str, *, ttl_s: Optional[float] = None, max_total_s: Optional[float] = None, wait_s: float = 0.0,
            log: Callable[[str], None] = print, sleep: Callable[[float], None] = time.sleep,
            clock: Callable[[], float] = time.time) -> dict:
    """Take the lease for this process (and, through MC2_QUIET_LEASE_ID, its children). Waits up to wait_s for another holder."""
    ttl = TTL_S if ttl_s is None else ttl_s
    total = MAX_TOTAL_S if max_total_s is None else max_total_s
    start = clock()
    while True:
        with _lock():
            now = clock()
            cur = _read()
            if not _live(cur, now) or is_holder(cur):
                rec = {"id": (cur or {}).get("id") if is_holder(cur) and _live(cur, now) else uuid.uuid4().hex, "pid": os.getpid(),
                       "created": _created(os.getpid()), "tag": tag, "acquired": now, "expires": now + min(ttl, total, MAX_HOLD_S), "deadline": now + min(total, MAX_HOLD_S)}
                if is_holder(cur) and _live(cur, now):
                    rec["acquired"], rec["deadline"] = cur["acquired"], cur["deadline"]
                _write(rec)
                os.environ[ID_ENV] = rec["id"]
                return rec
        if clock() - start >= wait_s:
            raise QuietLeaseBusy(f"quiet-XTX lease held by {cur.get('tag')} pid {cur.get('pid')} until {cur.get('expires')}")
        log(f"[quiet-lease] held by {cur.get('tag')} pid {cur.get('pid')}; waiting")
        sleep(min(POLL_S, max(0, wait_s - (clock() - start))))


def renew(ttl_s: Optional[float] = None, clock: Callable[[], float] = time.time) -> Optional[dict]:
    """Push the expiry out (never past the deadline). None when this process no longer holds the lease."""
    ttl = TTL_S if ttl_s is None else ttl_s
    with _lock():
        now = clock()
        rec = _read()
        if rec and is_holder(rec) and _alive(int(rec["pid"]), rec.get("created")) and now >= min(float(rec["deadline"]), float(rec["acquired"]) + MAX_HOLD_S):
            print(f"[quiet-lease] REFUSED renew: '{rec.get('tag')}' hit the {MAX_HOLD_S:.0f}s hard cap; release and re-acquire per capture", flush=True)
            return None
        if not _live(rec, now) or not is_holder(rec):
            return None
        rec["expires"] = min(now + ttl, float(rec["deadline"]), float(rec["acquired"]) + MAX_HOLD_S)
        _write(rec)
        return rec


def remaining_s(clock: Callable[[], float] = time.time) -> float:
    """Seconds left of the hold cap for the live lease (0 when none)."""
    rec = active(clock())
    return max(0.0, min(float(rec["deadline"]), float(rec["acquired"]) + MAX_HOLD_S) - clock()) if rec else 0.0


def release() -> bool:
    """Drop the lease if this process holds it (or it is stale)."""
    with _lock():
        rec = _read()
        if rec is None:
            return False
        if _live(rec, time.time()) and not is_holder(rec):
            return False
        try:
            path().unlink()
        except OSError:
            return False
    if os.environ.get(ID_ENV) == (rec or {}).get("id"):
        os.environ.pop(ID_ENV, None)
    return True


@contextmanager
def held(tag: str, **kwargs):
    rec = acquire(tag, **kwargs)
    try:
        yield rec
    finally:
        release()


def wait_clear(label: str, *, timeout_s: Optional[float] = None, log: Callable[[str], None] = print,
               sleep: Callable[[float], None] = time.sleep, clock: Callable[[], float] = time.time) -> Optional[float]:
    """Block while another process holds the lease. -> seconds waited, or None when timeout_s ran out first.
    Always bounded: the lease expires by itself (TTL_S after the last renew, MAX_TOTAL_S overall)."""
    start, announced, last = clock(), False, 0.0
    while True:
        rec = active(clock())
        if rec is None or is_holder(rec):
            return clock() - start
        now = clock()
        if timeout_s is not None and now - start >= timeout_s:
            return None
        if not announced or now - last >= REPORT_EVERY_S:
            log(f"[quiet-lease] {label} waits: XTX timing run '{rec.get('tag')}' (pid {rec.get('pid')}) holds the quiet lease, "
                f"expires in {max(0, float(rec['expires']) - now):.0f}s")
            announced, last = True, now
        sleep(POLL_S if timeout_s is None else min(POLL_S, timeout_s - (now - start)))


def main(argv=None) -> int:
    cmd = (argv if argv is not None else sys.argv[1:]) or ["status"]
    if cmd[0] == "status":
        rec = active()
        print(json.dumps(rec) if rec else "no live quiet-XTX lease")
        return 0
    if cmd[0] == "release":
        print("released" if release() else "nothing to release (absent, or a live lease of another process)")
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
