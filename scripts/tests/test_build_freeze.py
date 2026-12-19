"""BUILD FREEZE for timing leases (offline: fake processes only, nothing real is ever suspended)."""
import json
import os
import sys

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
sys.path.insert(0, os.path.join(ROOT, "tools", "ops"))
from smoke_lib import build_freeze as bf  # noqa: E402
import watchdog as wd  # noqa: E402


class FakeHandle:
    def __init__(self):
        self.suspended = 0
        self.resumed = 0

    def suspend(self):
        self.suspended += 1

    def resume(self):
        self.resumed += 1


def P(pid, ppid, name, cmd="", cwd="", created=100.0):
    return bf.Proc(pid, ppid, name, cmd, cwd, created, FakeHandle())


LANE = "A:\\Games\\mc2-slot03\\build64"
OWNER = "A:\\Games\\mc2-opengl-src\\build64"


@pytest.fixture(autouse=True)
def private(tmp_path, monkeypatch):
    monkeypatch.setenv(bf.RECORD_ENV, str(tmp_path / "bf.json"))
    monkeypatch.setenv(bf.REFUSED_ENV, str(tmp_path / "REFUSED"))
    monkeypatch.setenv(bf.W135_ENV, str(tmp_path / "w135.txt"))
    monkeypatch.setenv("MC2_BUILD_FREEZE", "1")
    monkeypatch.delenv("MC2_BUILD_FREEZE_MAX_S", raising=False)
    monkeypatch.setattr(bf, "_holder_alive", lambda rec: True)
    yield


def names(procs):
    return sorted(p.name for p in procs)


def test_classification_lane_vs_owner_vs_protected():
    assert bf.is_lane_build_root("cl.exe", f"cl.exe /c {LANE}\\a.cpp", "")
    assert bf.is_lane_build_root("link.exe", "link.exe", "f:\\mc2-tmp\\x\\build")
    assert bf.is_lane_build_root("ninja.exe", "ninja", "A:/Games/mc2-wt-sep-movers-fx/build64")
    assert bf.is_lane_build_root("python.exe", "python -m pytest scripts/tests", "A:/Games/mc2-slot05")
    assert bf.is_lane_build_root("clang-cl.exe", "clang-cl x", "F:/mc2-tmp/lane/wt-pool3")
    assert not bf.is_lane_build_root("cl.exe", f"cl.exe {OWNER}\\a.cpp", OWNER)                 # owner's build
    assert not bf.is_lane_build_root("python.exe", "python gate.py", LANE)                      # not pytest
    assert not bf.is_lane_build_root("git.exe", "git status", LANE)
    assert not bf.is_lane_build_root("ssh.exe", "ssh host", LANE)
    assert not bf.is_lane_build_root("mc2.exe", "mc2.exe", LANE)                                # the game
    assert not bf.is_lane_build_root("claudewatch.exe", "claudewatch", LANE)
    assert not bf.is_lane_build_root("MsMpEng.exe", "", LANE)
    assert not bf.is_lane_build_root("python.exe", "python -m pytest profile_4k", LANE)         # the timing tool itself


def test_select_targets_walks_descendants_but_spares_protected_self_and_ancestors():
    me = os.getpid()
    procs = [
        P(1, 0, "claude.exe"), P(2, 1, "bash.exe"), P(me, 2, "python.exe", "python profile_4k.py", LANE),
        P(10, 99, "ninja.exe", "ninja", LANE), P(11, 10, "cmd.exe", "cmd /c cl", LANE), P(12, 11, "cl.exe", "cl a.cpp", LANE),
        P(13, 10, "git.exe", "git rev-parse", LANE),                         # protected descendant stays running
        P(20, 99, "cl.exe", f"cl {OWNER}\\x.cpp", OWNER),                    # owner build
        P(30, me, "mc2.exe", "game", ""),                                    # the game being timed (our child)
        P(31, me, "cl.exe", f"cl {LANE}", LANE),                             # even a lane-looking child of ours
        P(40, 99, "link.exe", "link", LANE),
        P(50, 99, "MsMpEng.exe", "", ""),
    ]
    got = sorted(p.pid for p in bf.select_targets(procs, me=me))
    assert got == [10, 11, 12, 40]


