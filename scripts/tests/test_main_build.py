"""tools/main_build.py: the merges keep their builds of main, comparisons take them instead of compiling (12-23: 19 such builds, 107 min, in one day)."""
import io
import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "tools")]
import console_child  # noqa: E402
import main_build as mb  # noqa: E402
import pc_run  # noqa: E402


def git(repo, *args):
    return console_child.run_console(subprocess.run, ["git", "-C", str(repo), "-c", "user.name=t", "-c", "user.email=t@t", *args], capture_output=True, text=True, check=True).stdout.strip()


@pytest.fixture()
def tree(tmp_path, monkeypatch):
    """A gated tree: a commit, and a build folder whose exe says which commit it was built from."""
    monkeypatch.setenv("MC2_MAIN_BUILDS", str(tmp_path / "store"))
    repo = tmp_path / "tree"
    (repo / mb.BUILD).mkdir(parents=True)
    git(repo, "init", "-q")
    (repo / ".gitignore").write_text(f"{mb.BUILD}/\n")
    git(repo, "add", ".gitignore")
    git(repo, "commit", "-qm", "0")
    import exe_fingerprint
    monkeypatch.setattr(exe_fingerprint, "extract", lambda exe: {"present": True, "sha": Path(exe).read_text().split()[0], "dirty": "dirty" in Path(exe).read_text()})
    monkeypatch.setattr(mb, "payload", lambda t: [Path("mc2.exe"), Path("x.dll")])
    return repo


def merge(repo, n, dirty=False, exe_of=None):
    """One more main, built and kept."""
    git(repo, "commit", "-q", "--allow-empty", "-m", str(n))
    head = git(repo, "rev-parse", "HEAD")
    (repo / mb.BUILD / "mc2.exe").write_text(f"{exe_of or head} {'dirty' if dirty else ''}")
    (repo / mb.BUILD / "x.dll").write_bytes(b"d" * 1000)
    os.utime(repo / mb.BUILD / "x.dll")
    said = mb.keep(repo)
    if (mb.store() / head).is_dir():
        os.utime(mb.store() / head, (n * 100, n * 100))
    return head, said


def test_the_last_builds_stay_and_an_equal_file_is_on_the_disk_once(tree, monkeypatch):
    monkeypatch.setattr(mb, "KEEP", 3)
    shas = [merge(tree, n)[0] for n in range(1, 6)]
    assert [p.name for p in mb.kept()] == shas[:1:-1]
    dlls = [p / mb.BUILD / "x.dll" for p in mb.kept()]
    assert len({d.stat().st_ino for d in dlls}) == 1 and dlls[0].read_bytes() == b"d" * 1000
    assert mb.size(mb.kept()) < 2000 and "is kept already" in mb.keep(tree)


def test_the_size_limit_removes_the_oldest_but_never_the_newest(tree, monkeypatch):
    monkeypatch.setattr(mb, "MAX_BYTES", 1)
    merge(tree, 1)
    head, said = merge(tree, 2)
    assert [p.name for p in mb.kept()] == [head] and "removed" in said


@pytest.mark.parametrize("wrong", [{"dirty": True}, {"exe_of": "f" * 40}])
def test_only_the_clean_build_of_the_trees_commit_is_kept(tree, wrong):
    assert merge(tree, 1, **wrong)[1].startswith("not kept") and not mb.kept()


def test_a_build_that_a_deploy_reads_is_not_removed(tree, monkeypatch):
    monkeypatch.setattr(mb, "KEEP", 1)
    old, _ = merge(tree, 1)
    with mb.build_for(old, tree) as folder:
        assert folder == mb.store() / old / mb.BUILD
        merge(tree, 2)
        assert (folder / "mc2.exe").is_file()
    assert mb.prune() == [old]


def test_a_later_commit_without_a_build_input_takes_the_build_and_another_one_none(tree):
    import exe_fingerprint
    head, _ = merge(tree, 1)
    git(tree, "commit", "-q", "--allow-empty", "-m", "a script")
    later = git(tree, "rev-parse", "HEAD")
    real = exe_fingerprint.build_current
    try:
        exe_fingerprint.build_current = lambda sha, want, repo, dirty=False: sha == head and want in (head, later)
        with mb.build_for(later, tree) as folder:
            assert folder
        with mb.build_for("e" * 40, tree) as folder:
            assert folder is None
    finally:
        exe_fingerprint.build_current = real


