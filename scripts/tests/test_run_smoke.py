"""run_smoke: lane lock fails closed, one verdict for report and exit, --require-gate needs a fresh dump per mission."""
import ast
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import pytest  # noqa: E402
import run_smoke  # noqa: E402

SOURCE = Path(run_smoke.__file__).read_text(encoding="utf-8")


def _main_node():
    return next(n for n in ast.parse(SOURCE).body if isinstance(n, ast.FunctionDef) and n.name == "main")


def test_main_never_shadows_the_proc_module():
    """#54: an assignment to `proc` anywhere in main() makes proc.pid_alive an UnboundLocalError at the lock check."""
    assigned = [n.lineno for n in ast.walk(_main_node()) for t in getattr(n, "targets", [])
                if isinstance(t, ast.Name) and t.id == "proc"]
    assert assigned == []


def test_live_lock_holder_is_refused_and_stale_one_is_replaced(tmp_path):
    lock = tmp_path / "smoke.x.lock"
    lock.write_text("4242")
    assert run_smoke._acquire_lane_lock(lock, lambda pid: pid == 4242) == "4242"
    assert lock.read_text() == "4242"
    assert run_smoke._acquire_lane_lock(lock, lambda pid: False) is None
    assert lock.read_text() != "4242"
    lock.unlink()


def test_unknown_liveness_fails_closed_and_keeps_the_lock(tmp_path):
    lock = tmp_path / "smoke.y.lock"
    lock.write_text("4242")
    def broken(pid):
        raise RuntimeError("cannot tell")
    assert run_smoke._acquire_lane_lock(lock, broken) is not None
    assert lock.read_text() == "4242"
    lock.write_text("")
    assert run_smoke._acquire_lane_lock(lock, lambda pid: False) is not None
    assert lock.exists()


def test_late_checks_run_before_either_report_is_rendered():
    """#55: veg, order-liveness, require-gate and required-diag failures must be in run_failures before render_json."""
    calls = {}
    for n in ast.walk(_main_node()):
        if isinstance(n, ast.Call):
            name = n.func.attr if isinstance(n.func, ast.Attribute) else getattr(n.func, "id", "")
            calls.setdefault(name, []).append(n.lineno)
    assert "render_json" in calls and "_late_run_failures" in calls
    assert max(calls["_late_run_failures"]) < min(calls["render_markdown"]) < min(calls["render_json"])


def test_late_run_failures_cover_veg_order_gate_and_diag():
    out = run_smoke._late_run_failures(veg_active=True, veg_failures=["v"], order_active=True,
                                       order_failures=["o"], gate_failures=["g"], diag_failure="d")
    assert [s.split(":")[0] for s in out] == ["VEG-SMOKE-FLOOR", "ORDER-LIVENESS", "REQUIRE_GATE", "DIAG_STATE"]
    assert run_smoke._late_run_failures(veg_active=False, veg_failures=["v"], order_active=False,
                                        order_failures=["o"], gate_failures=[], diag_failure="") == []


def _dump(state_dir, frames, written_at, session="s1"):
    state_dir.mkdir(parents=True, exist_ok=True)
    (state_dir / "latest_render_state.json").write_text(json.dumps(
        {"session_id": session, "written_at_epoch": written_at, "frame_graph": {"frame_graph_dryrun": {"frames": frames}}}))


def test_require_gate_accepts_only_a_fresh_dump_with_a_counter(tmp_path):
    gate = ["MC2_FRAMEGRAPH_DRYRUN"]
    assert run_smoke._require_gate_failures(gate, tmp_path, 100.0)  # no dump at all
    _dump(tmp_path, 5, 50.0)  # previous run's positive counter
    assert any("stale" in f for f in run_smoke._require_gate_failures(gate, tmp_path, 100.0))
    _dump(tmp_path, 0, 150.0)
    assert any("counter" in f for f in run_smoke._require_gate_failures(gate, tmp_path, 100.0))
    _dump(tmp_path, 5, 150.0, session="")
    assert any("session_id" in f for f in run_smoke._require_gate_failures(gate, tmp_path, 100.0))
    _dump(tmp_path, 5, 150.0)
    assert run_smoke._require_gate_failures(gate, tmp_path, 100.0) == []


