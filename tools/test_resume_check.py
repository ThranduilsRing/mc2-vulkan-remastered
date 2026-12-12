"""Tests for tools/resume_check.py: a synthetic repo + ops dir reproducing the VEG-06.2 and orphan-reap-1 failure shapes."""
import os
import subprocess
import sys
import time

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "scripts"))
import console_child  # noqa: E402
import resume_check as rc  # noqa: E402


def g(root, *a):
    return console_child.run_console(subprocess.run, ["git", "-C", str(root), "-c", "user.name=t", "-c", "user.email=t@t", *a], check=True,
                                     capture_output=True, text=True).stdout.strip()


def commit(root, name):
    (root / name).write_text(name)
    g(root, "add", name)
    g(root, "commit", "-qm", f"add {name}")
    return g(root, "rev-parse", "HEAD")


@pytest.fixture
def world(tmp_path):
    repo = tmp_path / "repo"
    repo.mkdir()
    g(repo, "init", "-q", "-b", "main")
    commit(repo, "base")
    g(repo, "update-ref", "refs/remotes/origin/main", "HEAD")
    ops = tmp_path / "ops"
    (ops / "state").mkdir(parents=True)
    (ops / "state" / "NOW.md").write_text("NOW 2026-12-11 22:00:00 (generated)\nMERGE-PENDING 0\n")
    return repo, ops, tmp_path


def run(world, **kw):
    repo, ops, _ = world
    return rc.run(str(repo), str(ops), "origin/main", 40, **kw)


def kinds(rep):
    return [f.split(":")[0] for f in rep.findings]


def test_clean_state_has_no_findings(world):
    assert run(world).findings == []


def test_expired_lease_and_unparseable_lease(world):
    repo, ops, _ = world
    (ops / "state" / "pc-hold.until").write_text("2020-01-01T00:00\n")
    (ops / "state" / "live.until").write_text(str(int(time.time()) + 3600))
    (ops / "state" / "junk.until").write_text("soon")
    rep = run(world)
    assert sorted(kinds(rep)) == ["BAD-LEASE", "STALE-LEASE"]
    assert "live.until" in "\n".join(rep.info)


def test_hold_citing_expired_lease(world):
    repo, ops, _ = world
    (ops / "state" / "pc-hold.until").write_text("2020-01-01T00:00")
    (ops / "W135-queue.txt").write_text("12:00 PC HOLD (lease state/pc-hold.until) so the deploy finishes\n")
    assert "STALE-HOLD" in kinds(run(world))


def test_worktree_diverged_from_branch_is_the_veg_pattern(world):
    repo, ops, tmp = world
    g(repo, "checkout", "-qb", "claude/box-veg")
    first = commit(repo, "a")
    wt = tmp / "box-veg"
    g(repo, "worktree", "add", "-q", "--detach", str(wt), first)
    commit(wt, "fix")                                   # the reviewed fix exists only in the detached worktree
    g(repo, "checkout", "-q", "main")
    rep = run(world)
    assert "WORKTREE-DIVERGED" in kinds(rep)
    assert "box-veg" in rep.findings[0]


def test_pending_queue_entry_already_on_main_is_stale(world):
    repo, ops, _ = world
    g(repo, "checkout", "-qb", "lane1")
    tip = commit(repo, "x")
    g(repo, "checkout", "-q", "main")
    g(repo, "merge", "-q", "--ff-only", "lane1")
    g(repo, "update-ref", "refs/remotes/origin/main", "HEAD")
    (ops / "merge-queue.txt").write_text(f"lane1 {tip[:12]} CHECKED (done long ago)\n")
    assert "STALE-QUEUE" in kinds(run(world))


def test_done_claim_with_missing_commits(world):
    repo, ops, _ = world
    g(repo, "checkout", "-qb", "lane2")
    commit(repo, "y")
    tip = commit(repo, "z")
    g(repo, "checkout", "-q", "main")
    push = commit(repo, "other")
    g(repo, "update-ref", "refs/remotes/origin/main", "HEAD")
    (ops / "merge-queue.txt").write_text(f"DONE {push[:12]} pushed 12-11: lane2 {tip[:12]} CHECKED\n")
    rep = run(world)
    assert kinds(rep) == ["CLAIMED-MERGED-MISSING"]


def test_cli_exit_codes(world, capsys):
    repo, ops, _ = world
    assert rc.main(["--root", str(repo), "--ops", str(ops), "--no-fetch"]) == 0
    (ops / "state" / "old.until").write_text("1000000000")
    assert rc.main(["--root", str(repo), "--ops", str(ops), "--no-fetch"]) == 1
    assert "STALE-LEASE" in capsys.readouterr().out
    assert rc.main(["--root", str(repo), "--ops", str(ops), "--no-fetch", "--main", "nope"]) == 2
