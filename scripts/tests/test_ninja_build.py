"""The oversize-PDB guard deletes mc2.exe, so it may only run when the invocation relinks mc2."""
import os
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