class _Smoke:
    """run_smoke.main() with a fake game: real leases in private files, the exit handlers run as at a process exit, LAUNCH-QUEUE-OFF in tmp_path."""

    def __init__(self, tmp_path, monkeypatch):
        import asset_parity
        from scripts.smoke_lib import deploy_lease, host_lease, preflight_cache
        self.tmp, self.patch, self.log = tmp_path, monkeypatch, []
        self.install = tmp_path / "seed" / "install"
        (self.install / "mods" / "m").mkdir(parents=True)
        (self.install / "mc2.exe").write_bytes(b"stub")
        (self.install / "options.cfg").write_text("ResolutionX = 854", encoding="utf-8")   # a missing one is written by the game itself
        self.ops = tmp_path / "ops"
        self.ops.mkdir()
        monkeypatch.setenv("MC2_OPS_DIR", str(self.ops))
        monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "card.json"))
        monkeypatch.setenv("MC2_QUIET_LEASE_PATH", str(tmp_path / "quiet.json"))
        monkeypatch.setenv("MC2_SMOKE_REQUIRE_FINGERPRINT", "0")
        monkeypatch.delenv("MC2_IN_GATE", raising=False)
        monkeypatch.delenv("MC2_HOST_LEASE_BATCH", raising=False)
        monkeypatch.setattr(host_lease, "_registered", False)
        monkeypatch.setattr(deploy_lease, "LEASE_REGISTRY_PATH", tmp_path / "folders.json")
        monkeypatch.setattr(run_smoke, "ARTIFACT_ROOT", tmp_path / "artifacts")
        monkeypatch.setattr(run_smoke, "_cockpit", None)
        monkeypatch.setattr(run_smoke, "_enum_mc2_processes", lambda: [])
        monkeypatch.setattr(run_smoke._exe_guard, "check_exe", lambda *a, **k: type("Ok", (), {"ok": True, "banner": lambda self: "stub exe"})())
        monkeypatch.setattr(asset_parity, "capture_drift", lambda install: None)
        monkeypatch.setattr(preflight_cache, "check_cache_hit", lambda *a: {})      # the two advisory scripts did run before
        monkeypatch.setattr(run_smoke, "gpu_routing_failure", lambda *a: None)
        self.leases, self.card = deploy_lease, host_lease
        real_check, real_take, self.on_check, self.on_queue, self.on_game = run_smoke._check_install, host_lease.acquire, None, None, None

        def check(args):
            self.log.append("check under the card" if host_lease.holds() else "check")
            if self.on_check:
                self.on_check()
            real_check(args)

        def acquire(label, **kw):
            self.log.append("queue" if not self.folders() else "queue WITH THE FOLDER LOCKED")
            if self.on_queue:
                self.on_queue()
            real_take(label, **kw)
        monkeypatch.setattr(run_smoke, "_check_install", check)
        monkeypatch.setattr(host_lease, "acquire", acquire)
        monkeypatch.setattr(run_smoke, "run_one", self._game)

    def _game(self, cfg):
        from scripts.smoke_lib.gates import Verdict
        from scripts.smoke_lib.logparse import LogSummary
        from scripts.smoke_lib.runner import RunResult
        assert self.card.holds()
        self.log.append(f"game {cfg.stem}")
        if self.on_game:
            self.on_game(cfg)
        now = run_smoke.time.time()
        return RunResult(summary=LogSummary(), verdict=Verdict(passed=True), exit_code=0, walltime_s=0.0, spawned_at=now, exited_at=now,
                         stdout_text="[RESOLUTION] Pre-window: 854x480 (from MC2_WIDTH/MC2_HEIGHT env)")

    def folders(self):
        return self.leases.held_by_pid(run_smoke.os.getpid())

    def run(self, *missions, off=None, instead=None):
        import atexit
        if off is not None:
            (self.ops / "LAUNCH-QUEUE-OFF").write_text(off, encoding="utf-8")
        handlers = []
        self.patch.setattr(atexit, "register", lambda f, *a, **k: handlers.append((f, a, k)))
        self.patch.setattr(sys, "argv", ["run_smoke", "--exe", str(self.install / "mc2.exe"), "--duration", "1",
                                         *(instead or (x for m in missions or ("mc2_01",) for x in ("--mission", m)))])
        try:
            with pytest.raises(SystemExit) as ended:
                run_smoke.main()
            return ended.value.code
        finally:
            for f, a, k in reversed(handlers):
                f(*a, **k)

    def report(self):
        return json.loads(next((self.tmp / "artifacts").glob("*/report.json")).read_text(encoding="utf-8"))

    def history(self):
        path = self.ops / "state" / "launch-history.jsonl"
        return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines()] if path.exists() else []

    def nothing_left(self):
        return (self.leases._read_registry() == {} and not self.card.holds() and not list((self.tmp / "artifacts").glob("smoke.*.lock"))
                and (self.card._read(self.card.lease_path().with_suffix(".queue.json")) or {}).get("tickets", []) == [])


