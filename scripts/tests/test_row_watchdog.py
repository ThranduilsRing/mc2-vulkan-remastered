"""Row silence watchdog (owner 12-17 12:18: contracts checks fail/hang loudly; merge-1217-115639 sat 600 s silent).

A row that prints nothing and burns no CPU dies as HANG within the limit with its tail, process tree and a gate-hang record; a slow row
that keeps printing, or computes silently, passes."""
import json
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tools" / "ops"))
import console_child  # noqa: E402
import row_watchdog  # noqa: E402

HANGS = [sys.executable, "-c", "print('row: waiting on something', flush=True); import time; time.sleep(120)"]
PRINTS = [sys.executable, "-c", "import time\nfor i in range(7):\n    print('tick', i, flush=True); time.sleep(1)"]
COMPUTES = [sys.executable, "-c", "import time\nt = time.time()\nwhile time.time() - t < 7: pass\nprint('done', flush=True)"]


def _watch(tmp_path, argv, monkeypatch):
    monkeypatch.setattr(row_watchdog, "HANG_LOG", tmp_path / "gate-hang.jsonl")
    log = (tmp_path / "row.log").open("wb")
    proc = subprocess.Popen(argv, stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, **console_child.child_kwargs(redirected=True))
    t0 = time.monotonic()
    rc, how = row_watchdog.watch(proc, log, "contracts", timeout=60, limit=3, poll_s=0.5, where="test")
    log.close()
    return rc, how, time.monotonic() - t0, (tmp_path / "row.log").read_text(encoding="utf-8", errors="replace")


def test_a_silent_row_fails_as_hang_within_the_limit(tmp_path, monkeypatch):
    rc, how, secs, text = _watch(tmp_path, HANGS, monkeypatch)
    assert (rc, how) == (row_watchdog.RC_HANG, "hang") and secs < 20
    assert "HANG row=contracts silent=" in text and "row: waiting on something" in text
    assert "--- live process tree ---" in text and "time.sleep(120)" in text
    rec = json.loads((tmp_path / "gate-hang.jsonl").read_text(encoding="utf-8").splitlines()[-1])
    assert rec["row"] == "contracts" and rec["where"] == "test"


def test_a_slow_row_that_keeps_printing_passes(tmp_path, monkeypatch):
    rc, how, secs, text = _watch(tmp_path, PRINTS, monkeypatch)
    assert (rc, how) == (0, "ok") and "HANG" not in text and secs >= 6


def test_a_silent_row_that_computes_passes(tmp_path, monkeypatch):
    rc, how, secs, text = _watch(tmp_path, COMPUTES, monkeypatch)
    assert (rc, how) == (0, "ok") and "HANG" not in text


def test_run_logged_kills_a_silent_child_with_a_hang_report(tmp_path, monkeypatch):
    import importlib.util   # this tree's tools/lane_merge.py, whatever another test module put in sys.modules first
    spec = importlib.util.spec_from_file_location("lane_merge_under_test", ROOT / "tools" / "lane_merge.py")
    lane_merge = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(lane_merge)
    monkeypatch.setattr(row_watchdog, "HANG_LOG", tmp_path / "gate-hang.jsonl")
    t0 = time.monotonic()
    r = lane_merge.run_logged(str(tmp_path), HANGS, log_path=str(tmp_path / "gate.log"), row="contracts", silent_s=3, tick_s=0.5)
    assert r.returncode == row_watchdog.RC_HANG and time.monotonic() - t0 < 20
    assert "HANG row=contracts" in r.stdout and "row: waiting on something" in r.stdout
    assert "HANG row=contracts" in (tmp_path / "gate.log").read_text(encoding="utf-8")
    ok = lane_merge.run_logged(str(tmp_path), PRINTS, row="slow", silent_s=3, tick_s=0.5)
    assert ok.returncode == 0 and "HANG" not in ok.stdout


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
