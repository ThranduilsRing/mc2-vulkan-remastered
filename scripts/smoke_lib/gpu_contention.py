"""GPU contention evidence for timing verdicts (owner 12-17 11:49: "if GPU is under load or contention then they also just get a warning,
not a fail").

A timing check (GPU ms, frame/present timing, a timing A/B) taken while another process used the XTX is a WARN, never a FAIL, and a GPU init
failure under RECORDED contention is NOT RUN + WARN. Without evidence nothing changes: on a quiet GPU the measurement and its verdict stand.

    contended(started=None, ended=None) -> ["lease holder merge-gate-12 pid 4242 ...", "engine mc2.exe pid 77 (not ours)", ...]
    with Watch() as w: run(); w.evidence / w.warn_line()   # sampled at start, every interval_s, and at exit

Evidence = live host-lease holders this process does not own (overlapping [started, ended] when given), engines running without a lease,
foreign engines (the owner's game), another process's XTX timing reservation. The process's own game children are never evidence."""
from __future__ import annotations

import os
import threading
import time
from typing import Callable, List, Optional


def _lease():
    from smoke_lib import host_lease
    return host_lease


def _own_process(pid: int) -> bool:
    """True when pid is this process or one of its descendants (our own game run is not contention)."""
    if pid == os.getpid():
        return True
    try:
        import psutil
        return os.getpid() in {p.pid for p in psutil.Process(pid).parents()}
    except Exception:  # noqa: BLE001 unreadable process: not ours
        return False


def contended(*, started: Optional[float] = None, ended: Optional[float] = None, lease=None,
              own: Callable[[int], bool] = _own_process) -> List[str]:
    """Evidence strings that another process used the GPU (empty list = quiet). started/ended (time.time()) bound lease holders."""
    lease = lease or _lease()
    out = []
    try:
        holders = lease.busy_holders()
    except Exception:  # noqa: BLE001 evidence is best effort: an unreadable lease is not contention
        holders = []
    for rec in holders:
        since = rec.get("since")
        beat = rec.get("heartbeat", since)
        if ended is not None and since is not None and since > ended:
            continue
        if started is not None and beat is not None and beat < started:
            continue
        tag = rec.get("batch") or rec.get("label") or "unknown"
        out.append(f"lease holder {tag} pid {rec.get('pid', '?')}")
    for kind, probe in (("engine", lambda: lease.foreign_engines()), ("unleased lane engine", lambda: lease.unleased_lane_engines(holders))):
        try:
            engines = probe()
        except Exception:  # noqa: BLE001
            engines = []
        out += [f"{kind} {image} pid {pid} (not ours)" for pid, image in engines if not own(pid)]
    try:
        res = lease.reserved_by_other()
    except Exception:  # noqa: BLE001
        res = None
    if res:
        out.append(f"timing reservation {res.get('label', '?')} pid {res.get('pid', '?')}")
    return list(dict.fromkeys(out))


class Watch:
    """Samples contended() while a measurement runs. evidence: every distinct string seen at any sample (start, every interval_s, exit)."""

    def __init__(self, probe: Optional[Callable[[], List[str]]] = None, interval_s: float = 15.0):
        self.probe = probe or (lambda: contended(started=self.started))
        self.interval_s = interval_s
        self.started = None
        self.evidence: List[str] = []
        self._stop = threading.Event()
        self._thread = None

    def sample(self) -> None:
        try:
            found = self.probe()
        except Exception:  # noqa: BLE001 evidence is best effort
            found = []
        self.evidence = list(dict.fromkeys(self.evidence + list(found)))

    def _loop(self):
        while not self._stop.wait(self.interval_s):
            self.sample()

    def __enter__(self):
        self.started = time.time()
        self.sample()
        if self.interval_s > 0:
            self._thread = threading.Thread(target=self._loop, daemon=True)
            self._thread.start()
        return self

    def __exit__(self, *exc):
        self._stop.set()
        if self._thread:
            self._thread.join(timeout=5)
        self.sample()
        return False

    def warn_line(self) -> str:
        return ("WARN: GPU contended during the measurement (timing is a warning, not a fail; owner 12-17): " + "; ".join(self.evidence)
                if self.evidence else "")