@pytest.fixture()
def smoke(tmp_path, monkeypatch):
    return _Smoke(tmp_path, monkeypatch)


def test_every_mission_runs_with_its_own_install_locked(smoke):
    """12-21: mission 2 and later locked the PARENT of the install (A:/mc2-seed) and left the install open to a redeploy (merge-1221-042754)."""
    locked = []
    smoke.on_game = lambda cfg: locked.append((cfg.stem, smoke.folders()))
    assert smoke.run("mc2_01", "mc2_10") == 0
    install = str(smoke.install.resolve()).replace("\\", "/")
    assert locked == [("mc2_01", [install]), ("mc2_10", [install])]
    assert smoke.nothing_left()


def test_the_checks_run_before_the_card_and_never_twice_for_an_unchanged_install(smoke):
    assert smoke.run("mc2_01", "mc2_10") == 0
    assert smoke.log == ["check", "queue", "game mc2_01", "queue", "game mc2_10"]


@pytest.mark.parametrize("off", ["checks", ""])
def test_the_off_switch_restores_the_old_order(smoke, off):
    held = []
    from scripts.smoke_lib import report
    smoke.patch.setattr(report, "render_json", lambda *a, _real=report.render_json, **k: (held.append(smoke.card.holds()), _real(*a, **k))[1])
    smoke.on_game = lambda cfg: (smoke.install / "options.cfg").write_text("changed", encoding="utf-8")
    assert smoke.run(off=off) == 0                          # and no VOID: that is part of what is switched off
    assert smoke.log == ["queue", "check under the card", "game mc2_01"] and held == [True]


def test_another_word_in_the_off_file_leaves_the_checks_on(smoke):
    assert smoke.run(off="order, guard") == 0
    assert smoke.log[0] == "check"


@pytest.mark.parametrize("change", ["options.cfg", "mods/m/new.fit", "mc2.exe"])
def test_an_install_changed_while_waiting_is_checked_again_under_the_card(smoke, change):
    smoke.on_queue = lambda: (smoke.install / change).write_text("changed while it waited", encoding="utf-8")
    assert smoke.run() == 0
    assert smoke.log == ["check", "queue", "check under the card", "game mc2_01"]


def test_a_deploy_that_started_while_waiting_stops_the_run(smoke):
    from scripts import deploy_coherence_gate
    smoke.on_queue = lambda: deploy_coherence_gate.write_marker(smoke.install, "a deploy that never finished")
    assert smoke.run() == deploy_coherence_gate.EXIT_INCOHERENT
    assert smoke.log == ["check", "queue", "check under the card"] and smoke.nothing_left()
    assert [r["outcome"] for r in smoke.history()] == ["REFUSED"]


def _refuse():
    raise SystemExit(2)


def test_a_refused_install_never_joins_the_line(smoke):
    smoke.on_check = _refuse
    assert smoke.run() == 2
    assert smoke.log == ["check"] and smoke.nothing_left()
    row, = smoke.history()
    assert row["outcome"] == "REFUSED" and row["granted"] is None


