"""parent_watchdog: polling loops stop once the process that started them is gone (a TaskStop kills the shell, not always its child)."""
import os
import subprocess
import sys
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import console_child  # noqa: E402
import parent_watchdog  # noqa: E402

def _wait(pred, s=20.0):
    end = time.time() + s
    while time.time() < end:
        if pred():
            return True
        time.sleep(0.2)
    return False


def test_live_parent_is_not_gone():
    assert not parent_watchdog.ParentWatch().gone()


def test_dead_watched_process_is_gone_and_logged_once():
    pytest.importorskip("psutil")
    p = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         **console_child.child_kwargs(redirected=True))
    lines = []
    w = parent_watchdog.ParentWatch(pid=p.pid, log=lines.append)
    assert not w.gone()
    p.kill()
    p.wait(10)
    assert _wait(w.gone)
    assert w.gone() and len(lines) == 1


def test_reused_pid_counts_as_gone():
    pytest.importorskip("psutil")
    w = parent_watchdog.ParentWatch(pid=os.getpid(), log=lambda m: None)
    w.created -= 100.0                                   # the remembered parent started long before this pid's process
    assert w.gone()
