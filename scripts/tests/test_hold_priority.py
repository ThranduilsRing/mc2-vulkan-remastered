"""A merge window never waits on an idle process (owner 12-21 22:41): every lock a merge can want lifts its holder out of idle priority.

The locks are real; the process's own priority class is a variable here, so the test runner's class never changes and never matters."""
import os
import subprocess
import sys
import threading
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(ROOT / "scripts"), str(ROOT / "tools")]

import console_child  # noqa: E402

pytestmark = pytest.mark.skipif(sys.platform != "win32", reason="Windows priority class")
IDLE, BELOW = console_child.IDLE_CLASS, console_child.BELOW_CLASS


@pytest.fixture
def cls(monkeypatch):
    """The class of "this process", starting idle; .now() reads it."""
    from scripts import console_child as second   # tools/verified.py imports it by this name: both copies, also when one test runs alone
    state = {"cls": IDLE}
    for module in (console_child, second):
        monkeypatch.setattr(module, "own_class", lambda: state["cls"])
        monkeypatch.setattr(module, "set_own_class", lambda c: state.update(cls=c) or True)
    return lambda: state["cls"]


def test_hold_is_counted_visible_and_restores(cls):
    me = os.getpid()
    with console_child.hold_priority():
        with console_child.hold_priority():
            assert cls() == BELOW and console_child.holds_priority(me)
        assert cls() == BELOW and console_child.holds_priority(me)   # the inner lock does not end the outer hold
    assert cls() == IDLE and not console_child.holds_priority(me)


def test_hold_leaves_a_process_that_was_not_idle_alone(cls):
    console_child.set_own_class(0x20)
    with console_child.hold_priority():
        assert cls() == 0x20
    assert cls() == 0x20


def test_both_import_names_share_one_hold(cls):
    from scripts import console_child as second
    with second.hold_priority():
        with console_child.hold_priority():
            pass
        assert cls() == BELOW, "the other copy of the module ended this one's hold"


def _held(cm, cls):
    with cm:
        assert cls() == BELOW, "an idle process holds a lock the merge waits on"
    assert cls() == IDLE


def test_build_token_queue_lock(cls, tmp_path):
    import build_tokens
    _held(build_tokens._queue_lock(tmp_path), cls)


def test_host_lease_and_quiet_lease_file_lock(cls, tmp_path):
    from smoke_lib import host_os
    with open(tmp_path / "x.lock", "a+b") as fh:
        _held(host_os.file_lock(fh), cls)


def test_deploy_lease_registry_lock(cls, tmp_path, monkeypatch):
    from smoke_lib import deploy_lease
    monkeypatch.setattr(deploy_lease, "_lock_path", lambda: tmp_path / "leases.lock")
    _held(deploy_lease._registry_lock(), cls)


def test_pak_cache_lock(cls, tmp_path):
    import deploy_payload
    _held(deploy_payload._pak_cache_lock(tmp_path / "entry"), cls)


def test_cooked_blob_lock(cls, tmp_path):
    import kit_payload
    _held(kit_payload.blob_lock(tmp_path), cls)


def test_verified_ledger_lock(cls, tmp_path):
    from tools import verified
    _held(verified.ledger_lock(tmp_path / "verified.json"), cls)


def test_lane_registry_lock(cls, tmp_path):
    from tools.repo_intel import lane_registry
    _held(lane_registry._lock(tmp_path / "lanes.json"), cls)


def test_game_slot_holder(cls, tmp_path, monkeypatch):
    from smoke_lib import host_lease
    monkeypatch.setattr(host_lease, "_acquire", lambda label, **k: None)
    monkeypatch.setattr(host_lease, "_records", lambda: [])
    monkeypatch.setattr(host_lease, "_refresh_game_affinity", lambda: None)
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    host_lease.acquire("a")
    host_lease.acquire("a")   # re-entry, one release
    assert cls() == BELOW
    host_lease.release()
    assert cls() == IDLE and not console_child.holds_priority(os.getpid())


def test_a_refused_game_slot_leaves_no_hold(cls, monkeypatch):
    from smoke_lib import host_lease

    def busy(label, **k):
        raise host_lease.HostLeaseBusy("busy")
    monkeypatch.setattr(host_lease, "_acquire", busy)
    with pytest.raises(host_lease.HostLeaseBusy):
        host_lease.acquire("a", wait=False)
    assert cls() == IDLE