def test_a_refusal_during_a_change_is_asked_again_under_the_card(smoke):
    """A deploy that is still writing makes a good install look bad for a moment: that must not fail a run that used to wait for it."""
    def half_deployed():
        if smoke.log == ["check"]:
            (smoke.install / "options.cfg").write_text("still deploying", encoding="utf-8")
            _refuse()
    smoke.on_check = half_deployed
    assert smoke.run() == 0
    assert smoke.log == ["check", "queue", "check under the card", "game mc2_01"]


def test_a_refusal_while_another_process_holds_the_install_is_asked_again(smoke):
    smoke.patch.setattr(smoke.leases, "held_by_other", lambda folder: True)
    smoke.on_check = lambda: _refuse() if smoke.log == ["check"] else None
    assert smoke.run() == 0
    assert smoke.log == ["check", "queue", "check under the card", "game mc2_01"]


@pytest.mark.parametrize("change", ["mc2.exe", ".deployed_manifest.csv", "options.cfg", "mods/m/new.fit"])
def test_an_install_changed_during_the_run_gives_no_verdict(smoke, change, capsys):
    import merge_gate
    smoke.on_game = lambda cfg: (smoke.install / change).write_text("changed under the game", encoding="utf-8")
    assert smoke.run("mc2_01", "mc2_10") == run_smoke.RC_VOID
    assert smoke.log == ["check", "queue", "game mc2_01"]   # the second mission would test another install
    rep = smoke.report()
    assert rep["outcome"] == "VOID" and rep["overall_result"] != "PASS" and change in rep["run_failures"][0]
    assert [r["outcome"] for r in smoke.history()] == ["VOID"] and smoke.nothing_left()
    assert merge_gate.infra_status(run_smoke.RC_VOID, capsys.readouterr().err).startswith("INFRA (8)")      # never a red against the branch


def test_an_install_changed_between_two_missions_gives_no_verdict(smoke):
    smoke.on_queue = lambda: "game mc2_01" in smoke.log and (smoke.install / "options.cfg").write_text("redeployed", encoding="utf-8")
    assert smoke.run("mc2_01", "mc2_10") == run_smoke.RC_VOID
    assert smoke.log == ["check", "queue", "game mc2_01", "queue"] and smoke.nothing_left()
    assert [r["outcome"] for r in smoke.history()] == ["VOID", "VOID"]


def test_what_a_run_writes_itself_is_no_change(smoke):
    def writes(cfg):
        for rel in ("cache/a.bin", "savegame/x.ims", "logs/l.txt", "debug_state/s.json", "crashes/c.txt", "mods/.modindex-cache", "mods/m/cache/b"):
            (smoke.install / rel).parent.mkdir(parents=True, exist_ok=True)
            (smoke.install / rel).write_text(cfg.stem, encoding="utf-8")
    smoke.on_game = writes
    assert smoke.run("mc2_01", "mc2_10") == 0


def test_the_card_is_free_while_the_report_is_written_and_the_folder_is_not(smoke):
    from scripts.smoke_lib import report
    seen = []
    smoke.patch.setattr(report, "render_json", lambda *a, _real=report.render_json, **k: (seen.append((smoke.card.holds(), len(smoke.folders()))), _real(*a, **k))[1])
    assert smoke.run() == 0
    assert seen == [(False, 1)]


def test_the_lane_lock_goes_before_the_folder_lock(smoke):
    """The next run of this install may hold the card already: it must not get the folder and then meet this run's lane lock (exit 5)."""
    seen = []
    real = smoke.leases.release_lease
    smoke.patch.setattr(smoke.leases, "release_lease", lambda f: (seen.append(list((smoke.tmp / "artifacts").glob("smoke.*.lock"))), real(f)))
    assert smoke.run() == 0
    assert seen == [[]]


def test_a_later_mission_that_gets_no_card_ends_as_a_wait_not_as_a_traceback(smoke, capsys):
    def busy():
        if "game mc2_01" in smoke.log:
            raise smoke.card.HostLeaseBusy("gave up after 1 s: the host game lease is held by another lane")
    smoke.on_queue = busy
    assert smoke.run("mc2_01", "mc2_10") == 4
    assert "last_stage=lease_wait" in capsys.readouterr().err and smoke.nothing_left()


