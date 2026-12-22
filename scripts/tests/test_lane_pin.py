"""Lane build affinity and who gets which priority class (fake processes, plus a few real short-lived children of the test itself)."""
import json
import os
import subprocess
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
IDLE, BELOW, NORMAL = 0x40, 0x4000, 0x20
BUNDLE = "A:\\Games\\mc2-orch\\70bbb34198f2\\tools\\"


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
def on(monkeypatch, tmp_path):
    monkeypatch.setattr(lp, "enabled", lambda: True)
    monkeypatch.setenv("MC2_OPS_DIR", str(tmp_path / "ops"))      # no merge window runs, whatever the PC does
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
    got = {q.pid: c for q, c in lp.plan(tree(), CM, GM)}
    assert set(got) == {10, 11, 13, 14, 40}
    assert got[10] == got[14] == list(range(4, 16))     # cores 0-3 removed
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
            assert q.handle.set_aff is None
    assert {q.pid for q in procs if q.handle.set_prio == IDLE} == {10, 11, 12, 13, 14, 40}   # lane work is idle, whatever it was before
    assert not [q.pid for q in procs if q.handle.set_prio not in (None, IDLE)]
    for q in procs:                                                                    # apply the changes: nothing left to fix
        if q.handle.set_aff:
            q.handle.aff = q.handle.set_aff
        if q.handle.set_prio:
            q.handle.prio = q.handle.set_prio
    assert lp.repin(lister=lambda: procs, masks_fn=lambda: (CM, GM)) == []


def wanted(procs, **kw):
    kw.setdefault("env_marks", lambda p: False)
    kw.setdefault("held", lambda pid: False)
    return {q.pid: cls for q, cls in lp.class_plan(procs, me=99999, **kw)}


def busy_machine():
    """A merge window in slot02, a lane in slot03, helpers, the board, the owner's own things. Everything at BELOW_NORMAL, as before 12-22."""
    B = dict(prio=BELOW)
    slot2, slot3 = "A:\\Games\\mc2-slot02", "A:\\Games\\mc2-slot03"
    return [
        P(1, 0, "explorer.exe"),
        P(100, 1, "python.exe", f"python -B {BUNDLE}ops\\merge_run.py --window merge-1 --repo A:/Games/mc2-slot02", slot2, **B),
        P(101, 100, "python.exe", "python tools/pc_run.py --repo A:/Games/mc2-slot02 -- contracts", slot2, **B),
        P(102, 101, "python.exe", "python -B -m pytest scripts/tests", slot2, **B),
        P(103, 102, "git.exe", "git status", slot2, **B),
        P(104, 100, "python.exe", f"python {BUNDLE}ops\\astra_tip_review.py scan", slot2, **B),
        P(105, 104, "python.exe", "python -m pytest -q", "A:\\mc2-tmp\\review-1", **B),
        P(110, 9, "cl.exe", "cl /c x.cpp", slot2 + "\\build64-ninja", **B),                          # started by the cache server
        P(200, 1, "claude.exe", "claude", slot3, prio=NORMAL),
        P(201, 200, "bash.exe", "bash -c 'py -3 tools/pc_run.py -- lint'", slot3, prio=NORMAL),
        P(202, 201, "python.exe", "python tools/pc_run.py -- lint contracts unit", slot3, **B),
        P(203, 202, "bash.exe", "bash scripts/check-contracts.sh --quiet", slot3, **B),
        P(204, 203, "ninja.exe", "ninja -j6", slot3, **B),
        P(210, 1, "python.exe", "python A:/Games/mc2-orch/70bbb34198f2/tools/ops/lane_wait.py j1 --hb x", slot3, **B),
        P(211, 1, "python.exe", "python tools/detached_job.py wait j1 --timeout 300", slot3, **B),
        P(212, 1, "python.exe", "python A:/Games/mc2-maintools/scripts/wait_job.py --log A:/Games/mc2-ops/W135-queue.txt", "A:\\mc2-tmp", **B),
        P(220, 1, "python.exe", "python A:\\Games\\mc2-slot03\\tools\\detached_job.py _run A:\\mc2-tmp\\jobs\\g.json 1f", slot3, **B),
        P(221, 220, "python.exe", "python scripts/run_pilot_sequence.py --mission mc2_01", slot3, **B),
        P(222, 221, "mc2.exe", "mc2.exe", "A:\\mc2-tmp\\inst", **B),
        P(230, 1, "python.exe", f"python {BUNDLE}main_red_alarm.py scoped-green full-board --root A:/Games/mc2-maintools", "A:\\Games\\mc2-maintools", **B),
        P(231, 230, "python.exe", "python -m pytest -q", "A:\\mc2-tmp\\board", **B),
        P(240, 1, "python.exe", "python A:/mc2-tmp/study/measure.py", "C:\\", prio=NORMAL),
        P(250, 1, "pythonw.exe", f"pythonw {BUNDLE}ops\\watchdog.py", "A:\\Games\\mc2-ops", **B),
        P(251, 1, "pythonw.exe", f"pythonw {BUNDLE}ops\\dispatch.py", "A:\\Games\\mc2-ops", **B),
        P(300, 1, "ninja.exe", "ninja", "A:\\Games\\mc2-main\\build64", prio=NORMAL),                    # the owner's
        P(301, 1, "python.exe", "python C:/Users/x/tool.py", "C:\\Users\\x", prio=NORMAL),
        P(302, 1, "node.exe", "node A:/mc2-tmp/server.js", slot3, prio=NORMAL),
        P(303, 1, "mc2.exe", "mc2.exe", "A:\\Games\\mc2-opengl", prio=NORMAL),
    ]


