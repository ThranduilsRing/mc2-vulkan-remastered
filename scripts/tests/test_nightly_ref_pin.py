"""nightly-ref-pin: the PC nightly tests the integration ref (origin/main), not the dead claude/play-1113 pin (12eec0e499), and a tested tree
that lacks a stage the tool tree asked for is a clear error instead of a merge_gate argparse exit with 0 rows (12-13 07:05)."""
import os
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import integration_ref  # noqa: E402
import nightly_gate  # noqa: E402


def _git(repo, *args):
    return nightly_gate.console_child.run_console(subprocess.run, ["git", "-C", str(repo), "-c", "user.name=T", "-c", "user.email=t@example.invalid", *args],
                          check=True, capture_output=True, text=True).stdout.strip()


def test_nightly_ref_is_the_integration_ref_not_the_old_play_pin():
    assert nightly_gate.NIFTY == integration_ref.name()
    assert "play-1113" not in nightly_gate.NIFTY and "nifty-mendeleev" not in nightly_gate.NIFTY


@pytest.fixture
def trees(monkeypatch, tmp_path):
    """main repo with an old commit A (what the stale worktree sits on) and the integration ref `integ` at B; ROOT = a worktree at A."""
    main, tree = tmp_path / "main", tmp_path / "nightly"
    main.mkdir()
    _git(main, "init", "-q")
    _git(main, "commit", "-q", "--allow-empty", "-m", "old")
    old = _git(main, "rev-parse", "HEAD")
    _git(main, "commit", "-q", "--allow-empty", "-m", "new")
    new = _git(main, "rev-parse", "HEAD")
    _git(main, "branch", "integ", new)
    _git(main, "worktree", "add", "-q", "--detach", str(tree), old)
    monkeypatch.setattr(nightly_gate, "MAIN_ROOT", str(main))
    monkeypatch.setattr(nightly_gate, "ROOT", str(tree))
    monkeypatch.setattr(nightly_gate, "NIFTY", "integ")
    steps = []

    def child(cmd, label):
        if cmd[0] == "git":
            return nightly_gate.console_child.run_console(subprocess.run, ["git", *cmd[1:]], cwd=tree, capture_output=True).returncode
        steps.append(label)
        return 0
    monkeypatch.setattr(nightly_gate, "run_child", child)
    return old, new, tree, steps


def test_prepare_worktree_lands_on_the_requested_sha_not_a_stale_one(trees):
    old, new, tree, steps = trees
    assert _git(tree, "rev-parse", "HEAD") == old
    assert nightly_gate.prepare_worktree() is None
    assert _git(tree, "rev-parse", "HEAD") == new
    assert steps and steps[-1] == "ninja_build"


def test_prepare_worktree_refuses_when_the_tree_is_not_at_the_requested_sha(trees, monkeypatch):
    old, new, tree, steps = trees
    real = nightly_gate.run_child
    monkeypatch.setattr(nightly_gate, "run_child", lambda cmd, label: 0 if "checkout" in cmd else real(cmd, label))   # checkout silently no-ops
    why = nightly_gate.prepare_worktree()
    assert why and old[:10] in why and new[:10] in why and "asked to test" in why
    assert not steps   # no provision/configure/build on the wrong tree


def test_prepare_worktree_refuses_an_unresolvable_ref(trees, monkeypatch):
    monkeypatch.setattr(nightly_gate, "NIFTY", "no-such-ref")
    assert "does not resolve" in nightly_gate.prepare_worktree()


def _tree_with_stages(tmp_path, names):
    (tmp_path / "scripts").mkdir()
    (tmp_path / "scripts" / "merge_gate.py").write_text(f"def plan(jobs):\n    return [(n, [], {{}}) for n in {names!r}]\n")
    return str(tmp_path)


def test_stage_mismatch_names_the_missing_stages(monkeypatch, tmp_path):
    root = _tree_with_stages(tmp_path, ["deploy", "contracts", "determinism-mc2_01"])
    monkeypatch.setattr(nightly_gate, "git", lambda *a, cwd=None: "12eec0e499")
    assert nightly_gate.missing_stages(["deploy", "determinism-mc2_10-stock"], root) == ["determinism-mc2_10-stock"]
    why = nightly_gate.stage_mismatch_reason(["deploy", "determinism-mc2_10-stock"], root)
    assert "stage list mismatch" in why and "determinism-mc2_10-stock" in why and "12eec0e499" in why and "Nothing was run" in why
    assert nightly_gate.stage_mismatch_reason(["deploy", "contracts"], root) is None


def test_unreadable_stage_list_is_an_error_not_a_pass(monkeypatch, tmp_path):
    monkeypatch.setattr(nightly_gate, "git", lambda *a, cwd=None: "")
    assert nightly_gate.missing_stages(["deploy"], str(tmp_path)) is None   # no scripts/merge_gate.py there
    assert "could not read the stage list" in nightly_gate.stage_mismatch_reason(["deploy"], str(tmp_path))


def test_the_real_tool_tree_knows_every_stage_it_plans():
    """Same tree on both sides (the correct post-fix situation): no mismatch for the nightly or weekly stage list."""
    for weekly in (False, True):
        assert nightly_gate.missing_stages(nightly_gate.stage_names(weekly), ROOT) == []
