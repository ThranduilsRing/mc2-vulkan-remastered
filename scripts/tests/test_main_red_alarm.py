"""main_red_alarm: merge-diff guard, post-push remote check and the red/unverified tick check (throwaway git repos only)."""
import json
import os
import shutil
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import console_child  # noqa: E402
import main_red_alarm as mra  # noqa: E402
import pytest  # noqa: E402


@pytest.fixture(autouse=True)
def _box_live(monkeypatch):
    """The real BOX file must not decide a test: a retired box would claim a real pool root."""
    monkeypatch.setenv("MC2_BOX_RETIRED", "0")


def _git(repo, *args):
    r = console_child.run_console(subprocess.run, ["git", "-C", str(repo), *args], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return r.stdout.strip()


def _commit(repo, name, text):
    (repo / name).write_text(text, encoding="utf-8")
    _git(repo, "add", name)
    _git(repo, "-c", "user.email=t@t", "-c", "user.name=t", "commit", "-q", "-m", name)
    return _git(repo, "rev-parse", "HEAD")


@pytest.fixture(scope="module")
def pair_seed(tmp_path_factory):
    """Build the common history once. Each test gets independent refs, index and files."""
    tmp_path = tmp_path_factory.mktemp("main-red-pair")
    bare = tmp_path / "bare.git"
    console_child.run_console(subprocess.run, ["git", "init", "-q", "--bare", "-b", "main", str(bare)], check=True)
    work = tmp_path / "work"
    console_child.run_console(subprocess.run, ["git", "clone", "-q", str(bare), str(work)], check=True)
    _git(work, "checkout", "-q", "-B", "main")
    gated = _commit(work, "a.txt", "1")
    _git(work, "push", "-q", "origin", "main")
    return tmp_path, gated


def _clone_pair(tmp_path, pair_seed):
    seed, gated = pair_seed
    bare = tmp_path / "bare.git"
    work = tmp_path / "work"
    shutil.copytree(seed / "bare.git", bare)
    shutil.copytree(seed / "work", work)
    _git(work, "remote", "set-url", "origin", str(bare))
    return work, gated


def test_guard_passes_when_pushed_main_is_the_gated_tree(tmp_path, pair_seed):
    work, gated = _clone_pair(tmp_path, pair_seed)
    assert mra.guard(str(work), gated, "origin/main", remote=True) == []


def test_guard_refuses_a_diff_that_was_not_gated(tmp_path, pair_seed):
    work, gated = _clone_pair(tmp_path, pair_seed)
    _commit(work, "b.txt", "extra hunk")
    _git(work, "push", "-q", "origin", "main")
    problems = mra.guard(str(work), gated, "origin/main")
    assert len(problems) == 1 and "b.txt" in problems[0] and "differs from the gated" in problems[0]


def test_guard_remote_flags_a_push_that_did_not_land(tmp_path, pair_seed):
    work, gated = _clone_pair(tmp_path, pair_seed)
    _commit(work, "c.txt", "local only")
    _git(work, "update-ref", "refs/remotes/origin/main", "HEAD")   # tracking ref ahead of the real remote
    problems = mra.guard(str(work), "origin/main", "origin/main", remote=True)
    assert len(problems) == 1 and "did not land" in problems[0]


def test_guard_unresolvable_ref(tmp_path, pair_seed):
    work, _ = _clone_pair(tmp_path, pair_seed)
    assert "cannot resolve" in mra.guard(str(work), "nope", "origin/main")[0]


def test_state_red_unverified_ok_pending():
    now = 10_000.0
    tip = "a" * 40
    assert mra.state_of(tip, now, {tip: {"status": "FAIL", "note": "pytest"}}, now, 30)[0] == "RED"
    assert mra.state_of(tip, 0, {tip: {"status": "PASS"}}, now, 30)[0] == "OK"
    assert mra.state_of(tip, now - 31 * 60, {}, now, 30)[0] == "UNVERIFIED"
    assert mra.state_of(tip, now - 5 * 60, {}, now, 30)[0] == "PENDING"
    assert mra.state_of(tip, 0, {"b" * 40: {"status": "FAIL"}}, now, 30)[0] == "UNVERIFIED"   # a record for another sha does not count


def test_record_roundtrip_and_check_exit_codes(tmp_path, pair_seed):
    work, _ = _clone_pair(tmp_path, pair_seed)
    rec = str(tmp_path / "state" / "verify.json")
    args = ["--root", str(work), "--record-file", rec]
    assert mra.main(args + ["check", "--max-age-min", "0"]) == 1             # old enough, unrecorded -> UNVERIFIED
    assert mra.main(args + ["check", "--max-age-min", "100000"]) == 0        # fresh -> pending
    tip = _git(work, "rev-parse", "origin/main")
    mra.record(tip, "FAIL", "gate failed", rec)
    assert mra.main(args + ["check"]) == 1
    mra.record(tip, "PASS", "", rec)
    assert mra.main(args + ["check"]) == 0


def test_verify_records_the_gate_result(tmp_path, pair_seed):
    work, _ = _clone_pair(tmp_path, pair_seed)
    rec = str(tmp_path / "v.json")
    args = ["--root", str(work), "--record-file", rec]
    tip = _git(work, "rev-parse", "origin/main")
    assert mra.main(args + ["verify", "--", sys.executable, "-c", "raise SystemExit(0)"]) == 0
    assert mra.load(rec)[tip]["status"] == "PASS"
    assert mra.main(args + ["verify", "--", sys.executable, "-c", "raise SystemExit(3)"]) == 1
    assert mra.load(rec)[tip]["status"] == "FAIL" and "exited 3" in mra.load(rec)[tip]["note"]


# ---- fetch failure and the default verify gate (watchdog-1) ----
def test_failed_fetch_is_unverified_exit_1(tmp_path, pair_seed, capsys):
    work, _ = _clone_pair(tmp_path, pair_seed)
    _git(work, "remote", "set-url", "origin", str(tmp_path / "does-not-exist.git"))
    rec = tmp_path / "rec.json"
    rc = mra.main(["--root", str(work), "--record-file", str(rec), "check"])
    cap = capsys.readouterr()
    assert rc == 1 and "UNVERIFIED" in cap.out and "fetch" in cap.err


def test_failed_fetch_also_stops_verify(tmp_path, pair_seed, monkeypatch):
    work, _ = _clone_pair(tmp_path, pair_seed)
    _git(work, "remote", "set-url", "origin", str(tmp_path / "gone.git"))
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: (_ for _ in ()).throw(AssertionError("gate must not run")))
    assert mra.main(["--root", str(work), "--record-file", str(tmp_path / "r.json"), "verify"]) == 1
    assert not (tmp_path / "r.json").exists()


