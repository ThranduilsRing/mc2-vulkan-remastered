"""Lane builds borrow the merge reserve and give it back within one build step (12-22: the reserve stood empty 95 % of the day)."""
import json
import os
import subprocess
import sys
import threading
import time

import psutil
import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import build_borrow  # noqa: E402
import build_tokens  # noqa: E402
import console_child  # noqa: E402

COUNTER = "import sys,time\nn=0\nwhile True:\n    n+=1\n    open(sys.argv[1],'w').write(str(n))\n    time.sleep(0.02)\n"


@pytest.fixture
def pool(tmp_path, monkeypatch):
    f = tmp_path / "BUILD_POOL"
    f.write_text("24 8 12\n")
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(f))
    for k in ("MC2_BOX_MERGE", "MC2_MERGE_PRIORITY", "_MC2_WARM_BUILD", "MC2_BUILD_BORROW"):
        monkeypatch.delenv(k, raising=False)
    return str(tmp_path / "tok")


@pytest.fixture
def ninja(tmp_path):
    """A stand-in for ninja.exe: a process that counts while it runs."""
    out = tmp_path / "count"
    p = subprocess.Popen([sys.executable, "-c", COUNTER, str(out)], **console_child.child_kwargs(redirected=True))
    until(lambda: out.exists() and out.read_text())
    yield psutil.Process(p.pid), lambda: moves(out)
    p.kill()
    p.wait()


def until(check, seconds=20):
    end = time.monotonic() + seconds
    while not check():
        assert time.monotonic() < end, "did not happen"
        time.sleep(0.02)


def moves(out):
    first = out.read_text()
    time.sleep(0.4)
    return out.read_text() != first


def lane(d, want=6, free=lambda: True, wait=0.05):
    return build_tokens.acquire(want, total=24, directory=d, timeout_s=wait, poll_s=0.01, borrow=free)


def merge(d, monkeypatch, want=18):
    with monkeypatch.context() as m:
        m.setenv("MC2_BOX_MERGE", "1")
        return build_tokens.acquire(want, total=24, directory=d, timeout_s=0.05, poll_s=0.01)


def test_lanes_fill_the_reserve_but_never_more_than_the_pool(pool):
    held = [lane(pool) for _ in range(5)]
    assert [len(t) for t in held] == [6, 6, 6, 6, 0]
    assert [t.borrowed for t in held] == [0, 0, 6, 6, 0]
    held[0].close()   # a lane place: the borrowers count against the pool, so exactly one more build fits
    more = [lane(pool), lane(pool)]
    assert [len(t) for t in more] == [6, 0]
    for t in held + more:
        t.close()


def test_a_merge_starts_at_once_during_borrowed_builds_which_pause_and_go_on(pool, ninja, monkeypatch):
    proc, runs = ninja
    own, lent = lane(pool, 12), lane(pool)
    assert lent.borrowed == 6
    said = []
    keeper = build_borrow.Keeper(lent, poll_s=0.02, free=lambda: True, ninjas=lambda: [proc], say=said.append)
    assert runs()
    m = merge(pool, monkeypatch)
    assert len(m) == 12 and m.waited_s < 5   # all the places it can ever have beside the lanes
    until(lambda: keeper.stopped)
    assert not runs()
    assert len(lane(pool)) == 0   # nobody else borrows now
    m.close()
    until(lambda: not keeper.stopped)
    assert runs() and lent.borrowed == 6
    m = merge(pool, monkeypatch)
    until(lambda: keeper.stopped)
    own.close()   # the lane share has room: the build moves there though the merge goes on
    until(lambda: not lent.borrowed)
    until(lambda: not keeper.stopped)
    assert runs() and len(lent) == len(lent.handles) == 6
    keeper.close()
    m.close()
    lent.close()
    assert len(build_tokens._take(pool, 24, 24)) == 24
    assert any("paused" in s for s in said) and not list(tmp_notes(pool))


def tmp_notes(d):
    return [n for n in os.listdir(d) if n.startswith("paused-")]


def test_a_merge_of_an_older_checkout_finds_the_places_free(pool, monkeypatch):
    lanes, lent = lane(pool, 12), [lane(pool), lane(pool)]
    assert [t.borrowed for t in lent] == [6, 6]
    assert len(build_tokens._take(pool, 24, 24)) == 12   # what the older acquire() does under the queue lock
    for t in (lanes, *lent):
        t.close()


