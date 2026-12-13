"""build_pack must never destroy the installed mod when a rebuild fails."""
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.bt2018_mechs import build_pack as bp


def make_pack(d, sentinel="old"):
    (d / "content").mkdir(parents=True)
    (d / "content" / "report.json").write_text("{}")
    (d / "sentinel.txt").write_text(sentinel)
    return d


def fake_build(fail):
    def _b(args, stage):
        stage.mkdir(parents=True)
        (stage / "sentinel.txt").write_text("new")
        (stage / "content").mkdir()
        (stage / "content" / "report.json").write_text("{}")
        if fail == "exit":
            raise SystemExit("validation failed")
        if fail == "exc":
            raise RuntimeError("boom")
        return {"ok": 1}
    return _b


@pytest.mark.parametrize("fail", ["exit", "exc"])
def test_failed_build_keeps_old_mod(tmp_path, monkeypatch, fail):
    out = make_pack(tmp_path / "mod")
    monkeypatch.setattr(bp, "_build_into", fake_build(fail))
    with pytest.raises((SystemExit, RuntimeError)):
        bp.build(SimpleNamespace(), out)
    assert (out / "sentinel.txt").read_text() == "old"
    assert sorted(p.name for p in tmp_path.iterdir()) == ["mod"]


def test_success_replaces(tmp_path, monkeypatch):
    out = make_pack(tmp_path / "mod")
    monkeypatch.setattr(bp, "_build_into", fake_build(None))
    assert bp.build(SimpleNamespace(), out) == {"ok": 1}
    assert (out / "sentinel.txt").read_text() == "new"
    assert sorted(p.name for p in tmp_path.iterdir()) == ["mod"]


def test_fresh_out(tmp_path, monkeypatch):
    monkeypatch.setattr(bp, "_build_into", fake_build(None))
    bp.build(SimpleNamespace(), tmp_path / "mod")
    assert (tmp_path / "mod" / "sentinel.txt").read_text() == "new"


def test_refuses_foreign_dir(tmp_path, monkeypatch):
    out = tmp_path / "mod"
    out.mkdir()
    (out / "precious.txt").write_text("x")
    monkeypatch.setattr(bp, "_build_into", fake_build(None))
    with pytest.raises(SystemExit):
        bp.build(SimpleNamespace(), out)
    assert (out / "precious.txt").exists()


def test_swap_rename_failure_restores(tmp_path, monkeypatch):
    out = make_pack(tmp_path / "mod")
    new = make_pack(tmp_path / ".mod.new", "new")
    real = Path.rename

    def bad(self, target):
        if self == new:
            raise OSError("locked")
        return real(self, target)
    monkeypatch.setattr(Path, "rename", bad)
    with pytest.raises(OSError):
        bp.swap_dir(new, out)
    assert (out / "sentinel.txt").read_text() == "old"