def test_default_verify_is_box_build_unit_smoke_lite_recorded_per_sha(tmp_path, pair_seed, monkeypatch):
    work, gated = _clone_pair(tmp_path, pair_seed)
    ran = []
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: ran.append((cmd, cwd)) or 0)
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    rec = tmp_path / "rec.json"
    assert mra.main(["--root", str(work), "--record-file", str(rec), "verify"]) == 0
    cmd, cwd = ran[0]
    assert cmd[1:] == ["tools/box_run.py", "--gpu", "auto", "--", "build", "unit", "smoke-lite"]
    assert gated[:8] in cwd and not os.path.exists(cwd), "gate runs in a detached worktree of the tip, removed afterwards"
    assert mra.load(str(rec))[gated]["status"] == "PASS"


def test_failing_verify_records_fail_for_that_sha(tmp_path, pair_seed, monkeypatch):
    work, gated = _clone_pair(tmp_path, pair_seed)
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: 2)   # (3 is pc_run's deploy-infra exit, 76 its lock timeout: see test_infra_exits_*)
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    rec = tmp_path / "rec.json"
    assert mra.main(["--root", str(work), "--record-file", str(rec), "verify"]) == 1
    assert mra.load(str(rec))[gated]["status"] == "FAIL"
    assert mra.main(["--root", str(work), "--record-file", str(rec), "check"]) == 1


def test_infra_exit_77_is_no_verdict_not_fail(tmp_path, pair_seed, monkeypatch):
    work, gated = _clone_pair(tmp_path, pair_seed)
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: 77)
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    rec = tmp_path / "rec.json"
    args = ["--root", str(work), "--record-file", str(rec)]
    assert mra.main(args + ["verify"]) == 77
    assert mra.load(str(rec))[gated]["status"] == "NO_VERDICT"
    assert mra.state_of(gated, 0, mra.load(str(rec)), 10_000.0, 30)[0] == "UNVERIFIED"   # not RED


def test_reset_infra_demotes_only_exit_77_fails(tmp_path):
    rec = str(tmp_path / "r.json")
    mra.record("a" * 40, "FAIL", "gate `x` exited 77", rec)
    mra.record("b" * 40, "FAIL", "gate `x` exited 3", rec)
    assert mra.main(["--record-file", rec, "reset-infra"]) == 0
    d = mra.load(rec)
    assert d["a" * 40]["status"] == "NO_VERDICT" and d["b" * 40]["status"] == "FAIL"


def test_retired_box_default_verify_runs_in_a_claimed_pool_root_at_the_tip(tmp_path, pair_seed, monkeypatch):
    import make_wt
    work, gated = _clone_pair(tmp_path, pair_seed)
    calls, ran = [], []
    pool = str(tmp_path / "wt-pool-09")
    monkeypatch.setenv("MC2_BOX_RETIRED", "1")
    monkeypatch.setattr(make_wt, "claim", lambda name, base=None: calls.append(("claim", base)) or pool)
    monkeypatch.setattr(make_wt, "release", lambda path: calls.append(("release", path)))
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: ran.append((cmd, cwd)) or 0)
    rec = str(tmp_path / "rec.json")
    assert mra.main(["--root", str(work), "--record-file", rec, "verify"]) == 0
    assert ran == [(mra.default_gate(), pool)] and calls == [("claim", gated), ("release", pool)]
    assert mra.load(rec)[gated]["status"] == "PASS"


def test_retired_box_with_no_free_pool_root_is_no_verdict(tmp_path, pair_seed, monkeypatch):
    import make_wt
    work, gated = _clone_pair(tmp_path, pair_seed)
    monkeypatch.setenv("MC2_BOX_RETIRED", "1")
    monkeypatch.setattr(make_wt, "claim", lambda name, base=None: sys.exit("claim: all pool roots are busy"))
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: (_ for _ in ()).throw(AssertionError("gate must not run")))
    rec = str(tmp_path / "rec.json")
    assert mra.main(["--root", str(work), "--record-file", rec, "verify"]) == mra.INFRA_RC
    assert mra.load(rec)[gated]["status"] == "NO_VERDICT"


# ---- MERGE_BLOCKED is cleared when the reason that wrote it clears ----
def _args(work, tmp_path):
    return ["--root", str(work), "--record-file", str(tmp_path / "state" / "main-verify.json")]


def _block(tmp_path, text):
    (tmp_path / "state").mkdir(exist_ok=True)
    p = tmp_path / "state" / "MERGE_BLOCKED"
    p.write_text(text, encoding="utf-8")
    return p


def _pass_verify(work, tmp_path, monkeypatch):
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: 0)
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    monkeypatch.delenv("MC2_MERGE_BLOCKED_FILE", raising=False)
    return mra.main(_args(work, tmp_path) + ["verify"])


def test_verify_pass_removes_unverified_block_for_same_sha(tmp_path, pair_seed, monkeypatch):
    work, gated = _clone_pair(tmp_path, pair_seed)
    p = _block(tmp_path, f"main_red_alarm: UNVERIFIED: main {gated[:9]} has no gate record 40 min after its commit (merges blocked: state/MERGE_BLOCKED)")
    assert _pass_verify(work, tmp_path, monkeypatch) == 0
    assert not p.exists()


def test_verify_pass_removes_red_block_for_older_sha(tmp_path, pair_seed, monkeypatch):
    work, old = _clone_pair(tmp_path, pair_seed)
    _commit(work, "n.txt", "new")
    _git(work, "push", "-q", "origin", "main")
    p = _block(tmp_path, f"main_red_alarm: RED: main {old[:9]} is RED: gate failed; block the next merge")
    assert _pass_verify(work, tmp_path, monkeypatch) == 0
    assert not p.exists()


def test_check_ok_removes_block_and_fetch_failed_block(tmp_path, pair_seed, monkeypatch):
    work, gated = _clone_pair(tmp_path, pair_seed)
    mra.record(gated, "PASS", "", str(tmp_path / "state" / "main-verify.json"))
    monkeypatch.delenv("MC2_MERGE_BLOCKED_FILE", raising=False)
    p = _block(tmp_path, "main_red_alarm: UNVERIFIED: fetch failed")
    assert mra.main(_args(work, tmp_path) + ["check"]) == 0
    assert not p.exists()


def test_block_for_newer_unknown_sha_is_kept(tmp_path, pair_seed, monkeypatch):
    work, gated = _clone_pair(tmp_path, pair_seed)
    p = _block(tmp_path, "main_red_alarm: RED: main deadbeef1 is RED: gate failed")
    assert _pass_verify(work, tmp_path, monkeypatch) == 0
    assert p.exists()


