"""box_run.probe(): three attempts with backoff, each miss logged; one slow handshake must not send rows to the PC."""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
import box_run  # noqa: E402


def _setup(monkeypatch, results):
    calls, waits = [], []
    monkeypatch.setattr(box_run, "box_retired", lambda *a, **k: False)
    monkeypatch.setattr(box_run, "_backoff", waits.append)

    def fake_run(cmd, **kw):
        calls.append((cmd, kw))
        r = results[len(calls) - 1]
        if isinstance(r, Exception):
            raise r
        return SimpleNamespace(returncode=r)
    monkeypatch.setattr(box_run, "run", fake_run)
    return calls, waits


def test_miss_then_success(monkeypatch, capsys):
    calls, waits = _setup(monkeypatch, [subprocess.TimeoutExpired("ssh", 30), 0])
    assert box_run.probe() == 0
    assert len(calls) == 2 and len(waits) == 1
    assert "probe miss 1/5" in capsys.readouterr().err
    assert "ConnectTimeout=90" in calls[0][0] and calls[0][1]["timeout"] == 120


def test_three_misses_fail_and_log_each(monkeypatch, capsys):
    calls, waits = _setup(monkeypatch, [subprocess.TimeoutExpired("ssh", 120), 255, subprocess.TimeoutExpired("ssh", 120), 255, 255])
    assert box_run.probe() != 0
    err = capsys.readouterr().err
    assert len(calls) == 5 and len(waits) == 4
    assert all(f"probe miss {n}/5" in err for n in (1, 2, 3, 4, 5))


def test_unreachable_line_is_loud_and_names_allow_local():
    src = Path(box_run.__file__).read_text(encoding="utf-8")
    assert "BOX_UNREACHABLE" in src and "--allow-local" in src
