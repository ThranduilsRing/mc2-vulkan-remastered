"""Unwired source media inventory and named target mapping contracts."""

from __future__ import annotations

from collections.abc import Mapping
from dataclasses import dataclass

from .manifest import CompatibilityIssue


# TODO(MC1-29): Inventory music, Betty, sound and movie references with provenance.
@dataclass(frozen=True)
class MediaRef:
    """One numeric source media reference at its ABL call site."""

    kind: str
    source_id: int
    source_file: str
    source_line: int | None


# TODO(MC1-29): Resolve IDs to named target assets or explicit unsupported entries.
@dataclass(frozen=True)
class MediaMap:
    """(Media kind, source ID) mappings; None means explicitly unresolved."""

    targets: dict[tuple[str, int], str | None]
    issues: tuple[CompatibilityIssue, ...]


def collect_media_refs(sources: Mapping[str, str]) -> list[MediaRef]:
    """Reserve media-call inventory from named ABL sources."""
    # TODO(MC1-29): Identify numeric media calls and retain their locations.
    raise NotImplementedError("MC1-29")


def rewrite_media_calls(source: str, media_map: MediaMap, *, source_file: str) -> str:
    """Reserve media-call translation without changing existing ABL rewriting."""
    # TODO(MC1-29): Rewrite only validated mappings and report unsupported entries.
    raise NotImplementedError("MC1-29")