def test_block_for_a_sha_newer_than_the_verified_tip_is_kept(tmp_path, pair_seed, monkeypatch):
    work, gated = _clone_pair(tmp_path, pair_seed)
    newer = _commit(work, "n.txt", "new")   # local only: origin/main stays at gated
    p = _block(tmp_path, f"main_red_alarm: RED: main {newer[:9]} is RED: gate failed")
    assert _pass_verify(work, tmp_path, monkeypatch) == 0
    assert p.exists()


def test_block_written_by_another_tool_is_never_removed(tmp_path, pair_seed, monkeypatch):
    work, gated = _clone_pair(tmp_path, pair_seed)
    p = _block(tmp_path, "owner freeze: hold all merges until 18:00")
    assert _pass_verify(work, tmp_path, monkeypatch) == 0
    assert p.exists()
    mra.record(gated, "PASS", "", str(tmp_path / "state" / "main-verify.json"))
    assert mra.main(_args(work, tmp_path) + ["check"]) == 0
    assert p.exists()


def _verdict(tmp_path, head, verdict="PASS", complete=True):
    import json
    p = tmp_path / "gate-verdict.json"
    p.write_text(json.dumps({"head": head, "verdict": verdict, "complete": complete}), encoding="utf-8")
    return str(p)


def test_accept_records_pass_from_the_merges_own_gate_receipt(tmp_path, pair_seed):
    work, gated = _clone_pair(tmp_path, pair_seed)
    rec = str(tmp_path / "rec.json")
    assert mra.main(["--root", str(work), "--record-file", rec, "accept", "--verdict", _verdict(tmp_path, gated)]) == 0
    assert mra.load(rec)[gated]["status"] == "PASS"


def test_accept_refuses_a_failed_incomplete_or_other_tree_receipt(tmp_path, pair_seed):
    work, gated = _clone_pair(tmp_path, pair_seed)
    rec = str(tmp_path / "rec.json")
    for bad in (_verdict(tmp_path, gated, "FAIL"), _verdict(tmp_path, gated, complete=False), str(tmp_path / "missing.json")):
        assert mra.main(["--root", str(work), "--record-file", rec, "accept", "--verdict", bad]) == 1
    _commit(work, "b.txt", "2")
    _git(work, "push", "-q", "origin", "main")   # main moved past the gated tree: the receipt no longer covers it
    assert mra.main(["--root", str(work), "--record-file", rec, "accept", "--verdict", _verdict(tmp_path, gated)]) == 1
    assert mra.load(rec) == {}


def _pass_verdict(tmp_path, head, **kw):
    import json
    d = dict(head=head, verdict="PASS", complete=True, not_run=[], failed=[])
    d.update(kw)
    p = tmp_path / "v.json"
    p.write_text(json.dumps(d), encoding="utf-8")
    return str(p)


def test_push_receipt_needs_a_pass_for_the_exact_tree(tmp_path, pair_seed):
    work, gated = _clone_pair(tmp_path, pair_seed)
    assert mra.receipt_covers(str(work), _pass_verdict(tmp_path, gated), "HEAD") == (True, gated)
    _commit(work, "b.txt", "survivor differs")          # surviving stack after a drop: new tree, old verdict
    ok, msg = mra.receipt_covers(str(work), _pass_verdict(tmp_path, gated), "HEAD")
    assert not ok and "no PASS of its own" in msg
    new = _git(work, "rev-parse", "HEAD")
    assert mra.receipt_covers(str(work), _pass_verdict(tmp_path, new), "HEAD")[0]


def test_push_receipt_refuses_partial_or_failed_verdicts(tmp_path, pair_seed):
    work, gated = _clone_pair(tmp_path, pair_seed)
    assert not mra.receipt_covers(str(work), _pass_verdict(tmp_path, gated, verdict="PARTIAL", complete=False))[0]
    assert not mra.receipt_covers(str(work), _pass_verdict(tmp_path, gated, not_run=["det"]))[0]
    assert not mra.receipt_covers(str(work), _pass_verdict(tmp_path, gated, failed=[{"name": "unit"}]))[0]
    assert not mra.receipt_covers(str(work), str(tmp_path / "missing.json"))[0]


def test_push_command_refuses_without_receipt_and_pushes_with_one(tmp_path, pair_seed):
    work, gated = _clone_pair(tmp_path, pair_seed)
    new = _commit(work, "b.txt", "x")
    assert mra.main(["--root", str(work), "push"]) == 1
    assert mra.main(["--root", str(work), "push", "--verdict", _pass_verdict(tmp_path, gated)]) == 1
    assert mra.main(["--root", str(work), "push", "--verdict", _pass_verdict(tmp_path, new)]) == 0
    assert _git(work, "ls-remote", "origin", "main").split()[0] == new


def _put(repo, files):
    for name, text in files.items():
        (repo / name).parent.mkdir(parents=True, exist_ok=True)
        (repo / name).write_text(text, encoding="utf-8")
        _git(repo, "add", name)
    _git(repo, "-c", "user.email=t@t", "-c", "user.name=t", "commit", "-q", "-m", ",".join(files))
    return _git(repo, "rev-parse", "HEAD")


def _gated_then_main_moves(tmp_path, pair_seed, main_files):
    """origin/main = base; the gated stack (a runtime file) sits on base; main moves by `main_files` during the gate; HEAD = the stack replayed onto
    the new main (what merge_run pushes after a tooling-only move, 12-17)."""
    work, base = _clone_pair(tmp_path, pair_seed)
    gated = _put(work, {"code/x.cpp": "1"})
    _git(work, "checkout", "-q", "--detach", base)
    _put(work, main_files)
    _git(work, "push", "-q", "origin", "HEAD:main")
    _git(work, "fetch", "-q", "origin")
    _git(work, "-c", "user.email=t@t", "-c", "user.name=t", "cherry-pick", gated)
    return work, gated


def test_push_receipt_covers_the_gated_stack_replayed_over_tooling_only_main_commits(tmp_path, pair_seed):
    work, gated = _gated_then_main_moves(tmp_path, pair_seed, {"tools/t.py": "1", "scripts/tests/test_t.py": "def test_t(): pass\n", "docs/n.md": "x"})
    v = _pass_verdict(tmp_path, gated)
    ok, msg = mra.receipt_covers(str(work), v, "HEAD")
    assert ok and msg.startswith(gated) and "3 tooling-only path(s)" in msg
    head = _git(work, "rev-parse", "HEAD")
    assert mra.main(["--root", str(work), "push", "--verdict", v]) == 0
    assert _git(work, "ls-remote", "origin", "main").split()[0] == head


