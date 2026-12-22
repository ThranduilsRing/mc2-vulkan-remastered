"""`git worktree remove --force` empties the folder a junction in the tree points at (12-21). console_child.run_console takes the links out first.
Every link here points at a folder this test made in its own tmp_path."""
import io
import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "tools")]
import console_child  # noqa: E402

pytestmark = pytest.mark.skipif(sys.platform != "win32", reason="Windows junctions")


def git(cwd, *args):
    return console_child.run_console(subprocess.run, ["git", "-c", "user.name=t", "-c", "user.email=t@t", *args], cwd=cwd, capture_output=True, text=True)


@pytest.fixture
def linked(tmp_path):
    """(repo, worktree with two links, the folder behind them)."""
    import _winapi
    repo, wt, data = tmp_path / "repo", tmp_path / "wt", tmp_path / "data"
    repo.mkdir()
    (data / "sub").mkdir(parents=True)
    (data / "keep.txt").write_text("keep")
    (data / "sub" / "deep.txt").write_text("deep")
    git(repo, "init", "-q")
    (repo / "a.txt").write_text("a")
    git(repo, "add", "a.txt")
    assert git(repo, "commit", "-qm", "a").returncode == 0
    assert git(repo, "worktree", "add", "-q", "--detach", str(wt)).returncode == 0
    (wt / "build" / "x").mkdir(parents=True)
    _winapi.CreateJunction(str(data), str(wt / "data"))
    _winapi.CreateJunction(str(data / "sub"), str(wt / "build" / "x" / "sub"))
    return repo, wt, data


def intact(data):
    return (data / "keep.txt").read_text() == "keep" and (data / "sub" / "deep.txt").read_text() == "deep"


@pytest.mark.parametrize("form", ["absolute", "relative to -C", "relative to cwd"])
def test_remove_leaves_the_folder_behind_a_link(linked, form, capfd):
    repo, wt, data = linked
    args, cwd = {"absolute": (["-C", str(repo), "worktree", "remove", "--force", str(wt)], None),
                 "relative to -C": (["-C", str(repo), "worktree", "remove", "--force", "../wt"], None),
                 "relative to cwd": (["worktree", "remove", "--force", "../wt"], str(repo))}[form]
    r = console_child.run_console(subprocess.run, ["git", *args], cwd=cwd, capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    assert not wt.exists() and intact(data)
    assert "took out the folder link" in capfd.readouterr().err


def test_a_link_that_cannot_be_removed_stops_git(linked, monkeypatch):
    repo, wt, data = linked

    def refuse(path):
        raise PermissionError(path)
    monkeypatch.setattr(console_child.os, "rmdir", refuse)
    with pytest.raises(PermissionError):
        console_child.run_console(subprocess.run, ["git", "-C", str(repo), "worktree", "remove", "--force", str(wt)], capture_output=True)
    assert wt.exists() and intact(data)


def test_pc_run_ab_cleanup(linked, monkeypatch, tmp_path):
    import pc_run
    repo, wt, data = linked
    ran = []

    def run_cmd(argv, ctx, log, timeout):
        ran.append(argv)
        assert argv[:3] == ["git", "-C", str(repo)] and not os.path.lexists(wt / "data"), "git runs (without run_console's guard) on a tree with a link"
        return git(repo, *argv[3:]).returncode
    monkeypatch.setattr(pc_run, "run_cmd", run_cmd)
    pc_run._ab_cleanup(type("Ctx", (), {"repo": repo})(), io.BytesIO(), wt, tmp_path / "none", True)
    assert ran and not wt.exists() and intact(data)


def test_test_repos_start_no_maintenance_process(tmp_path):
    env = dict(os.environ, GIT_TRACE="1")
    for args in (["init", "-q"], ["-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "--allow-empty", "-m", "x"]):
        r = console_child.run_console(subprocess.run, ["git", *args], cwd=tmp_path, env=env, capture_output=True, text=True)
        assert r.returncode == 0 and "maintenance run" not in r.stderr
    assert "built-in: git commit" in r.stderr   # the trace works
