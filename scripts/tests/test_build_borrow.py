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

COUNTER = "import sys,time\nwhile True:\n    open(sys.argv[1],'a').write('.')\n    time.sleep(0.02)\n"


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
    first = out.stat().st_size   # it only grows: a rewritten file can be caught empty twice and look still
    time.sleep(0.4)
    return out.stat().st_size != first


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


def test_a_dead_borrower_leaves_no_place_taken_and_no_ninja(pool, ninja, tmp_path):
    proc, runs = ninja
    own = lane(pool, 12)
    code = ("import os,sys,psutil\nsys.path.insert(0,sys.argv[1])\nimport build_tokens,build_borrow\n"
            "t=build_tokens.acquire(6,total=24,directory=sys.argv[2],borrow=lambda:True)\nassert t.borrowed==6\n"
            "k=build_borrow.Keeper(t,poll_s=30,ninjas=lambda:[psutil.Process(int(sys.argv[3]))])\nk._pause()\nos._exit(1)\n")
    subprocess.run([sys.executable, "-c", code, os.path.join(os.path.dirname(__file__), ".."), pool, str(proc.pid)], timeout=60,
                   env=dict(os.environ), **console_child.child_kwargs(redirected=True))
    assert not runs() and len(tmp_notes(pool)) == 1
    assert json.loads((tmp_path / "tok" / tmp_notes(pool)[0]).read_text())["ninjas"][0][0] == proc.pid
    assert build_borrow.end_orphans(pool) == 1
    proc.wait(20)   # it is ended, not resumed: nobody holds its tree lock or its places
    assert not runs() and not tmp_notes(pool)
    both = [lane(pool), lane(pool)]
    assert [t.borrowed for t in both] == [6, 6]   # its places are free again
    for t in (own, *both):
        t.close()


def test_only_the_process_the_note_names_is_ended(pool, ninja):
    """Windows hands out a process number again: number and start time must both match, for the builder and for its ninja."""
    proc, runs = ninja
    os.makedirs(pool, exist_ok=True)
    note, me = os.path.join(pool, "paused-1.json"), psutil.Process()

    def orphans(owner, ninjas):
        with open(note, "w", encoding="utf-8") as f:
            json.dump({"owner": owner, "ninjas": ninjas}, f)
        return build_borrow.end_orphans(pool)
    mine, gone = [me.pid, me.create_time()], [me.pid, me.create_time() - 100]
    assert orphans(gone, [[proc.pid, proc.create_time() - 100]]) == 0 and runs()     # another program has the number now
    assert orphans(gone, [[proc.pid, proc.create_time() + 0.5]]) == 0 and runs()
    assert orphans(mine, [[proc.pid, proc.create_time()]]) == 0 and runs()           # its builder lives
    assert orphans(gone, [[proc.pid, proc.create_time()]]) == 1
    proc.wait(20)


def test_an_orphans_steps_end_with_it(pool, tmp_path):
    out = tmp_path / "step"
    code = ("import subprocess,sys\np=subprocess.Popen([sys.executable,'-c',sys.argv[2],sys.argv[1]],creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))\n"
            "p.wait()\n")
    top = subprocess.Popen([sys.executable, "-c", code, str(out), COUNTER], **console_child.child_kwargs(redirected=True))
    try:
        until(lambda: out.exists() and out.read_text())
        p, me = psutil.Process(top.pid), psutil.Process()
        steps = p.children(recursive=True)
        os.makedirs(pool, exist_ok=True)
        with open(os.path.join(pool, "paused-1.json"), "w", encoding="utf-8") as f:
            json.dump({"owner": [me.pid, 1.0], "ninjas": [[p.pid, p.create_time()]]}, f)
        assert steps and build_borrow.end_orphans(pool) == 1
        assert not psutil.wait_procs(steps, timeout=20)[1]
    finally:
        top.kill()
        top.wait()


@pytest.mark.parametrize("server", ["sccache.exe", "mspdbsrv.exe", "some-new-helper.exe"])
def test_a_server_that_a_step_started_survives_the_end_of_its_build(pool, tmp_path, monkeypatch, server):
    """Owner 12-23: only the crashed build's own programs end. The servers serve every build; what they started is not the build's either."""
    spawn = "import subprocess,sys\np=subprocess.Popen([sys.executable,*sys.argv[1:]],creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))\np.wait()\n"
    out = tmp_path / "work"
    # ninja -> step -> server -> its worker (which counts)
    top = subprocess.Popen([sys.executable, "-c", spawn, "-c", spawn, "-c", spawn, "-c", COUNTER, str(out)], **console_child.child_kwargs(redirected=True))
    p, chain = psutil.Process(top.pid), []
    try:
        until(lambda: out.exists() and out.read_text())
        chain = p.children(recursive=True)
        step, helper, worker = chain[-3:]   # a venv's python.exe may add a process in front
        real = build_borrow._name
        monkeypatch.setattr(build_borrow, "_name", lambda q: server if q.pid == helper.pid else real(q))
        os.makedirs(pool, exist_ok=True)
        with open(os.path.join(pool, "paused-1.json"), "w", encoding="utf-8") as f:
            json.dump({"owner": [os.getpid(), 1.0], "ninjas": [[p.pid, p.create_time()]]}, f)
        assert build_borrow.end_orphans(pool) == 1
        assert not psutil.wait_procs([p, step], timeout=20)[1]
        assert helper.is_running() and worker.is_running() and moves(out)
    finally:
        for q in (*chain, top):
            try:
                q.kill()
            except psutil.NoSuchProcess:
                pass
        top.wait()