@pytest.mark.parametrize("main_files", [
    {"code/y.cpp": "1"},                                   # runtime
    {"scripts/smoke_lib/playpath_checks.py": "x=1\n"},     # the gate's game rows consume it (light_paths HEAVY_RE)
    {"tools/pc_run.py": "x=1\n"},                          # the gate's own row runner
    {"CMakeLists.txt": "x"},
])
def test_push_receipt_refuses_a_replay_over_runtime_or_gate_machinery_commits(tmp_path, pair_seed, main_files):
    work, gated = _gated_then_main_moves(tmp_path, pair_seed, main_files)
    ok, msg = mra.receipt_covers(str(work), _pass_verdict(tmp_path, gated), "HEAD")
    assert not ok and next(iter(main_files)) in msg


def test_push_receipt_refuses_a_tooling_file_whose_content_is_not_origin_mains(tmp_path, pair_seed):
    work, gated = _gated_then_main_moves(tmp_path, pair_seed, {"tools/t.py": "1"})
    _put(work, {"tools/t.py": "2"})   # light, but nobody gated or pushed this content
    ok, msg = mra.receipt_covers(str(work), _pass_verdict(tmp_path, gated), "HEAD")
    assert not ok and "tools/t.py" in msg


def test_accept_records_pass_for_the_gated_stack_replayed_over_tooling_only_commits(tmp_path, pair_seed):
    work, gated = _gated_then_main_moves(tmp_path, pair_seed, {"tools/t.py": "1"})
    _git(work, "push", "-q", "origin", "HEAD:main")
    head = _git(work, "rev-parse", "HEAD")
    rec = str(tmp_path / "rec.json")
    assert mra.main(["--root", str(work), "--record-file", rec, "accept", "--verdict", _verdict(tmp_path, gated)]) == 0
    assert mra.load(rec)[head]["status"] == "PASS" and "tooling-only" in mra.load(rec)[head]["note"]


def test_tooling_only_waiver(tmp_path, pair_seed):
    work, gated = _clone_pair(tmp_path, pair_seed)
    os.makedirs(work / "tools")
    _commit(work, "tools/x.py", "1")
    assert mra.tooling_only(str(work))[0]
    _commit(work, "src.cpp", "1")
    assert not mra.tooling_only(str(work))[0]


@pytest.mark.parametrize("rc", [3, 76, 77])
def test_infra_exits_are_no_verdict_not_fail(tmp_path, pair_seed, monkeypatch, rc):
    work, gated = _clone_pair(tmp_path, pair_seed)
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: rc)
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    rec = tmp_path / "rec.json"
    assert mra.main(["--root", str(work), "--record-file", str(rec), "verify"]) == mra.INFRA_RC
    assert mra.load(str(rec))[gated]["status"] == "NO_VERDICT"


def test_failed_gate_exit_1_is_fail(tmp_path, pair_seed, monkeypatch):
    work, gated = _clone_pair(tmp_path, pair_seed)
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: 1)
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    rec = tmp_path / "rec.json"
    assert mra.main(["--root", str(work), "--record-file", str(rec), "verify"]) == 1
    assert mra.load(str(rec))[gated]["status"] == "FAIL"


def test_verify_is_single_flight_per_sha(tmp_path, pair_seed, monkeypatch):
    work, gated = _clone_pair(tmp_path, pair_seed)
    rec = tmp_path / "rec.json"
    ran = []
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: ran.append(1) or 0)
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    args = ["--root", str(work), "--record-file", str(rec), "verify"]
    lock = f"{rec}.verify-{gated[:12]}.lock"
    assert mra.take_lock(lock) is None          # a verify of this sha is "running" (this live process holds the lock)
    assert mra.main(args) == mra.RC_VERIFY_RUNNING and not ran and not rec.exists()
    mra.drop_lock(lock)
    assert mra.main(args) == 0 and ran and not os.path.exists(lock)


def test_a_dead_owners_verify_lock_is_broken(tmp_path):
    (tmp_path / "x.lock").write_text("999999 12345")   # no such pid
    assert mra.take_lock(str(tmp_path / "x.lock")) is None


def test_concurrent_records_keep_every_entry(tmp_path):
    import threading
    rec = str(tmp_path / "rec.json")
    ts = [threading.Thread(target=mra.record, args=(f"{i:040x}", "PASS", "", rec)) for i in range(12)]
    [t.start() for t in ts]
    [t.join() for t in ts]
    assert len(mra.load(rec)) == 12


def _commit_pin(repo, trailer=None):
    d = repo / "tests" / "smoke" / "sim_determinism"
    d.mkdir(parents=True, exist_ok=True)
    (d / "mc2_10.json").write_text(os.urandom(6).hex(), encoding="utf-8")
    _git(repo, "add", "-A")
    _git(repo, "-c", "user.email=t@t", "-c", "user.name=t", "commit", "-q", "-m", "pin", *(["--trailer", trailer] if trailer else []))
    return _git(repo, "rev-parse", "HEAD")


def test_guard_flags_untrailered_pin_commit(tmp_path, pair_seed):
    work, gated = _clone_pair(tmp_path, pair_seed)
    bad = _commit_pin(work)
    _commit_pin(work, "Repin-Sim: mc2_10 -- AI change")
    wrong = _commit_pin(work, "Repin-Sim: mc2_24 -- wrong mission")
    problems = mra.guard(str(work), "HEAD", "HEAD", since=gated)
    assert [p.split(":")[0] for p in problems] == [f"undeclared sim re-pin in {wrong[:9]}", f"undeclared sim re-pin in {bad[:9]}"]


def test_guard_since_defaults_to_newest_pass_ancestor(tmp_path, pair_seed):
    work, gated = _clone_pair(tmp_path, pair_seed)
    rec = str(tmp_path / "verify.json")
    mra.record(gated, "PASS", path=rec)
    mra.record(_commit_pin(work, "Repin-Sim: mc2_10 -- x"), "FAIL", path=rec)
    assert mra.default_since(str(work), "HEAD", rec) == gated
    assert mra.default_since(str(work), "HEAD", str(tmp_path / "none.json")) is None



# ---- tooling-only fast path (owner 12-16) -------------------------------------------------------------------------

