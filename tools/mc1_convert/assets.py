"""Unwired target asset dependency inventory and resolution contracts."""

from __future__ import annotations

from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from pathlib import Path

from .manifest import CompatibilityIssue
from .mission_src import Mc1Mission


# TODO(MC1-02): Inventory each selected type's complete dependency chain.
@dataclass(frozen=True)
class AssetRequirement:
    """A logical dependency qualified by its source asset pool and kind."""

    pool: str
    logical_name: str
    kind: str


# TODO(MC1-03): Resolve foreign pool types to validated target object numbers.
@dataclass(frozen=True)
class ResolvedType:
    """Proposed target binding; required files are relative to the target root."""

    pool: str
    logical_name: str
    target_object_number: int
    required_files: tuple[Path, ...]


def collect_requirements(
    mission: Mc1Mission, stand_ins: Mapping[str, object]
) -> list[AssetRequirement]:
    """Reserve collection of CSV, component, appearance and texture dependencies."""
    # TODO(MC1-02): Include all selected assets before any emission begins.
    raise NotImplementedError("MC1-02")


def validate_requirements(
    requirements: Sequence[AssetRequirement], target_root: Path
) -> list[CompatibilityIssue]:
    """Reserve dependency validation against the selected target installation."""
    # TODO(MC1-02): Report missing dependencies rather than accepting foreign IDs.
    raise NotImplementedError("MC1-02")
