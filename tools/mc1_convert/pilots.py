"""Unwired pilot identity and skill translation, independent of brain selection."""

from __future__ import annotations

from dataclasses import dataclass

from .fit import FitBlock
from .manifest import CompatibilityIssue


# TODO(MC1-27): Preserve pilot identity, skills and presentation references.
@dataclass(frozen=True)
class PilotSpec:
    """Authored pilot information before any MC2 substitution."""

    source_file: str
    source_id: str
    name: str
    skills: dict[str, float]
    portrait: str | None
    voice: str | None


# TODO(MC1-27): Make skill and presentation substitutions explicit.
@dataclass(frozen=True)
class PilotMapping:
    """A proposed target pilot and an explicit source-to-target skill map."""

    source: PilotSpec
    target_profile: str
    skill_map: dict[str, str]
    target_portrait: str | None
    target_voice: str | None
    issues: tuple[CompatibilityIssue, ...]


def read_pilot(text: str, *, source_file: str) -> PilotSpec:
    """Reserve source pilot parsing with provenance."""
    # TODO(MC1-27): Parse one verified profile before generalizing the skill map.
    raise NotImplementedError("MC1-27")


def pilot_blocks(mapping: PilotMapping) -> list[FitBlock]:
    """Reserve target pilot FIT blocks without changing warrior brains."""
    # TODO(MC1-27): Emit explicit skills and report unsupported substitutions.
    raise NotImplementedError("MC1-27")
