"""Unwired source actor identity contracts, independent of substitute assets."""

from __future__ import annotations

from dataclasses import dataclass

from .mission_src import Mc1Mission


# TODO(MC1-04): Bind source actors without relying on stock ABL ID arithmetic.
@dataclass(frozen=True)
class ActorBinding:
    """One source actor and its proposed runtime ID; group/member may be absent."""

    source_part: int
    source_type: int
    source_team: int
    source_commander: int
    source_group: int | None
    source_member: int | None
    runtime_part_id: int


# TODO(MC1-04): Represent the runtime layout explicitly before assigning IDs.
@dataclass(frozen=True)
class IdentityLayout:
    """Commander bases and group capacities supplied by the caller."""

    commander_bases: dict[int, int]
    groups_per_commander: int
    members_per_group: int


# TODO(MC1-04): Reject duplicate and ambiguous bindings when building indexes.
@dataclass(frozen=True)
class IdentityMap:
    """Source part index and (source commander, source group) roster index."""

    by_source_part: dict[int, ActorBinding]
    by_source_group: dict[tuple[int, int], tuple[ActorBinding, ...]]


def build_identity_map(mission: Mc1Mission, layout: IdentityLayout) -> IdentityMap:
    """Reserve explicit source-to-runtime actor binding construction."""
    # TODO(MC1-04): Validate the 512/704/896 bases and ambiguous source identities.
    raise NotImplementedError("MC1-04")


def force_members(identity: IdentityMap, source_commander: int) -> tuple[ActorBinding, ...]:
    """Reserve a force roster selected by source commander, before team folding."""
    # TODO(MC1-08): Keep player and allied force membership distinct.
    raise NotImplementedError("MC1-08")


def group_members(
    identity: IdentityMap, source_commander: int, source_group: int
) -> tuple[ActorBinding, ...]:
    """Reserve an authored group roster without runtime range inference."""
    # TODO(MC1-08): Account explicitly for empty and overflowing source groups.
    raise NotImplementedError("MC1-08")
