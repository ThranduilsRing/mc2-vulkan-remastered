"""Unwired source terrain material classification contracts."""

from __future__ import annotations

from collections.abc import Mapping
from dataclasses import dataclass

from .dat import DatMap
from .elv import ElvMap
from .manifest import CompatibilityIssue


# TODO(MC1-19): Preserve distinct source material classes and unresolved counts.
@dataclass(frozen=True)
class TerrainMaterialPlan:
    """Row-major target material assignments; None identifies unresolved vertices."""

    width: int
    height: int
    materials: tuple[int | None, ...]
    unresolved_classes: dict[int, int]
    issues: tuple[CompatibilityIssue, ...]


def classify_vertices(
    dat: DatMap, elv: ElvMap, material_map: Mapping[int, int]
) -> TerrainMaterialPlan:
    """Reserve classification of a verified source-to-target material subset."""
    # TODO(MC1-19): Classify source vertices without painting or changing emission.
    raise NotImplementedError("MC1-19")