@pytest.mark.parametrize("paths,light", [
    (["tools/ops/x.py", "scripts/tests/test_x.py", "docs/a.md", "NOTES.md", ".claude/agents/m.md"], True),
    (["tools/main_red_alarm.py"], True),
    (["code/foo.cpp"], False),
    (["mclib/camera.h"], False),
    (["shaders/a.frag"], False),
    (["CMakeLists.txt"], False),
    (["tools/mc2_launcher/CMakeLists.txt"], False),
    (["scripts/merge_gate.py"], False),
    (["tools/box_run.py"], False),
    (["tools/ops/x.cpp"], False),
    (["data/mission.fit"], False),
    (["tools/ops/x.py", "GameOS/a.cpp"], False),
    ([], False),
])
def test_light_paths(paths, light):
    assert mra.light_paths(paths)[0] is light


def _tooling_repo(tmp_path, pair_seed, touch):
    work, gated = _clone_pair(tmp_path, pair_seed)
    rec = str(tmp_path / "rec.json")
    mra.record(gated, "PASS", path=rec)
    (work / "tools").mkdir(exist_ok=True)
    (work / "code").mkdir(exist_ok=True)
    tip = gated
    for name in touch:
        tip = _commit(work, name, "x = 1\n")
    _git(work, "push", "-q", "origin", "main")
    return work, gated, tip, rec


def test_tooling_only_tip_inherits_green_after_quick_check(tmp_path, pair_seed, monkeypatch):
    work, gated, tip, rec = _tooling_repo(tmp_path, pair_seed, ["tools/a.py"])
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    calls = []
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: calls.append(cmd) or 0)
    assert mra.main(["--root", str(work), "--record-file", rec, "verify"]) == 0
    r = mra.load(rec)[tip]
    assert r["status"] == "PASS" and r["note"].startswith("inherited")
    assert len(calls) <= 1 and all("pytest" in c for c in map(" ".join, calls))   # only the quick pytest ran, never the box gate


def test_quick_check_failure_is_fail(tmp_path, pair_seed, monkeypatch):
    work, gated, tip, rec = _tooling_repo(tmp_path, pair_seed, ["tools/a.py"])
    (work / "scripts" / "tests").mkdir(parents=True)
    _commit(work, "scripts/tests/test_q.py", "def test_q():\n    assert True\n")
    _git(work, "push", "-q", "origin", "main")
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: 1)
    assert mra.main(["--root", str(work), "--record-file", rec, "verify"]) == 1
    assert mra.load(rec)[mra.rev(str(work), "origin/main")]["status"] == "FAIL"


def test_quick_check_on_a_tree_that_lost_files_is_no_verdict_not_fail(tmp_path, pair_seed, monkeypatch):
    """7817d171bd (12-16): pytest died collecting a checkout whose cmake/ vanished and main went falsely RED. A red run on a tree missing
    tracked files is retried once in a fresh checkout, and a second broken tree is NO_VERDICT, never FAIL."""
    work, gated, tip, rec = _tooling_repo(tmp_path, pair_seed, ["tools/a.py", "tools/b.py"])
    (work / "scripts" / "tests").mkdir(parents=True)
    tip = _commit(work, "scripts/tests/test_q.py", "def test_q():\n    assert True\n")
    _git(work, "push", "-q", "origin", "main")
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    calls = []

    def broken_tree(cmd, cwd):
        calls.append(cwd)
        os.remove(os.path.join(cwd, "tools", "b.py"))   # the tree loses a tracked file under the run
        return 2
    monkeypatch.setattr(mra, "run_gate", broken_tree)
    assert mra.main(["--root", str(work), "--record-file", rec, "verify"]) == mra.INFRA_RC
    assert len(calls) == 2 and calls[0] != calls[1]   # retried once, in a fresh checkout
    assert mra.load(rec)[tip]["status"] == "NO_VERDICT"


def test_quick_check_retry_on_lost_files_can_still_pass(tmp_path, pair_seed, monkeypatch):
    work, gated, tip, rec = _tooling_repo(tmp_path, pair_seed, ["tools/a.py", "tools/b.py"])
    (work / "scripts" / "tests").mkdir(parents=True)
    tip = _commit(work, "scripts/tests/test_q.py", "def test_q():\n    assert True\n")
    _git(work, "push", "-q", "origin", "main")
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    calls = []

    def flaky_tree(cmd, cwd):
        calls.append(cwd)
        if len(calls) == 1:
            os.remove(os.path.join(cwd, "tools", "b.py"))
            return 2
        return 0
    monkeypatch.setattr(mra, "run_gate", flaky_tree)
    assert mra.main(["--root", str(work), "--record-file", rec, "verify"]) == 0
    assert mra.load(rec)[tip]["status"] == "PASS"


@pytest.mark.parametrize("body,status,rc", [
    ("def test_q():\n    assert 1 + 1 == 3\n", "FAIL", 1),                       # genuinely broken tooling test: real FAIL
    ("import no_such_module_xyz\n\ndef test_q():\n    pass\n", "FAIL", 1),       # collection error on a WHOLE tree is still a FAIL
    ("def test_q():\n    assert True\n", "PASS", 0),
])
def test_quick_check_runs_real_pytest_on_a_whole_checkout(tmp_path, pair_seed, monkeypatch, body, status, rc):
    """No run_gate mock: the real pytest runs in the real scratch checkout (hooks off). Broken tooling still fails; green passes."""
    work, gated, tip, rec = _tooling_repo(tmp_path, pair_seed, ["tools/a.py"])
    (work / "scripts" / "tests").mkdir(parents=True)
    _commit(work, "scripts/tests/test_q.py", body)
    _git(work, "push", "-q", "origin", "main")
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    assert mra.main(["--root", str(work), "--record-file", rec, "verify"]) == rc
    assert mra.load(rec)[mra.rev(str(work), "origin/main")]["status"] == status
    assert not [p for p in os.listdir(tmp_path) if p.startswith("main-quick-")]   # scratch checkout and hooks dir removed


def test_syntax_error_in_changed_py_fails_quick_check(tmp_path, pair_seed, monkeypatch):
    work, gated, tip, rec = _tooling_repo(tmp_path, pair_seed, [])
    (work / "tools").mkdir(exist_ok=True)
    _commit(work, "tools/bad.py", "def (:\n")
    _git(work, "push", "-q", "origin", "main")
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: 0)
    assert mra.main(["--root", str(work), "--record-file", rec, "verify"]) == 1


def test_runtime_tip_still_gets_the_full_gate(tmp_path, pair_seed, monkeypatch):
    work, gated, tip, rec = _tooling_repo(tmp_path, pair_seed, ["tools/a.py", "code/b.cpp"])
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    calls = []
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: calls.append(cmd) or 0)
    assert mra.main(["--root", str(work), "--record-file", rec, "verify"]) == 0
    assert "box_run.py" in " ".join(calls[0]) and not mra.load(rec)[tip]["note"].startswith("inherited")


