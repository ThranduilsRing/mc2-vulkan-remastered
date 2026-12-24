import os
import sys
import multiprocessing
import subprocess
import time

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import build_tokens  # noqa: E402
import console_child  # noqa: E402


def test_pool_size_reads_build_pool_file(tmp_path, monkeypatch):
    f = tmp_path / "BUILD_POOL"
    f.write_text("12\n")
    assert build_tokens.pool_size(str(f)) == 12
    # the env override names the pool file; JOBS (per-agent -j) never sizes the pool
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(f))
    assert build_tokens.pool_size() == 12
    monkeypatch.delenv("MC2_BUILD_POOL_FILE")
    # missing or garbage file: cpu_count - 4, at least 1
    g = tmp_path / "bad"
    g.write_text("zero\n")
    want = min(max(1, (os.cpu_count() or 8) - 4), build_tokens.compile_cpu_count())
    assert build_tokens.pool_size(str(tmp_path / "missing")) == want
    assert build_tokens.pool_size(str(g)) == want


def test_tokens_are_shared_and_released(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(tmp_path / "missing"))
    d = str(tmp_path)
    a = build_tokens.acquire(3, total=4, directory=d)
    assert len(a) == 3
    waits = []
    b = build_tokens.acquire(3, total=4, directory=d, timeout_s=0.05, poll_s=0.01, on_wait=waits.append)
    assert len(b) == 0 and waits == [4]  # one free slot cannot meet the per-build floor
    assert len(build_tokens.status(d, total=4)["waiters"]) == 0  # timed-out ticket is reclaimed
    a.close()
    d2 = build_tokens.acquire(4, total=4, directory=d)
    assert len(d2) == 4
    d2.close()
    # A wide request runs at the floor once it has waited its full-width allowance (here none).
    with build_tokens.acquire(3, total=6, directory=d):
        with build_tokens.acquire(6, total=6, directory=d, full_wait_s=0) as partial:
            assert len(partial) == 3


def test_a_queued_request_is_announced_even_when_its_deadline_passes_before_the_first_look(tmp_path):
    """merge-1222-050239: on a busy PC 0.05 s were over before the first deadline check, so on_wait never ran and the merge went red."""
    d = str(tmp_path)
    now = [0.0]

    def clock():   # every look at the clock is 10 s later: the deadline is past at the first check
        now[0] += 10.0
        return now[0]

    waits = []
    with build_tokens.acquire(3, total=4, directory=d):
        late = build_tokens.acquire(3, total=4, directory=d, timeout_s=0.05, on_wait=waits.append, clock=clock,
                                    sleep=lambda _: pytest.fail("a request past its deadline must not sleep"))
    assert len(late) == 0 and waits == [4]


def test_ninja_pool_keeps_one_ticket_and_requested_width(monkeypatch):
    import ninja_build

    seen, calls = {}, []

    def acquire(want, **kwargs):
        seen.update(kwargs)
        calls.append(want)
        return build_tokens.Tokens([object()] * 3, 125, 6)

    monkeypatch.setattr(build_tokens, "acquire", acquire)
    argv, tokens = ninja_build.pool_jobs(["mc2", "-j1"])
    assert seen.get("timeout_s") is None and calls == [1]
    assert argv == ["mc2", "-j1"] and len(tokens) == 3
    tokens.handles = []


@pytest.mark.parametrize("config,floor", [("12\n", 3), ("12 4\n", 4), ("12 bad\n", 3)])
def test_floor_is_the_least_a_wide_build_accepts_after_the_full_width_wait(tmp_path, monkeypatch, config, floor):
    config_file = tmp_path / "BUILD_POOL"
    config_file.write_text(config)
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(config_file))
    assert build_tokens.pool_size() == 12
    with build_tokens.acquire(3, total=6, directory=str(tmp_path)):   # three tokens stay free
        wide = build_tokens.acquire(6, total=6, directory=str(tmp_path), timeout_s=0, poll_s=0.01, full_wait_s=0)
        try:
            assert len(wide) == (3 if floor == 3 else 0)
        finally:
            wide.close()


def test_small_requests_reserve_only_their_width(tmp_path):
    d = str(tmp_path)
    with build_tokens.acquire(1, total=6, directory=d) as one, build_tokens.acquire(2, total=6, directory=d) as two:
        assert (len(one), len(two)) == (1, 2)
    with build_tokens.acquire(1, total=2, directory=d) as small:   # a tiny pool stays usable
        assert len(small) == 1


def test_j2_is_admitted_when_two_tokens_are_free(tmp_path):
    d = str(tmp_path)
    with build_tokens.acquire(10, total=12, directory=d):
        with build_tokens.acquire(2, total=12, directory=d, timeout_s=0, poll_s=0.01) as j2:
            assert len(j2) == 2