def test_merge_stays_below_normal_and_other_work_is_idle():
    got = wanted(busy_machine())
    assert got == dict.fromkeys((202, 203, 204, 230, 231, 240, 105), IDLE)
    # untouched: the window with its children and its cache-server compile (100-103, 110), sessions, waiters, watchdog, dispatcher, the owner's
    # programs, every game, and the harness that drives a running game (220, 221)


def test_an_idle_merge_process_is_raised():
    procs = busy_machine()
    for p in procs:
        if p.pid in (101, 110):
            p.handle.prio = IDLE
    got = wanted(procs)
    assert got[101] == got[110] == BELOW


def test_deploy_marker_makes_a_detached_child_of_the_window_merge_work():
    deploy = P(400, 1, "python.exe", "python scripts/deploy_payload.py --target game", "A:\\Games\\mc2-maintools", prio=IDLE)
    assert wanted([deploy]) == {}
    assert wanted([deploy], env_marks=lambda p: p.pid == 400) == {400: BELOW}


def test_the_holder_of_a_shared_lock_is_never_idle():
    lane = P(500, 1, "python.exe", "python scripts/ninja_build.py", LANE, prio=IDLE)
    assert wanted([lane], held=lambda pid: True) == {500: BELOW}
    lane.handle.prio = BELOW
    assert wanted([lane], held=lambda pid: True) == {} and wanted([lane]) == {500: IDLE}


MAIN_CHECK = f"pythonw {BUNDLE}main_red_alarm.py --root A:/Games/mc2-maintools user-run --log A:/Games/mc2-ops/state/main-verify-task.log"
BOARD = f"pythonw {BUNDLE}main_red_alarm.py suites --jobs 2 --one-by-one scripts/run_scripts_tests.py"


def test_a_check_of_main_that_blocks_merges_is_not_idle_and_its_hourly_board_is():
    """12-22 02:52: main had no record, merges were blocked, and the check that would free them ran at idle priority under seven busy lanes."""
    pool = "A:\\mc2-tmp\\wt-pool-11"
    procs = [P(800, 1, "pythonw.exe", MAIN_CHECK, "A:\\Games\\mc2-maintools", prio=IDLE),
             P(801, 800, "pythonw.exe", "pythonw tools/box_run.py --gpu auto -- build unit smoke-lite", pool, prio=IDLE),
             P(802, 801, "ninja.exe", "ninja -j6 mc2", pool, prio=IDLE),
             P(810, 800, "pythonw.exe", BOARD, pool, prio=BELOW),
             P(811, 810, "python.exe", "python -m pytest scripts/tests/test_x.py", pool, prio=BELOW)]
    assert wanted(procs) == {800: BELOW, 801: BELOW, 802: BELOW, 810: IDLE, 811: IDLE}
    assert lp.merge_builds(procs)   # so the compile cache server is not idle either


@pytest.mark.parametrize("cmd,kind", [(MAIN_CHECK, True), (BOARD, False), ("python tools/main_red_alarm.py push --tooling-only", True),
                                      ("python tools/main_red_alarm.py --log main-verify.log check", None), ("python tools/pc_run.py -- verify", None)])
