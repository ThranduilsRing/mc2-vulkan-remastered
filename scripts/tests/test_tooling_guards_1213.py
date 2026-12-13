"""LANE-TOOLING-GUARDS-1213: fail-closed fixes for 090-06 (corrupt registry), 090-05 (--ours on authored files),
090-04 (reviewed SHA vs branch re-resolution) and 074 (clean-install --work). Temp fixtures only."""
import importlib.util
import json
import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
for sub in ("tools", "tools/repo_intel", "scripts"):
    sys.path.insert(0, str(ROOT / sub))
import lane_registry  # noqa: E402
import lane_slot  # noqa: E402


def _git(cwd, *a):
    r = subprocess.run(["git", "-C", str(cwd), *a], capture_output=True, text=True)  # background-launch: allow git helper on temp fixture repos; captured stdio, no game, no window
    assert r.returncode == 0, r.stdout + r.stderr
    return r.stdout.strip()


def _lane_merge():
    spec = importlib.util.spec_from_file_location("lane_merge_guards", ROOT / "tools" / "lane_merge.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def test_corrupt_registry_is_an_error_and_retire_gc_refuse(tmp_path, monkeypatch):
    store = tmp_path / "reg.json"
    store.write_text("{not json", encoding="utf-8")
    monkeypatch.setattr(lane_registry, "store_path", lambda root: store)
    with pytest.raises(lane_registry.RegistryCorrupt):
        lane_registry.list_lanes(tmp_path)
    store.write_text('{"lanes": []}', encoding="utf-8")          # wrong shape is corrupt too
    with pytest.raises(lane_registry.RegistryCorrupt):
        lane_registry.list_lanes(tmp_path)
    store.unlink()                                               # missing = genuinely empty
    assert lane_registry.list_lanes(tmp_path)["lanes"] == []
    store.write_text("{not json", encoding="utf-8")
    monkeypatch.setattr(lane_slot, "known_slots", lambda: ["A:/Games/mc2-slot99"])
    monkeypatch.setattr(lane_slot, "SLOT_PATHS", [])
    with pytest.raises(SystemExit, match="cannot check claims"):
        lane_slot.retire("A:/Games/mc2-slot99")
    with pytest.raises(SystemExit, match="nothing deleted"):
        lane_slot.gc(dry_run=True)
    assert store.read_text(encoding="utf-8") == "{not json"      # never overwritten


@pytest.mark.parametrize("path", ["Gates/feature_only_rows.json", "RenderCore/RendererFeatureRegistry.h"])
def test_authored_gate_files_never_resolve_to_ours(path):
    lm = _lane_merge()
    assert not lm.is_generated(path) and not lm.is_regenerable(path)   # conflict -> "conflicts outside the regenerable set" stop
    assert lm.is_generated("Gates/gate_table.json")                    # real generated files are unchanged


def test_reviewed_sha_is_pinned_and_a_moved_branch_is_refused(tmp_path):
    repo = tmp_path / "r"
    repo.mkdir()
    _git(repo, "init", "-q", "-b", "main")
    _git(repo, "config", "user.email", "t@t")
    _git(repo, "config", "user.name", "t")
    (repo / "a.txt").write_text("a\n")
    _git(repo, "add", "-A")
    _git(repo, "commit", "-q", "-m", "base")
    _git(repo, "checkout", "-q", "-b", "lane")
    (repo / "b.txt").write_text("b\n")
    _git(repo, "add", "-A")
    _git(repo, "commit", "-q", "-m", "reviewed")
    reviewed = _git(repo, "rev-parse", "lane")
    _git(repo, "checkout", "-q", "main")
    lm = _lane_merge()
    lm.require_merge_receipts(str(repo), ["lane"], [f"lane={reviewed}"])
    assert lm.plan(str(repo), "lane")["sha"] == reviewed
    _git(repo, "checkout", "-q", "lane")
    (repo / "c.txt").write_text("c\n")
    _git(repo, "add", "-A")
    _git(repo, "commit", "-q", "-m", "unreviewed push after the check")
    _git(repo, "checkout", "-q", "main")
    with pytest.raises(lm.Stop, match="moved"):
        lm.plan(str(repo), "lane")


def test_clean_install_work_dir_nonempty_is_refused_not_deleted(tmp_path):
    spec = importlib.util.spec_from_file_location("tlci", ROOT / "scripts" / "test_linux_clean_install.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    work = tmp_path / "operator"
    work.mkdir()
    (work / "keep.txt").write_text("mine")
    with pytest.raises(SystemExit):
        mod.refuse_foreign_work(work)
    assert (work / "keep.txt").exists()
    mod.refuse_foreign_work(tmp_path / "absent")
    mod.refuse_foreign_work(None)
