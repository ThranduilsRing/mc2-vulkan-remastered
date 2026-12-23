"""C: compile-cache write budget (owner 12-17 08:26: reads fine, no half a TB of writes to C: a day): scripts/cache_budget.py and the
per-compile switch in scripts/cc_launcher.py."""
import csv
import os
import sys
import time
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import cache_budget as cb  # noqa: E402
import cc_launcher  # noqa: E402


def _entry(cache, name, size):
    p = cache / name[0] / name[1] / name
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_bytes(b"x" * size)
    return p


def test_scan_counts_todays_writes_and_keeps_evicted_ones(tmp_path):
    cache, state = tmp_path / "cache", tmp_path / "state"
    a = _entry(cache, "aa11", 1000)
    _entry(cache, "bb22", 500)
    s = cb.scan(str(cache), str(state))
    assert s["bytes_written"] == 1500 and s["entries_written"] == 2 and s["mode"] in ("rw", "ro")
    a.unlink()                                   # LRU eviction: the write already happened today and still counts
    _entry(cache, "cc33", 250)
    s = cb.scan(str(cache), str(state))
    assert s["bytes_written"] == 1750 and s["entries_written"] == 3 and s["cache_bytes"] == 750
    tomorrow = time.time() + 86400              # new day: nothing was created "today", the seen-set resets
    s = cb.scan(str(cache), str(state), now=tomorrow)
    assert s["bytes_written"] == 0 and s["entries_written"] == 0
    with open(state / "c-cache-writes.csv", newline="") as f:
        rows = list(csv.DictReader(f))
    assert [r["date"] for r in rows] == [time.strftime("%Y-%m-%d"), time.strftime("%Y-%m-%d", time.localtime(tomorrow))]
    assert rows[0]["bytes_written"] == "1750"   # one row per day, rewritten in place


def test_budget_spent_or_low_c_free_means_read_only(tmp_path, monkeypatch):
    cache, state = tmp_path / "cache", tmp_path / "state"
    _entry(cache, "aa11", 1000)
    monkeypatch.setattr(cb, "free_bytes", lambda *_: 100 * 1024 ** 3)
    assert cb.write_mode(str(cache), str(state)) == "rw"
    monkeypatch.setattr(cb, "DAILY_WRITE_BUDGET", 1000)
    assert cb.write_mode(str(cache), str(state)) == "ro"     # the status file's bytes are re-judged against the budget every call
    monkeypatch.setattr(cb, "DAILY_WRITE_BUDGET", 30 * 1024 ** 3)
    monkeypatch.setattr(cb, "free_bytes", lambda *_: 24 * 1024 ** 3)
    assert cb.write_mode(str(cache), str(state)) == "ro"     # C: below 25 GB free: never write


def test_scan_is_throttled_and_single(tmp_path, monkeypatch):
    cache, state = tmp_path / "cache", tmp_path / "state"
    cache.mkdir()
    monkeypatch.setattr(cb, "free_bytes", lambda *_: 100 * 1024 ** 3)
    real, scans = cb.scan, []
    monkeypatch.setattr(cb, "scan", lambda *a, **k: scans.append(1) or real(*a, **k))
    now = time.time()
    for dt in (0, 1, 30):
        assert cb.write_mode(str(cache), str(state), now=now + dt) == "rw"
    assert len(scans) == 1
    cb.write_mode(str(cache), str(state), now=now + cb.SCAN_EVERY_S + 1)
    assert len(scans) == 2
    assert not (state / "c-cache-budget.lock").exists()


def test_unreadable_budget_fails_closed_to_read_only(tmp_path, monkeypatch):
    state = tmp_path / "state"
    state.mkdir()
    (state / "c-cache-budget.lock").write_text("")          # another launcher is scanning; no status file yet
    monkeypatch.setattr(cb, "free_bytes", lambda *_: 100 * 1024 ** 3)
    assert cb.write_mode(str(tmp_path / "cache"), str(state)) == "ro"


def test_launcher_routes_to_read_only_server_only_for_the_c_cache(monkeypatch):
    base = {"SCCACHE_DIR": "C:/mc2-build-cache", "SCCACHE_BASEDIRS": "x"}
    monkeypatch.setattr(cb, "write_mode", lambda *_: "rw")
    assert cc_launcher.budget_env(base) is None              # read-write: inherit, the default server
    monkeypatch.setattr(cb, "write_mode", lambda *_: "ro")
    env = cc_launcher.budget_env(base)
    assert env["SCCACHE_SERVER_PORT"] == cb.RO_PORT and env["SCCACHE_LOCAL_RW_MODE"] == "READ_ONLY" and env["SCCACHE_BASEDIRS"] == "x"
    assert cc_launcher.budget_env({"SCCACHE_DIR": "A:/somewhere-else"}) is None
    assert cc_launcher.budget_env({}) is None

    def boom(*_):
        raise RuntimeError("budget broken")
    monkeypatch.setattr(cb, "write_mode", boom)
    assert cc_launcher.budget_env(base)["SCCACHE_LOCAL_RW_MODE"] == "READ_ONLY"


def test_the_size_limit_comes_from_one_file_for_every_tree(monkeypatch, tmp_path):
    cap = tmp_path / "SCCACHE_CAP"
    monkeypatch.setattr(cb, "SIZE_CAP_FILE", str(cap))
    assert cb.size_cap() == "55G"   # no file
    cap.write_text("60G  # owner\n")
    assert cb.size_cap() == "60G"
    for bad in ("", "lots", "55", "0x7G", "60g", "60GB", "60GiB", "55gib", "1500M", "0G", "1500G"):   # sccache falls back to 10 GiB or prints it rounded
        cap.write_text(bad)
        assert cb.size_cap() == "55G"
    assert cb.size_bytes("55G") == cb.size_bytes("55 GiB") == 55 * 1024 ** 3 and cb.size_bytes("55") is None


def test_the_read_only_server_ends_when_idle():
    assert cb.sccache_env({"SCCACHE_IDLE_TIMEOUT": "0"}, "ro")["SCCACHE_IDLE_TIMEOUT"] == "600"


def test_budget_numbers_match_the_owner_rule():
    assert cb.DEFAULT_SIZE_CAP == "55G" and cb.DAILY_WRITE_BUDGET == 30 * 1024 ** 3 and cb.MIN_C_FREE == 25 * 1024 ** 3
    assert cb.applies("c:\\mc2-build-cache\\") and not cb.applies("A:/mc2-build/compile-cache")


def test_a_limit_that_cannot_be_compared_never_restarts_the_server():
    from configure_ninja import wrong_server_size
    assert wrong_server_size("max cache size  25 gib\n", "55G") == "25 gib"
    assert wrong_server_size("max cache size  55 gib\n", "55G") == ""
    for wanted, shown in (("1500M", "1 gib"), ("50GB", "10 gib"), ("60g", "10 gib"), ("", "10 gib")):
        assert wrong_server_size(f"max cache size  {shown}\n", wanted) == ""
