"""[FIRST60 v3]: the ordered 60-sample line next to the unchanged v1/v2 aggregates (PERF-03.11 S1)."""
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))

import first60_v3  # noqa: E402
from smoke_lib import via_menu  # noqa: E402

VALS = [8.0 + (i % 7) * 0.5 for i in range(60)]
VALS[9] = 15.01      # index 10: over
VALS[2] = 40.0       # index 3: before the window, ignored
VALS[59] = 15.0      # index 60: exactly 15.000 is not over
LINE = "[FIRST60 v3] n=60 frames=412 ms=" + ",".join(f"{v:.2f}" for v in VALS) + "\n"
V1 = "[FIRST60 v1] n=60 avg_ms=9.00 p50_ms=8.50 p99_ms=15.01 max_ms=40.00 first_ms=8.00 load_frame_ms=900.00\n"


def test_v3_has_sixty_ordered_values():
    first, vals = first60_v3.parse_v3("noise\n" + V1 + LINE)
    assert first == 412 and len(vals) == 60
    assert vals == [float(f"{v:.2f}") for v in VALS]


def test_window_violations_are_one_based_4_to_60():
    _, vals = first60_v3.parse_v3(LINE)
    assert first60_v3.violations(vals) == [(10, 15.01)]
    assert first60_v3.violations(vals, 1, 60) == [(3, 40.0), (10, 15.01)]


def test_missing_or_short_line_is_none():
    assert first60_v3.parse_v3(V1) is None
    assert first60_v3.parse_v3("[FIRST60 v3] n=60 frames=1 ms=1.00,2.00\n") is None


def test_v1_parser_unaffected_by_v3_line():
    assert via_menu.FIRST60_RE.search(V1 + LINE) is not None
    assert via_menu.FIRST60_RE.search(LINE) is None


def test_source_emits_v3_after_v2_and_keeps_v1_v2_strings():
    src = (ROOT / "GameOS" / "gameos" / "gos_smoke.cpp").read_text(encoding="utf-8")
    i1, i2, i3 = src.index("[FIRST60 v1] n="), src.index("[FIRST60 v2] worst5="), src.index("[FIRST60 v3] n=")
    assert i1 < i2 < i3
    assert "[FIRST60 v1] n={:d} avg_ms={:.2f} p50_ms={:.2f} p99_ms={:.2f} max_ms={:.2f} first_ms={:.2f} load_frame_ms={:.2f}\\n" in src
