"""Wet mask and dominant water body for an MC1 .dat map (T14)."""

from __future__ import annotations

from collections import Counter
from dataclasses import dataclass, field

from .dat import DatMap
from .elv import ElvMap
from .manifest import CompatibilityIssue

MIN_BODY_VERTICES = 16


@dataclass
class WaterPlan:
    width: int
    height: int
    wet: list[bool]             # per vertex, row-major
    body_level: int | None      # dominant wet level (1 on m0101)
    body: list[bool]            # wet AND level == body_level, in a large 4-connected component
    painted: list[bool]         # wet but not in body -> impassable, no plane
    levels: list[int] = field(default_factory=list)   # dat level per vertex


def plan_water(dat: DatMap) -> WaterPlan:
    n = len(dat.vertices)
    wet = [v.all_wet for v in dat.vertices]
    levels = [v.level for v in dat.vertices]
    counts = Counter(levels[i] for i in range(n) if wet[i])
    body_level = None
    if counts:
        # most common level; ties go to the lower level
        body_level = min(counts, key=lambda lv: (-counts[lv], lv))
    body = [False] * n
    if body_level is not None:
        cand = [wet[i] and levels[i] == body_level for i in range(n)]
        seen = [False] * n
        for start in range(n):
            if not cand[start] or seen[start]:
                continue
            comp = [start]
            seen[start] = True
            k = 0
            while k < len(comp):
                i = comp[k]
                k += 1
                r, c = divmod(i, dat.width)
                for rr, cc in ((r - 1, c), (r + 1, c), (r, c - 1), (r, c + 1)):
                    if 0 <= rr < dat.height and 0 <= cc < dat.width:
                        j = rr * dat.width + cc
                        if cand[j] and not seen[j]:
                            seen[j] = True
                            comp.append(j)
            if len(comp) >= MIN_BODY_VERTICES:
                for i in comp:
                    body[i] = True
    painted = [wet[i] and not body[i] for i in range(n)]
    return WaterPlan(dat.width, dat.height, wet, body_level, body, painted, levels)


# TODO(MC1-18): Diagnose authored dry terrain below the proposed water plane.
@dataclass(frozen=True)
class WaterDiagnostics:
    """Row-major vertex indices for water mismatches and associated issues."""

    dry_below_plane: tuple[int, ...]
    wet_without_plane: tuple[int, ...]
    issues: tuple[CompatibilityIssue, ...]


def validate_water_plan(dat: DatMap, elv: ElvMap, plan: WaterPlan) -> WaterDiagnostics:
    """Reserve water consistency diagnostics without altering the current plan."""
    # TODO(MC1-18): Flag flooding while preserving the verified height ordering.
    raise NotImplementedError("MC1-18")


# TODO(MC1-21): Represent disconnected water components and separate elevations.
@dataclass(frozen=True)
class WaterBody:
    """One proposed water component with source level and row-major membership."""

    body_id: int
    source_level: int
    vertices: tuple[int, ...]
    elevation: float | None


def partition_water_bodies(dat: DatMap, elv: ElvMap) -> list[WaterBody]:
    """Reserve multi-body water analysis; no runtime planes are created."""
    # TODO(MC1-21): Keep separate components and elevations in the review model.
    raise NotImplementedError("MC1-21")
