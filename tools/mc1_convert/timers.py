"""Mission and objective time limits for a converted MC1 scenario (lane 345).

MC1 keeps a mission limit in mis<nnnn>.fit [Objectives] TimeLeft and, rarely, a per-objective limit in
[Objective<n>] TimeLeft (-1 = none). The template FIT carries TimeLimit = -1, so getTimeLeft returned -1 and the
scripts' `gettimeleft == 0.0` branches never fired.

Mission limit: [MissionSettings] TimeLimit (code/mission_init_load.cpp reads it into m_timeLimit, which
getTimeLeft counts down). Objective limit: MC2 has no per-objective timer, but an objective takes failure
conditions; ElapsedMissionTime (code/objective.cpp CElapsedMissionTime, species 23) is OS_SUCCESSFUL once
actualTime >= Time, so as a FAILURE condition it fails the objective at that mission time.
"""

from __future__ import annotations

from .fit import FitBlock
from .objectives import BOOLEAN_FLAG_IS_SET

ELAPSED_MISSION_TIME = BOOLEAN_FLAG_IS_SET + 1   # code/objective.h condition_species_type order


def mission_limit(mission) -> float | None:
    """Seconds, or None when the mission has no limit."""
    t = getattr(mission, "time_left", -1.0)
    return float(t) if t and t > 0 else None


def countdown(mission) -> float | None:
    """The [MissionSettings] TimeLimit: the mission limit, else the longest objective limit."""
    t = mission_limit(mission)
    if t is not None:
        return t
    # no [Objectives] TimeLeft: the longest objective limit is the countdown the player sees (mis0304: 900 s)
    # and the scripts' time-up branch (gettimeleft == 0.0) must run when it ends
    limits = [float(o.time_left) for o in getattr(mission, "objectives", ()) if o.time_left and o.time_left > 0]
    return max(limits) if limits else None


def settings_fields(mission) -> list[tuple[str, object]]:
    """(key, value) pairs for set_field on the template's [MissionSettings] block."""
    t = countdown(mission)
    return [("TimeLimit", f"{t:.6f}")] if t is not None else []


def objective_limits(mission) -> dict[int, float]:
    """Objective block index -> limit in seconds. A limit equal to the mission limit is the mission timeout."""
    top = mission_limit(mission)
    return {i: float(o.time_left) for i, o in enumerate(mission.objectives)
            if o.time_left and o.time_left > 0 and o.time_left != top}


def add_objective_limits(blocks: list[FitBlock], mission) -> list[FitBlock]:
    """Give each limited objective one ElapsedMissionTime failure condition (new list; input untouched)."""
    limits = objective_limits(mission)
    if not limits:
        return blocks
    out: list[FitBlock] = []
    for name, fields in blocks:
        out.append((name, fields))
        for i, t in limits.items():
            if name == f"Team0Objective{i}":
                out[-1] = (name, [(typ, k, 1 if k == "NumFailureConditions" else v) for typ, k, v in fields])
            elif name == f"Team0Objective{i}Condition0":
                out.append((f"Team0Objective{i}FailureCondition0", [
                    ("ul", "FailureConditionSpecies", ELAPSED_MISSION_TIME),
                    ("st", "FailureConditionSpeciesString", "ElapsedMissionTime"),
                    ("f", "Time", t),
                ]))
    return out
