"""Tests for tools/merge_receipt_check.py: synthetic repos plus the audit fixtures (skipped when the objects are absent)."""
import os
import subprocess
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "scripts"))
import console_child  # noqa: E402
import merge_receipt_check as mrc  # noqa: E402

REPO = os.path.abspath(os.path.join(HERE, ".."))


def g(root, *a):
    return console_child.run_console(subprocess.run, ["git", "-C", str(root), "-c", "user.name=t", "-c", "user.email=t@t", *a], check=True,
                                     capture_output=True, text=True).stdout.strip()


def commit(root, name, text="x"):
    (root / name).write_text(text)
    g(root, "add", name)
    g(root, "commit", "-qm", f"add {name}")
    return g(root, "rev-parse", "HEAD")


@pytest.fixture
def repo(tmp_path):
    g(tmp_path, "init", "-q", "-b", "main")
    commit(tmp_path, "base")
    g(tmp_path, "update-ref", "refs/remotes/origin/main", "HEAD")
    return tmp_path


def test_unmerged_commits_fail_and_are_listed(repo):
    g(repo, "checkout", "-qb", "lane")
    a = commit(repo, "a")
    b = commit(repo, "b")
    rc = mrc.check(str(repo), b, branch="lane")
    assert not rc.ok
    assert [s for s, _ in rc.missing] == [a, b]


def test_pre_phase_skips_cherry(repo):
    g(repo, "checkout", "-qb", "lane")
    b = commit(repo, "b")
    assert mrc.check(str(repo), b, branch="lane", phase="pre").ok


def test_branch_tip_differs_from_reviewed(repo):
    g(repo, "checkout", "-qb", "lane")
    a = commit(repo, "a")
    commit(repo, "b")
    rc = mrc.check(str(repo), a, branch="lane", phase="pre")
    assert not rc.ok and "branch lane tip" in rc.problems[0]


def test_branch_only_on_origin_uses_remote_ref(repo):
    """12-17 merge-1217-173141 handed back 199g: its branch existed only as origin/<branch> in the merge repo -> 'does not exist'."""
    g(repo, "checkout", "-qb", "lane")
    a = commit(repo, "a")
    b = commit(repo, "b")
    g(repo, "checkout", "-q", "main")
    g(repo, "update-ref", "refs/remotes/origin/lane", b)
    g(repo, "branch", "-D", "lane")
    assert mrc.check(str(repo), b, branch="lane", phase="pre").ok
    rc = mrc.check(str(repo), a, branch="lane", phase="pre")   # origin/<branch> must still equal the reviewed sha
    assert not rc.ok and "tip" in rc.problems[0]
    rc = mrc.check(str(repo), b, branch="gone", phase="pre")
    assert not rc.ok and "does not exist" in rc.problems[0]


def test_worktree_head_differs_from_reviewed(repo, tmp_path_factory):
    g(repo, "checkout", "-qb", "lane")
    a = commit(repo, "a")
    wt = tmp_path_factory.mktemp("wt") / "w"
    g(repo, "worktree", "add", "-q", "--detach", str(wt), a)
    b = commit(wt, "b")                      # the worktree moved on; the branch still sits at a
    rc = mrc.check(str(repo), a, branch="lane", worktree=str(wt), phase="pre")
    assert not rc.ok and any("worktree" in p for p in rc.problems)
    assert mrc.check(str(repo), b, worktree=str(wt), phase="pre").ok


def test_rebased_commits_pass_by_patch_equivalence(repo):
    g(repo, "checkout", "-qb", "lane")
    commit(repo, "a")
    tip = commit(repo, "b")
    g(repo, "checkout", "-q", "main")
    g(repo, "cherry-pick", "lane~1", "lane")           # new shas, same patches
    g(repo, "update-ref", "refs/remotes/origin/main", "HEAD")
    rc = mrc.check(str(repo), tip, branch="lane")
    assert rc.ok and rc.missing == []


def test_unresolvable_reviewed_raises(repo):
    with pytest.raises(mrc.RefError):
        mrc.check(str(repo), "deadbeef" * 5)


def test_cli_exit_codes_and_final_line(repo, capsys):
    g(repo, "checkout", "-qb", "lane")
    tip = commit(repo, "a")
    assert mrc.main(["--root", str(repo), "--reviewed", tip, "--item", "x"]) == 1
    out = capsys.readouterr().out
    assert "MISSING from main" in out and "RECEIPT FAIL x" in out
    assert mrc.main(["--root", str(repo), "--reviewed", "nope"]) == 2


