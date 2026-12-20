"""video_upscale peek/sheet tools must fail loudly and sort frames numerically (Astra 12-19 #176, #177, #179).

The scripts are run as __main__ via runpy with subprocess.run faked, so no ffmpeg is needed.
"""
import json
import os
import runpy
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
TOOLS = ROOT / "tools" / "video_upscale"


def _run(script, argv, monkeypatch):
    monkeypatch.setattr(sys, "argv", [str(TOOLS / script)] + [str(a) for a in argv])
    try:
        runpy.run_path(str(TOOLS / script), run_name="__main__")
    except SystemExit as e:
        return e.code or 0
    return 0


def _write_png(path, color=(200, 10, 10), size=(32, 24)):
    Image.new("RGB", size, color).save(path)


def test_peek_class_fails_when_ffmpeg_fails(tmp_path, monkeypatch, capsys):
    inv = [{"name": "a.bik", "w": 128, "h": 72, "frames": 50, "audio": 0},
           {"name": "broken.bik", "w": 128, "h": 72, "frames": 3, "audio": 0}]
    (tmp_path / "inv.json").write_text(json.dumps(inv))

    def fake_run(cmd, **kw):
        if "broken.bik" in cmd[cmd.index("-i") + 1]:
            return SimpleNamespace(returncode=1)  # ffmpeg error, no output
        _write_png(cmd[-1])
        return SimpleNamespace(returncode=0)

    monkeypatch.setattr(subprocess, "run", fake_run)
    out = tmp_path / "sheet.png"
    rc = _run("peek_class.py", [tmp_path / "inv.json", tmp_path, out], monkeypatch)
    assert rc != 0
    assert "broken.bik" in capsys.readouterr().err
    assert not out.exists()


def test_peek_class_fails_when_clip_has_no_frame_8(tmp_path, monkeypatch, capsys):
    inv = [{"name": "short.bik", "w": 128, "h": 72, "frames": 5, "audio": 0}]
    (tmp_path / "inv.json").write_text(json.dumps(inv))
    # ffmpeg exits 0 but select=eq(n,8) matched nothing, so no image is written
    monkeypatch.setattr(subprocess, "run", lambda cmd, **kw: SimpleNamespace(returncode=0))
    rc = _run("peek_class.py", [tmp_path / "inv.json", tmp_path, tmp_path / "s.png"], monkeypatch)
    assert rc != 0
    assert "short.bik" in capsys.readouterr().err


def test_peek_class_ok_path_still_writes_sheet(tmp_path, monkeypatch):
    inv = [{"name": "a.bik", "w": 128, "h": 72, "frames": 50, "audio": 0}]
    (tmp_path / "inv.json").write_text(json.dumps(inv))

    def fake_run(cmd, **kw):
        _write_png(cmd[-1])
        return SimpleNamespace(returncode=0)

    monkeypatch.setattr(subprocess, "run", fake_run)
    out = tmp_path / "s.png"
    assert _run("peek_class.py", [tmp_path / "inv.json", tmp_path, out], monkeypatch) == 0
    assert out.exists()


def test_peek_frames_sorts_numerically_past_99999(tmp_path, monkeypatch, capsys):
    names = ["%05d.png" % i for i in range(1, 100000)] + ["100000.png"]
    monkeypatch.setattr(subprocess, "run", lambda cmd, **kw: SimpleNamespace(returncode=0))
    monkeypatch.setattr(os, "listdir", lambda p: list(names))
    monkeypatch.setattr(Image, "open", lambda p, *a, **k: Image.new("RGB", (8, 8)))
    out = tmp_path / "o.png"
    assert _run("peek_frames.py", ["clip.bik", out, 2, 8], monkeypatch) == 0
    line = capsys.readouterr().out
    assert "100000 frames" in line
    assert "'100000.png'" in line  # last sample is the last frame, not 99999.png
    assert "'99999.png'" not in line


def test_text_sheets_skips_empty_classes(tmp_path, monkeypatch):
    inv = [{"name": "x.bik", "w": 320, "h": 240, "frames": 12, "audio": 0}]
    (tmp_path / "inv.json").write_text(json.dumps(inv))

    def fake_run(cmd, **kw):
        d = os.path.dirname(cmd[-1])
        for i in range(1, 13):
            _write_png(os.path.join(d, "%06d.png" % i), size=(320, 240))
        return SimpleNamespace(returncode=0)

    monkeypatch.setattr(subprocess, "run", fake_run)
    outdir = tmp_path / "sheets"
    assert _run("text_sheets.py", [tmp_path / "inv.json", tmp_path, outdir], monkeypatch) == 0
    assert (outdir / "c320_240.png").exists()
    assert not (outdir / "c256.png").exists()