def test_main_check(cmd, kind):
    assert lp.main_check(cmd) is kind


@pytest.mark.parametrize("above,cls", [([MAIN_CHECK], BELOW), ([BOARD, MAIN_CHECK], IDLE), (["claude.exe"], IDLE)])
def test_a_build_started_by_a_check_of_main_starts_below_normal(monkeypatch, above, cls):
    psutil = sys.modules["psutil"]
    psutil.Error = OSError
    parents = [type("Q", (), {"cmdline": lambda self, c=c: c.split()})() for c in above]
    psutil.Process = lambda *a: type("Me", (), {"parents": lambda self: parents})()
    monkeypatch.setenv("MC2_MERGE_PRIORITY", "0")
    monkeypatch.setattr(lp.console_child, "set_own_class", lambda c: True)
    monkeypatch.setattr(lp.console_child, "holds_priority", lambda pid: False)
    assert lp.set_class() == cls
    assert (os.environ["MC2_MERGE_PRIORITY"] == lp.CHECK) is (cls == BELOW)


def lease(tmp_path, window, *, pid=None, start=None):
    from smoke_lib import child_registry
    path = tmp_path / "ops" / "state" / "merge.lease"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps({"window": window, "pid": pid or os.getpid(), "pid_start": start or child_registry.process_create_time(os.getpid())}), encoding="utf-8")


@pytest.mark.parametrize("window,beside", [("merge-1222-050239", True), ("tooling-push", False)])
def test_a_check_of_main_beside_a_merge_window_is_idle_work(tmp_path, monkeypatch, window, beside):
    """No merge waits for such a check any more (orch dbdaa34), and one that already ran when the window started took CPU from the window's build."""
    pool = "A:\\mc2-tmp\\wt-pool-11"
    procs = [P(800, 1, "pythonw.exe", MAIN_CHECK, "A:\\Games\\mc2-maintools", prio=BELOW),
             P(801, 800, "pythonw.exe", "pythonw tools/box_run.py --gpu auto -- build unit smoke-lite", pool, prio=BELOW),
             P(802, 801, "ninja.exe", "ninja -j6 mc2", pool, prio=BELOW)]
    for q in procs[1:]:       # they were started before the window, with the marker of a check
        q.handle.environ = lambda: {"MC2_MERGE_PRIORITY": lp.CHECK}
    lease(tmp_path, window)
    assert wanted(procs) == ({800: IDLE, 801: IDLE, 802: IDLE} if beside else {})
    assert lp.main_check(MAIN_CHECK) is not beside
    assert lp.main_check("python tools/main_red_alarm.py push --tooling-only") is True      # a push to main is still waited for
    assert lp.for_merge({"MC2_MERGE_PRIORITY": lp.CHECK}, []) is not beside
    assert lp.for_merge({"MC2_BOX_MERGE": "1"}, []) is True


@pytest.mark.parametrize("change", [{"start": 12345}, {"pid": 2 ** 30}, {"window": ""}])
def test_a_lease_that_a_dead_window_left_makes_no_check_idle(tmp_path, change):
    lease(tmp_path, **{"window": "merge-1222-050239", **change})
    assert not lp.window_live()
    (tmp_path / "ops" / "state" / "merge.lease").write_text("[half", encoding="utf-8")
    assert not lp.window_live()


def test_a_program_whose_dead_parents_pid_we_reuse_is_not_ours():
    ours = P(700, 1, "python.exe", "python tools/pc_run.py -- unit", LANE, prio=NORMAL)
    child, owners = P(701, 700, "link.exe", prio=NORMAL), P(702, 700, "photoshop.exe", prio=NORMAL)
    child.created, owners.created = 101.0, 50.0
    assert wanted([ours, child, owners]) == {700: IDLE, 701: IDLE}


def test_what_a_lock_holder_started_counts_with_it():
    """A tooling push holds the merge lease while its contracts row runs: that row is not idle work."""
    push = P(600, 1, "python.exe", f"python {BUNDLE}ops\\tooling_push.py --root A:/mc2-tmp/wt-pool-09", "A:\\mc2-tmp\\wt-pool-09", prio=BELOW)
    row = P(601, 600, "python.exe", "python tools/pc_run.py -- contracts", "A:\\mc2-tmp\\wt-pool-09", prio=IDLE)
    assert wanted([push, row], held=lambda pid: pid == 600) == {601: BELOW}
    row.handle.prio = BELOW
    assert wanted([push, row]) == {601: IDLE}


