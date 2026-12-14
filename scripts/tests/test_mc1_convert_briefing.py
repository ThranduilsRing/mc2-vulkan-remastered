"""Tests for tools.mc1_convert.briefing."""

import os
from pathlib import Path

import pytest

from tools.mc1_convert.briefing import briefing_lines

SAMPLES = Path(os.environ.get("MC1_SAMPLES", "G:/mc2-tmp/mc1-convert/samples"))
SAMPLE_PATH = SAMPLES / "missions" / "brf0101.txt"


def test_synthetic() -> None:
    raw = b"%fm%fc1%c**X**%n\r\n%fc21-Go%n%n%t9area.%n"
    assert briefing_lines(raw) == ["**X**", "1-Go", "", "area."]


def test_sample() -> None:
    if not SAMPLE_PATH.is_file():
        pytest.skip("MC1 samples not found")
    lines = briefing_lines(SAMPLE_PATH.read_bytes())
    assert len(lines) == 32
    assert lines[0] == "****CLASSIFIED****"
    assert lines[-1] == "<<<<END DISPATCH"
    assert sum(1 for line in lines if line == "") == 7