def test_timing_freeze_spares_merge_contracts_and_their_children():
    procs = [
        P(10, 0, "pythonw.exe", 'pythonw "C:/live bundle/tools/ops/merge_run.py" --window merge-test', LANE),
        P(11, 10, "python.exe", "python scripts/merge_gate.py", LANE),
        P(12, 11, "bash.exe", "bash scripts/check-contracts.sh", LANE),
        P(13, 12, "python.exe", "python -m pytest scripts/tests/test_row_watchdog.py", LANE),
        P(14, 13, "python.exe", "python -c print_loop", LANE),
        P(20, 0, "python.exe", "python -m pytest scripts/tests/test_merge_run.py", LANE),
        P(21, 20, "python.exe", "python -c lane_test_child", LANE),
    ]
    with bf.build_freeze("merge-overlap", lister=lambda: procs) as freeze:
        assert set(freeze.frozen) == {20, 21}
        assert [p.handle.suspended for p in procs] == [0, 0, 0, 0, 0, 1, 1]


def test_freeze_suspends_resumes_and_writes_record_and_w135(tmp_path):
    procs = [P(10, 99, "cl.exe", "cl", LANE), P(11, 99, "link.exe", "link", LANE)]
    logs = []
    with bf.build_freeze("t1", cap_s=60, lister=lambda: procs, log=logs.append) as fz:
        assert fz is not None and len(fz.frozen) == 2
        assert all(p.handle.suspended == 1 for p in procs)
        rec = json.loads(bf.record_path().read_text())
        assert {e["pid"] for e in rec["procs"]} == {10, 11} and rec["deadline"] > rec["started"]
        assert rec["owner_pid"] == os.getpid()
    assert all(p.handle.resumed == 1 for p in procs)
    assert not bf.record_path().exists()
    line = (tmp_path / "w135.txt").read_text()
    assert "BUILD-FREEZE 't1'" in line and "pids 2" in line and "resumed 2" in line


def test_resume_even_when_the_body_raises():
    procs = [P(10, 99, "cl.exe", "cl", LANE)]
    with pytest.raises(RuntimeError):
        with bf.build_freeze("boom", lister=lambda: procs, log=lambda m: None):
            raise RuntimeError("capture failed")
    assert procs[0].handle.resumed == 1 and not bf.record_path().exists()


def test_cap_default_180_max_240(monkeypatch):
    assert bf.max_s() == 180 and bf.max_s(999) == 240 and bf.max_s(30) == 30
    monkeypatch.setenv("MC2_BUILD_FREEZE_MAX_S", "500")
    assert bf.max_s() == 240


def test_timer_resumes_at_the_cap_and_sweeps_new_children():
    t = [1000.0]
    procs = [P(10, 99, "cl.exe", "cl", LANE)]
    fz = bf.BuildFreeze("cap", 10, lister=lambda: procs, clock=lambda: t[0], log=lambda m: None, sweep_s=0.01).start()
    procs.append(P(11, 99, "cl.exe", "cl2", LANE))     # a live parent spawned another compiler
    deadline = os.times()[4] + 3
    while procs[1].handle.suspended == 0 and os.times()[4] < deadline:
        import time
        time.sleep(0.02)
    assert procs[1].handle.suspended == 1
    t[0] = 1011.0                                       # past the cap: the timer resumes by itself
    deadline = os.times()[4] + 3
    while not fz.expired and os.times()[4] < deadline:
        import time
        time.sleep(0.02)
    assert fz.expired and all(p.handle.resumed == 1 for p in procs) and not bf.record_path().exists()


def test_refused_file_disables_and_env_switch(tmp_path, monkeypatch):
    procs = [P(10, 99, "cl.exe", "cl", LANE)]
    (tmp_path / "REFUSED").write_text("no")
    with bf.build_freeze("x", lister=lambda: procs, log=lambda m: None) as fz:
        assert fz is None
    assert procs[0].handle.suspended == 0
    (tmp_path / "REFUSED").unlink()
    monkeypatch.setenv("MC2_BUILD_FREEZE", "0")
    with bf.build_freeze("x", lister=lambda: procs, log=lambda m: None) as fz:
        assert fz is None


def test_one_freeze_at_a_time_second_job_queues_not_freezes():
    procs = [P(10, 99, "cl.exe", "cl", LANE)]
    with bf.build_freeze("first", lister=lambda: procs, log=lambda m: None) as a:
        assert a is not None
        with bf.build_freeze("second", lister=lambda: procs, wait_s=0, log=lambda m: None) as b:
            assert b is None                       # did not freeze again
        assert procs[0].handle.suspended == 1 and procs[0].handle.resumed == 0
        # a waiter polls until the first releases
        sleeps = []
        state = {"n": 0}

        def sleep(s):
            sleeps.append(s)
            state["n"] += 1
            if state["n"] == 2:
                a.stop()

        with bf.build_freeze("third", lister=lambda: [], wait_s=30, sleep=sleep, log=lambda m: None) as c:
            assert c is not None and len(sleeps) >= 2