def test_edge_count_never_caps_width_below_request(tmp_path):
    d = str(tmp_path)
    with build_tokens.acquire(8, total=12, directory=d, edges=2) as small:   # undercounted dry-run must not shrink -j
        assert len(small) == 8
    with build_tokens.acquire(8, total=12, directory=d, edges=0) as noop:
        assert len(noop) == 1


def test_full_width_wait_then_partial_start(tmp_path):
    d = str(tmp_path)
    with build_tokens.acquire(3, total=6, directory=d):
        patient = build_tokens.acquire(6, total=6, directory=d, timeout_s=0.2, poll_s=0.02, full_wait_s=60)
        assert len(patient) == 0   # still inside its full-width allowance
        waited = build_tokens.acquire(6, total=6, directory=d, timeout_s=60, poll_s=0.02, full_wait_s=0.1)
        try:
            assert len(waited) == 3   # allowance over: start with what is free
        finally:
            waited.close()


def _background(directory, want, out, **kw):
    import threading
    started = threading.Event()
    thread = threading.Thread(target=lambda: out.append(build_tokens.acquire(
        want, total=6, directory=directory, poll_s=0.02, on_wait=lambda _: started.set(), **kw)))
    thread.start()
    assert started.wait(30)
    return thread


def test_backfill_passes_a_blocked_head_however_old_it_is(tmp_path):
    d = str(tmp_path)
    blocker = build_tokens.acquire(4, total=6, directory=d)
    head = []
    thread = _background(d, 6, head, full_wait_s=600)   # the head needs everything and will not settle for less yet
    try:
        with build_tokens.acquire(2, total=6, directory=d, timeout_s=50, poll_s=0.02) as small:
            assert len(small) == 2   # backfilled behind the blocked head
        with build_tokens.acquire(2, total=6, directory=d, timeout_s=50, poll_s=0.02, backfill_age_s=0) as late:
            assert len(late) == 2   # 12-23 18:18: a head that cannot start held up everybody behind it
    finally:
        blocker.close()
        thread.join(30)
    assert len(head[0]) == 6
    head[0].close()


def test_lanes_pass_a_head_that_has_no_room_beside_the_merge_reserve(tmp_path, monkeypatch):
    """12-23 18:18, pool `24 8 12`: the head wanted 8, 6 of the lanes' 12 were free and the 12 of the merge. Those 12 made the head look able to start."""
    pool = tmp_path / "pool"
    pool.write_text("24 8 12", encoding="utf-8")
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(pool))
    monkeypatch.delenv("MC2_BOX_MERGE", raising=False)
    d = str(tmp_path / "t")
    now = dict(total=24, directory=d, poll_s=0)
    with build_tokens.acquire(6, **now):
        with build_tokens._queue_lock(d):
            _, head = build_tokens._new_ticket(d, build_tokens._base_record(state="waiter", requested=8, owner=False, edges=400, tree="big",
                                                                          created=time.time() - build_tokens.BACKFILL_AGE_S - 60))
        with head, build_tokens.acquire(4, timeout_s=0, **now) as behind:
            assert len(behind) == 4


def test_an_old_head_starts_with_less_than_the_floor(tmp_path):
    d = str(tmp_path)
    with build_tokens.acquire(4, total=6, directory=d):
        look = dict(total=6, directory=d, timeout_s=0, poll_s=0, full_wait_s=0, minimum=4)
        assert len(build_tokens.acquire(6, **look)) == 0
        with build_tokens.acquire(6, backfill_age_s=0, **look) as aged:
            assert len(aged) == build_tokens.AGED_FLOOR == 2


def test_warm_waiters_queue_behind_foreground_and_never_backfill(tmp_path, monkeypatch):
    live = [(tmp_path / "ticket-1", dict(state="waiter", warm=True)),
            (tmp_path / "ticket-2", dict(state="waiter", warm=False)),
            (tmp_path / "ticket-3", dict(state="waiter", warm=False, owner=True)),
            (tmp_path / "ticket-4", dict(state="demand"))]
    order = [p.name for p, _ in build_tokens._ordered_waiters(live)]
    assert order == ["ticket-3", "ticket-2", "ticket-1"]
    d = str(tmp_path)
    blocker = build_tokens.acquire(4, total=6, directory=d)
    head = []
    thread = _background(d, 6, head, full_wait_s=60)
    try:
        monkeypatch.setenv("_MC2_WARM_BUILD", "1")
        warm = build_tokens.acquire(2, total=6, directory=d, timeout_s=0.3, poll_s=0.02)
        assert len(warm) == 0   # 2 tokens were free, but a warm build never backfills past a foreground head
    finally:
        monkeypatch.delenv("_MC2_WARM_BUILD")
        blocker.close()
        thread.join(30)
    head[0].close()


def test_demand_ticket_is_visible_but_takes_no_tokens(tmp_path):
    d = str(tmp_path)
    with build_tokens.register_demand(d, tree="T"):
        snap = build_tokens.status(d, total=6)
        assert [r["tree"] for r in snap["demand"]] == ["T"] and not snap["holders"] and not snap["waiters"]
        with build_tokens.acquire(6, total=6, directory=d) as all_six:   # demand never blocks the pool
            assert len(all_six) == 6
    assert not build_tokens.status(d, total=6)["demand"]


