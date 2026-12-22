"""deploy_phase stops a phase for lack of progress, never for total time, and says where; the tree pack is read from the asset store.

merge-1221-220854 lost its window to "phase payload enumeration timed out after 300.1s": the listing was still hashing the tree pack from
E:, a hard disk that about 80 whole-tree searches were reading at the time."""
import hashlib
import subprocess
import sys
import threading
from pathlib import Path
from types import SimpleNamespace

import pytest

import deploy_payload as dp

ROOT = Path(__file__).resolve().parents[2]


@pytest.fixture
def watched(monkeypatch):
    """A fake clock, a fast poll, recorded exits, and a wait for the watcher to have looked twice since now."""
    now, polls, exits, looked = [0.0], [0], [], threading.Condition()
    real = dp._phase_activity

    def activity():
        value = real()
        with looked:
            polls[0] += 1
            looked.notify_all()
        return value

    def seen_twice():
        with looked:
            goal = polls[0] + 2
            assert looked.wait_for(lambda: polls[0] >= goal, timeout=120)

    monkeypatch.setattr(dp, "_phase_activity", activity)
    monkeypatch.setattr(dp, "PHASE_POLL_S", 0.01)
    monkeypatch.setattr(dp, "time", SimpleNamespace(monotonic=lambda: now[0]))
    monkeypatch.setattr(dp.os, "_exit", exits.append)
    return SimpleNamespace(now=now, exits=exits, seen_twice=seen_twice)


def test_slow_listing_that_progresses_passes(tmp_path, watched, capsys):
    files = [tmp_path / f"a{i}.ktx2" for i in range(6)]
    for f in files:
        f.write_bytes(b"x")
    with dp.deploy_phase("payload enumeration", 300):
        for f in files:
            watched.now[0] += 200          # every file takes 200 s: 1200 s in total, four times the limit
            dp.sha256_file(f)
            watched.seen_twice()
    assert watched.exits == []
    assert "finished 1200.000s" in capsys.readouterr().out


def test_listing_without_progress_stops_and_names_the_file(watched, capsys):
    with dp.deploy_phase("payload enumeration", 300):
        dp.phase_step("hash E:/pack/a.ktx2")
        watched.seen_twice()
        watched.now[0] += 299
        watched.seen_twice()
        assert watched.exits == []
        watched.now[0] += 2
        watched.seen_twice()
    assert 8 in watched.exits
    assert "Stopped at step: hash E:/pack/a.ktx2" in capsys.readouterr().out


def test_stuck_read_ends_the_real_process_with_the_place():
    """The real clock and process: neither the watcher's own polling nor its log lines count as progress."""
    code = ("import sys, threading; sys.path.insert(0, 'scripts'); import deploy_payload as d\n"
            "def stuck_read():\n    d.phase_step('hash E:/pack/a.ktx2'); threading.Event().wait(100)\n"
            "with d.deploy_phase('payload enumeration', 1):\n    stuck_read()\n")
    result = subprocess.run([sys.executable, "-c", code], cwd=ROOT, capture_output=True, text=True, timeout=90,
                            **dp.console_child.child_kwargs(redirected=True))
    assert result.returncode == 8, result.stdout + result.stderr
    error = next(line for line in result.stdout.splitlines() if "ERROR" in line)
    assert "phase payload enumeration timed out: no progress for" in error
    assert "Stopped at step: hash E:/pack/a.ktx2" in error and "stuck_read:" in error


def test_a_working_child_is_progress_and_an_idle_one_is_not():
    child = subprocess.Popen([sys.executable, "-c", "import sys, time\nprint('ready', flush=True); sys.stdin.readline()\n"
                              "while time.process_time() < 0.5: pass\nprint('done', flush=True); sys.stdin.readline()"],
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, **dp.console_child.child_kwargs(redirected=True))
    try:
        child_row = lambda: [row for row in dp._phase_activity()[2:] if row[0] == child.pid]
        assert child.stdout.readline().strip() == "ready"
        idle = child_row()
        assert idle and child_row() == idle
        child.stdin.write("go\n")
        child.stdin.flush()
        assert child.stdout.readline().strip() == "done"
        assert child_row() != idle
    finally:
        child.communicate("\n", timeout=60)


