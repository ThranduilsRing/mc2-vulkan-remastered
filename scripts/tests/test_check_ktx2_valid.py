"""check_ktx2_valid: an explicit --install must exist, be a directory and hold textures."""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "mc2texcook"))
import check_ktx2_valid as chk  # noqa: E402


def _patch(monkeypatch, tmp_path, argv):
    monkeypatch.setattr(chk, "find_ktx", lambda: "ktx")
    monkeypatch.setattr(chk, "fixture_files", lambda td: [td / "f1.ktx2", td / "f2.ktx2"])
    monkeypatch.setattr(subprocess, "run", lambda *a, **k: subprocess.CompletedProcess(a, 0, "", ""))
    monkeypatch.setattr(sys, "argv", ["check", *argv])


def test_missing_install_dir_fails(tmp_path, monkeypatch, capsys):
    _patch(monkeypatch, tmp_path, ["--install", str(tmp_path / "typo")])
    assert chk.main() != 0
    assert "typo" in capsys.readouterr().out


def test_install_is_a_file_fails(tmp_path, monkeypatch):
    f = tmp_path / "f"; f.write_text("x")
    _patch(monkeypatch, tmp_path, ["--install", str(f)])
    assert chk.main() != 0


def test_empty_install_sweep_fails(tmp_path, monkeypatch):
    (tmp_path / "inst").mkdir()
    _patch(monkeypatch, tmp_path, ["--install", str(tmp_path / "inst")])
    assert chk.main() != 0


def test_counts_reported_separately(tmp_path, monkeypatch, capsys):
    inst = tmp_path / "inst"; inst.mkdir(); (inst / "a.ktx2").write_bytes(b"")
    _patch(monkeypatch, tmp_path, ["--install", str(inst)])
    assert chk.main() == 0
    out = capsys.readouterr().out
    assert "install 1/1" in out and "fixtures 2/2" in out


def test_no_install_still_passes(tmp_path, monkeypatch):
    _patch(monkeypatch, tmp_path, [])
    assert chk.main() == 0