def test_an_install_that_a_deploy_holds_is_not_read_before_the_queue(smoke, monkeypatch):
    """Windows lets nobody replace a file that is being read: the check of a waiting run ended the deploy with its marker left behind."""
    import types
    monkeypatch.setattr(run_smoke._install_seal, "take", lambda *a: pytest.fail("read while the deploy writes"))
    held = types.SimpleNamespace(held_by_deploy=lambda folder: True, held_by_other=lambda folder: True)
    args = types.SimpleNamespace(exe=str(smoke.install / "mc2.exe"), menu_canary=False, play_campaign=None, menu_shot=False, via_menu=False)
    assert run_smoke._check_before_queue(args, held) is None


def test_no_game_starts_on_an_install_that_cannot_be_stamped(smoke, capsys):
    smoke.on_queue = lambda: smoke.patch.setattr(run_smoke._install_seal, "take", lambda *a: None)
    assert smoke.run() == run_smoke.RC_VOID
    assert not any(line.startswith("game") for line in smoke.log) and smoke.nothing_left()
    assert "[runner] VOID: the install could not be read" in capsys.readouterr().err and smoke.history()[-1]["outcome"] == "VOID"


@pytest.mark.parametrize("written, code", [("mc2.exe", 8), ("data/loose.fit", 8), ("options.cfg", 0), ("prefs.cfg", 0), ("cache/x", 0)])
def test_a_campaign_run_has_no_verdict_when_the_install_changed(smoke, monkeypatch, written, code):
    import sweep_campaign

    def play(exe, *rest):
        (smoke.install / written).parent.mkdir(parents=True, exist_ok=True)
        (smoke.install / written).write_text("swapped", encoding="utf-8")
        return 0
    monkeypatch.setattr(sweep_campaign, "play_campaign", play)
    (smoke.install / "prefs.cfg").write_text("old", encoding="utf-8")
    assert smoke.run(instead=["--play-campaign", "x"]) == code
    assert smoke.nothing_left() and smoke.history()[-1]["outcome"] == ("VOID" if code else "PASS")


def test_a_full_disk_is_refused_before_the_line_and_blames_no_branch(smoke, capsys):
    import merge_gate
    from scripts.smoke_lib import install_seal
    smoke.patch.setattr(install_seal, "DISK_FLOOR", 1 << 60)
    smoke.patch.setattr(install_seal.disk_refusal, "__defaults__", (1 << 60, install_seal.shutil.disk_usage))
    assert smoke.run() == run_smoke.RC_REFUSED
    assert smoke.log == [] and [r["outcome"] for r in smoke.history()] == ["REFUSED"]
    assert merge_gate.infra_status(run_smoke.RC_REFUSED, capsys.readouterr().err)


def test_the_verdict_names_the_commit_of_the_start(smoke):
    """A commit made while the game runs gets no credit: the reference is pinned before the first launch."""
    shas = ["a" * 40]
    smoke.patch.setattr(run_smoke._fingerprint, "resolve_reference", lambda *a, **k: {"mode": "head", "requested": "HEAD", "sha": shas[-1]})
    smoke.on_game = lambda cfg: shas.append("b" * 40)
    smoke.run()
    assert smoke.report()["fingerprint"]["reference"]["sha"] == "a" * 40 and smoke.history()[0]["sha"] == "a" * 40


def test_the_history_row_has_the_times_that_were_seen(smoke):
    assert smoke.run() == 0
    row, = smoke.history()
    times = [row[k] for k in ("queued", "checked", "granted", "game_start", "game_exit", "released")]
    assert None not in times and times == sorted(times)
    assert row["outcome"] == "PASS" and row["tool"] == "run_smoke" and row["class"] == "check" and row["seal"] and row["ready"] is None


