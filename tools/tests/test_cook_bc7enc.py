"""tools/texcook/cook_bc7enc.py: atomic sidecar write and destination collisions (Astra #154, #155)."""
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "texcook"))
np = pytest.importorskip("numpy")
PIL = pytest.importorskip("PIL.Image")
import cook_bc7enc as cb  # noqa: E402


@pytest.fixture(autouse=True)
def fake_encoder(monkeypatch):
    # one BC7 block per 4x4 of the level; the real encoder binary is not needed to test the file handling
    monkeypatch.setattr(cb, "encode_level", lambda bc7enc, lv, role, wd: bytes(((lv.shape[1] + 3) // 4) * ((lv.shape[0] + 3) // 4) * 16))


def _png(path, color):
    path.parent.mkdir(parents=True, exist_ok=True)
    PIL.fromarray(np.full((8, 8, 4), color, np.uint8), "RGBA").save(path)
    return path


def _main(monkeypatch, *argv):
    monkeypatch.setattr(sys, "argv", ["cook_bc7enc.py", "--bc7enc", "fake", *map(str, argv)])
    return cb.main()


def test_duplicate_destination_is_rejected_before_any_work(monkeypatch, tmp_path, capsys):
    a, b = _png(tmp_path / "in" / "xa" / "body.png", 10), _png(tmp_path / "in" / "xb" / "body.png", 200)
    out = tmp_path / "cooked"
    out.mkdir()
    assert _main(monkeypatch, "--out-dir", out, a, b, "--jobs", 2) == 1
    assert "collision" in capsys.readouterr().out
    assert not list(out.iterdir())


def test_distinct_destinations_still_cook(monkeypatch, tmp_path):
    a, b = _png(tmp_path / "in" / "xa" / "one.png", 10), _png(tmp_path / "in" / "xb" / "two.png", 200)
    out = tmp_path / "cooked"
    out.mkdir()
    assert _main(monkeypatch, "--out-dir", out, a, b, "--jobs", 2) == 0
    assert sorted(p.name for p in out.iterdir()) == ["one.ktx2", "two.ktx2"]


def test_failed_write_keeps_the_existing_sidecar_and_leaves_no_partial(monkeypatch, tmp_path):
    src = _png(tmp_path / "in" / "body.png", 10)
    sidecar = src.with_suffix(".ktx2")
    sidecar.write_bytes(b"valid old sidecar")

    def disk_full(self, payload):
        with open(self, "wb") as part:
            part.write(payload[:10])
        raise OSError("disk full")
    monkeypatch.setattr(Path, "write_bytes", disk_full)
    monkeypatch.setattr(cb.os, "fsync", lambda fd: (_ for _ in ()).throw(OSError("disk full")))
    assert _main(monkeypatch, "--force", src) == 1
    assert sidecar.read_bytes() == b"valid old sidecar"
    assert sorted(p.name for p in sidecar.parent.iterdir()) == ["body.ktx2", "body.png"]
