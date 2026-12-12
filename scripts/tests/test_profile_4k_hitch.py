"""PERF-03.2: the hitch criterion is the union of 2x median and the 16.7 ms floor; the strict form needs both."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import profile_4k as p  # noqa: E402


def test_union_criterion_boundaries():
    assert not p.is_hitch(20.0, 10.0)       # exactly 2x median is not a hitch, and below the floor
    assert p.is_hitch(20.1, 10.0)           # just above 2x median (below the floor)
    assert p.is_hitch(16.8, 12.0)           # above the floor, below 2x median
    assert not p.is_hitch(16.7, 12.0)       # exactly on the floor


def test_strict_needs_both():
    assert not p.is_strict_hitch(20.1, 10.0)   # 2x only
    assert not p.is_strict_hitch(16.8, 12.0)   # floor only
    assert p.is_strict_hitch(40.0, 10.0)


def test_rank_strict_filters():
    scene = {"hitches": [{"kind": "cpu", "zone": "a", "excess_ms": 5.0, "ms": 20.0, "scene": "s", "frame": 1, "pose": None, "strict": False},
                         {"kind": "cpu", "zone": "a", "excess_ms": 30.0, "ms": 40.0, "scene": "s", "frame": 2, "pose": None, "strict": True}]}
    assert p.rank_hitches([scene])[0]["count"] == 2
    assert p.rank_hitches([scene], strict=True)[0]["count"] == 1
