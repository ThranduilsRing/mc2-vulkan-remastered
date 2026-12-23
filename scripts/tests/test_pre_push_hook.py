"""scripts/hooks/pre-push: a push into the repository itself is refused before the LFS step; any other push reaches that step."""
import os
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import console_child  # noqa: E402

HOOK = Path(__file__).resolve().parents[1] / "hooks/pre-push"


@pytest.fixture
def repo(tmp_path):
    """git(*args, at=...) in a repository with the hook and a stand-in for git-lfs; .lfs_calls() = the git-lfs calls in git's own trace.
    Not a note of the stand-in: without MSYSTEM (the merge runs so) Git for Windows puts its own folder first and the real git-lfs answers."""
    tools = tmp_path / "tools"
    tools.mkdir()
    trace = tmp_path / "trace.txt"
    (tools / "git-lfs").write_text("#!/bin/sh\ncat >/dev/null\n", newline="\n")
    (tools / "git-lfs").chmod(0o755)
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    env["GIT_TRACE"] = str(trace)
    env["PATH"] = str(tools) + os.pathsep + env["PATH"]

    def git(*args, at=tmp_path / "repo"):
        return console_child.run_console(subprocess.run, ["git", *args], cwd=at, env=env, capture_output=True, text=True, stdin=subprocess.DEVNULL)
    (tmp_path / "repo").mkdir()
    git("init", "-q", "-b", "main")
    hooks = tmp_path / "repo/.git/hooks"
    hooks.mkdir(exist_ok=True)
    shutil.copyfile(HOOK, hooks / "pre-push")
    (hooks / "pre-push").chmod(0o755)
    git("config", "core.hooksPath", str(hooks))
    git("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "--allow-empty", "-m", "one")
    git("worktree", "add", "-q", "--detach", str(tmp_path / "tree"))
    git.lfs_calls = lambda: [line.split("exec: ", 1)[1] for line in trace.read_text().splitlines() if "exec: git-lfs " in line]
    return git


@pytest.mark.parametrize("to", [".", "path", "url", "from a worktree", "worktree to repo"])
def test_a_push_into_the_repository_itself_is_refused(repo, tmp_path, to):
    home, tree = tmp_path / "repo", tmp_path / "tree"
    at = tree if "worktree" in to else home
    target = {"path": str(home), "url": home.as_uri(), "worktree to repo": str(home)}.get(to, ".")
    done = repo("push", target, "HEAD:refs/heads/moved", at=at)
    assert done.returncode and "REFUSED" in done.stderr and "git branch -f" in done.stderr
    assert repo.lfs_calls() == [] and repo("rev-parse", "--verify", "-q", "moved").returncode


def test_a_push_to_another_repository_goes_on_to_lfs(repo, tmp_path):
    repo("init", "-q", "--bare", str(tmp_path / "other.git"))
    repo("remote", "add", "origin", str(tmp_path / "other.git"))
    done = repo("push", "origin", "HEAD:refs/heads/main")
    assert done.returncode == 0, done.stderr
    calls = repo.lfs_calls()
    assert len(calls) == 1 and calls[0].startswith("git-lfs pre-push origin"), calls
