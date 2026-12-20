"""relabel_map must not overwrite its source frames; vu_batch re-plan must retry failed clips (Astra 12-19 #178, #180)."""
import importlib.util
import json
import os
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
TOOLS = ROOT / "tools" / "video_upscale"


def _load(name):
    spec = importlib.util.spec_from_file_location("vu_test_" + name, TOOLS / (name + ".py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def test_relabel_map_rejects_out_dir_equal_to_frames_dir(tmp_path, monkeypatch):
    relabel = pytest.importorskip("cv2") and _load("relabel_map")
    frames = tmp_path / "frames"
    frames.mkdir()
    png = frames / "000001.png"
    png.write_bytes(b"original-bytes")
    (tmp_path / "t.json").write_text("[]")
    (tmp_path / "l.csv").write_text("")
    for out in (frames, tmp_path / "frames" / ".." / "frames", frames / "sub"):
        monkeypatch.setattr(sys, "argv", ["relabel_map.py", str(frames), str(tmp_path / "t.json"), str(tmp_path / "l.csv"), "1", str(out)])
        with pytest.raises(SystemExit) as e:
            relabel.main()
        assert "overlaps" in str(e.value.code)
        assert png.read_bytes() == b"original-bytes"
    assert not (frames / "sub").exists()


@pytest.fixture
def vb(tmp_path, monkeypatch):
    m = _load("vu_batch")
    monkeypatch.setattr(m, "ROOT", tmp_path)
    for n, d in (("MAN", "manifest"), ("LOCKS", "locks"), ("WORK", "work"), ("QC", "qc"), ("LOGS", "logs"), ("OUT", "hd/data/movies")):
        monkeypatch.setattr(m, n, tmp_path / d)
    inv = [dict(name="A.bik", sha256="x", frames=10, r_fps="15/1", w=320, h=180)]
    (tmp_path / "inventory.json").write_text(json.dumps(inv))
    m.MAN.mkdir(); m.LOCKS.mkdir()
    return m


def test_replan_resets_failed_clip_and_reclaims_dead_lock(vb):
    vb.save_m("A", dict(clip="A.bik", status="failed: encode: boom"))
    (vb.LOCKS / "A").mkdir()
    vb.plan()
    assert vb.load_m("A") is None
    assert not (vb.LOCKS / "A").exists()


def test_replan_keeps_failed_clip_with_live_owner(vb, monkeypatch):
    vb.save_m("A", dict(clip="A.bik", status="failed: x"))
    (vb.LOCKS / "A").mkdir()
    (vb.LOCKS / "A" / "owner").write_text("4242")
    monkeypatch.setattr(vb, "pid_alive", lambda pid: pid == 4242)
    vb.plan()
    assert vb.load_m("A")["status"].startswith("failed")
    assert (vb.LOCKS / "A").exists()


def test_worker_releases_lock_after_processing(vb, monkeypatch):
    (vb.ROOT / "queue.json").write_text(json.dumps([dict(name="A.bik", frames=10)]))
    monkeypatch.setattr(vb, "free_gb", lambda: 100)
    def boom(x, gpu): raise RuntimeError("encode")
    monkeypatch.setattr(vb, "process", boom)
    vb.worker(0)
    assert vb.load_m("A")["status"].startswith("failed")
    assert not (vb.LOCKS / "A").exists()
    vb.worker(0)  # failed manifest blocks retry until re-plan
    monkeypatch.setattr(vb, "process", lambda x, g: pytest.fail("retried without re-plan"))
    vb.worker(0)
    vb.plan()
    assert vb.load_m("A") is None
