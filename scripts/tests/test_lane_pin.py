"""Lane build affinity (offline: fake processes only; the real-process check is a separate manual measurement)."""
import os
import sys

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
sys.path.insert(0, os.path.join(ROOT, "tools", "ops"))
from smoke_lib import build_freeze as bf  # noqa: E402
from smoke_lib import lane_pin as lp  # noqa: E402
import watchdog as wd  # noqa: E402

LANE = "A:\\Games\\mc2-slot03\\build64"
OWNER = "A:\\Games\\mc2-opengl-src\\build64"
CM, GM = 0xFFF0, 0x000F


class H:
    def __init__(self, aff, prio=0x20):
        self.aff, self.prio, self.set_aff, self.set_prio = list(aff), prio, None, None

    def cpu_affinity(self, cores=None):
        if cores is None:
            return list(self.aff)
        self.set_aff = list(cores)

    def nice(self, value=None):
        if value is None:
            return self.prio
        self.set_prio = value


def P(pid, ppid, name, cmd="", cwd="", aff=range(16), prio=0x20):
    return bf.Proc(pid, ppid, name, cmd, cwd, 100.0, H(aff, prio))


@pytest.fixture(autouse=True)
def on(monkeypatch):
    monkeypatch.setattr(lp, "enabled", lambda: True)
    monkeypatch.setitem(sys.modules, "psutil", type(sys)("psutil"))
    sys.modules["psutil"].BELOW_NORMAL_PRIORITY_CLASS = 0x4000


def tree():
    return [
        P(1, 0, "explorer.exe"),
        P(10, 1, "cmake.exe", "cmake --build .", LANE),
        P(11, 10, "ninja.exe", "ninja", LANE),
        P(12, 11, "cl.exe", "cl /c a.cpp", LANE, aff=range(4, 16), prio=0x4000),
        P(13, 10, "MSBuild.exe", "MSBuild x.vcxproj", LANE),
        P(14, 13, "Tracker.exe", "Tracker", LANE, prio=0x4000),
        P(20, 1, "cmake.exe", "cmake --build .", OWNER),            # the owner's build: never touched
        P(30, 1, "MsMpEng.exe", "", ""),                              # Defender: never touched
        P(31, 1, "firefox.exe", "", ""),
        P(40, 1, "python.exe", "python -m pytest tests", LANE),      # lane pytest
    ]


def test_plan_selects_only_offspec_lane_processes():
    got = {q.pid: (c, low) for q, c, low in lp.plan(tree(), CM, GM)}
    assert set(got) == {10, 11, 13, 14, 40}
    assert got[10] == (list(range(4, 16)), True)        # cores 0-3 removed, lowered
    assert got[14] == (list(range(0, 16))[:0] or list(range(4, 16)), False)  # already low, still on game cores
    assert 12 not in got and 20 not in got and 30 not in got and 31 not in got


def test_repin_applies_and_second_pass_is_clean():
    procs = tree()
    lines = lp.repin(lister=lambda: procs, masks_fn=lambda: (CM, GM))
    assert len(lines) == 5 and any("cmake.exe[10]" in ln for ln in lines)
    for q in procs:
        if q.pid in (10, 11, 13, 14, 40):
            assert q.handle.set_aff == list(range(4, 16))
            assert min(q.handle.set_aff) >= 4
        else:
            assert q.handle.set_aff is None and q.handle.set_prio is None
    assert procs[1].handle.set_prio == 0x4000 and procs[5].handle.set_prio is None   # ninja lowered, Tracker already low
    for q in procs:                                                                    # apply the changes: nothing left to fix
        if q.handle.set_aff:
            q.handle.aff = q.handle.set_aff
        if q.handle.set_prio:
            q.handle.prio = q.handle.set_prio
    assert lp.repin(lister=lambda: procs, masks_fn=lambda: (CM, GM)) == []


def test_scan_changes_nothing():
    procs = tree()
    assert lp.repin(lister=lambda: procs, apply=False, masks_fn=lambda: (CM, GM))
    assert all(q.handle.set_aff is None and q.handle.set_prio is None for q in procs)


def test_all_game_core_affinity_falls_back_to_compile_mask():
    procs = [P(10, 1, "ninja.exe", "ninja", LANE, aff=[0, 1, 2, 3], prio=0x4000)]
    ((_, cores, low),) = lp.plan(procs, CM, GM)
    assert cores == list(range(4, 16)) and low is False


def test_disabled_is_noop(monkeypatch):
    monkeypatch.setattr(lp, "enabled", lambda: False)
    procs = tree()
    assert lp.repin(lister=lambda: procs) == []
    assert lp.pin_self(LANE) == 0


def test_msbuild_and_tracker_are_lane_build_tools():
    assert bf.is_lane_build_root("MSBuild.exe", "MSBuild a.sln", LANE) and bf.is_lane_build_root("Tracker.exe", "Tracker", LANE)
    assert not bf.is_lane_build_root("MSBuild.exe", "MSBuild a.sln", OWNER)


def test_pin_self_not_in_lane_tree(monkeypatch, tmp_path):
    monkeypatch.chdir(tmp_path)
    assert lp.pin_self("A:/Games/mc2-opengl-src/scripts/x.py") == 0


def test_watchdog_act_throttle_and_report(tmp_path, monkeypatch):
    p = wd.Paths(tmp_path) if hasattr(wd, "Paths") else None
    if p is None:
        pytest.skip("Paths ctor differs")
    calls = []
    out = "lane_pin repin: 2 process(es)\n  cmake.exe[1] affinity->4-15 BELOW_NORMAL\n  ninja.exe[2] affinity->4-15\n"
    runner = lambda argv, t, cwd=None: calls.append(argv) or (0, out)  # noqa: E731
    p.state.mkdir(parents=True, exist_ok=True)
    monkeypatch.setattr(wd, "MAIN_ROOT", type(wd.MAIN_ROOT)(ROOT))
    ok, txt = wd.act_lane_repin(p, now=1000.0, runner=runner)
    assert ok is True and "2 stray" in txt and "cmake.exe[1]" in txt
    assert wd.act_lane_repin(p, now=1010.0, runner=runner) == (None, "") and len(calls) == 1   # throttled
    runner2 = lambda argv, t, cwd=None: (0, "lane_pin repin: 0 process(es)\n")  # noqa: E731
    assert wd.act_lane_repin(p, now=1100.0, runner=runner2) == (None, "")
    assert wd.act_lane_repin(p, now=1200.0, runner=lambda a, t, cwd=None: (None, "timed out")) [0] is False