def test_the_history_row_tells_loading_from_playing(smoke):
    """`ready` was null in every row until 12-22: the moment the mission could be played, from the game's own [TIMING v1] event=mission_ready."""
    game = smoke._game

    def loads_47_s(cfg):
        result = game(cfg)
        result.summary.mission_ready_ms = 47422.2
        return result
    smoke.patch.setattr(run_smoke, "run_one", loads_47_s)
    assert smoke.run() == 0
    row, = smoke.history()
    assert row["ready"] - row["game_start"] == pytest.approx(47.4, abs=0.11)


def test_auto_acquire_refuses_a_folder_instead_of_locking_its_parent(tmp_path, monkeypatch):
    from scripts.smoke_lib import deploy_lease
    monkeypatch.setattr(deploy_lease, "LEASE_REGISTRY_PATH", tmp_path / "folders.json")
    (tmp_path / "seed" / "install").mkdir(parents=True)
    with pytest.raises(deploy_lease.LeaseError, match="needs the exe path"):
        deploy_lease.auto_acquire(explicit_folder=str(tmp_path / "seed" / "install"))
    assert deploy_lease._read_registry() == {}


# ---------------------------------------------------------------- launch queue slice 1: the card taken away, and the wait for the install folder

ROOT = str(Path(__file__).resolve().parents[2])
_GATE = ("import sys; sys.path.insert(0, sys.argv[1]); from scripts.smoke_lib import host_lease as h\n"
         "h.acquire('tier1', timeout_s=30, log=lambda m: None); print('held', flush=True); sys.stdin.read(); h.release()\n")
_FOLDER = ("import sys; sys.path.insert(0, sys.argv[1]); from scripts.smoke_lib import deploy_lease as d\n"
           "d.acquire_lease(sys.argv[2], 'missions:mc2_24'); print('held', flush=True); sys.stdin.read()\n")


class _Other:
    """Another process that holds something until stop()."""

    def __init__(self, script, *args, **env):
        import os
        import subprocess
        from scripts import console_child
        self.p = subprocess.Popen([sys.executable, "-c", script, ROOT, *args], env=dict(os.environ, **env),
                                  **console_child.child_kwargs(redirected=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))
        assert self.p.stdout.readline().strip() == "held"

    def stop(self):
        self.p.communicate(timeout=30)


def _other_run(smoke):
    return _Other(_FOLDER, str(smoke.install), MC2_DEPLOY_LEASE_PATH=str(smoke.leases.LEASE_REGISTRY_PATH))


def test_a_run_whose_card_the_merge_gate_took_has_no_verdict(smoke, capsys):
    """12-22 03:55: a run without a heartbeat had the card for 193 s, the merge gate took it, and the run reported a normal result."""
    import merge_gate
    smoke.patch.setenv("MC2_HOST_GAME_SLOTS", "1")        # with a second place free the merge takes that one
    smoke.patch.setenv("MC2_LEASE_HOG_OPS", str(smoke.ops))
    gates, card = [], smoke.card

    def game(cfg):
        path = card.lease_path()
        card._write_record(path, dict(card._read(path), since=run_smoke.time.time() - 193, since_boot=card._boot() - 193))
        gates.append(_Other(_GATE, MC2_IN_GATE="1"))
    smoke.on_game = game
    try:
        assert smoke.run("mc2_01", "mc2_10") == run_smoke.RC_VOID
        assert smoke.log == ["check", "queue", "game mc2_01"]
        assert card._read(card.lease_path())["pid"] == gates[0].p.pid           # the gate still has it
    finally:
        for g in gates:
            g.stop()
    row = smoke.history()[0]
    assert row["tool"] == "run_smoke" and row["outcome"] == "ENV:lease-lost" and "the merge took it" in row["reason"] and smoke.nothing_left()
    assert smoke.report()["outcome"] == "VOID" and smoke.report()["overall_result"] != "PASS"
    assert merge_gate.infra_status(run_smoke.RC_VOID, capsys.readouterr().err).startswith("INFRA (8)")


