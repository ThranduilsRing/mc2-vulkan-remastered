#!/usr/bin/env python3
"""Seconds since the last weapon volley for every frame of a game fire sequence (a run_frame_sequence dir with MC2_FX_FORCE_SPAWN + MC2_LOG=1).

The loop fixture logs "[FX_FORCE_SPAWN loop] event=mech_fire ... scenarioTime=T" per volley; each seq_NNNN.json carries the capture's scenario_time.
The toy is then drawn at the same age (toy_scene --time AGE), so a toy|game pair shows the effect at the same moment of its life.

  fx_ages.py DIR            prints one "seq_0007.png age" line per frame that has a volley behind it (age <= --max)
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

FIRE = re.compile(r"\[FX_FORCE_SPAWN loop\] event=mech_fire .*?scenarioTime=([0-9.]+)")


def ages(directory: Path, max_age: float = 3.0) -> "list[tuple[str, float, float]]":
    log = next(iter(sorted(directory.glob("*sequence.log"))), None)
    if log is None:
        return []
    fires = [float(m.group(1)) for line in log.read_text(errors="replace").splitlines() if (m := FIRE.search(line))]
    out = []
    for js in sorted(directory.glob("seq_*.json")):
        t = json.loads(js.read_text()).get("sim_identity", {}).get("scenario_time")
        if t is None:
            continue
        past = [f for f in fires if f <= t + 1e-6]
        if not past:
            continue
        out.append((js.with_suffix(".png").name, round(t - max(past), 3), t))
    return [(n, a, t) for n, a, t in out if a <= max_age]


def first_fire(directory: Path) -> "float | None":
    log = next(iter(sorted(directory.glob("*sequence.log"))), None)
    if log is None:
        return None
    fires = [float(m.group(1)) for line in log.read_text(errors="replace").splitlines() if (m := FIRE.search(line))]
    return min(fires) if fires else None


def scenario_time(directory: Path, name: str) -> "float | None":
    js = directory / (Path(name).stem + ".json")
    if not js.exists():
        return None
    return json.loads(js.read_text()).get("sim_identity", {}).get("scenario_time")


def match_bg(directory: Path, bg_dir: Path, name: str, tol: float = 0.04) -> "Path | None":
    """The frame of a no-fire arm (bg_dir) captured at the same scenario time as `name` in `directory` (within tol s), else None.

    Two runs of one mission share the scenario clock, not the render frame number: pair by sim_identity.scenario_time."""
    t = scenario_time(directory, name)
    if t is None:
        return None
    best = None
    for js in sorted(bg_dir.glob("seq_*.json")):
        bt = json.loads(js.read_text()).get("sim_identity", {}).get("scenario_time")
        if bt is not None and abs(bt - t) <= tol and (best is None or abs(bt - t) < best[0]):
            best = (abs(bt - t), js.with_suffix(".png"))
    return best[1] if best and best[1].exists() else None


class MissingSequenceLog(ValueError):
    """The run dir has no *sequence.log: nothing proves what it fired."""


def volleys(directory: Path) -> "list[float]":
    """Every logged volley's scenario time; [] only for a log that exists and holds none. A missing log raises MissingSequenceLog."""
    log = next(iter(sorted(directory.glob("*sequence.log"))), None)
    if log is None:
        raise MissingSequenceLog(f"no *sequence.log in {directory}")
    return [float(m.group(1)) for line in log.read_text(errors="replace").splitlines() if (m := FIRE.search(line))]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dir", type=Path)
    ap.add_argument("--max", type=float, default=3.0)
    a = ap.parse_args()
    for name, age, t in ages(a.dir, a.max):
        print(f"{name} {age} {t}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
