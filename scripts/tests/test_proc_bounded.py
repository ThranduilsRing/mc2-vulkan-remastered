"""proc.snapshot_names / image_running: bounded, three-valued (True / False / None = UNKNOWN), no tasklist/wmic."""
import os
import threading
import time

import proc


def test_snapshot_lists_this_process():
    snap = proc.snapshot_names(10)
    assert snap is not None and os.getpid() in snap


def test_image_running_true_false():
    me = proc.snapshot_names(10)[os.getpid()]
    assert proc.image_running(me, timeout=10) is True
    assert proc.image_running("definitely-not-a-process-xyz.exe", timeout=10) is False


def test_hung_inventory_is_unknown_within_the_deadline(monkeypatch):
    release = threading.Event()
    monkeypatch.setattr(proc, "_is_windows", lambda: True)
    monkeypatch.setattr(proc, "_toolhelp_snapshot", lambda: release.wait(5) and {})
    t = time.time()
    try:
        assert proc.image_running("mc2.exe", timeout=0.3) is None
        assert time.time() - t < 2
    finally:
        release.set()


def test_failed_inventory_is_unknown_not_false(monkeypatch):
    def boom():
        raise proc.InventoryUnavailable("nope")
    monkeypatch.setattr(proc, "_is_windows", lambda: True)
    monkeypatch.setattr(proc, "_toolhelp_snapshot", boom)
    assert proc.image_running("mc2.exe") is None
    assert proc.snapshot_names() is None