OLD_KEYS = {"pid", "worktree", "requested", "created", "state", "owner", "warm"}


def test_old_and_new_clients_share_one_pool(tmp_path):
    """A pre-rollout client writes tickets with only the original keys; a new client must read them, and its own tickets must carry every
    original key so an old client reads them too (additive keys only)."""
    d = str(tmp_path)
    old_record = {"pid": 4242, "worktree": "A:/old", "requested": 3, "created": time.time() - 1000, "state": "waiter", "owner": False,
                  "warm": False}
    with build_tokens._queue_lock(d):
        _, old_ticket = build_tokens._new_ticket(d, old_record)   # byte-compatible with the old writer: lock, seek(1), JSON
    try:
        snap = build_tokens.status(d, total=6)
        assert [w["pid"] for w in snap["waiters"]] == [4242]
        held = build_tokens._take(d, 6, 4)   # an old-format holder's four slot locks
        # the old head wants 3, only 2 are free and it is old: a new client passes it
        with build_tokens.acquire(2, total=6, directory=d, timeout_s=0.2, poll_s=0.02) as passed:
            assert len(passed) == 2
    finally:
        old_ticket.close()
    with build_tokens.acquire(2, total=6, directory=d, timeout_s=2, poll_s=0.02) as mine:
        assert len(mine) == 2   # the four slots the old client holds are not taken twice
        with build_tokens._queue_lock(d):
            raw = [rec for _, rec in build_tokens._live_tickets(d)]
        assert raw and all(OLD_KEYS <= set(r) for r in raw)
        assert {"tokens", "admitted"} <= set(raw[0])
    for fh in held:
        fh.close()


def test_malformed_cpu_split_is_a_clear_error_not_a_traceback(tmp_path, monkeypatch):
    (tmp_path / "CPU_SPLIT").write_text("compile=zzz\n")
    monkeypatch.setattr(build_tokens, "OPS", str(tmp_path))
    with pytest.raises(SystemExit) as exc:
        build_tokens.compile_cpu_count()
    assert "CPU_SPLIT" in str(exc.value) and "malformed" in str(exc.value)


def test_pooled_command_sizes_by_edges_and_skips_noops(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_BUILD_TOKEN_DIR", str(tmp_path))
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(tmp_path / "missing"))
    monkeypatch.delenv("MC2_BUILD_TOKENS", raising=False)
    monkeypatch.delenv(build_tokens.GRANT_ENV, raising=False)
    cmd = ["cmake", "--build", "tree", "--config", "R", "--target", "t", "--parallel", "6"]
    monkeypatch.setattr(build_tokens, "count_edges", lambda tree, targets=(): 2)
    with build_tokens.pooled_command(cmd) as small:
        assert small[small.index("--parallel") + 1] == "6"
        assert len(build_tokens.status(str(tmp_path), total=6)["holders"]) == 1
    monkeypatch.setattr(build_tokens, "count_edges", lambda tree, targets=(): 0)
    with build_tokens.pooled_command(cmd) as noop:
        assert noop == cmd and not build_tokens.status(str(tmp_path), total=6)["holders"]
    monkeypatch.setattr(build_tokens, "count_edges", lambda tree, targets=(): None)
    with build_tokens.pooled_command(["ninja", "-C", "tree", "-j3", "x"]) as unknown:
        assert unknown[unknown.index("-C") + 2] == "-j3"
    with build_tokens.pooled_command(["cmake", "--build", "tree"]) as no_width:   # no width asked for (MSBuild tree): untouched
        assert no_width == ["cmake", "--build", "tree"]


def test_grant_gives_children_one_ticket(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_BUILD_TOKEN_DIR", str(tmp_path))
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(tmp_path / "missing"))
    monkeypatch.delenv("MC2_BUILD_TOKENS", raising=False)
    monkeypatch.delenv(build_tokens.GRANT_ENV, raising=False)
    with build_tokens.pooled_grant(3):
        assert os.environ[build_tokens.GRANT_ENV] == "3"
        for _ in range(3):   # six builds would be six tickets before; under a grant none queues again
            with build_tokens.pooled_command(["ninja", "-C", "t", "-j8"]) as capped:
                assert "-j3" in capped
        assert len(build_tokens.status(str(tmp_path), total=6)["holders"]) == 1
    assert build_tokens.GRANT_ENV not in os.environ