def _have(*shas):
    return all(console_child.run_console(subprocess.run, ["git", "-C", REPO, "cat-file", "-e", s + "^{commit}"], capture_output=True).returncode == 0
               for s in shas)


@pytest.mark.skipif(not _have("49f414558b", "9e522a3896", "4904ddad2e"), reason="VEG-06.2 objects not in this clone")
def test_fixture_veg_062_fails_with_two_missing_commits():
    rc = mrc.check(REPO, "49f414558b", item="VEG-06.2", main="4904ddad2e")
    assert not rc.ok
    assert sorted(s[:10] for s, _ in rc.missing) == ["49f414558b", "9e522a3896"]


@pytest.mark.skipif(not _have("c7c81b9998", "4904ddad2e"), reason="orphan-reap-1 objects not in this clone")
def test_fixture_orphan_reap_1_passes_as_already_landed():
    rc = mrc.check(REPO, "c7c81b9998", item="orphan-reap-1", main="4904ddad2e")
    assert rc.ok and rc.missing == []


def test_tag_named_like_branch_does_not_stand_in_for_branch_tip(repo):
    """#119: tag `lane` at reviewed A, branch `lane` at unreviewed B: rev-parse prefers the tag and used to PASS."""
    g(repo, "checkout", "-qb", "lane")
    a = commit(repo, "a")
    g(repo, "tag", "lane", a)
    commit(repo, "b")
    rc = mrc.check(str(repo), a, branch="lane", phase="pre")
    assert not rc.ok and "branch lane tip" in rc.problems[0]


def test_tag_does_not_hide_remote_branch(repo):
    """#119: with only a tag `lane` and origin/lane at another commit, the remote fallback must still decide."""
    g(repo, "checkout", "-qb", "lane")
    a = commit(repo, "a")
    b = commit(repo, "b")
    g(repo, "checkout", "-q", "main")
    g(repo, "update-ref", "refs/remotes/origin/lane", b)
    g(repo, "branch", "-D", "lane")
    g(repo, "tag", "lane", a)
    rc = mrc.check(str(repo), a, branch="lane", phase="pre")
    assert not rc.ok and "tip" in rc.problems[0]
    assert mrc.check(str(repo), b, branch="lane", phase="pre").ok


def test_qualified_branch_names_are_accepted(repo):
    g(repo, "checkout", "-qb", "lane")
    b = commit(repo, "b")
    assert mrc.check(str(repo), b, branch="refs/heads/lane", phase="pre").ok
    assert mrc.check(str(repo), b, branch="refs/remotes/origin/lane", phase="pre").ok


def test_merge_commit_with_conflict_resolution_missing_from_main_fails(repo):
    """#118: main has both parents' changes (cherry shows no '+') but not the reviewed merge's own resolution."""
    g(repo, "checkout", "-qb", "side")
    commit(repo, "s", "side")
    g(repo, "checkout", "-q", "main")
    commit(repo, "m", "main")
    g(repo, "checkout", "-qb", "lane")
    g(repo, "merge", "-q", "--no-ff", "--no-commit", "side")
    (repo / "resolution").write_text("only in the merge")
    g(repo, "add", "resolution")
    g(repo, "commit", "-qm", "merge side")
    merged = g(repo, "rev-parse", "HEAD")
    # main receives both parents' commits by cherry-pick (patch-equivalent) but not the merge result
    g(repo, "checkout", "-q", "main")
    g(repo, "cherry-pick", "side")
    g(repo, "update-ref", "refs/remotes/origin/main", "HEAD")
    rc = mrc.check(str(repo), merged, branch="lane")
    assert not rc.ok
    assert any(sha == merged for sha, _ in rc.missing) or any("merge" in p for p in rc.problems)


def test_merge_commit_landed_verbatim_passes(repo):
    g(repo, "checkout", "-qb", "side")
    commit(repo, "s", "side")
    g(repo, "checkout", "-q", "main")
    commit(repo, "m", "main")
    g(repo, "checkout", "-qb", "lane")
    g(repo, "merge", "-q", "--no-ff", "side", "-m", "merge side")
    merged = g(repo, "rev-parse", "HEAD")
    g(repo, "checkout", "-q", "main")
    g(repo, "merge", "-q", "--ff-only", "lane")
    g(repo, "update-ref", "refs/remotes/origin/main", "HEAD")
    assert mrc.check(str(repo), merged, branch="lane").ok