# ------------------------------------------------------------------------------------------------ children
def test_children_take_the_class_of_an_idle_parent(cls, monkeypatch):
    monkeypatch.setattr(console_child, "has_console", lambda: True)
    assert console_child.child_kwargs() == {"creationflags": IDLE}
    console_child.set_own_class(0x20)
    assert console_child.child_kwargs() == {"creationflags": BELOW}


@pytest.mark.parametrize("argv,want", [(["git", "-C", "x", "fetch", "origin"], BELOW), (["git", "-c", "a=b", "worktree", "add"], BELOW),
                                       (["git", "status"], IDLE), (["git", "-C", "fetch", "log"], IDLE)])
def test_git_that_locks_the_shared_repo_is_not_idle(cls, monkeypatch, argv, want):
    monkeypatch.setattr(console_child, "has_console", lambda: True)
    assert console_child.run_console(lambda a, **k: k["creationflags"], argv) == want


def test_one_git_call_is_one_git_process(tmp_path, monkeypatch):
    """<git>/cmd/git.exe only starts <git>/mingw64/bin/git.exe: run_console starts the real one."""
    for rel in ("cmd", "mingw64/bin"):
        (tmp_path / rel).mkdir(parents=True)
        (tmp_path / rel / "git.exe").write_bytes(b"x")
    monkeypatch.setenv("PATH", str(tmp_path / "cmd"))
    seen = console_child.run_console(lambda a, **k: (a, k.get("executable")), ["git", "status"])
    assert seen == (["git", "status"], (tmp_path / "mingw64/bin/git.exe").as_posix())
    (tmp_path / "mingw64/bin/git.exe").unlink()
    console_child._GIT_EXE.clear()
    assert console_child.run_console(lambda a, **k: k.get("executable"), ["git", "status"]) is None
    assert console_child.run_console(lambda a, **k: k.get("executable"), ["python", "x"]) is None
    console_child._GIT_EXE.clear()


# ------------------------------------------------------------------------------------------------ slots of its own, lifts
def test_a_merge_lint_never_queues_behind_lane_lints(tmp_path, monkeypatch):
    import lint_slots
    lane = lint_slots.LintSlots(directory=str(tmp_path), n=1)
    held = lane.acquire()
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    t0 = time.monotonic()
    mine = lint_slots.LintSlots(directory=str(tmp_path), n=1).acquire(wait_s=5)
    assert time.monotonic() - t0 < 3
    monkeypatch.delenv("MC2_BOX_MERGE")
    assert lane.try_acquire() is None, "the merge took a lane slot"
    held.close()
    again = lane.try_acquire()
    assert again is not None, "the merge's slot counts against the lanes"
    again.close()
    mine.close()


def test_a_merge_build_lifts_the_warm_build_that_holds_its_tree(tmp_path, monkeypatch):
    import ninja_build
    from smoke_lib import lane_pin
    monkeypatch.setenv("MC2_NO_CPU_PIN", "1")
    lifted = []
    monkeypatch.setattr(lane_pin, "lift", lambda pid: lifted.append(pid) or 1)
    ninja_build.lift_for_merge("pid 4242 since 01:00")
    assert lifted == []
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    ninja_build.lift_for_merge("unknown")
    ninja_build.lift_for_merge("pid 4242 since 01:00")
    assert lifted == [4242]


def test_a_waiter_gets_the_lock_an_idle_process_held(tmp_path):
    """End to end with a real idle child: it leaves idle for exactly as long as it holds the build queue lock."""
    code = ("import sys;sys.path[:0]=[sys.argv[1]];import build_tokens as b,console_child as c;"
            "print(c.own_class());\nwith b._queue_lock(sys.argv[2]): print(c.own_class(),flush=True);input()\nprint(c.own_class(),flush=True)")
    p = subprocess.Popen([sys.executable, "-B", "-c", code, str(ROOT / "scripts"), str(tmp_path)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         text=True, **console_child.child_kwargs(redirected=True, creationflags=IDLE))
    try:
        assert [p.stdout.readline().strip(), p.stdout.readline().strip()] == [str(IDLE), str(BELOW)]
        assert console_child.holds_priority(p.pid)
        got = threading.Event()

        def wait():
            import build_tokens
            with build_tokens._queue_lock(tmp_path):
                got.set()
        t = threading.Thread(target=wait)
        t.start()
        out, _ = p.communicate("\n", timeout=60)
        t.join(30)
        assert got.is_set() and out.strip() == str(IDLE)
    finally:
        p.kill()