def test_branch_claim_and_reap(tmp_path, monkeypatch, capsys):
    wt = tmp_path / "wt"
    (wt / ".git").mkdir(parents=True)
    (wt / ".git" / "HEAD").write_text("ref: refs/heads/claude/some-lane\n")
    assert build_tokens._branch_of(wt) == "claude/some-lane"
    log = wt / "build64-ninja" / ".ninja_log"
    log.parent.mkdir()
    log.write_text("x")
    old = time.time() - 7200
    os.utime(log, (old, old))
    assert build_tokens._ninja_log_age(str(wt)) >= 7000
    held = {"pid": 1, "worktree": str(wt), "tokens": 3, "held_s": 7200, "claim": "", "ninja_log_age_s": 7200, "branch": "b"}
    live = dict(held, pid=2, claim="lane-x")
    fresh = dict(held, pid=3, ninja_log_age_s=10)
    unknown = dict(held, pid=4, claim=None)
    snap = {"holders": [held, live, fresh, unknown], "waiters": [], "demand": [], "pool_size": 6, "build_floor": 3}
    assert [r["pid"] for r in build_tokens.reap_candidates(snap, 1800)] == [1]   # no claim and stalled, nobody else
    monkeypatch.setattr(build_tokens, "lanes_status", lambda *a, **k: snap)
    assert build_tokens.main(["reap"]) == 0
    out = capsys.readouterr().out
    assert "dry-run" in out and "would run: taskkill /PID 1 /T /F" in out and "/PID 2" not in out
    monkeypatch.delenv("MC2_ORCHESTRATOR", raising=False)
    with pytest.raises(SystemExit):   # a lane worktree cannot ask for commands
        build_tokens.main(["reap", "--no-dry-run"])
    monkeypatch.setenv("MC2_ORCHESTRATOR", "1")
    assert build_tokens.main(["reap", "--no-dry-run"]) == 0
    assert "run: taskkill /PID 1" in capsys.readouterr().out


def test_status_lanes_columns(tmp_path, monkeypatch, capsys):
    monkeypatch.setenv("MC2_BUILD_TOKEN_DIR", str(tmp_path))
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(tmp_path / "none"))
    monkeypatch.setattr(build_tokens, "_claims", lambda: {})
    with build_tokens.acquire(2, total=6, directory=str(tmp_path)):
        assert build_tokens.main(["status", "--lanes"]) == 0
    out = capsys.readouterr().out
    assert "claim=NONE" in out and "branch=" in out and "ninja_log_age=" in out


def test_ninja_j_space_form_is_one_width():
    import ninja_build
    assert ninja_build.normalize_jobs(["-j", "4", "mc2"]) == ["-j4", "mc2"]
    assert ninja_build.normalize_jobs(["-j8", "-j", "x"]) == ["-j8", "-j", "x"]
    assert ninja_build.job_width(["-j4", "mc2"]) == (0, 4)


def test_warm_pool_waits_instead_of_skipping(monkeypatch):
    import ninja_build
    seen = {}

    def acquire(want, **kwargs):
        seen.update(kwargs)
        return build_tokens.Tokens([object()], 0, 6)

    monkeypatch.setenv("_MC2_WARM_BUILD", "1")
    monkeypatch.setattr(build_tokens, "acquire", acquire)
    _, tokens = ninja_build.pool_jobs(["-j2", "mc2"], edges=5, tree="T")
    assert seen["timeout_s"] >= 60 and seen["edges"] == 5 and callable(seen["sleep"])
    tokens.handles = []


def test_ninja_build_takes_tree_lock_before_tokens(tmp_path, monkeypatch):
    import ninja_build
    order = []

    class Lock:
        def __init__(self, *a): pass
        def acquire(self, wait): order.append("tree"); return True
        def close(self): pass
        def holder(self): return "?"

    monkeypatch.setattr(ninja_build, "TreeLock", Lock)
    monkeypatch.setattr(ninja_build, "pool_for_build", lambda *a: order.append("tokens") or (a[2], None))
    monkeypatch.setattr(ninja_build, "ensure_tree", lambda *a: None)
    monkeypatch.setattr(ninja_build, "pin_compile_cores", lambda *a: 0)
    monkeypatch.setattr(ninja_build, "build_warning", lambda *a: "")
    monkeypatch.setattr(ninja_build, "drop_oversize_pdb", lambda *a: False)
    monkeypatch.setattr(ninja_build, "tree_uses_cache", lambda *a: False)
    monkeypatch.setattr(ninja_build.deps_guard, "guard_before", lambda *a: None)
    monkeypatch.setattr(ninja_build.deps_guard, "refusal_after", lambda *a: None)
    monkeypatch.setattr(ninja_build, "prune_orphan_spv", lambda *a: [])
    monkeypatch.setattr(ninja_build, "ninja_outputs", lambda *a: set())
    monkeypatch.setattr(ninja_build, "under_vcvars", lambda *a, **k: 0)
    monkeypatch.setattr(build_tokens, "register_demand", lambda *a, **k: build_tokens._Demand(None))
    import provision_deps
    monkeypatch.setattr(provision_deps, "provision", lambda: None)
    monkeypatch.setattr(sys, "argv", ["ninja_build.py", "-j", "3", "mc2"])
    monkeypatch.delenv("MC2_BUILD_TOKENS", raising=False)
    with pytest.raises(SystemExit) as exc:
        ninja_build.main()
    assert exc.value.code == 0 and order == ["tree", "tokens"]


