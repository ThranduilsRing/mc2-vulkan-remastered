"""Unwired MC1 purchase and salvage translation contracts."""

from __future__ import annotations

from collections.abc import Mapping
from dataclasses import dataclass
from typing import Literal

from .fit import FitBlock
from .manifest import CompatibilityIssue


# TODO(MC1-25): Preserve quantities and explicitly map components and units.
@dataclass(frozen=True)
class PurchaseInventory:
    """Authored logical item quantities and proposed target names."""

    source_file: str
    quantities: dict[str, int]
    target_items: dict[str, str | None]
    issues: tuple[CompatibilityIssue, ...]


def read_purchase(text: str, *, source_file: str) -> PurchaseInventory:
    """Reserve parsing of one source purchase list with provenance."""
    # TODO(MC1-25): Inventory unavailable substitutions without purchase_All fallback.
    raise NotImplementedError("MC1-25")


def purchase_blocks(inventory: PurchaseInventory) -> list[FitBlock]:
    """Reserve MC2 purchase FIT emission from an explicit inventory."""
    # TODO(MC1-25): Map supported quantities and reject unresolved items.
    raise NotImplementedError("MC1-25")


# TODO(MC1-26): Record each authored salvage call, including unresolved arguments.
@dataclass(frozen=True)
class SalvageGrant:
    """A source grant retained as ABL expressions until its contract is resolved."""

    source_file: str
    source_line: int | None
    arguments: tuple[str, ...]


# TODO(MC1-26): Select a safe MC2 integration and persistence contract.
@dataclass(frozen=True)
class SalvagePolicy:
    """Proposed grant handling; this record never enables the legacy native."""

    mode: Literal["unsupported", "translate"]
    target_integration: str | None
    persistence_requirements: tuple[str, ...]


def collect_salvage_calls(sources: Mapping[str, str]) -> list[SalvageGrant]:
    """Reserve salvage-call inventory from source filename-to-ABL text mapping."""
    # TODO(MC1-26): Surface every discarded grant with source provenance.
    raise NotImplementedError("MC1-26")