def test_an_owner_game_or_timing_run_stops_borrowing(pool, ninja):
    proc, runs = ninja
    game = [False]
    own, lent = lane(pool, 12), lane(pool)
    keeper = build_borrow.Keeper(lent, poll_s=0.02, free=lambda: not game[0], ninjas=lambda: [proc], say=lambda _: None)
    game[0] = True
    build_borrow.HOST_EVERY_S, before = 0.0, build_borrow.HOST_EVERY_S
    try:
        until(lambda: keeper.stopped)
        assert not runs() and len(own) == 12   # the 12 lane places go on
        assert len(lane(pool, free=lambda: not game[0])) == 0
        game[0] = False
        until(lambda: not keeper.stopped)
        assert runs()
    finally:
        build_borrow.HOST_EVERY_S = before
        keeper.close()
        lent.close()
        own.close()


def test_what_counts_as_a_game_or_a_timing_run(monkeypatch):
    from smoke_lib import host_lease
    monkeypatch.delenv("MC2_BUILD_BORROW", raising=False)
    monkeypatch.setattr(host_lease, "timing_reservation", lambda: None)
    monkeypatch.setattr(host_lease, "owner_engines", lambda: [])
    monkeypatch.setattr(host_lease, "_holder_alive", lambda rec: True)
    records = [(None, None), (None, {"label": "lane smoke"})]
    monkeypatch.setattr(host_lease, "_records", lambda: records)
    assert build_borrow.host_free()
    records.append((None, {"exclusive": True}))
    assert not build_borrow.host_free()
    records.pop()
    monkeypatch.setattr(host_lease, "owner_engines", lambda: [(7, "mc2.exe")])
    assert not build_borrow.host_free()

    def broken():
        raise OSError("no process list")
    monkeypatch.setattr(host_lease, "owner_engines", broken)
    assert not build_borrow.host_free()


def test_a_dead_borrower_leaves_no_place_taken_and_no_ninja_asleep(pool, ninja, tmp_path):
    proc, runs = ninja
    own = lane(pool, 12)
    code = ("import os,sys,psutil\nsys.path.insert(0,sys.argv[1])\nimport build_tokens,build_borrow\n"
            "t=build_tokens.acquire(6,total=24,directory=sys.argv[2],borrow=lambda:True)\nassert t.borrowed==6\n"
            "k=build_borrow.Keeper(t,poll_s=30,ninjas=lambda:[psutil.Process(int(sys.argv[3]))])\nk._pause()\nos._exit(1)\n")
    subprocess.run([sys.executable, "-c", code, os.path.join(os.path.dirname(__file__), ".."), pool, str(proc.pid)], timeout=60,
                   env=dict(os.environ), **console_child.child_kwargs(redirected=True))
    assert not runs() and len(tmp_notes(pool)) == 1
    assert json.loads((tmp_path / "tok" / tmp_notes(pool)[0]).read_text())["ninjas"][0][0] == proc.pid
    assert build_borrow.resume_orphans(pool) == 1
    assert runs() and not tmp_notes(pool)
    both = [lane(pool), lane(pool)]
    assert [t.borrowed for t in both] == [6, 6]   # its places are free again
    for t in (own, *both):
        t.close()


def test_a_live_borrowers_ninja_stays_paused(pool, ninja, monkeypatch):
    proc, runs = ninja
    own, lent = lane(pool, 12), lane(pool)
    keeper = build_borrow.Keeper(lent, poll_s=0.02, free=lambda: True, ninjas=lambda: [proc], say=lambda _: None)
    m = merge(pool, monkeypatch)
    until(lambda: keeper.stopped and tmp_notes(pool))
    assert build_borrow.resume_orphans(pool) == 0 and not runs()
    m.close()
    keeper.close()
    assert runs()
    lent.close()
    own.close()


def test_warm_owner_and_merge_builds_never_borrow(pool, monkeypatch):
    own = lane(pool, 12)
    asked = threading.Event()
    kw = dict(total=24, directory=pool, timeout_s=0.05, poll_s=0.01, borrow=lambda: asked.set() or True)
    assert len(build_tokens.acquire(6, owner=True, **kw)) == 0
    monkeypatch.setenv("_MC2_WARM_BUILD", "1")
    assert len(build_tokens.acquire(2, **kw)) == 0
    assert not asked.is_set()
    own.close()
