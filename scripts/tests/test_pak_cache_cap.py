"""Shared pak cache: LRU caps, live locks and disk reserve."""
import os
from types import SimpleNamespace

import pytest
import deploy_payload as dp


def entry(root, name, size, age):
    path = root / name
    path.mkdir(parents=True)
    (path / "payload").write_bytes(b"x" * size)
    os.utime(path, (age, age))
    return path


def test_lru_hit_and_live_lock(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_PAK_CACHE_MAX_ENTRIES", "2")
    oldest = entry(tmp_path, "oldest", 10, 1)
    stale = entry(tmp_path, "stale", 10, 2)
    recent = entry(tmp_path, "recent", 10, 3)
    with dp._pak_cache_lock(tmp_path / ".locks/oldest.lock"):
        dp.prune_pak_cache(tmp_path)
        assert oldest.exists() and not stale.exists() and recent.exists()
    with dp.pak_cache_entry(oldest):
        pass
    entry(tmp_path, "new", 10, 4)
    dp.prune_pak_cache(tmp_path)
    assert oldest.exists() and not recent.exists()


def test_byte_cap_and_oversize_write(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_PAK_CACHE_MAX_GB", str(15 / 2**30))
    old = entry(tmp_path, "old", 10, 1)
    new = entry(tmp_path, "new", 10, 2)
    dp.prune_pak_cache(tmp_path)
    assert not old.exists() and new.exists()
    with dp.pak_cache_entry(new):
        (new / "payload").write_bytes(b"x" * 20)
    assert not new.exists()


def test_disk_floor_evicts_then_refuses(tmp_path, monkeypatch):
    old = entry(tmp_path, "old", 10, 1)
    floor = 30 * 2**30
    monkeypatch.setattr(dp.shutil, "disk_usage", lambda _: SimpleNamespace(free=floor + (0 if old.exists() else 10)))
    with dp.pak_cache_entry(tmp_path / "writing") as reserve:
        reserve(5)
        assert not old.exists()
        with pytest.raises(OSError, match="30 GiB"):
            reserve(11)


def test_exception_releases_lock(tmp_path):
    path = entry(tmp_path, "failed", 1, 1)
    with pytest.raises(ValueError):
        with dp.pak_cache_entry(path):
            raise ValueError("failed write")
    with dp._pak_cache_lock(tmp_path / ".locks/failed.lock", wait=False):
        pass


def test_wait_outlasts_a_nine_minute_pack(tmp_path, monkeypatch, capsys):
    clock = [0.0]
    attempts = []
    def locking(*args):
        attempts.append(clock[0])
        if clock[0] < 540:
            raise OSError("pack holder")
    monkeypatch.setattr(dp.time, "monotonic", lambda: clock[0])
    monkeypatch.setattr(dp.time, "sleep", lambda seconds: clock.__setitem__(0, clock[0] + 30))
    if os.name == "nt":
        import msvcrt
        monkeypatch.setattr(msvcrt, "locking", locking)
    else:
        import fcntl
        monkeypatch.setattr(fcntl, "flock", locking)
    with dp._pak_cache_lock(tmp_path / "same-key.lock"):
        assert clock[0] == 540
    assert len(attempts) > 1
    assert "waiting for pack holder" in capsys.readouterr().out


def test_pak_cache_lives_on_the_build_drive_not_the_install_ssd():
    """merge-1217-002757: F: (installs, 38 GB free, the rest the owner's) refused the 6.8 GB loose-pack cache write at the 30 GiB floor after a
    461 s convert, so every merge deploy repacked and failed again. The cache is a cook cache: it lives beside COOK_CACHE_ROOT on A:."""
    from pathlib import Path
    from smoke_lib import paths
    if os.environ.get("MC2_PAK_CACHE"):
        pytest.skip("MC2_PAK_CACHE overrides the default")
    assert Path(dp.PAK_CACHE_ROOT) == Path(paths.BUILD_DRIVE + "/mc2-pak-cache")
