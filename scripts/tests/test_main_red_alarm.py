"""main_red_alarm: merge-diff guard, post-push remote check and the red/unverified tick check (throwaway git repos only)."""
import os
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import console_child  # noqa: E402
import main_red_alarm as mra  # noqa: E402


def _git(repo, *args):
    r = console_child.run_console(subprocess.run, ["git", "-C", str(repo), *args], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return r.stdout.strip()


def _commit(repo, name, text):
    (repo / name).write_text(text, encoding="utf-8")
    _git(repo, "add", name)
    _git(repo, "-c", "user.email=t@t", "-c", "user.name=t", "commit", "-q", "-m", name)
    return _git(repo, "rev-parse", "HEAD")


def _clone_pair(tmp_path):
    bare = tmp_path / "bare.git"
    console_child.run_console(subprocess.run, ["git", "init", "-q", "--bare", "-b", "main", str(bare)], check=True)
    work = tmp_path / "work"
    console_child.run_console(subprocess.run, ["git", "clone", "-q", str(bare), str(work)], check=True)
    _git(work, "checkout", "-q", "-B", "main")
    gated = _commit(work, "a.txt", "1")
    _git(work, "push", "-q", "origin", "main")
    return work, gated


def test_guard_passes_when_pushed_main_is_the_gated_tree(tmp_path):
    work, gated = _clone_pair(tmp_path)
    assert mra.guard(str(work), gated, "origin/main", remote=True) == []


def test_guard_refuses_a_diff_that_was_not_gated(tmp_path):
    work, gated = _clone_pair(tmp_path)
    _commit(work, "b.txt", "extra hunk")
    _git(work, "push", "-q", "origin", "main")
    problems = mra.guard(str(work), gated, "origin/main")
    assert len(problems) == 1 and "b.txt" in problems[0] and "differs from the gated" in problems[0]


def test_guard_remote_flags_a_push_that_did_not_land(tmp_path):
    work, gated = _clone_pair(tmp_path)
    _commit(work, "c.txt", "local only")
    _git(work, "update-ref", "refs/remotes/origin/main", "HEAD")   # tracking ref ahead of the real remote
    problems = mra.guard(str(work), "origin/main", "origin/main", remote=True)
    assert len(problems) == 1 and "did not land" in problems[0]


def test_guard_unresolvable_ref(tmp_path):
    work, _ = _clone_pair(tmp_path)
    assert "cannot resolve" in mra.guard(str(work), "nope", "origin/main")[0]


def test_state_red_unverified_ok_pending():
    now = 10_000.0
    tip = "a" * 40
    assert mra.state_of(tip, now, {tip: {"status": "FAIL", "note": "pytest"}}, now, 30)[0] == "RED"
    assert mra.state_of(tip, 0, {tip: {"status": "PASS"}}, now, 30)[0] == "OK"
    assert mra.state_of(tip, now - 31 * 60, {}, now, 30)[0] == "UNVERIFIED"
    assert mra.state_of(tip, now - 5 * 60, {}, now, 30)[0] == "PENDING"
    assert mra.state_of(tip, 0, {"b" * 40: {"status": "FAIL"}}, now, 30)[0] == "UNVERIFIED"   # a record for another sha does not count


def test_record_roundtrip_and_check_exit_codes(tmp_path):
    work, _ = _clone_pair(tmp_path)
    rec = str(tmp_path / "state" / "verify.json")
    args = ["--root", str(work), "--record-file", rec]
    assert mra.main(args + ["check", "--max-age-min", "0"]) == 1             # old enough, unrecorded -> UNVERIFIED
    assert mra.main(args + ["check", "--max-age-min", "100000"]) == 0        # fresh -> pending
    tip = _git(work, "rev-parse", "origin/main")
    mra.record(tip, "FAIL", "gate failed", rec)
    assert mra.main(args + ["check"]) == 1
    mra.record(tip, "PASS", "", rec)
    assert mra.main(args + ["check"]) == 0


def test_verify_records_the_gate_result(tmp_path):
    work, _ = _clone_pair(tmp_path)
    rec = str(tmp_path / "v.json")
    args = ["--root", str(work), "--record-file", rec]
    tip = _git(work, "rev-parse", "origin/main")
    assert mra.main(args + ["verify", "--", sys.executable, "-c", "raise SystemExit(0)"]) == 0
    assert mra.load(rec)[tip]["status"] == "PASS"
    assert mra.main(args + ["verify", "--", sys.executable, "-c", "raise SystemExit(3)"]) == 1
    assert mra.load(rec)[tip]["status"] == "FAIL" and "exited 3" in mra.load(rec)[tip]["note"]