def _waiter(directory, index, waiting, admitted, release, results, owner):
    with build_tokens.acquire(3, total=3, directory=directory, poll_s=0.01,
                              on_wait=lambda _: waiting.set(), owner=owner):
        results.put(index)
        admitted.set()
        if not release.wait(120):
            raise RuntimeError("test did not release the admitted build")


@pytest.fixture
def queued_builds(tmp_path, monkeypatch, request):
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(tmp_path / "missing"))
    context = multiprocessing.get_context("spawn")
    blocker = build_tokens.acquire(3, total=3, directory=str(tmp_path))
    results = []
    children = []
    try:
        for index, owner in enumerate(getattr(request, "param", (False, False, False))):
            results.append(context.Queue())  # a killed writer must not strand another child's queue lock
            waiting, admitted, release = (context.Event() for _ in range(3))
            process = context.Process(target=_waiter, args=(str(tmp_path), index, waiting, admitted, release, results[index], owner))
            process.start()
            children.append((process, admitted, release))
            assert waiting.wait(60), f"waiter failed to register its ticket (exit={process.exitcode})"
        yield blocker, children, results
    finally:
        blocker.close()
        for process, _, release in children:
            # terminate() can strand Event's condition semaphore in a dead waiter.
            # Its token locks are already released; never signal its test event.
            if process.is_alive():
                release.set()
            process.join(5)
            if process.is_alive():
                process.terminate()
                process.join(5)
        for queue in results:
            queue.close()
            queue.join_thread()


def test_three_waiters_admitted_in_ticket_order(queued_builds):
    blocker, children, results = queued_builds
    blocker.close()
    for index, (process, admitted, release) in enumerate(children):
        assert admitted.wait(60)
        assert results[index].get(timeout=60) == index
        release.set()
        process.join(60)
        assert process.exitcode == 0


@pytest.mark.parametrize("queued_builds", [(False, True, True)], indirect=True)
def test_owners_jump_lane_waiters_in_fifo_order(queued_builds, tmp_path):
    blocker, children, results = queued_builds
    snapshot = build_tokens.status(str(tmp_path), total=3)
    assert [w["pid"] for w in snapshot["waiters"]] == [children[i][0].pid for i in (1, 2, 0)]
    assert not any(admitted.is_set() for _, admitted, _ in children)
    blocker.close()
    for index in (1, 2, 0):
        _, admitted, release = children[index]
        assert admitted.wait(60)
        assert results[index].get(timeout=60) == index
        release.set()


def test_owner_uses_at_most_six_tokens_from_the_shared_pool(tmp_path):
    with build_tokens.acquire(3, total=12, directory=tmp_path) as lane:
        with build_tokens.acquire(12, total=12, directory=tmp_path, owner=True) as owner:
            assert len(lane) == 3
            assert len(owner) == 6


def test_killed_waiter_is_skipped(queued_builds):
    blocker, children, results = queued_builds
    dead = children[0][0]
    dead.terminate()
    dead.join(60)
    assert not dead.is_alive()
    blocker.close()
    for index in (1, 2):
        process, admitted, release = children[index]
        assert admitted.wait(60)
        assert results[index].get(timeout=60) == index
        release.set()
        process.join(60)
        assert process.exitcode == 0


def test_killed_holder_releases_tokens_and_ticket(queued_builds):
    blocker, children, results = queued_builds
    blocker.close()
    process, admitted, _ = children[0]
    assert admitted.wait(60)
    assert results[0].get(timeout=60) == 0
    process.terminate()
    process.join(60)
    assert not process.is_alive()
    for index in (1, 2):
        process, admitted, release = children[index]
        assert admitted.wait(60)
        assert results[index].get(timeout=60) == index
        release.set()
        process.join(60)
        assert process.exitcode == 0


def test_status_lists_holder_and_ordered_waiters(queued_builds, tmp_path, monkeypatch):
    _, children, _ = queued_builds
    snapshot = build_tokens.status(str(tmp_path), total=3)
    assert snapshot["pool_size"] == 3
    assert [(h["pid"], h["worktree"], h["tokens"]) for h in snapshot["holders"]] == [(os.getpid(), os.getcwd(), 3)]
    assert snapshot["holders"][0]["held_s"] >= 0
    assert [w["pid"] for w in snapshot["waiters"]] == [p.pid for p, _, _ in children]
    assert all(w["waiting_s"] >= 0 and w["worktree"] == os.getcwd() for w in snapshot["waiters"])
    pool = tmp_path / "BUILD_POOL"
    pool.write_text("3\n")
    monkeypatch.setenv("MC2_BUILD_TOKEN_DIR", str(tmp_path))
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(pool))
    result = subprocess.run([sys.executable, build_tokens.__file__, "status"], capture_output=True, text=True,
                            timeout=60, **console_child.child_kwargs(redirected=True))
    assert result.returncode == 0, result.stderr
    assert "Pool: 3 tokens" in result.stdout
    assert f"Holder pid={os.getpid()} worktree={os.getcwd()} tokens=3 held for " in result.stdout
    for index, (process, _, _) in enumerate(children, 1):
        assert f"Waiter {index} pid={process.pid} worktree={os.getcwd()} requested=3 waiting for " in result.stdout


