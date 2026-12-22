"""Owner 12-17 12:25: merge row caps are ~1.25x the worst COMPLETED row (rounded up to the minute, never below the old cap), not 5x."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import merge_run as mr  # noqa: E402

# worst completed row (s), from W135-queue.txt MERGE_RUN rows[] and the gate.log cited in merge_run.py; a row killed at its cap is excluded
WORST_COMPLETED = {"build": 1080, "lint": 302, "unit": 192, "determinism:mc2_10": 145, "determinism:mc2_01": 115, "saveload:mc2_10": 101,
                   "smoke-lite": 120, "gate": 1298}


def test_row_caps_sit_slightly_beyond_the_worst_completed_row():
    for row, worst in WORST_COMPLETED.items():
        cap = mr.ROW_TIMEOUT[row]
        assert cap >= worst * 1.25, (row, cap, worst)
        assert cap <= max(worst * 1.25 + 60, {"build": 1500, "unit": 600, "smoke-lite": 900}.get(row, 360)), (row, cap, worst)   # no 5x
    assert mr.ROW_TIMEOUT["gate"] == 28 * 60 and mr.ROW_TIMEOUT["lint"] == 7 * 60
    assert mr.ROW_TIMEOUT["contracts"] == 20 * 60                       # owner 12-17: contracts gets 20 min
    assert mr.DEFAULT_ROW_TIMEOUT == 900 and max(mr.ROW_TIMEOUT.values()) <= 30 * 60
