"""The oversize-PDB guard deletes mc2.exe, so it may only run when the invocation relinks mc2. A build that names no -j takes the lane width."""
import os
import re
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import ninja_build  # noqa: E402


def _run(monkeypatch, tmp_path, targets):
    monkeypatch.setenv("MC2_BUILD_TOKENS", "0")
    monkeypatch.delenv("MC2_NINJA_TREE", raising=False)
    tree_lock = ninja_build.TreeLock
    monkeypatch.setattr(ninja_build, "TreeLock", lambda root, tree: tree_lock(str(tmp_path), "tree"))
    monkeypatch.setattr(ninja_build, "ensure_tree", lambda *a: None)
    monkeypatch.setattr(sys, "argv", [ninja_build.__file__, *targets, "-j1"])
    guard = []
    monkeypatch.setattr(ninja_build, "drop_oversize_pdb", lambda *a: guard.append(a) or False)
    monkeypatch.setattr(ninja_build, "tree_uses_cache", lambda *a: False)
    monkeypatch.setattr(ninja_build, "under_vcvars", lambda command, env: 0)
    monkeypatch.setattr(ninja_build, "ninja_outputs", lambda *_: set())
    monkeypatch.setattr(ninja_build.deps_guard, "scan", lambda *_: {})
    with pytest.raises(SystemExit):
        ninja_build.main()
    return guard


@pytest.mark.parametrize("targets", [["shader_schema"], ["mc2_tests"], ["shader_schema", "-v"]])
def test_an_unrelated_target_never_runs_the_pdb_guard(monkeypatch, tmp_path, targets):
    assert _run(monkeypatch, tmp_path, targets) == []


@pytest.mark.parametrize("targets", [["mc2"], ["mc2.exe"], ["shader_schema", "mc2"], []])
def test_a_target_that_relinks_mc2_runs_the_pdb_guard(monkeypatch, tmp_path, targets):
    assert _run(monkeypatch, tmp_path, targets)


# ---- the default width (12-21: 776 of 923 lane builds ran -j2 while the PC profile says 6 per lane) ----
@pytest.fixture
def width(monkeypatch, tmp_path):
    """-> run(jobs file text or None, *argv): the -j ninja really gets, with a private 24-token pool that keeps 12 for the merge build."""
    for name in ("MC2_BUILD_JOBS", "MC2_NINJA_TREE", "MC2_BOX_MERGE", "MC2_ELASTIC_JOBS", "MC2_POOL_GRANT", "_MC2_WARM_BUILD"):
        monkeypatch.delenv(name, raising=False)
    (tmp_path / "pool").write_text("24 8 12", encoding="utf-8")
    (tmp_path / "split").write_text("game0=0x3\ngame1=0xC\ncompile=0xFFFFFF00\n", encoding="utf-8")
    monkeypatch.setenv("MC2_BUILD_TOKENS", "1")
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(tmp_path / "pool"))
    monkeypatch.setenv("MC2_CPU_SPLIT_FILE", str(tmp_path / "split"))
    monkeypatch.setenv("MC2_BUILD_TOKEN_DIR", str(tmp_path / "tokens"))
    monkeypatch.setenv("MC2_JOBS_FILE", str(tmp_path / "JOBS"))
    tree_lock = ninja_build.TreeLock
    monkeypatch.setattr(ninja_build, "TreeLock", lambda root, tree: tree_lock(str(tmp_path), "tree"))
    for name, fn in {"ensure_tree": lambda *a: None, "tree_uses_cache": lambda *a: False, "drop_oversize_pdb": lambda *a: False,
                     "ninja_outputs": lambda *_: set(), "warm_should_yield": lambda start=False: False}.items():
        monkeypatch.setattr(ninja_build, name, fn)
    monkeypatch.setattr(ninja_build.deps_guard, "scan", lambda *_: {})
    ran = []
    monkeypatch.setattr(ninja_build, "under_vcvars", lambda command, env, **kw: ran.append(command) or 0)

    def run(jobs, *argv):
        if jobs is not None:
            (tmp_path / "JOBS").write_text(jobs, encoding="utf-8")
        monkeypatch.setattr(sys, "argv", [ninja_build.__file__, "mc2_tests", *argv])
        try:
            ninja_build.main()
        except SystemExit as ex:
            assert not ex.code, ex.code
        return int(re.search(r" -j(\d+)", ran[-1])[1])
    return run


def _others(*widths):
    """Other lane builds that hold tokens now."""
    import build_tokens
    return [build_tokens.acquire(w, timeout_s=0) for w in widths]


def test_a_lane_build_takes_the_width_of_the_jobs_file(width):
    held = _others(2)                                  # not alone: no burst, so this is the default itself
    try:
        assert width("6\n") == 6
        assert width("4") == 4
        assert width("6", "-j3") == 3                  # a named width wins
    finally:
        for t in held:
            t.close()


@pytest.mark.parametrize("text", [None, "", "six", "0", "-4", "30"])
def test_without_a_usable_jobs_file_it_stays_at_two(width, text):
    held = _others(2)
    try:
        assert width(text) == 2
    finally:
        for t in held:
            t.close()


def test_env_owner_and_warm_builds_keep_their_own_width(width, monkeypatch, tmp_path):
    held = _others(2)
    try:
        assert width("4", "--priority", "owner") == 6
        assert width("6", "--warm-run") == 2
        monkeypatch.delenv("_MC2_WARM_BUILD", raising=False)
        monkeypatch.setenv("MC2_BUILD_JOBS", "3")
        assert width("6") == 3
    finally:
        for t in held:
            t.close()


def test_lane_builds_together_never_pass_the_lane_share(width):
    """Two lane builds fill the 12 lane tokens; a third gets none until one ends, and the merge build still starts at once."""
    import build_tokens
    want = int(ninja_build.default_jobs())
    assert want == 2 and width("6") == 6               # alone: 6 = half of the lane share, so no burst above it
    want = int(ninja_build.default_jobs())
    held = _others(want, want)
    try:
        third = build_tokens.acquire(want, timeout_s=0)
        assert [len(t) for t in held] == [6, 6] and len(third) == 0
        os.environ["MC2_BOX_MERGE"] = "1"
        merge = build_tokens.acquire(24, timeout_s=0)
        assert len(merge) == 12
        merge.close()
    finally:
        os.environ.pop("MC2_BOX_MERGE", None)
        for t in held:
            t.close()
