# scripts/smoke_lib/timed_row.py
"""Quiet machine for merge-gate rows that carry a time limit (owner 12-12).

playpath / player-path fail on SLOW_LOAD > 2000 ms (and MAIN_STALL / HITCH) when other lanes push the CPU to 96-100%. The limit is never
raised; the row instead measures on a quiet PC, like profile_4k's timing captures: post the host timing reservation (new game leases wait,
running ones finish), wait for the host to drain, freeze the lane builds, run the row, then give everything back. The row's own game
launcher is a descendant of the reserving gate, so its lease request is not blocked (host_lease.reserved_by_other).
Bounded: drain wait DRAIN_WAIT_S, reservation TTL HOLD_S, freeze capped by build_freeze. A drain that times out runs the row anyway (loudly).
"""
from __future__ import annotations

import contextlib
import os
import time

try:
    from . import build_freeze, host_lease
except ImportError:                       # top-level import from scripts/
    import build_freeze                   # type: ignore
    import host_lease                     # type: ignore

TIMED_ROWS = ("playpath", "player-path")   # rows whose verdict has a wall-clock limit (SLOW_LOAD 2000 ms, MAIN_STALL, HITCH)
DRAIN_WAIT_S = float(os.environ.get("MC2_TIMED_ROW_DRAIN_S") or 240)
HOLD_S = float(os.environ.get("MC2_TIMED_ROW_HOLD_S") or 240)
LABEL = "merge-gate timed row"


def is_timed(name: str) -> bool:
    return name in TIMED_ROWS


@contextlib.contextmanager
def timed_row(name, *, lease=host_lease, freezer=build_freeze.build_freeze, drain_wait_s=None, hold_s=None,
              sleep=time.sleep, clock=time.monotonic, log=lambda m: print(m, flush=True)):
    """Reservation + drain + build freeze around one timed row. A no-op for other rows and when MC2_GATE_TIMED_ROW=0."""
    # OFF by default (owner 12-17): the timed rows now tolerate a loaded host (playpath_checks.LOADED_LIMIT_MS), so draining the
    # PC and freezing lane builds only cost minutes and deadlocked with lane leases. MC2_GATE_TIMED_ROW=1 turns it back on.
    if not is_timed(name) or os.environ.get("MC2_GATE_TIMED_ROW", "0") != "1":
        yield None
        return
    drain_wait_s = DRAIN_WAIT_S if drain_wait_s is None else drain_wait_s
    hold_s = HOLD_S if hold_s is None else hold_s
    label = f"{LABEL} {name}"
    t0, announced = clock(), False
    posted = False
    try:
        while True:
            if not posted:
                posted = lease.reserve_timing(label, ttl_s=min(lease.RESERVE_TTL_S, drain_wait_s + 30))
            if posted:
                busy = lease.busy_holders()
                if not busy:
                    break
                if not announced:
                    announced = True
                    log(f"[timed-row] {name}: reservation posted, waiting for {len(busy)} running lease(s) to finish: "
                        + ", ".join(f"{r.get('label')} pid {r.get('pid')}" for r in busy))
            elif not announced:
                announced = True
                log(f"[timed-row] {name}: another timing reservation is pending; waiting")
            if clock() - t0 >= drain_wait_s:
                log(f"[timed-row] {name}: host did not drain in {drain_wait_s:.0f} s; running the row anyway (a slow-load verdict may reflect load)")
                break
            lease.reserve_timing(label, ttl_s=min(lease.RESERVE_TTL_S, drain_wait_s + 30)) if posted else None
            sleep(2.0)
        if posted:
            lease.reserve_timing(label, ttl_s=hold_s)
        with freezer(f"merge-gate {name}", cap_s=hold_s, wait_s=30.0) as fz:
            log(f"[timed-row] {name}: build freeze " + (f"on, {len(fz.frozen)} lane build pids suspended" if fz is not None else "not active")
                + f"; waited {clock() - t0:.0f} s")
            yield fz
    finally:
        lease.release_timing_reservation()