@pytest.mark.parametrize("kept", [True, False])
def test_the_before_side_of_a_comparison_compiles_only_without_a_kept_build(tree, tmp_path, monkeypatch, kept):
    head, _ = merge(tree, 1)
    if not kept:
        monkeypatch.setenv("MC2_MAIN_BUILDS", str(tmp_path / "none"))
    ran, log = [], io.BytesIO()
    monkeypatch.setattr(pc_run.console_child, "drop_links", lambda wt: None)
    monkeypatch.setattr(pc_run, "bootstrap_cmds", lambda install: ([], []))
    monkeypatch.setattr(pc_run, "run_cmd", lambda cmd, *a, **k: ran.append(cmd["argv"] if isinstance(cmd, dict) else cmd) or 0)
    c = pc_run.Ctx(tree, tmp_path / "i", tmp_path, 4)
    assert pc_run._ab_before(c, log, tree, tmp_path / "i-abbefore", head) == 0
    steps = [a[1] for a in ran if a[0] != "git"]
    assert steps == ["scripts/deploy_payload.py"] if kept else steps == ["scripts/ninja_build.py", "scripts/deploy_payload.py"]
    assert (str(mb.store() / head / mb.BUILD) in ran[-1]) is kept and (pc_run.KEPT_BUILD.encode() in log.getvalue()) is kept


def test_remove_takes_only_the_before_install_of_this_lane(tree, tmp_path, monkeypatch):
    monkeypatch.setattr(pc_run, "lane_install_root", lambda: tmp_path / "i")
    git(tree, "checkout", "-qb", "claude/my-lane")
    for name in ("my-lane", "my-lane-main-before", "other-main-before"):
        (tmp_path / "i" / name).mkdir(parents=True)
    assert mb.remove(tree) == 0
    assert sorted(p.name for p in (tmp_path / "i").iterdir() if p.is_dir()) == ["my-lane", "other-main-before"]


@pytest.mark.parametrize("changed, exact", [("scripts/tests/test_x.py", False), ("mods/magic-a/data/x.csv", True), ("scripts/deploy_payload.py", True)])
def test_a_lane_place_gets_the_main_build_into_its_own_second_install(tree, tmp_path, monkeypatch, capsys, changed, exact):
    """1094: a third install is refused, so `install` fills `<place>-b`, and never while somebody uses it."""
    import standing_install
    from smoke_lib import deploy_lease
    head, _ = merge(tree, 1)
    (tree / changed).parent.mkdir(parents=True)
    (tree / changed).write_text("x")
    git(tree, "add", changed)
    git(tree, "commit", "-qm", "no build input")
    later, root, filled, busy = git(tree, "rev-parse", "HEAD"), tmp_path / "i", [], []
    import exe_fingerprint
    monkeypatch.setattr(exe_fingerprint, "build_current", lambda *a, **k: True)
    monkeypatch.setattr(pc_run, "lane_install_root", lambda: root)
    monkeypatch.setattr(pc_run, "place_in_use", lambda repo: "pc-lane-03")
    monkeypatch.setattr(pc_run, "AB_TREE", str(tmp_path / "ab"))
    monkeypatch.setattr(pc_run, "_ab_before", lambda ctx, log, wt, ainst, sha: filled.append((ainst, sha)) or 0)
    monkeypatch.setattr(deploy_lease, "wait_free", lambda folder, s: None)

    def running(install):
        if busy:
            raise standing_install.Busy(busy[0])
    monkeypatch.setattr(standing_install, "refuse_if_running", running)
    assert mb.install(tree, later) == 0 and filled == [(root / "pc-lane-03-b", later if exact else head)]   # the kept build's commit only when nothing shipped changed
    assert (f"holds {head[:12]}, the same build and data as {later[:12]}" in capsys.readouterr().out) is not exact
    with pc_run.ab_turn(root / "pc-lane-03-b", 0):
        assert mb.install(tree, later) == 75
    busy.append("mc2.exe is running")
    assert mb.install(tree, later) == 75 and len(filled) == 1
    first, second = capsys.readouterr().out.splitlines()
    assert f"pid {os.getpid()}" in first and second.endswith("pc-lane-03-b is in use: mc2.exe is running")
    (root / "pc-lane-03-b").mkdir()
    assert mb.remove(tree) == 0 and (root / "pc-lane-03-b").is_dir()
