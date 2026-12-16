"""Unwired train actor and route planning; these contracts do not create trains."""

from __future__ import annotations

from collections.abc import Mapping
from dataclasses import dataclass

from .identity import ActorBinding, IdentityMap
from .manifest import CompatibilityIssue
from .mission_src import Mc1Mission


# TODO(MC1-28): Inventory source train actors, routes and script predicates.
@dataclass(frozen=True)
class TrainSpec:
    """Source actor, world-space route, and authored query expressions."""

    source_actor_id: int
    route: tuple[tuple[float, float], ...]
    speed: float | None
    predicates: tuple[str, ...]


# TODO(MC1-28): Specify proxy speed, position and death behavior before integration.
@dataclass(frozen=True)
class TrainProxyPlan:
    """Proposed train binding and behavior requirements, with unresolved issues."""

    source: TrainSpec
    binding: ActorBinding | None
    speed_contract: str
    position_contract: str
    death_contract: str
    issues: tuple[CompatibilityIssue, ...]


def read_trains(mission: Mc1Mission, sources: Mapping[str, str]) -> list[TrainSpec]:
    """Reserve train inventory from mission data and named ABL sources."""
    # TODO(MC1-28): Account for every MIS0205 use of actor 512000.
    raise NotImplementedError("MC1-28")


def plan_train_proxy(train: TrainSpec, identity: IdentityMap) -> TrainProxyPlan:
    """Reserve a proxy proposal without spawning actors or rewriting scripts."""
    # TODO(MC1-28): Bind queries and document unsupported runtime behavior.
    raise NotImplementedError("MC1-28")
