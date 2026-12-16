"""Warrior pilot counts and brain NumValues are range-checked before they index fixed arrays."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def _code(name):
    return (ROOT / "code" / name).read_text(encoding="utf-8", errors="replace")


def test_brain_array_reads_check_count_first():
    text = _code("warrior_brain.cpp")
    assert text.count('"NumValues"') == 2
    assert text.count("brainValueCountOk(numValues, std::size(values))") == 2
    first = text.index('"NumValues"')
    second = text.index('"NumValues"', first + 1)
    assert text.index("brainValueCountOk", first) < text.index("readIdIntArray", first)
    assert text.index("brainValueCountOk", second) < text.index("readIdFloatArray", second)


def test_pilot_counts_checked_in_codec_and_legacy_load():
    assert "warriorCountsInRange(v)" in _code("warrior_pilot_codec.h")
    state = _code("warrior_state.cpp")
    assert state.index("warriorCountsInRange(warriorData)") < state.index("init(warriorData, wide);")