def test_a_lock_taken_while_the_sweep_lowers_is_seen(monkeypatch):
    lane = P(500, 1, "python.exe", "python scripts/ninja_build.py", LANE, aff=[8], prio=BELOW)
    looks = iter([False, True])   # free when planned, held right after the change
    monkeypatch.setattr(lp.console_child, "holds_priority", lambda pid: next(looks))
    monkeypatch.setattr(lp, "class_plan", lambda procs: [(lane, IDLE)] if not next(looks) else [])
    lp.repin(lister=lambda: [lane], masks_fn=lambda: (CM, GM))
    assert lane.handle.set_prio == BELOW


def test_cache_server_follows_the_merge_compile(monkeypatch):
    calls = []
    monkeypatch.setattr(lp, "set_cache_servers", lambda cls, procs=None: calls.append(cls) or 0)
    procs = busy_machine()
    lp.repin(lister=lambda: procs, masks_fn=lambda: (CM, GM))
    procs.append(P(111, 101, "ninja.exe", "ninja", "A:\\Games\\mc2-slot02\\build64-ninja", aff=[8], prio=BELOW))
    lp.repin(lister=lambda: procs, masks_fn=lambda: (CM, GM))
    assert calls == [IDLE, BELOW]


@pytest.mark.parametrize("env,argv,merge", [({}, ["pc_run.py"], False), ({"MC2_BOX_MERGE": "1"}, ["pc_run.py"], True),
                                            ({"MC2_MERGE_PRIORITY": "1"}, ["deploy_payload.py"], True), ({}, ["A:\\x\\merge_run.py"], True)])
def test_for_merge(env, argv, merge):
    assert lp.for_merge(env, argv) is merge


@pytest.mark.skipif(sys.platform != "win32", reason="Windows priority class")
@pytest.mark.parametrize("marker,cls", [(None, IDLE), ("MC2_BOX_MERGE", BELOW)])
def test_a_real_build_entry_and_its_child_get_the_class(marker, cls):
    env = {k: v for k, v in os.environ.items() if k not in ("MC2_NO_CPU_PIN", "PYTEST_CURRENT_TEST", *lp.MERGE_ENV)}
    env.update({marker: "1"} if marker else {})
    code = ("import sys,subprocess;sys.path.insert(0,sys.argv[1]);from smoke_lib import lane_pin as lp;import console_child as c;"
            "lp.pin_self('A:/Games/mc2-slot03');print(c.own_class(),flush=True);"
            "subprocess.run([sys.executable,'-c','import sys;sys.path.insert(0,sys.argv[1]);import console_child as c;print(c.own_class())',sys.argv[1]],"
            "**c.child_kwargs())")
    out = subprocess.run([sys.executable, "-c", code, os.path.join(ROOT, "scripts")], env=env, capture_output=True, text=True,
                         **lp.console_child.child_kwargs(redirected=True, creationflags=BELOW)).stdout
    assert out.split()[-2:] == [str(cls)] * 2, out


@pytest.mark.skipif(sys.platform != "win32", reason="Windows priority class")
def test_lift_raises_only_the_idle_tree_it_is_given(monkeypatch):
    monkeypatch.delitem(sys.modules, "psutil")
    import psutil
    child = subprocess.Popen([sys.executable, "-c", "input()"], stdin=subprocess.PIPE,
                             **lp.console_child.child_kwargs(redirected=True, creationflags=IDLE))
    try:
        assert lp.lift(child.pid) >= 1 and psutil.Process(child.pid).nice() == BELOW
        assert lp.lift(child.pid) == 0
    finally:
        child.communicate(b"\n")


def test_scan_changes_nothing():
    procs = tree()
    assert lp.repin(lister=lambda: procs, apply=False, masks_fn=lambda: (CM, GM))
    assert all(q.handle.set_aff is None and q.handle.set_prio is None for q in procs)


def test_all_game_core_affinity_falls_back_to_compile_mask():
    procs = [P(10, 1, "ninja.exe", "ninja", LANE, aff=[0, 1, 2, 3], prio=0x4000)]
    ((_, cores),) = lp.plan(procs, CM, GM)
    assert cores == list(range(4, 16))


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