def test_one_large_file_is_progress_while_it_is_hashed(tmp_path):
    (tmp_path / "pak").write_bytes(bytes(3 << 20))
    before = dp._STEP["count"]
    dp.sha256_file(tmp_path / "pak")
    assert dp._STEP["count"] - before == 4     # the named step, then one per MiB


@pytest.mark.skipif(dp.os.name != "nt", reason="own I/O counts only on Windows")
def test_the_watchers_own_log_line_is_not_progress(tmp_path, monkeypatch):
    before = dp._phase_activity()[1]
    monkeypatch.setattr(dp, "log", lambda msg: dp.os.listdir(tmp_path))   # a log line that costs I/O calls, as a console write may
    dp._watch_log("phase x: running")
    assert dp._phase_activity()[1] == before
    dp.os.listdir(tmp_path)
    assert dp._phase_activity()[1] != before


def test_a_closed_log_does_not_end_the_watch(monkeypatch):
    def closed(msg):
        raise ValueError("I/O operation on closed file")
    monkeypatch.setattr(dp, "log", closed)
    dp._watch_log("phase x: running")
    assert not dp._WATCH_LOCK.locked()


@pytest.fixture
def pack(tmp_path, monkeypatch):
    pack, store = tmp_path / "pack", tmp_path / "store"
    pack.mkdir()
    store.mkdir()
    (pack / "a.ktx2").write_bytes(b"tree")
    monkeypatch.setattr(dp, "DEFAULT_TREE_MAKER_PACK", str(pack))
    monkeypatch.setenv("MC2_ASSET_STORE", str(store))
    return SimpleNamespace(dir=pack, store=store, sha=hashlib.sha256(b"tree").hexdigest())


def test_second_deploy_does_not_read_the_pack_disk(pack):
    blob = pack.store / pack.sha
    assert dp.tree_pack_file(pack.dir, "a.ktx2", pack.sha) == blob and blob.read_bytes() == b"tree"
    (pack.dir / "a.ktx2").unlink()
    assert dp.tree_pack_file(pack.dir, "a.ktx2", pack.sha) == blob
    assert [p.name for p in pack.store.iterdir()] == [pack.sha]


def test_corrupt_store_copy_is_replaced_from_the_pack(pack):
    (pack.store / pack.sha).write_bytes(b"torn")
    assert dp.tree_pack_file(pack.dir, "a.ktx2", pack.sha).read_bytes() == b"tree"
    assert (pack.store / pack.sha).read_bytes() == b"tree"


def test_blob_locked_by_a_parallel_deploy_ships_from_the_pack(pack, monkeypatch):
    (pack.store / pack.sha).write_bytes(b"tree")
    real = dp.sha256_file

    def locked(path):
        if Path(path).parent == pack.store:
            raise PermissionError(13, "sharing violation")
        return real(path)
    monkeypatch.setattr(dp, "sha256_file", locked)
    assert dp.tree_pack_file(pack.dir, "a.ktx2", pack.sha) == pack.dir / "a.ktx2"
    assert [p.name for p in pack.store.iterdir()] == [pack.sha]


def test_wrong_bytes_or_path_are_refused(pack):
    assert dp.tree_pack_file(pack.dir, "a.ktx2", "0" * 64) is None
    assert dp.tree_pack_file(pack.dir, "../a.ktx2", pack.sha) is None
    assert not list(pack.store.iterdir())


def test_override_pack_and_missing_store_ship_from_the_pack(pack, tmp_path, monkeypatch):
    other = tmp_path / "other"
    other.mkdir()
    (other / "a.ktx2").write_bytes(b"tree")
    assert dp.tree_pack_file(other, "a.ktx2", pack.sha) == other / "a.ktx2"
    assert not list(pack.store.iterdir())
    monkeypatch.setenv("MC2_ASSET_STORE", str(tmp_path / "absent"))
    assert dp.tree_pack_file(pack.dir, "a.ktx2", pack.sha) == pack.dir / "a.ktx2"
    assert not (tmp_path / "absent").exists()
