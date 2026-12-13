# scripts/smoke_lib/lane_pin.py
"""Every LANE build process runs BELOW_NORMAL on the CPU_SPLIT compile cores (never game cores 0-3), from the moment it starts (owner 12-12 20:30).

Two layers:
  * pin_self(): called first thing by the lane build entry points (lane_finish_check, build_variants, pc_run, box_run, deploy_payload; ninja_build
    already pins itself). Sets this process BELOW_NORMAL + the compile mask when it runs in a lane tree; every child (cmake, ninja, MSBuild, Tracker,
    cl, link, pytest, bash) inherits both, so nothing is ever born on a game core.
  * repin(): the sweep for strays that were not launched through a pinned entry (a lane typing `cmake`/`ninja` by hand, a cache server, an old
    process). Same lane-owned rule as build_freeze.select_targets. ClaudeWatch runs `lane_pin.py repin` every pass (tools/ops/watchdog.py act_lane_repin).
Never touches the owner's builds, Defender, firefox, the game, git/ssh/claude/codex or system processes (build_freeze.PROTECTED_PREFIXES).
Off the PC (non-Windows) or under MC2_NO_CPU_PIN everything here is a no-op.

  py -3 scripts/smoke_lib/lane_pin.py scan     # what repin would change (changes nothing)
  py -3 scripts/smoke_lib/lane_pin.py repin    # apply
"""
from __future__ import annotations

import os
import sys
from pathlib import Path
from typing import Callable, Optional

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE.parent.parent / "tools"))
from smoke_lib import build_freeze as bf  # noqa: E402

BELOW_NORMAL = 0x4000
IDLE = 0x40


def enabled() -> bool:
    return os.name == "nt" and not os.environ.get("MC2_NO_CPU_PIN") and not os.environ.get("PYTEST_CURRENT_TEST")   # never pin the test runner


def masks() -> tuple[int, int]:
    """(compile mask, game mask) from CPU_SPLIT."""
    import lint_slots
    m = lint_slots.cpu_masks()
    return m["compile"], m["game0"] | m["game1"]


def _bits(mask: int) -> list[int]:
    return [i for i in range(mask.bit_length()) if mask >> i & 1]


def in_lane(*paths: str) -> bool:
    return bf.in_lane_tree(" ".join(paths), "")


def _is_low(prio) -> bool:
    """psutil priority (int class on Windows) or a fake's int/str: BELOW_NORMAL or IDLE."""
    return prio in (BELOW_NORMAL, IDLE) or str(prio).lower().startswith(("below", "idle"))


def pin_self(*hints: str) -> int:
    """BELOW_NORMAL + compile affinity for THIS process when it runs in a lane tree (cwd, argv[0] or a hint path). Returns the mask applied, 0 if none.
    Never raises: a pin failure must never fail a build."""
    try:
        if not enabled() or not in_lane(os.getcwd(), sys.argv[0] if sys.argv else "", *hints):
            return 0
        import psutil
        me = psutil.Process()
        if not _is_low(me.nice()):
            me.nice(psutil.BELOW_NORMAL_PRIORITY_CLASS)
        import lint_slots
        return lint_slots.pin_cpus("compile")
    except Exception:  # noqa: BLE001
        return 0


def plan(procs, compile_mask: int, game_mask: int):
    """Pure: [(Proc, new_cores or None, lower_priority)] for every selected lane build process that is off-spec. A process whose affinity touches a
    game core is moved to (its affinity minus the game cores), or the whole compile mask if that leaves nothing; one above BELOW_NORMAL is lowered."""
    out = []
    game = set(_bits(game_mask))
    for q in bf.select_targets(procs):
        try:
            aff = set(q.handle.cpu_affinity())
            low = _is_low(q.handle.nice())
        except Exception:  # noqa: BLE001 gone or access denied
            continue
        cores = (sorted(aff - game) or _bits(compile_mask)) if aff & game else None
        if cores is not None or not low:
            out.append((q, cores, not low))
    return out


def repin(lister: Callable = bf.list_procs, apply: bool = True, masks_fn: Callable = masks) -> list[str]:
    """Fix every off-spec lane build process; returns one line per process. apply=False only reports."""
    if not enabled():
        return []
    cm, gm = masks_fn()
    lines = []
    for q, cores, lower in plan(lister(), cm, gm):
        what = []
        if cores is not None:
            what.append(f"affinity->{cores[0]}-{cores[-1]}")
        if lower:
            what.append("BELOW_NORMAL")
        if apply:
            try:
                if cores is not None:
                    q.handle.cpu_affinity(cores)
                if lower:
                    import psutil
                    q.handle.nice(psutil.BELOW_NORMAL_PRIORITY_CLASS)
            except Exception as ex:  # noqa: BLE001
                what.append(f"FAILED {type(ex).__name__}")
        lines.append(f"{q.name}[{q.pid}] " + " ".join(what))
    return lines


def main(argv: Optional[list] = None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    cmd = argv[0] if argv else "scan"
    if cmd not in ("scan", "repin"):
        print(__doc__)
        return 2
    lines = repin(apply=cmd == "repin")
    print(f"lane_pin {cmd}: {len(lines)} process(es)" + "".join("\n  " + s for s in lines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