def test_elastic_lane_build_alone_bursts_to_half_pool_but_never_when_shared(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_ELASTIC_JOBS", raising=False)
    d = str(tmp_path)
    with build_tokens.acquire(4, total=12, directory=d, elastic=True) as alone:
        assert len(alone) == 6   # half the pool: the next lane still finds 6 free
        with build_tokens.acquire(4, total=12, directory=d, elastic=True, timeout_s=0, poll_s=0.01) as second:
            assert len(second) == 4   # not alone: no burst
    with build_tokens.acquire(4, total=12, directory=d) as plain:
        assert len(plain) == 4   # elastic is opt-in


def test_elastic_width_bounds(monkeypatch):
    monkeypatch.delenv("MC2_ELASTIC_JOBS", raising=False)
    assert build_tokens.elastic_width(12, 4) == 6
    assert build_tokens.elastic_width(12, 8) == 8            # never below the request
    assert build_tokens.elastic_width(12, 4, edges=5) == 5   # never more than the edges to run
    assert build_tokens.elastic_width(12, 4, edges=2) == 4
    monkeypatch.setenv("MC2_ELASTIC_JOBS", "0")
    assert build_tokens.elastic_width(12, 4) == 4
    monkeypatch.setenv("MC2_ELASTIC_JOBS", "9")
    assert build_tokens.elastic_width(12, 4) == 9


def test_elastic_never_applies_to_owner_or_warm(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_ELASTIC_JOBS", raising=False)
    d = str(tmp_path)
    with build_tokens.acquire(4, total=12, directory=d, elastic=True, owner=True) as owner:
        assert len(owner) == 4
    monkeypatch.setenv("_MC2_WARM_BUILD", "1")
    with build_tokens.acquire(4, total=12, directory=d, elastic=True) as warm:
        assert len(warm) == 4


def test_merge_window_builds_queue_ahead_of_lanes_behind_the_owner(monkeypatch):
    """merge_run sets MC2_BOX_MERGE=1 for its rows: a merge build (ninja, deploy_payload's tg_import_dump) queued 87 s behind lane builds
    (merge-1217-002757 deploy). It queues ahead of lane and warm builds, behind the owner; FIFO inside each class."""
    from pathlib import Path
    live = [(Path("ticket-1"), dict(state="waiter", warm=False)),
            (Path("ticket-2"), dict(state="waiter", warm=False, merge=True)),
            (Path("ticket-3"), dict(state="waiter", warm=False, owner=True)),
            (Path("ticket-4"), dict(state="waiter", warm=True))]
    assert [p.name for p, _ in build_tokens._ordered_waiters(live)] == ["ticket-3", "ticket-2", "ticket-1", "ticket-4"]
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    assert build_tokens._base_record()["merge"] is True
    monkeypatch.delenv("MC2_BOX_MERGE")
    assert build_tokens._base_record()["merge"] is False


def test_merge_reserve_caps_lane_builds_and_a_merge_starts_at_once(tmp_path, monkeypatch):
    """Core budget (owner 12-17 12:05): BUILD_POOL `total floor reserve`; lanes together never take the merge reserve, a lone lane bursts to
    half of the lane share, and a merge build starts at once with what is free instead of waiting 60 s for the whole pool (bench: -j28 waited 60 s)."""
    pool = tmp_path / "BUILD_POOL"
    pool.write_text("12 2 6\n")
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(pool))
    monkeypatch.delenv("MC2_BOX_MERGE", raising=False)
    monkeypatch.delenv("_MC2_WARM_BUILD", raising=False)
    d = str(tmp_path / "tok")
    assert build_tokens.merge_reserve(12) == 6
    with build_tokens.acquire(2, total=12, directory=d, elastic=True, edges=500) as alone:
        assert len(alone) == 3                                    # half of the 6-token lane share, not half the pool
        with build_tokens.acquire(3, total=12, directory=d, elastic=True, timeout_s=0, poll_s=0.01) as second:
            assert len(second) == 3                               # the lane share is now full
            with build_tokens.acquire(2, total=12, directory=d, timeout_s=0.05, poll_s=0.01) as third:
                assert len(third) == 0                            # six tokens are free, but they are the merge reserve
            monkeypatch.setenv("MC2_BOX_MERGE", "1")
            with build_tokens.acquire(12, total=12, directory=d, timeout_s=60,
                                      sleep=lambda _: pytest.fail("a merge build must start at the first look")) as merge:
                assert len(merge) == 6                            # at once, no full-width wait
    monkeypatch.delenv("MC2_BOX_MERGE")
    with build_tokens.acquire(12, total=12, directory=d, full_wait_s=0) as wide_lane:
        assert len(wide_lane) == 6                                # a lane's -j is clamped to the lane share


def test_a_merge_starts_at_once_also_when_its_places_are_fewer_than_the_floor_of_a_build(tmp_path, monkeypatch):
    """BUILD_POOL `24 8 6` (live since 12-22 11:44): with three lane builds of 6 at work a merge build got 0 places in 16 s."""
    pool = tmp_path / "BUILD_POOL"
    pool.write_text("24 8 6\n")
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(pool))
    for k in ("MC2_BOX_MERGE", "MC2_MERGE_PRIORITY", "_MC2_WARM_BUILD"):
        monkeypatch.delenv(k, raising=False)
    d = str(tmp_path / "tok")
    with build_tokens.acquire(18, total=24, directory=d, timeout_s=0, full_wait_s=0) as lanes:
        assert len(lanes) == 18
        monkeypatch.setenv("MC2_BOX_MERGE", "1")
        with build_tokens.acquire(24, total=24, directory=d, timeout_s=0.05, poll_s=0.01) as merge:
            assert len(merge) == 6