def test_stale_record_is_resumed_by_the_next_freeze_and_by_resume_stale(monkeypatch):
    h = FakeHandle()
    rec = {"id": "old", "tag": "dead", "owner_pid": 1, "owner_created": 1.0, "started": 0, "deadline": 1,
           "procs": [{"pid": 77, "created": 5.0, "name": "cl.exe"}]}
    bf.record_path().write_text(json.dumps(rec))
    monkeypatch.setattr(bf, "_pid_matches", lambda pid, created: h if pid == 77 else None)
    monkeypatch.setattr(bf, "resume_record", lambda r, finder=None: (h.resume(), 1)[1])
    msg = bf.resume_stale(now=500)
    assert msg and "resumed 1/1" in msg and h.resumed == 1 and not bf.record_path().exists()


def test_watchdog_resumes_past_deadline_and_dead_holder_but_not_live(tmp_path):
    p = wd.Paths(tmp_path)
    p.state.mkdir(parents=True)
    rec = {"tag": "cap", "owner_pid": 4242, "owner_created": 50.0, "started": 1000, "deadline": 1180,
           "procs": [{"pid": 7, "created": 60.0}, {"pid": 8, "created": 61.0}, {"pid": 9, "created": 62.0}]}
    f = p.state / "build-freeze.json"
    resumed = []
    created = {7: 60.0, 8: 61.0, 9: 999.0}                 # pid 9 was reused by another process: must not be resumed
    alive = lambda pid, cr: pid in (4242, 7, 8, 9) and (cr is None or abs(created.get(pid, 50.0) - cr) < 2)  # noqa: E731
    kw = dict(created=created.get, resume=lambda pid: resumed.append(pid) or True, alive=alive)
    f.write_text(json.dumps(rec))
    assert wd.act_build_freeze_resume(p, now=1100, **kw) == (None, "")       # live holder, before the deadline
    assert f.exists() and not resumed
    ok, txt = wd.act_build_freeze_resume(p, now=1190, **kw)                    # past deadline + 5 s grace
    assert ok and "resumed 2/3" in txt and sorted(resumed) == [7, 8] and not f.exists()
    resumed.clear()
    f.write_text(json.dumps(rec))
    alive2 = lambda pid, cr: pid in (7, 8)  # noqa: E731                        # holder (4242) crashed or the box rebooted
    ok, txt = wd.act_build_freeze_resume(p, now=1100, created=created.get, resume=lambda pid: resumed.append(pid) or True, alive=alive2)
    assert ok and "holder gone" in txt and sorted(resumed) == [7, 8] and not f.exists()


def test_watchdog_pass_calls_the_resume_every_pass(tmp_path):
    p = wd.Paths(tmp_path)
    seen = []
    acts = {"freeze_resume": lambda: seen.append(1) or (True, "build-freeze 'x' past its deadline: resumed 1/1 pids, record cleared")}
    from test_watchdog import readings
    r = wd.pass_once(p, now=1_800_000_000.0, readings=readings(), actions=acts)
    assert seen == [1] and any("build-freeze" in ln for ln in r["lines"])


def test_list_procs_makes_no_per_process_ppid_calls(monkeypatch):
    """Per-process ppid() rebuilt a full process snapshot each call (34 s for 953 procs, timed out lane repin)."""
    import psutil

    class FakeP:
        def __init__(self, pid):
            self.pid = pid
            self.info = {"pid": pid, "ppid": 1, "name": "n%d" % pid, "cmdline": ["x"], "create_time": 1.0}

        def ppid(self):
            raise AssertionError("per-process ppid() call")

        def cwd(self):
            return "c"

    monkeypatch.setattr(psutil, "process_iter", lambda attrs=None, **k: iter([FakeP(5), FakeP(6)]))
    monkeypatch.setattr(bf, "_ppid_snapshot", lambda: {5: 1, 6: 5})
    out = bf.list_procs()
    assert [(p.pid, p.ppid, p.name, p.cmdline, p.cwd) for p in out] == [(5, 1, "n5", "x", "c"), (6, 5, "n6", "x", "c")]
