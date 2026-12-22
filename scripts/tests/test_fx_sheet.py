"""fx_sheet.py: a strip uses exactly this run's frames, and any failed or missing capture makes the command exit nonzero."""
from __future__ import annotations

import sys
from pathlib import Path

import pytest
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "toy_scene"))
import fx_sheet  # noqa: E402


class _R:
    def __init__(self, rc=0):
        self.returncode, self.stdout, self.stderr = rc, "", ""


def _png(p, colour):
    Image.new("RGB", (32, 16), colour).save(p)


def _fake(monkeypatch, behave):
    """behave(cmd) -> (rc, files to write); the toy is replaced by it."""
    def run(cmd, **_):
        rc, files = behave(cmd)
        for f, c in files:
            _png(f, c)
        return _R(rc)
    monkeypatch.setattr(fx_sheet.subprocess, "run", run)


def _args(tmp_path, *extra):
    return ["--exe", "toy.exe", "--cwd", str(tmp_path), "--out", str(tmp_path / "out"), "--presets", "day", "--cameras", "game",
            "--cell", "64", *extra]


def _main(args):
    old = sys.argv
    sys.argv = ["fx_sheet.py", *args]
    try:
        return fx_sheet.main()
    finally:
        sys.argv = old


def _cap(cmd):
    return Path(cmd[cmd.index("--capture") + 1])


def _seq(cmd):
    return int(cmd[cmd.index("--sequence") + 1]) if "--sequence" in cmd else 0


def _frames(cap, n, colour):
    return [(cap.with_name(f"{cap.stem}_{k:04d}.png"), colour) for k in range(n)]


def test_strip_ignores_frames_left_by_an_earlier_longer_run(tmp_path, monkeypatch):
    out = tmp_path / "out"
    state = {"colour": (255, 0, 0), "n": 8}

    def behave(cmd):
        cap = _cap(cmd)
        if _seq(cmd):
            return 0, _frames(cap, state["n"], state["colour"])
        return 0, [(cap, state["colour"])]

    _fake(monkeypatch, behave)
    assert _main(_args(tmp_path, "--strip", "8")) == 0
    state.update(colour=(0, 255, 0), n=4)
    assert _main(_args(tmp_path, "--strip", "4")) == 0
    strip = Image.open(out / "strip.png")
    assert strip.size == (4 * 32, 16)   # exactly the 4 requested frames in one row; 8 would wrap to a second row


def test_strip_with_a_missing_frame_fails(tmp_path, monkeypatch):
    def behave(cmd):
        cap = _cap(cmd)
        if _seq(cmd):
            return 0, _frames(cap, 3, (9, 9, 9))   # 4 requested, 3 written
        return 0, [(cap, (9, 9, 9))]

    _fake(monkeypatch, behave)
    assert _main(_args(tmp_path, "--strip", "4")) != 0


def test_failed_strip_run_fails(tmp_path, monkeypatch):
    def behave(cmd):
        cap = _cap(cmd)
        if _seq(cmd):
            return 1, _frames(cap, 2, (9, 9, 9))
        return 0, [(cap, (9, 9, 9))]

    _fake(monkeypatch, behave)
    assert _main(_args(tmp_path, "--strip", "2")) != 0


def test_ab_all_variants_failing_exits_nonzero(tmp_path, monkeypatch):
    _fake(monkeypatch, lambda cmd: (1, []))
    assert _main(_args(tmp_path, "--ab", "base=", "new=")) != 0


def test_ab_one_variant_failing_exits_nonzero(tmp_path, monkeypatch):
    def behave(cmd):
        cap = _cap(cmd)
        return (1, []) if cap.stem.endswith("new") else (0, [(cap, (9, 9, 9))])

    _fake(monkeypatch, behave)
    assert _main(_args(tmp_path, "--ab", "base=", "new=")) != 0


def test_partial_still_failure_exits_nonzero(tmp_path, monkeypatch):
    def behave(cmd):
        cap = _cap(cmd)
        return (1, []) if "close" in cap.stem else (0, [(cap, (9, 9, 9))])

    _fake(monkeypatch, behave)
    assert _main(_args(tmp_path, "--cameras", "game;close")) != 0


def test_all_good_exits_zero(tmp_path, monkeypatch):
    _fake(monkeypatch, lambda cmd: (0, [(_cap(cmd), (9, 9, 9))] if not _seq(cmd) else _frames(_cap(cmd), _seq(cmd), (9, 9, 9))))
    assert _main(_args(tmp_path, "--strip", "2")) == 0
    assert _main(_args(tmp_path, "--ab", "a=", "b=")) == 0
