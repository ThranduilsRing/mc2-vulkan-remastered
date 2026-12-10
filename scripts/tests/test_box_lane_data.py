"""box_run lane data: untracked data/ files named by tools/box_lane_data.json reach the lane install (never the golden); deploy_payload ships them."""
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))
import box_run
import console_child
import deploy_payload as dp


def git(repo, *args):
    return console_child.run_console(subprocess.run, ["git", "-C", str(repo), *args], check=True, capture_output=True, text=True).stdout.strip()


def world(tmp_path, payload=b"cooked-rock"):
    repo, gold, inst, store = tmp_path / "repo", tmp_path / "golden", tmp_path / "install", tmp_path / "store"
    repo.mkdir()
    git(repo, "init", "-q")
    git(repo, "config", "user.email", "t@t")
    git(repo, "config", "user.name", "t")
    (repo / "data").mkdir()
    (repo / "data/keep.txt").write_text("k")
    git(repo, "add", "-A")
    git(repo, "commit", "-qm", "base")
    base = git(repo, "rev-parse", "HEAD")
    sha = hashlib.sha256(payload).hexdigest()
    (repo / "tools").mkdir()
    (repo / "tools/box_lane_data.json").write_text(json.dumps({"files": [{"rel": "data/terrain_layers/x/rock.ktx2", "sha256": sha, "src": "unused"}]}))
    git(repo, "add", "-A")
    git(repo, "commit", "-qm", "tip")
    tip = git(repo, "rev-parse", "HEAD")
    (gold / "data").mkdir(parents=True)
    (gold / "data/keep.txt").write_text("k")
    shutil_copy = (inst / "data")
    shutil_copy.mkdir(parents=True)
    (shutil_copy / "keep.txt").write_text("k")
    store.mkdir()
    (store / sha).write_bytes(payload)
    return repo, gold, inst, store, base, tip, sha


def test_lane_data_lands_in_the_install_only_for_the_arm_that_carries_the_manifest(tmp_path):
    repo, gold, inst, store, base, tip, sha = world(tmp_path)
    box_run.apply_data_overlay(repo, base, tip, tip, inst, gold, str(store))
    dst = inst / "data/terrain_layers/x/rock.ktx2"
    assert dst.read_bytes() == b"cooked-rock"
    assert not (gold / "data/terrain_layers").exists()   # the golden stays clean
    box_run.apply_data_overlay(repo, base, tip, base, inst, gold, str(store))   # the before arm has no manifest: the previous file is removed
    assert not dst.exists()


def test_corrupt_store_file_is_refused(tmp_path):
    repo, gold, inst, store, base, tip, sha = world(tmp_path)
    (store / sha).write_bytes(b"tampered")
    with pytest.raises(RuntimeError):
        box_run.apply_data_overlay(repo, base, tip, tip, inst, gold, str(store))


def test_manifest_rejects_paths_outside_data():
    with pytest.raises(ValueError):
        box_run.parse_lane_data(json.dumps({"files": [{"rel": "scripts/x", "sha256": "0" * 64}]}))
    with pytest.raises(ValueError):
        box_run.parse_lane_data(json.dumps({"files": [{"rel": "data/../x", "sha256": "0" * 64}]}))


def test_remote_script_passes_the_store_and_main_uploads_before_the_run():
    assert '"/workspace/golden-install", "/workspace/lane-data"' in box_run.REMOTE
    assert "push_lane_data(repo, sha)" in Path(box_run.__file__).read_text(encoding="utf-8")


def test_repo_manifest_is_consistent_with_the_deploy_payload():
    files = json.loads((ROOT / box_run.LANE_DATA_MANIFEST).read_text(encoding="utf-8"))["files"]
    assert {f["rel"] for f in files} <= set(dp.TERRAIN_LAYER_PAYLOAD)
    box_run.parse_lane_data((ROOT / box_run.LANE_DATA_MANIFEST).read_text(encoding="utf-8"))


def test_ensure_rock_aerial_copies_only_pinned_bytes(tmp_path, monkeypatch):
    src, root = tmp_path / "set", tmp_path / "root"
    src.mkdir()
    (root / "tools").mkdir(parents=True)
    (src / "a.ktx2").write_bytes(b"aerial")
    sha = hashlib.sha256(b"aerial").hexdigest()
    (root / dp.ROCK_AERIAL_MANIFEST).write_text(json.dumps({"files": [{"rel": "data/terrain_layers/a.ktx2", "sha256": sha, "src": str(src / "a.ktx2")}]}))
    assert dp.ensure_rock_aerial(str(root)) == ["data/terrain_layers/a.ktx2"]
    assert dp.ensure_rock_aerial(str(root)) == []   # present and matching
    (root / "data/terrain_layers/a.ktx2").write_bytes(b"stale")
    (src / "a.ktx2").write_bytes(b"tampered")
    monkeypatch.setattr(dp, "ALLOW_STOCK_TREES", True)   # a pin mismatch is a cook failure, softened here
    assert dp.ensure_rock_aerial(str(root)) == []
    os.remove(src / "a.ktx2")
    assert dp.ensure_rock_aerial(str(root)) == []   # absent source: soft WARN