def test_inherited_pass_is_not_a_base_so_the_diff_stays_cumulative(tmp_path, pair_seed):
    work, gated, tip, rec = _tooling_repo(tmp_path, pair_seed, ["tools/a.py"])
    mra.record(tip, "PASS", "inherited green from x", rec)
    assert mra.full_pass_base(str(work), "HEAD", rec) == gated


def test_check_never_blocks_a_pending_tooling_only_tip(tmp_path, pair_seed, monkeypatch, capsys):
    work, gated, tip, rec = _tooling_repo(tmp_path, pair_seed, ["tools/a.py"])
    monkeypatch.setenv("MC2_QUICK_KICK", "0")
    rc = mra.main(["--root", str(work), "--record-file", rec, "check", "--max-age-min", "0"])
    assert rc == 0 and "PENDING" in capsys.readouterr().out


def test_check_still_flags_unverified_runtime_tip(tmp_path, pair_seed, monkeypatch):
    work, gated, tip, rec = _tooling_repo(tmp_path, pair_seed, ["code/b.cpp"])
    monkeypatch.setenv("MC2_QUICK_KICK", "0")
    assert mra.main(["--root", str(work), "--record-file", rec, "check", "--max-age-min", "0"]) == 1


def test_quick_check_runs_the_callers_contract_and_its_red_is_fail(tmp_path, pair_seed, monkeypatch):
    """merge_gate's script_callers row went red on every merge after a tooling-only push added an uncalled test file (16:24)."""
    work, gated, tip, rec = _tooling_repo(tmp_path, pair_seed, ["tools/a.py"])
    _commit(work, "tools/callers.py", "print('fixture')\n")
    _git(work, "push", "-q", "origin", "main")
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    calls = []
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: calls.append(" ".join(cmd)) or (1 if "callers.py" in " ".join(cmd) else 0))
    assert mra.main(["--root", str(work), "--record-file", rec, "verify"]) == 1
    r = mra.load(rec)[mra.rev(str(work), "origin/main")]
    assert r["status"] == "FAIL" and "callers.py --check" in r["note"] and "tools/callers.py --check" in calls[0]


# ---- brief 192: a tooling-only push runs the merge's contracts row (lint + scoped contracts + changed pytest files) before it lands ----
def _scripts_repo(tmp_path, pair_seed, base_ret="1"):
    """origin/main holds scripts/x.py and its test (base PASS recorded); returns (work, base sha, record file)."""
    work, gated = _clone_pair(tmp_path, pair_seed)
    (work / "scripts" / "tests").mkdir(parents=True)
    _commit(work, "scripts/x.py", f"def f():\n    return {base_ret}\n")
    base = _commit(work, "scripts/tests/test_x.py",
                   "import os, sys\nsys.path.insert(0, os.path.join(os.path.dirname(__file__), '..'))\nfrom x import f\n\n\ndef test_f():\n    assert f() == 1\n")
    _git(work, "push", "-q", "origin", "main")
    _git(work, "fetch", "-q", "origin")
    rec = str(tmp_path / "state" / "rec.json")
    mra.record(base, "PASS", path=rec)
    return work, base, rec


def _fake_pc_run(calls, rcs=None, texts=None):
    """Stands in for `tools/pc_run.py ... -- <row>`: the contracts row really runs the fixture's scripts/tests (a red test the diff did not touch
    is caught); `rcs`/`texts` override a row's exit/log."""
    rcs, texts = rcs or {}, texts or {}

    def run(argv, cwd, log, timeout, env=None):
        row = argv[argv.index("--") + 1]
        calls.append(row)
        if row in rcs:
            rc, text = rcs[row], texts.get(row, "[pc_run] repo=work\n")
        elif row == "contracts":
            r = console_child.run_console(subprocess.run, [sys.executable, "-m", "pytest", "-q", "-rf", "-p", "no:cacheprovider", "scripts/tests"], cwd=cwd, capture_output=True, text=True)
            rc, text = (1 if r.returncode else 0), "[pc_run] repo=work\n" + r.stdout + r.stderr
        else:
            rc, text = 0, texts.get(row, "[pc_run] repo=work\n")
        with open(log, "w", encoding="utf-8") as f:
            f.write(text)
        return rc
    return run


def _push(work, rec, *extra):
    return mra.main(["--root", str(work), "--record-file", rec, "push", "--tooling-only", *extra])


def _pc_run_present(work):
    (work / "tools").mkdir(exist_ok=True)
    _commit(work, "tools/pc_run.py", "# fixture: the tree has a pc_run\n")
    _git(work, "push", "-q", "origin", "main")
    _git(work, "fetch", "-q", "origin")


def test_tooling_push_refused_when_an_untouched_test_breaks(tmp_path, pair_seed, monkeypatch, capsys):
    work, base, rec = _scripts_repo(tmp_path, pair_seed)
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    calls = []
    monkeypatch.setattr(mra, "run_logged", _fake_pc_run(calls), raising=False)
    tip = _commit(work, "scripts/x.py", "def f():\n    return 2\n")   # breaks scripts/tests/test_x.py, which this tip does not touch
    assert _push(work, rec) == 1
    out = capsys.readouterr().out
    assert "PUSH REFUSED" in out and "scripts/tests/test_x.py::test_f" in out and "contracts" in calls
    assert _git(work, "ls-remote", "origin", "main").split()[0] == base   # nothing landed
    assert tip not in mra.load(rec)


def test_green_tooling_push_lands_and_records_pass(tmp_path, pair_seed, monkeypatch):
    work, base, rec = _scripts_repo(tmp_path, pair_seed)
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    calls = []
    monkeypatch.setattr(mra, "run_logged", _fake_pc_run(calls), raising=False)
    _commit(work, "scripts/tests/test_y.py", "def test_y():\n    assert True\n")
    tip = _commit(work, "scripts/y.py", "Y = 1\n")
    assert _push(work, rec) == 0
    assert _git(work, "ls-remote", "origin", "main").split()[0] == tip
    assert sorted(calls) == ["contracts", "lint", "pytest:scripts/tests/test_y.py"]   # merge_run's tooling-only rows, same test selection
    r = mra.load(rec)[tip]
    assert r["status"] == "PASS" and r["note"].startswith("inherited") and "contracts row" in r["note"]
    st, _ = mra.state_of(tip, 0, mra.load(rec), 1e12, 30)
    assert st == "OK"   # no PENDING window for a tip pushed through the row


