"""tools/standing_tree.py: a check gets a whole clean tree at its commit without writing one each time."""
import contextlib
import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "scripts")]
import console_child  # noqa: E402
import standing_tree as st  # noqa: E402


def git(repo, *a):
    return console_child.run_console(subprocess.run, ["git", "-C", str(repo), *a], capture_output=True, text=True, check=True).stdout.strip()


def commit(repo, files, msg="c"):
    for rel, text in files.items():
        p = repo / rel
        if text is None:
            p.unlink()
            continue
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8", newline="\n")
    git(repo, "add", "-A")
    git(repo, "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", msg)
    return git(repo, "rev-parse", "HEAD")


@pytest.fixture
def repo(tmp_path, monkeypatch):
    monkeypatch.setattr(st, "SMALL_INDEX", 0)
    r = tmp_path / "repo"
    r.mkdir()
    git(r, "init", "-q", "-b", "main")
    a = commit(r, {"a.txt": "one", "dir/b.txt": "b", "old/c.txt": "c", ".gitignore": "*.log\n"})
    b = commit(r, {"a.txt": "two", "old/c.txt": None, "new/d.txt": "d"})
    return r, a, b, tmp_path / "scratch"


def files(tree):
    return sorted(p.relative_to(tree).as_posix() for p in Path(tree).rglob("*") if p.is_file() and ".git" not in p.relative_to(tree).parts)


def test_second_use_writes_only_the_files_that_differ(repo):
    r, a, b, scratch = repo
    with st.checkout(str(r), a, str(scratch)) as t1:
        assert files(t1) == [".gitignore", "a.txt", "dir/b.txt", "old/c.txt"]
        before = os.stat(os.path.join(t1, "dir/b.txt"))
    with st.checkout(str(r), b, str(scratch)) as t2:
        assert t2 == t1
        after = os.stat(os.path.join(t2, "dir/b.txt"))
        assert (before.st_ino, before.st_mtime_ns) == (after.st_ino, after.st_mtime_ns)   # not written again
        assert files(t2) == [".gitignore", "a.txt", "dir/b.txt", "new/d.txt"]
        assert not os.path.isdir(os.path.join(t2, "old"))
        assert Path(t2, "a.txt").read_text() == "two"


def test_what_a_check_left_behind_is_gone(repo, tmp_path):
    r, a, _b, scratch = repo
    shared = tmp_path / "shared"
    shared.mkdir()
    (shared / "keep").write_text("keep")
    with st.checkout(str(r), a, str(scratch)) as t:
        Path(t, "a.txt").write_text("changed")
        Path(t, "dir/b.txt").unlink()
        Path(t, "x.log").write_text("ignored")
        Path(t, "junk/deep").mkdir(parents=True)
        Path(t, "junk/deep/f").write_text("f")
        Path(t, "empty").mkdir()
        git(t, "config", "core.bare", "false")
        git(t, "config", "check.left", "1")
        if os.name == "nt":
            import _winapi
            _winapi.CreateJunction(str(shared), os.path.join(t, "link"))
            _winapi.CreateJunction(str(shared), os.path.join(t, "dir", "link"))
    with st.checkout(str(r), a, str(scratch)) as t2:
        assert t2 == t
        assert files(t2) == [".gitignore", "a.txt", "dir/b.txt", "old/c.txt"] and Path(t2, "a.txt").read_text() == "one"
        assert sorted(os.listdir(t2)) == [".git", ".gitignore", "a.txt", "dir", "old"]
        assert os.listdir(os.path.join(t2, "dir")) == ["b.txt"]
        assert "check.left" not in Path(t2, ".git/config").read_text()
    assert (shared / "keep").read_text() == "keep"   # a link goes, never what it points at


def test_two_at_once_get_two_trees(repo):
    r, a, b, scratch = repo
    with st.checkout(str(r), a, str(scratch)) as one, st.checkout(str(r), b, str(scratch)) as two:
        assert one != two
        assert Path(one, "a.txt").read_text() == "one" and Path(two, "a.txt").read_text() == "two"


def test_all_trees_busy_falls_back_to_a_temporary_clone(repo, monkeypatch):
    r, a, _b, scratch = repo
    monkeypatch.setattr(st, "TREES", 1)
    with st.checkout(str(r), a, str(scratch)), st.checkout(str(r), a, str(scratch)) as extra:
        assert os.path.basename(os.path.dirname(extra)).startswith("lane-lint-") and files(extra)
    assert not os.path.exists(extra)


@pytest.mark.parametrize("damage", ["lock", "index", "no-git", "config"])
def test_a_damaged_tree_is_cloned_again(repo, damage, capsys):
    r, a, b, scratch = repo
    with st.checkout(str(r), a, str(scratch)) as t:
        pass
    if damage == "lock":
        Path(t, ".git/index.lock").write_text("")
    elif damage == "index":
        Path(t, ".git/index").write_bytes(b"broken")
    elif damage == "no-git":
        st.rmtree_force(os.path.join(t, ".git"))
    else:
        os.unlink(t + ".config")
    with st.checkout(str(r), b, str(scratch)) as t2:
        assert t2 == t and files(t2) == [".gitignore", "a.txt", "dir/b.txt", "new/d.txt"]
    assert "cloned again" in capsys.readouterr().out


