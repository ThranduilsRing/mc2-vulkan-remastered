"""Box install manifest: rows carry the dest_mtime_ns stamp (so pre-launch trusts them) and hashes are memoised across installs."""
import csv
import hashlib
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))
import box_run
import deploy_payload

COMMIT = "a" * 40


def _install(path):
    path.mkdir()
    (path / "mc2").write_bytes(f"MC2FP1|{COMMIT}|0|test|2026-11-09T12:00:00|/src|FP1END".encode())
    (path / "shaders/vulkan").mkdir(parents=True)
    (path / "shaders/vulkan/t.spv").write_bytes(b"spirv")
    (path / "data").mkdir()
    (path / "data/a.fit").write_bytes(b"data")
    return path


def test_rows_are_stamped_so_prelaunch_skips_hashing(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_BOX_HASH_CACHE", str(tmp_path / "cache.json"))
    install = _install(tmp_path / "i")
    box_run.write_payload_manifest(install, COMMIT)
    rep = deploy_payload.staleness_report(str(install))
    rows = list(csv.reader((install / ".deployed_manifest.csv").open(newline="")))[2:]
    assert rows and all(r[6].isdigit() and int(r[6]) == (install / r[0]).stat().st_mtime_ns for r in rows)
    assert rep["hashed"] == 0 and rep["skipped"] == len(rows)


def test_hash_cache_reused_for_hardlinks_and_invalidated_on_change(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_BOX_HASH_CACHE", str(tmp_path / "cache.json"))
    a = _install(tmp_path / "a")
    box_run.write_payload_manifest(a, COMMIT)
    calls = []
    real = deploy_payload.sha256_file
    monkeypatch.setattr(deploy_payload, "sha256_file", lambda p: calls.append(str(p)) or real(p))
    box_run.write_payload_manifest(a, COMMIT)
    assert calls == []   # unchanged files: all from the cache
    (a / "data/a.fit").write_bytes(b"changed!")
    box_run.write_payload_manifest(a, COMMIT)
    assert [Path(c).name for c in calls] == ["a.fit"]
    rows = {r[0]: r for r in csv.reader((a / ".deployed_manifest.csv").open(newline="")) if len(r) > 6}
    assert rows["data/a.fit"][1] == hashlib.sha256(b"changed!").hexdigest()