@pytest.mark.parametrize("rc,text", [(77, "[pc_run] repo=work\n"), (127, ""), (1, "Traceback\nModuleNotFoundError: No module named 'smoke_lib'\n")])
def test_tooling_push_infra_is_no_verdict_never_fail(tmp_path, pair_seed, monkeypatch, capsys, rc, text):
    work, base, rec = _scripts_repo(tmp_path, pair_seed)
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    monkeypatch.setattr(mra, "run_logged", _fake_pc_run([], rcs={"contracts": rc}, texts={"contracts": text}), raising=False)
    tip = _commit(work, "scripts/y.py", "Y = 1\n")
    assert _push(work, rec) == mra.INFRA_RC
    out = capsys.readouterr().out
    assert "NO_VERDICT" in out and "FAIL" not in out.replace("NO_VERDICT", "")
    assert _git(work, "ls-remote", "origin", "main").split()[0] == base
    assert mra.load(rec).get(tip, {}).get("status") != "FAIL"


def test_tooling_push_reuses_a_pass_receipt(tmp_path, pair_seed, monkeypatch, capsys):
    work, base, rec = _scripts_repo(tmp_path, pair_seed)
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    reused = "[pc_run] repo=work\n[pc_run] row=contracts reused PASS receipt (same tree abc) saved=140s log=E:/x/contracts.log\n"
    monkeypatch.setattr(mra, "run_logged", _fake_pc_run([], rcs={"contracts": 0}, texts={"contracts": reused}), raising=False)
    tip = _commit(work, "scripts/y.py", "Y = 1\n")
    assert _push(work, rec) == 0
    out = capsys.readouterr().out
    assert "reused contracts" in out and "E:/x/contracts.log" in out
    assert _git(work, "ls-remote", "origin", "main").split()[0] == tip


def test_known_red_passes_only_ids_red_on_origin_main_too(tmp_path, pair_seed, monkeypatch, capsys):
    work, base, rec = _scripts_repo(tmp_path, pair_seed, base_ret="2")   # origin/main is already red on test_x
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    monkeypatch.setenv("MC2_W135_QUEUE", str(tmp_path / "W135.txt"))
    monkeypatch.setattr(mra, "run_logged", _fake_pc_run([]), raising=False)
    tip = _commit(work, "scripts/y.py", "Y = 1\n")
    assert _push(work, rec) == 1                                                       # red, no waiver
    assert _push(work, rec, "--known-red", "scripts/tests/test_other.py::test_z") == 1   # waiver does not cover the red id
    assert _push(work, rec, "--known-red", "scripts/tests/test_x.py::test_f") == 0
    assert _git(work, "ls-remote", "origin", "main").split()[0] == tip
    assert "scripts/tests/test_x.py::test_f" in (tmp_path / "W135.txt").read_text(encoding="utf-8")
    assert mra.load(rec).get(tip, {}).get("status") != "PASS"   # a red main is not called green


def test_known_red_refused_when_the_id_is_green_on_origin_main(tmp_path, pair_seed, monkeypatch, capsys):
    work, base, rec = _scripts_repo(tmp_path, pair_seed)   # base green
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    monkeypatch.setenv("MC2_W135_QUEUE", str(tmp_path / "W135.txt"))
    monkeypatch.setattr(mra, "run_logged", _fake_pc_run([]), raising=False)
    _commit(work, "scripts/x.py", "def f():\n    return 2\n")   # this tip MADE it red
    assert _push(work, rec, "--known-red", "scripts/tests/test_x.py::test_f") == 1
    assert "green on origin/main" in capsys.readouterr().out
    assert _git(work, "ls-remote", "origin", "main").split()[0] == base


def test_quick_run_uses_the_contracts_row_when_the_tree_has_pc_run(tmp_path, pair_seed, monkeypatch):
    work, base, rec = _scripts_repo(tmp_path, pair_seed)
    _pc_run_present(work)
    mra.record(_git(work, "rev-parse", "HEAD"), "PASS", path=rec)
    tip = _commit(work, "scripts/x.py", "def f():\n    return 2\n")
    _git(work, "push", "-q", "origin", "main")
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    calls = []
    monkeypatch.setattr(mra, "run_logged", _fake_pc_run(calls), raising=False)
    monkeypatch.setattr(mra, "run_gate", lambda cmd, cwd: 0 if "callers.py" in " ".join(cmd) else (_ for _ in ()).throw(AssertionError(cmd)))
    assert mra.main(["--root", str(work), "--record-file", rec, "verify"]) == 1
    r = mra.load(rec)[tip]
    assert r["status"] == "FAIL" and "contracts" in r["note"] and "contracts" in calls


def test_contracts_row_cap_fits_the_board_it_runs(monkeypatch):
    # 12-17: 600 s was a certain timeout (NO_VERDICT) whenever pc_run ran the full board (913-2083 s measured); scoped boards keep 600 s.
    assert mra.row_timeout(["tools/ops/dispatch.py", "scripts/tests/test_dispatch.py"]) == mra.CONTRACTS_ROW_TIMEOUT
    assert mra.row_timeout(["scripts/merge_gate.py"]) == mra.CONTRACTS_ROW_TIMEOUT       # gate tooling is scoped since 12-17
    for floor in ("scripts/check-contracts.sh", "scripts/run_tools_tests.py", "CMakeLists.txt", "conftest.py"):
        assert mra.row_timeout(["tools/x.py", floor]) == mra.CONTRACTS_FULL_ROW_TIMEOUT, floor
    assert mra.row_timeout([f"tools/f{i}.py" for i in range(400)]) == mra.CONTRACTS_FULL_ROW_TIMEOUT
    assert mra.CONTRACTS_FULL_ROW_TIMEOUT >= 2 * 1080


def test_post_push_check_scopes_the_board_to_the_last_full_pass(tmp_path, pair_seed, monkeypatch):
    # The quick check against the last full PASS used to run every pytest module against the parked branch (MC2_CONTRACTS_FULL alone).
    work, base, rec = _scripts_repo(tmp_path, pair_seed)
    _pc_run_present(work)
    passed = _git(work, "rev-parse", "HEAD")
    _commit(work, "scripts/y.py", "Y = 1\n")
    _git(work, "push", "-q", "origin", "main")
    _git(work, "fetch", "-q", "origin")
    _commit(work, "scripts/z.py", "Z = 1\n")
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    monkeypatch.delenv("MC2_GATE_BASE", raising=False)
    monkeypatch.delenv("MC2_CONTRACTS_FULL", raising=False)  # 12-19: a FULL-board verify exports it to its pytest; contracts_row must add neither
    seen = {}

    def run(argv, cwd, log, timeout, env=None):
        row = argv[argv.index("--") + 1]
        seen[row] = (dict(env or {}), timeout)
        with open(log, "w", encoding="utf-8") as f:
            f.write("[pc_run] repo=work\n")
        return 0
    monkeypatch.setattr(mra, "run_logged", run, raising=False)
    assert mra.contracts_row(str(work), passed)[0] == 0
    env, timeout = seen["contracts"]
    assert env.get("MC2_CONTRACTS_FULL") == "1" and env.get("MC2_GATE_BASE") == passed and timeout == mra.CONTRACTS_ROW_TIMEOUT
    seen.clear()
    assert mra.contracts_row(str(work), "origin/main")[0] == 0                           # a push: pc_run scopes to origin/main itself
    assert "MC2_GATE_BASE" not in seen["contracts"][0] and "MC2_CONTRACTS_FULL" not in seen["contracts"][0]