def test_the_check_of_main_builds_in_the_merges_places_while_no_window_runs(tmp_path, monkeypatch):
    """12-22 600861339: the check's unit tests stood 1202 s behind lanes that held their whole share; the merge's 12 places were free all the time."""
    from smoke_lib import lane_pin
    pool = tmp_path / "BUILD_POOL"
    pool.write_text("12 2 6\n")
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(pool))
    for k in ("MC2_BOX_MERGE", "MC2_MERGE_PRIORITY", "_MC2_WARM_BUILD"):
        monkeypatch.delenv(k, raising=False)
    monkeypatch.setattr(lane_pin, "window_live", lambda: window[0])
    window, d = [False], str(tmp_path / "tok")
    with build_tokens.acquire(6, total=12, directory=d, timeout_s=0, full_wait_s=0) as lanes:
        assert len(lanes) == 6
        monkeypatch.setenv("MC2_MERGE_PRIORITY", lane_pin.CHECK)
        with build_tokens.acquire(6, total=12, directory=d, timeout_s=0.05, poll_s=0.01) as check:
            assert len(check) == 6 and build_tokens.status(d, total=12)["holders"][-1]["merge"]
        window[0] = True                                          # beside a window the check is a lane again: the places are the window's
        with build_tokens.acquire(6, total=12, directory=d, timeout_s=0.05, poll_s=0.01) as check:
            assert len(check) == 0
        monkeypatch.setenv("MC2_MERGE_PRIORITY", "1")              # what a push to main and the deploy after a merge carry
        with build_tokens.acquire(6, total=12, directory=d, timeout_s=0.05, poll_s=0.01) as push:
            assert len(push) == 6


def test_merge_reserve_absent_keeps_the_old_pool(tmp_path, monkeypatch):
    pool = tmp_path / "BUILD_POOL"
    pool.write_text("28 8\n")
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(pool))
    assert build_tokens.merge_reserve(28) == 0
    pool.write_text("24 8 40\n")
    assert build_tokens.merge_reserve(24) == 23                   # never the whole pool


def test_live_core_budget_files_agree(monkeypatch):
    """The PC's CPU_SPLIT and BUILD_POOL: the pool equals the compile mask's CPUs, no compile CPU is a game core, cores 2-3 (CPUs 4-7) stay
    off the compile mask for a third game and the harness, and a merge has places of its own: at least a lane build's width, at most half the pool."""
    split, pool = "A:/Games/mc2-ops/CPU_SPLIT", "A:/Games/mc2-ops/BUILD_POOL"
    if not (os.path.isfile(split) and os.path.isfile(pool)):
        pytest.skip("not the PC")
    sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "tools"))
    from lint_slots import parse_cpu_split
    masks = parse_cpu_split(open(split, encoding="utf-8").read())
    if masks["compile"] & 0xF0:
        pytest.skip("live CPU_SPLIT predates the 12-17 core budget")
    total, floor, reserve = (int(x) for x in open(pool, encoding="utf-8").read().split()[:3])
    assert masks["compile"] & (masks["game0"] | masks["game1"]) == 0
    assert total == bin(masks["compile"]).count("1") and total // 4 <= reserve <= total // 2 and floor <= total // 2


def test_a_merge_boards_role_env_does_not_reach_the_tests():
    """merge_run runs the contracts board with MC2_BOX_MERGE=1; inherited, it put this module and test_box_enforce in merge mode
    (4 failures on every merge board 12-17, green alone). conftest scrubs the role variables: this module passes under them."""
    env = dict(os.environ, MC2_BOX_MERGE="1", _MC2_WARM_BUILD="1", MC2_ELASTIC_JOBS="3", MC2_POOL_GRANT="4")
    r = console_child.run_console(subprocess.run, [sys.executable, "-m", "pytest", "-q", "-p", "no:cacheprovider", __file__,
                                                   "-k", "elastic_lane_build_alone or old_and_new_clients"],
                                  env=env, capture_output=True, text=True, timeout=120)
    assert r.returncode == 0, r.stdout[-2000:] + r.stderr[-2000:]