def test_a_run_that_waits_for_its_install_folder_does_not_hold_the_card(smoke):
    import threading
    other, seen = _other_run(smoke), []

    def watch():
        end = run_smoke.time.monotonic() + 2.5
        while run_smoke.time.monotonic() < end:
            seen.append(smoke.card.lease_path().exists() or smoke.card.lease_path().with_suffix(".queue.json").exists())
            run_smoke.time.sleep(0.05)
        other.stop()
    t = threading.Thread(target=watch)
    t.start()
    try:
        assert smoke.run() == 0
    finally:
        t.join()
    assert len(seen) > 20 and not any(seen)
    row, = smoke.history()
    assert list(row["waited_behind"]) == ["the install folder"] and row["wait_s"] >= 1 and row["card_s"] < row["wait_s"] and smoke.nothing_left()


def test_a_folder_taken_while_the_run_was_in_the_line_sends_the_card_back(smoke):
    """No deadlock and no idle card: the run keeps its place in the line by the time it first asked."""
    others, cards, asked = [], [], []
    smoke.patch.setattr(run_smoke, "FOLDER_GRACE_S", 0.3)
    smoke.on_queue = lambda: others or others.append(_other_run(smoke))
    real, take = smoke.leases.wait_free, smoke.card._acquire
    smoke.patch.setattr(smoke.card, "_acquire", lambda label, **kw: (asked.append(kw["queued"]), take(label, **kw))[1])

    def wait_free(folder, wait_s):
        cards.append(smoke.card.holds())
        if others:
            others[0].stop()
        real(folder, wait_s)
    smoke.patch.setattr(smoke.leases, "wait_free", wait_free)
    assert smoke.run() == 0
    assert smoke.log == ["check", "queue", "queue", "game mc2_01"] and cards == [False, False] and len(set(asked)) == 1 and smoke.nothing_left()


def test_the_wait_for_the_folder_ends_at_the_wait_limit_and_never_took_the_card(smoke):
    other = _other_run(smoke)
    try:
        assert smoke.run(instead=["--mission", "mc2_01", "--wait-timeout", "1"]) == 6
    finally:
        other.stop()
    assert smoke.log == ["check"] and [r["outcome"] for r in smoke.history()] == ["ENV:wait-limit"]


def test_an_install_that_cannot_be_locked_at_all_ends_the_run_at_once(smoke):
    def wrong(**kw):
        raise smoke.leases.LeaseError("folder not found")
    smoke.patch.setattr(smoke.leases, "auto_acquire", wrong)
    assert smoke.run() == 6
    assert smoke.log == ["check", "queue"] and smoke.nothing_left()


def test_the_word_order_in_the_off_file_restores_the_wait_under_the_card(smoke):
    import threading
    other, seen = _other_run(smoke), []

    def watch():
        end = run_smoke.time.monotonic() + 60
        while not smoke.card.lease_path().exists() and run_smoke.time.monotonic() < end:
            run_smoke.time.sleep(0.05)
        run_smoke.time.sleep(0.5)
        seen.append(smoke.card.lease_path().exists())
        other.stop()
    t = threading.Thread(target=watch)
    t.start()
    try:
        assert smoke.run(off="order") == 0
    finally:
        t.join()
    assert seen == [True] and smoke.nothing_left()


def test_a_launch_that_has_no_card_any_more_is_an_environment_red_not_a_traceback(smoke, capsys):
    import merge_gate

    def gone(cfg):
        smoke.card.lease_path().unlink()                    # an older checkout broke it: no note
        smoke.patch.setattr(smoke.card, "_folders_held_here", smoke.folders)
        smoke.card.ensure_held("nofocus run_smoke.py", log=lambda m: None)
    smoke.on_game = gone
    assert smoke.run("mc2_01", "mc2_10") == 4
    assert [r["outcome"] for r in smoke.history()] == ["ENV:lease-lost"] and smoke.nothing_left()
    assert merge_gate.infra_status(4, capsys.readouterr().err)


def test_the_word_checks_in_the_off_file_restores_the_verdict_of_a_run_that_lost_its_card(smoke):
    smoke.on_game = lambda cfg: smoke.card.lease_path().unlink()
    assert smoke.run(off="checks") == 0
