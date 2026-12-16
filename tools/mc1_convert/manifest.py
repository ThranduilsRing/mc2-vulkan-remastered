"""Unwired MC1 provenance and compatibility contracts; no files are hashed yet."""

from __future__ import annotations

from collections.abc import Iterable
from dataclasses import dataclass
from pathlib import Path
from typing import Literal


# TODO(MC1-17): Populate issues from the complete source-call capability audit.
@dataclass(frozen=True)
class CompatibilityIssue:
    """An unsupported feature with source provenance; lines are one-based if known."""

    code: str
    severity: Literal["info", "warning", "error"]
    source_file: str
    source_line: int | None
    detail: str


# TODO(MC1-01): Record content identity for conversion and proof receipts.
@dataclass(frozen=True)
class ConversionManifest:
    """Proposed provenance record; constructing one does not validate content."""

    converter_revision: str
    source_archives: dict[str, str]
    template_hashes: dict[str, str]
    stand_ins_hash: str
    warnings: tuple[str, ...]
    output_hashes: dict[str, str]
    issues: tuple[CompatibilityIssue, ...]


def hash_inputs(paths: Iterable[Path]) -> dict[str, str]:
    """Reserve path-to-content-hash collection for source and configuration files."""
    # TODO(MC1-01): Define stable path keys and hash the exact input bytes.
    raise NotImplementedError("MC1-01")


def hash_outputs(paths: Iterable[Path]) -> dict[str, str]:
    """Reserve path-to-content-hash collection for emitted files."""
    # TODO(MC1-01): Hash the complete emitted bundle for proof provenance.
    raise NotImplementedError("MC1-01")