def test_branches_of_the_caller_are_current(repo):
    r, a, b, scratch = repo
    git(r, "branch", "gone", a)
    with st.checkout(str(r), a, str(scratch)) as t:
        assert git(t, "rev-parse", "gone") == a and git(t, "rev-parse", "origin/main") == b
    git(r, "branch", "-D", "gone")
    git(r, "branch", "gone/below", b)
    c = commit(r, {"a.txt": "three"})
    with st.checkout(str(r), a, str(scratch)) as t2:
        assert t2 == t
        assert git(t2, "rev-parse", "main") == c == git(t2, "rev-parse", "origin/main") and git(t2, "rev-parse", "gone/below") == b
        assert git(t2, "branch", "--list", "gone") == ""


def test_a_tree_taken_from_a_standing_tree_comes_from_the_same_pool(repo, monkeypatch):
    """base_rot gets the lint tree as its root. 12-22: each such tree got a pool of its own."""
    r, a, b, scratch = repo
    with st.checkout(str(r), b, str(scratch)) as lint, st.checkout(lint, a, str(scratch), "lane-base-") as base:
        assert os.path.dirname(base) == os.path.dirname(lint) and base != lint and Path(base, "a.txt").read_text() == "one"
        alternates = Path(base, ".git/objects/info/alternates").read_text()
        assert "standing-trees" not in alternates and git(base, "config", "remote.origin.url") == str(r)
        monkeypatch.setattr(st, "TREES", 2)
        with st.checkout(base, b, str(scratch)) as extra, st.checkout(extra, a, str(scratch)) as more:   # temporary clones too
            assert "standing-trees" not in Path(more, ".git/objects/info/alternates").read_text()
    assert len(os.listdir(scratch / "standing-trees")) == 1


def test_base_rot_from_a_standing_tree_makes_no_second_pool(repo, monkeypatch):
    import lane_precheck
    r, _a, _b, scratch = repo
    monkeypatch.setattr(lane_precheck, "precheck_scratch_base", lambda root: str(scratch))
    base = commit(r, {"check.py": "print('FAILED tests/x.py::t - old fault')\nraise SystemExit(1)\n"})
    tip = commit(r, {"a.txt": "three"})

    def runner(root, cmd, env=None):
        return console_child.run_console(subprocess.run, [sys.executable, "check.py"], cwd=root, capture_output=True, text=True)
    with st.checkout(str(r), tip, str(scratch)) as lint:
        cmd = [sys.executable, "check.py"]
        assert lane_precheck.base_rot(lint, base, "check", cmd, runner(lint, cmd), runner)
    assert len(os.listdir(scratch / "standing-trees")) == 1 and not list(Path(lint).rglob("standing-trees"))


def test_only_names_that_moved_are_written(repo, monkeypatch):
    r, a, b, scratch = repo
    git(r, "tag", "v1", a)
    with st.checkout(str(r), a, str(scratch)) as t:
        assert git(t, "rev-parse", "v1") == a
    sent = []
    real = st._update_refs
    monkeypatch.setattr(st, "_update_refs", lambda tree, lines: sent.extend(lines) or real(tree, lines))
    with st.checkout(str(r), b, str(scratch)):
        assert sent == []
    git(r, "tag", "-d", "v1")
    git(r, "branch", "new", a)
    with st.checkout(str(r), b, str(scratch)) as t:
        assert sorted(sent) == ["delete refs/tags/v1", f"update refs/heads/new {a}", f"update refs/remotes/origin/new {a}"]
        assert git(t, "for-each-ref", "refs/tags") == ""


def test_an_error_in_the_block_frees_the_tree(repo):
    r, a, _b, scratch = repo
    with contextlib.suppress(ValueError), st.checkout(str(r), a, str(scratch)) as t:
        raise ValueError
    with st.checkout(str(r), a, str(scratch)) as t2:
        assert t2 == t


def test_a_tree_nobody_used_for_days_is_deleted(repo):
    r, a, _b, scratch = repo
    with st.checkout(str(r), a, str(scratch)) as one, st.checkout(str(r), a, str(scratch)) as two:
        pass
    os.utime(two + ".config", (1, 1))
    with st.checkout(str(r), a, str(scratch)) as t:
        assert t == one and not os.path.exists(two)


def test_a_small_repo_gets_no_standing_tree(repo, monkeypatch):
    r, a, _b, scratch = repo
    monkeypatch.setattr(st, "SMALL_INDEX", 1 << 20)
    scratch.mkdir()
    with st.checkout(str(r), a, str(scratch)) as t:
        assert files(t)
    assert os.listdir(scratch) == []