def _old_head(directory):
    """A full pool of 6 and a wide lane build that has waited longer than BACKFILL_AGE_S for it: nobody passes it in the pool."""
    full = build_tokens.acquire(6, total=6, directory=directory)
    with build_tokens._queue_lock(directory):
        path, ticket = build_tokens._new_ticket(directory, build_tokens._base_record(state="waiter", requested=6, owner=False, edges=400, tree="big",
                                                                 created=time.time() - build_tokens.BACKFILL_AGE_S - 60))
    return full, path, ticket


def test_a_small_build_starts_in_an_express_place_while_an_old_head_blocks_the_pool(tmp_path):
    """12-23: builds of 9 edges waited 873 s and 709 s behind a head nobody may pass."""
    d = str(tmp_path)
    full, head, ticket = _old_head(d)
    small = dict(total=6, directory=d, timeout_s=0, poll_s=0)
    with ticket, full, build_tokens.acquire(6, edges=9, **small) as one:
        assert len(one) == build_tokens.EXPRESS_WIDTH and not one.handles
        assert len(build_tokens.acquire(6, edges=9, **small)) == 0, "the pool is full: one place's width above it is the most"
        assert len(build_tokens.acquire(6, edges=16, **small)) == 0 and len(build_tokens.acquire(6, edges=None, **small)) == 0 and len(build_tokens.acquire(6, edges=0, **small)) == 0
        snap = build_tokens.status(d, 6)
        assert [w["edges"] for w in snap["waiters"]] == [400] and [h.get("express") for h in snap["holders"]] == [None, 3]
        assert sum(h["tokens"] for h in snap["holders"]) == 6   # what an older client adds up
        one.close()
        with build_tokens.acquire(1, edges=1, **small) as tiny:
            assert len(tiny) == 1


def test_the_head_gets_its_whole_width_beside_an_express_build(tmp_path):
    d = str(tmp_path)
    full, _, ticket = _old_head(d)
    ticket.close()
    with build_tokens.acquire(6, total=6, directory=d, timeout_s=0, edges=9) as one:
        assert one.express
        full.close()
        with build_tokens.acquire(6, total=6, directory=d, timeout_s=0, edges=400) as big:
            assert len(big) == 6


def test_a_second_express_place_only_where_the_pool_has_that_width_unused(tmp_path, monkeypatch):
    pool = tmp_path / "BUILD_POOL"
    pool.write_text("12 3 6")
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(pool))
    d = str(tmp_path / "t")
    small = dict(total=12, directory=d, timeout_s=0, poll_s=0, edges=9)
    with build_tokens.acquire(6, total=12, directory=d) as lane, build_tokens.acquire(6, **small) as a, build_tokens.acquire(6, **small) as b:   # the merge's 6 places are unused
        assert (len(lane), len(a), len(b)) == (6, 3, 3) and a.express and b.express
        assert len(build_tokens.acquire(6, **small)) == 0
        monkeypatch.setenv("MC2_BOX_MERGE", "1")
        with build_tokens.acquire(12, total=12, directory=d, timeout_s=0) as merge:
            assert len(merge) == 6, "a merge build finds its places free"


def test_a_small_build_takes_tokens_when_it_can_and_a_warm_or_owner_build_no_express_place(tmp_path, monkeypatch):
    d = str(tmp_path)
    with build_tokens.acquire(4, total=6, directory=d, edges=9) as t:
        assert len(t) == 4 and not t.express
        assert len(build_tokens.acquire(6, total=6, directory=d, timeout_s=0, edges=9, owner=True)) == 0
        monkeypatch.setenv("_MC2_WARM_BUILD", "1")
        assert len(build_tokens.acquire(6, total=6, directory=d, timeout_s=0, edges=9)) == 0


def test_the_place_of_a_killed_express_build_is_free_again(tmp_path):
    d = str(tmp_path)
    full = build_tokens.acquire(6, total=6, directory=d)
    code = ("import sys; sys.path.insert(0, sys.argv[1]); import build_tokens; t = build_tokens.acquire(6, total=6, directory=sys.argv[2], edges=9, timeout_s=0); "
            "print(len(t), flush=True); sys.stdin.read()")
    p = subprocess.Popen([sys.executable, "-c", code, os.path.dirname(build_tokens.__file__), d], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                         **console_child.child_kwargs(redirected=True))
    assert p.stdout.readline().strip() == "3"
    assert len(build_tokens.acquire(6, total=6, directory=d, timeout_s=0, edges=9)) == 0
    p.kill()
    p.communicate()
    with full, build_tokens.acquire(6, total=6, directory=d, timeout_s=0, edges=9) as t:
        assert t.express
