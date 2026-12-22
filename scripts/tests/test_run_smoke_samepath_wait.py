"""A same-install mc2.exe that is still exiting (previous row) is waited for, bounded; foreign installs never block."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import run_smoke  # noqa: E402

TGT = "D:/mc2-installs/a/mc2.exe"


def _clock():
    t = [0.0]
    return t, (lambda: t[0]), (lambda s: t.__setitem__(0, t[0] + s))


def test_exits_during_wait_returns_empty():
    t, clock, nap = _clock()
    it = iter([[(1, TGT, "")], [(1, TGT, "")], []])
    assert run_smoke._wait_same_install_exit(TGT, lambda: next(it), nap, clock, 60) == []


def test_still_alive_after_bound_is_returned():
    t, clock, nap = _clock()
    got = run_smoke._wait_same_install_exit(TGT, lambda: [(1, TGT, "")], nap, clock, 10)
    assert [p for p, _ in got] == [1] and t[0] >= 10


def test_foreign_install_does_not_wait():
    t, clock, nap = _clock()
    got = run_smoke._wait_same_install_exit(TGT, lambda: [(2, "D:/mc2-installs/b/mc2.exe", "")], nap, clock, 60)
    assert got == [] and t[0] == 0
