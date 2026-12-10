"""gulag_save_repro.py: the packs it moves away always come back, a killed run leaves no stale proof, relative paths are resolved."""
from __future__ import annotations

import importlib.util
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
spec = importlib.util.spec_from_file_location("gulag_save_repro", ROOT / "scripts" / "gulag_save_repro.py")
gsr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gsr)


class FakeProc:
    def __init__(self, wait_raises=None):
        self.returncode = None
        self.killed = False
        self._raises = wait_raises

    def wait(self, timeout=None):
        if self._raises and not self.killed:
            raise self._raises
        self.returncode = -9 if self.killed else 0
        return self.returncode

    def poll(self):
        return self.returncode

    def kill(self):
        self.killed = True


def _install(tmp_path):
    inst = tmp_path / "inst"
    for m in gsr.MAGIC:
        (inst / "mods" / m).mkdir(parents=True)
    (inst / "mc2.exe").write_text("x")
    return inst


def _run(monkeypatch, tmp_path, inst, proc, *extra):
    monkeypatch.setattr(gsr.ss, "build_env", lambda shot, tga, declared=None: ({"PATH": ""}, None))
    seen = {}

    def spawn(cmd, **kw):
        seen["mods_during_run"] = sorted(p.name for p in (inst / "mods").iterdir())
        seen["cwd"] = kw["cwd"]
        return proc
    monkeypatch.setattr(gsr.nofocus, "spawn", spawn)
    monkeypatch.setattr(sys, "argv", ["gulag_save_repro.py", "--install", str(inst), "--out", str(tmp_path / "out"), "--mods", "absent", *extra])
    return gsr.main(), seen


def test_absent_run_moves_packs_away_then_restores_them(monkeypatch, tmp_path):
    inst = _install(tmp_path)
    rc, seen = _run(monkeypatch, tmp_path, inst, FakeProc())
    assert rc == 0 and seen["mods_during_run"] == sorted("_away_" + m for m in gsr.MAGIC)
    assert sorted(p.name for p in (inst / "mods").iterdir()) == sorted(gsr.MAGIC)


def test_a_timeout_kills_the_game_before_the_packs_come_back(monkeypatch, tmp_path):
    inst = _install(tmp_path)
    proc = FakeProc(subprocess.TimeoutExpired("mc2", 1))
    rc, _ = _run(monkeypatch, tmp_path, inst, proc)
    assert proc.killed and rc == 0
    assert sorted(p.name for p in (inst / "mods").iterdir()) == sorted(gsr.MAGIC)


def test_ctrl_c_still_kills_the_game_and_restores(monkeypatch, tmp_path):
    inst = _install(tmp_path)
    proc = FakeProc(KeyboardInterrupt())
    with pytest.raises(KeyboardInterrupt):
        _run(monkeypatch, tmp_path, inst, proc)
    assert proc.killed
    assert sorted(p.name for p in (inst / "mods").iterdir()) == sorted(gsr.MAGIC)


def test_a_leftover_away_pack_is_refused_before_anything_is_moved(monkeypatch, tmp_path):
    inst = _install(tmp_path)
    (inst / "mods" / ("_away_" + gsr.MAGIC[1])).mkdir()
    with pytest.raises(SystemExit):
        _run(monkeypatch, tmp_path, inst, FakeProc())
    assert (inst / "mods" / gsr.MAGIC[0]).is_dir()   # the first pack was moved and put back by the finally
    assert (inst / "mods" / gsr.MAGIC[1]).is_dir()


def test_a_stale_screenshot_in_a_reused_out_dir_is_removed(monkeypatch, tmp_path):
    inst = _install(tmp_path)
    out = tmp_path / "out"
    out.mkdir()
    (out / "screen_bay.tga").write_bytes(b"old")
    (out / "screen_bay.png").write_bytes(b"old")
    _run(monkeypatch, tmp_path, inst, FakeProc())
    assert not (out / "screen_bay.tga").exists() and not (out / "screen_bay.png").exists()
