"""build_contract_harnesses serializes configure+build per mc2_tests tree (W138 laptop gate: the contracts board's
audio_music_stream row and the harnesses step built build64-tests at once and MSBuild failed with C1041 on the shared PDB)."""
import sys
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))
import build_contract_harnesses as bch
from ninja_build import TreeLock
import pytest

pytestmark = pytest.mark.real_treelock   # tests the real lock (temp-dir roots only)


def _fake_build(monkeypatch):
    calls = []
    monkeypatch.setattr(bch, "cmake_exe", lambda: "cmake")
    monkeypatch.setattr(bch.bd, "configure_args", lambda *a, **k: ["-S", "src"])
    monkeypatch.setattr(bch.bd, "build_args", lambda *a, **k: ["cmake", "--build"])
    monkeypatch.setattr(bch.subprocess, "run", lambda cmd, **k: calls.append(cmd) or SimpleNamespace(returncode=0, stdout="", stderr=""))
    return calls


def test_a_held_tree_blocks_the_build_and_a_free_one_builds(monkeypatch, tmp_path):
    calls = _fake_build(monkeypatch)
    monkeypatch.setattr(bch, "TREE_LOCK_WAIT_S", 0)
    holder = TreeLock(str(tmp_path), "build64-tests")
    assert holder.acquire(0)
    try:
        ok, detail = bch.build_and_run_unit_tests("RelWithDebInfo", run=False, build_root=tmp_path)
        assert not ok and "another build held build64-tests" in detail and calls == []
    finally:
        holder.close()
    ok, detail = bch.build_and_run_unit_tests("RelWithDebInfo", run=False, build_root=tmp_path)
    assert ok and detail.startswith("built in") and len(calls) == 2
    # the lock is released after the build: a later holder gets it at once
    later = TreeLock(str(tmp_path), "build64-tests")
    assert later.acquire(0)
    later.close()


def test_a_build_failure_still_releases_the_tree(monkeypatch, tmp_path):
    _fake_build(monkeypatch)
    monkeypatch.setattr(bch.subprocess, "run", lambda cmd, **k: SimpleNamespace(returncode=1, stdout="x error C1041: pdb", stderr=""))
    ok, detail = bch.build_and_run_unit_tests("RelWithDebInfo", run=False, build_root=tmp_path)
    assert not ok and detail.startswith("configure failed:")
    later = TreeLock(str(tmp_path), "build64-tests")
    assert later.acquire(0)
    later.close()


def test_configure_receipt_cannot_reuse_a_foreign_source_tree(tmp_path):
    import json
    configure = ["cmake", "-S", str(tmp_path / "own")]
    (tmp_path / "mc2_unit_configure.json").write_text(json.dumps(configure))
    cache = tmp_path / "CMakeCache.txt"
    cache.write_text(f"CMAKE_HOME_DIRECTORY:INTERNAL={tmp_path / 'foreign'}\n")
    assert not bch.prepare_unit_tree(tmp_path, configure)[0]
    cache.write_text(f"CMAKE_HOME_DIRECTORY:INTERNAL={tmp_path / 'own'}\n")
    assert bch.prepare_unit_tree(tmp_path, configure)[0]


def test_cache_naming_a_dead_toolchain_is_dropped(tmp_path):
    """12-17 main red: build64-tests kept G:/mc2-deps (dead drive) in its cache; every regeneration re-included it and failed."""
    bdir = tmp_path / "build64-tests"
    (bdir / "CMakeFiles" / "3.31.6-msvc6").mkdir(parents=True)
    (bdir / "mc2_unit_configure.json").write_text("[]", encoding="utf-8")
    live = tmp_path / "vcpkg"
    live.mkdir()
    (bdir / "CMakeCache.txt").write_text(f"Z_VCPKG_ROOT_DIR:INTERNAL={live.as_posix()}\n", encoding="utf-8")
    assert not bch.drop_stale_toolchain_cache(bdir) and (bdir / "CMakeCache.txt").is_file()
    dead = tmp_path / "gone" / "vcpkg"
    (bdir / "CMakeCache.txt").write_text(f"Z_VCPKG_ROOT_DIR:INTERNAL={dead.as_posix()}\n", encoding="utf-8")
    assert bch.drop_stale_toolchain_cache(bdir)
    assert not (bdir / "CMakeCache.txt").exists() and not (bdir / "CMakeFiles").exists()
    assert not (bdir / "mc2_unit_configure.json").exists()


def test_contracts_audio_row_uses_the_warm_compile_cache_tree_and_names_rows_in_flight():
    """merge-1217-115639: the contracts row timed out at 600 s, silent. audio_music_stream cold-built build64-tests with MSBuild
    (687 s on 12-17 09:38); the harnesses and unit rows build the warm build-cc-tests tree. The parallel runner now names each
    row as it starts and ends, so a slow row is visible in the merge log."""
    board = (ROOT / "scripts" / "check-contracts.sh").read_text(encoding="utf-8")
    row = next(ln for ln in board.splitlines() if ln.startswith('run_check "audio_music_stream"'))
    assert "--compile-cache" in row and "--full-program" in row
    worker = board[board.index("_par_worker() {"):board.index("\n}\n", board.index("_par_worker() {"))]
    assert 'echo "[contracts] row start: ${Q_LABEL[$i]}"' in worker
    assert "[contracts] row done: ${Q_LABEL[$i]} rc=$rc" in worker