def test_tooling_push_runs_the_whole_tree_ratchets_and_a_red_one_refuses_with_an_alarm(tmp_path, pair_seed, monkeypatch, capsys):
    """12-17: 73310fc252 (pak_pin.py) and b33a4c4843 (row_watchdog.py) pushed tooling-only without test_new_drive_paths / background_launch,
    which their scoped board never selected; main went red and the next merges failed on it. A push that changes any .py runs the ratchets
    in its pytest row; a red push is refused with the tooling_push_red alarm (state/guard-alarms + a W135 GUARD line)."""
    work, base, rec = _scripts_repo(tmp_path, pair_seed)
    _commit(work, "scripts/tests/test_new_drive_paths.py", "def test_ratchet():\n    assert True\n")
    _git(work, "push", "-q", "origin", "main")
    _git(work, "fetch", "-q", "origin")
    mra.record(mra.rev(str(work), "HEAD"), "PASS", path=rec)
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    ops = tmp_path / "alarm-ops"
    monkeypatch.setenv("MC2_SLOT_LOCK_OPS", str(ops))
    ratchet_row = "pytest:scripts/tests/test_new_drive_paths.py"
    red = "FAILED scripts/tests/test_new_drive_paths.py::test_ratchet - scripts/z.py: 1 hardcoded drive path(s)\n"
    calls = []
    monkeypatch.setattr(mra, "run_logged", _fake_pc_run(calls, rcs={ratchet_row: 1}, texts={ratchet_row: "[pc_run] repo=work\n" + red}),
                        raising=False)
    head = _git(work, "ls-remote", "origin", "main").split()[0]
    _commit(work, "scripts/z.py", "Z = 'A:/somewhere'\n")              # touches no test, yet a whole-tree ratchet judges it
    assert _push(work, rec) == 1
    assert ratchet_row in calls
    assert "PUSH REFUSED" in capsys.readouterr().out
    assert _git(work, "ls-remote", "origin", "main").split()[0] == head      # nothing landed
    alarm = json.loads((ops / "state" / "guard-alarms" / "tooling_push_red.json").read_text(encoding="utf-8"))
    assert "test_new_drive_paths.py::test_ratchet" in alarm["detail"]
    assert "GUARD TOOLING_PUSH_RED" in (ops / "W135-queue.txt").read_text(encoding="utf-8")


# ---- Astra HIGH 12-19 #108 #109 #110: the tooling push judges the pushed commit, keeps every row's outcome, and trusts only a completed test failure ----
def test_tooling_push_judges_the_committed_tree_not_a_dirty_worktree(tmp_path, pair_seed, monkeypatch, capsys):
    """#108: HEAD holds a broken script, an uncommitted edit fixes it; the row must run on the committed tree and refuse the push."""
    work, base, rec = _scripts_repo(tmp_path, pair_seed)
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    monkeypatch.setattr(mra, "run_logged", _fake_pc_run([]), raising=False)
    _commit(work, "scripts/x.py", "def f():\n    return 2\n")                   # committed: breaks test_x
    (work / "scripts" / "x.py").write_text("def f():\n    return 1\n", encoding="utf-8")   # uncommitted fix
    assert _push(work, rec) == 1
    assert "PUSH REFUSED" in capsys.readouterr().out
    assert _git(work, "ls-remote", "origin", "main").split()[0] == base


def test_known_red_push_refused_when_another_row_has_no_verdict(tmp_path, pair_seed, monkeypatch, capsys):
    """#109: contracts is red on an allowed id while the pytest row timed out: the timeout must not be lost behind RED."""
    work, base, rec = _scripts_repo(tmp_path, pair_seed, base_ret="2")
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    monkeypatch.setenv("MC2_W135_QUEUE", str(tmp_path / "W135.txt"))
    monkeypatch.setattr(mra, "run_logged", _fake_pc_run([], rcs={"pytest:scripts/tests/test_y.py": 124}), raising=False)
    _commit(work, "scripts/tests/test_y.py", "def test_y():\n    assert True\n")
    _commit(work, "scripts/y.py", "Y = 1\n")
    assert _push(work, rec, "--known-red", "scripts/tests/test_x.py::test_f") == mra.INFRA_RC
    assert "NO_VERDICT" in capsys.readouterr().out
    assert _git(work, "ls-remote", "origin", "main").split()[0] == base


def test_base_reds_collection_error_is_no_verdict_not_red(tmp_path, pair_seed, monkeypatch):
    """#110: pytest exit 2 (collection/import error) never ran the requested test: it must not waive the id via --known-red."""
    work, gated = _clone_pair(tmp_path, pair_seed)
    (work / "scripts" / "tests").mkdir(parents=True)
    base = _commit(work, "scripts/tests/test_z.py", "import module_that_does_not_exist_zz\n\n\ndef test_f():\n    pass\n")
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    with pytest.raises(RuntimeError):
        mra.base_reds(str(work), base, ["scripts/tests/test_z.py::test_f"], str(tmp_path / "state" / "rec.json"))


def test_base_reds_requires_the_exact_node_to_have_failed(tmp_path, pair_seed, monkeypatch):
    work, gated = _clone_pair(tmp_path, pair_seed)
    (work / "scripts" / "tests").mkdir(parents=True)
    base = _commit(work, "scripts/tests/test_z.py", "def test_f():\n    assert False\n\n\ndef test_g():\n    assert True\n")
    monkeypatch.setenv("MC2_VERIFY_TMP", str(tmp_path))
    rec = str(tmp_path / "state" / "rec.json")
    assert mra.base_reds(str(work), base, ["scripts/tests/test_z.py::test_f", "scripts/tests/test_z.py::test_g"], rec) == {"scripts/tests/test_z.py::test_f"}
