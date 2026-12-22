"""Row silence watchdog (owner 12-17 12:18: contracts checks fail/hang loudly; merge-1217-115639 sat 600 s silent).

A row that prints nothing and burns no CPU dies as HANG within the limit with its tail, process tree and a gate-hang record; a slow row
that keeps printing, or computes silently, passes.

The rows are real processes, the seconds are not: they are the watchdog's looks (`Looks`), so a PC that needs 30 s to start a Python changes nothing.
With real limits of 3 s and 20 s these tests measured the PC's load (21.6 s seen beside 12 busy processes, 12-22)."""
import functools
import json
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tools" / "ops"))
import console_child  # noqa: E402
import row_watchdog  # noqa: E402

pytestmark = pytest.mark.timeout(900)   # a bound on a hang, no measure of speed
SILENCE = row_watchdog.Silence
HANGS = [sys.executable, "-c", "print('row: waiting on something', flush=True); import time; time.sleep(1200)"]
WAITS_FOR = "import os, sys, time\ndef until(name):\n    while not os.path.exists(os.path.join(sys.argv[1], name)): time.sleep(0.05)\n"
PRINTS = [sys.executable, "-c", WAITS_FOR + "for i in range(7):\n    print('tick', i, flush=True); until(f'{i}.go')"]
SITS = [sys.executable, "-c", WAITS_FOR + "print('row: computes', flush=True); until('done.go'); print('done', flush=True)"]


class Looks:
    """The watchdog's clock: one second per look, counted from the row's first line on. `cpu_s`: the CPU seconds the row burns per second.
    A row gets its next `<n>.go` two seconds after its line n, and `done.go` after `ends` seconds."""

    def __init__(self, folder, monkeypatch, log, cpu_s=0, ends=10):
        self.now, self.folder, self.log, self.cpu_s, self.ends, self.lines = 0, folder, folder / log, cpu_s, ends, {}
        monkeypatch.setattr(row_watchdog, "HANG_LOG", folder / "gate-hang.jsonl")
        monkeypatch.setattr(row_watchdog, "Silence", functools.partial(SILENCE, clock=lambda: self.now, sample=self.sample))

    def sample(self, pid):
        text = self.log.read_text(encoding="utf-8", errors="replace") if self.log.exists() else ""
        ticks = text.count("tick ")
        if ticks and self.now - self.lines.setdefault(ticks, self.now) >= 2:
            (self.folder / f"{ticks - 1}.go").touch()   # the PC may take its time over the next line: no second passes meanwhile
        elif "done" not in text and text.strip():
            self.now += 1
        if self.now >= self.ends:
            (self.folder / "done.go").touch()
        return frozenset({pid}), float(self.now * self.cpu_s)


def _watch(tmp_path, argv, monkeypatch, timeout=300, **looks):
    log, clock = (tmp_path / "row.log").open("wb"), Looks(tmp_path, monkeypatch, "row.log", **looks)
    proc = subprocess.Popen(argv + [str(tmp_path)], stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                            **console_child.child_kwargs(redirected=True))
    rc, how = row_watchdog.watch(proc, log, "contracts", timeout=timeout, limit=3, poll_s=0.1, where="test",
                                 clock=row_watchdog.RowClock(timeout, clock=lambda: clock.now, waiting=lambda pid: False))
    log.close()
    assert proc.poll() is not None   # over, or really killed
    return rc, how, clock.now, (tmp_path / "row.log").read_text(encoding="utf-8", errors="replace")


def test_a_silent_row_fails_as_hang_within_the_limit(tmp_path, monkeypatch):
    rc, how, secs, text = _watch(tmp_path, HANGS, monkeypatch)
    assert (rc, how) == (row_watchdog.RC_HANG, "hang") and secs <= 5
    assert "HANG row=contracts silent=" in text and "row: waiting on something" in text
    assert "--- live process tree ---" in text and "time.sleep(1200)" in text
    rec = json.loads((tmp_path / "gate-hang.jsonl").read_text(encoding="utf-8").splitlines()[-1])
    assert rec["row"] == "contracts" and rec["where"] == "test"


def test_a_slow_row_that_keeps_printing_passes(tmp_path, monkeypatch):
    rc, how, secs, text = _watch(tmp_path, PRINTS, monkeypatch)
    assert (rc, how) == (0, "ok") and "HANG" not in text and secs >= 14


def test_a_silent_row_that_computes_passes_and_one_that_does_not_is_hung(tmp_path, monkeypatch):
    rc, how, secs, text = _watch(tmp_path, SITS, monkeypatch, cpu_s=2)
    assert (rc, how) == (0, "ok") and "HANG" not in text and secs >= 10
    (tmp_path / "done.go").unlink()
    assert _watch(tmp_path, SITS, monkeypatch, cpu_s=0)[:2] == (row_watchdog.RC_HANG, "hang")


def test_a_row_over_its_own_limit_is_really_killed(tmp_path, monkeypatch):
    rc, how, secs, _ = _watch(tmp_path, SITS, monkeypatch, timeout=6, cpu_s=2)
    assert (rc, how) == (124, "timeout") and 6 <= secs <= 7


def test_run_logged_kills_a_silent_child_with_a_hang_report(tmp_path, monkeypatch):
    import importlib.util   # this tree's tools/lane_merge.py, whatever another test module put in sys.modules first
    spec = importlib.util.spec_from_file_location("lane_merge_under_test", ROOT / "tools" / "lane_merge.py")
    lane_merge = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(lane_merge)
    clock = Looks(tmp_path, monkeypatch, "gate.log")
    r = lane_merge.run_logged(str(tmp_path), HANGS, log_path=str(tmp_path / "gate.log"), row="contracts", silent_s=3, tick_s=0.1)
    assert r.returncode == row_watchdog.RC_HANG and clock.now <= 5
    assert "HANG row=contracts" in r.stdout and "row: waiting on something" in r.stdout
    assert "HANG row=contracts" in (tmp_path / "gate.log").read_text(encoding="utf-8")
    clock = Looks(tmp_path, monkeypatch, "slow.log")
    ok = lane_merge.run_logged(str(tmp_path), PRINTS + [str(tmp_path)], log_path=str(tmp_path / "slow.log"), row="slow", silent_s=3, tick_s=0.1)
    assert ok.returncode == 0 and "HANG" not in ok.stdout and clock.now >= 14


def test_watchdog_raises_gate_hang_for_a_recent_record(tmp_path):
    import watchdog
    p = watchdog.Paths(tmp_path)
    p.state.mkdir(parents=True)
    now = time.time()
    (p.state / "gate-hang.jsonl").write_text(json.dumps({"t": datetime.fromtimestamp(now - 60).isoformat(timespec="seconds"), "row": "contracts",
                                                         "silent": 181, "log": "x.log", "where": "merge_run"}) + "\n", encoding="utf-8")
    got = watchdog.collect_gate_hang(p, now)
    assert [r["row"] for r in got["recent"]] == ["contracts"]
    assert watchdog.collect_gate_hang(p, now + 7 * 3600) == {"recent": []}