def test_a_live_borrowers_ninja_stays_paused(pool, ninja, monkeypatch):
    proc, runs = ninja
    own, lent = lane(pool, 12), lane(pool)
    keeper = build_borrow.Keeper(lent, poll_s=0.02, free=lambda: True, ninjas=lambda: [proc], say=lambda _: None)
    m = merge(pool, monkeypatch)
    until(lambda: keeper.stopped and tmp_notes(pool))
    assert build_borrow.end_orphans(pool) == 0 and not runs() and proc.is_running()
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


def test_a_queued_second_merge_build_gets_the_freed_lane_places_before_a_borrower(pool, monkeypatch):
    """Self-review of 4b0e80b271: a merge runs builds side by side; the second needs 8 places, and a borrower that takes the first 6 keeps it out."""
    lanes, lent = [lane(pool), lane(pool)], lane(pool)
    first = merge(pool, monkeypatch, 24)
    assert (lent.borrowed, len(first)) == (6, 12)
    got, looks, go_on = [], threading.Event(), threading.Event()

    def nap(_):
        looks.set()
        go_on.wait(20)
    with monkeypatch.context() as m:
        m.setenv("MC2_BOX_MERGE", "1")
        second = threading.Thread(target=lambda: got.append(build_tokens.acquire(24, total=24, directory=pool, timeout_s=20, sleep=nap)))
        second.start()
        assert looks.wait(20)   # it is in the queue and has read its environment
    for t in lanes:
        t.close()
        assert lent.settle() == "merge" and lent.borrowed == 6
    go_on.set()
    second.join(30)
    assert len(got[0].handles) == 12
    first.close()
    got[0].close()
    assert lent.settle() == "own"
    lent.close()


def test_a_waiting_lane_or_warm_build_does_not_keep_a_borrower_out(pool):
    """They stand behind it: only the head of the queue borrows."""
    own, lent = lane(pool, 12), lane(pool)
    tickets = [build_tokens._new_ticket(pool, build_tokens._base_record(state="waiter", requested=6, owner=False, warm=w))[1] for w in (False, True)]
    own.close()
    assert lent.settle() == "own"
    for t in (lent, *tickets):
        t.close()


@pytest.fixture
def held_deps(pool, tmp_path, monkeypatch):
    """A dead builder's paused ninja that still has <tree>/.ninja_deps open, which Windows then does not let anyone delete."""
    deps = tmp_path / ".ninja_deps"
    monkeypatch.setenv("MC2_BUILD_TOKEN_DIR", pool)
    p = subprocess.Popen([sys.executable, "-c", "import sys\nf=open(sys.argv[1],'w')\nprint(1,flush=True)\nsys.stdin.read()", str(deps)],
                         **console_child.child_kwargs(stdin=subprocess.PIPE, stdout=subprocess.PIPE))
    p.stdout.readline()
    ninja = psutil.Process(p.pid)
    ninja.suspend()
    os.makedirs(pool, exist_ok=True)
    with open(os.path.join(pool, "paused-1.json"), "w", encoding="utf-8") as f:
        json.dump({"owner": [os.getpid(), 1.0], "ninjas": [[p.pid, ninja.create_time()]]}, f)
    yield deps
    p.kill()
    p.communicate()


@pytest.mark.parametrize("entry", ["build", "warm"])
def test_a_paused_orphan_is_gone_before_the_next_build_touches_the_tree(held_deps, tmp_path, monkeypatch, entry):
    """Self-review of 3b898f8528: it was ended only just before ninja; reconfiguring removes .ninja_deps earlier and failed at every retry."""
    import ninja_build
    real = ninja_build.TreeLock
    monkeypatch.setenv("MC2_BUILD_TOKENS", "0")
    monkeypatch.setattr(ninja_build, "TreeLock", lambda root, tree: real(str(tmp_path), "tree"))
    monkeypatch.setattr(ninja_build, "warm_should_yield", lambda start=False: False)

    class Touched(Exception):
        pass

    def touch(root, tree):
        os.remove(held_deps)
        raise Touched
    monkeypatch.setattr(ninja_build, "ensure_tree", touch)
    monkeypatch.setattr(sys, "argv", [ninja_build.__file__, "mc2_tests", "-j1"])
    with pytest.raises(Touched):
        ninja_build.main() if entry == "build" else ninja_build._warm_locked(str(tmp_path), [], "tree", None)


def test_a_queued_owner_build_gets_a_freed_lane_place_before_a_borrower(pool):
    """Self-review of 28369b110a: the Keeper looks every second, the queue every two, so the borrower took the places the owner stood in line for."""
    a, b, lent = lane(pool), lane(pool), lane(pool)
    assert (a.borrowed, b.borrowed, lent.borrowed) == (0, 0, 6)
    got, looks, go_on = [], threading.Event(), threading.Event()

    def nap(_):
        looks.set()
        go_on.wait(20)
    owner = threading.Thread(target=lambda: got.append(build_tokens.acquire(6, total=24, directory=pool, owner=True, timeout_s=20, sleep=nap)))
    owner.start()
    assert looks.wait(20)
    a.close()   # a lane place comes free while the owner's build sleeps between two looks
    assert lent.settle() == "lent" and lent.borrowed == 6
    go_on.set()
    owner.join(30)
    assert len(got[0].handles) == 6
    b.close()
    assert lent.settle() == "own"   # nobody of the owner's waits now
    for t in (lent, *got):
        t.close()
