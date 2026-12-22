"""tools/mc2texcook/repack_ktx2.py: atomic replacement and level validation (Astra #114, #115)."""
import struct
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "mc2texcook"))
pytest.importorskip("numpy")
import repack_ktx2 as rk  # noqa: E402

texcook = rk.texcook


def _rgba8(w=4, h=4):
    levels = [bytes(range(256))[: w * h * 4].ljust(w * h * 4, b"\1")]
    return texcook.write_ktx2(texcook.VK_RGBA8_UNORM, w, h, levels), levels


@pytest.fixture
def run(monkeypatch, tmp_path):
    monkeypatch.setattr(rk.check_ktx2_valid, "find_ktx", lambda: "fake-ktx")
    monkeypatch.setattr(rk.subprocess, "run", lambda *a, **k: subprocess.CompletedProcess(a, 1))   # every file "fails validation"

    def go(*extra):
        monkeypatch.setattr(sys, "argv", ["repack_ktx2.py", str(tmp_path), *extra])
        return rk.main()
    return go


def test_write_failure_keeps_the_original_texture(run, monkeypatch, tmp_path):
    data, levels = _rgba8()
    f = tmp_path / "a.ktx2"
    f.write_bytes(data)

    def disk_full(self, payload):
        with open(self, "wb") as part:
            part.write(payload[:10])
        raise OSError("disk full")
    monkeypatch.setattr(Path, "write_bytes", disk_full)
    monkeypatch.setattr(rk.os, "fsync", lambda fd: (_ for _ in ()).throw(OSError("disk full")))
    run()
    assert f.read_bytes() == data
    assert [p.name for p in tmp_path.iterdir()] == ["a.ktx2"]   # no temp sibling left behind


def test_repack_replaces_through_a_temp_sibling(run, tmp_path):
    data, levels = _rgba8()
    f = tmp_path / "a.ktx2"
    f.write_bytes(data)
    assert run() == 0
    assert texcook.read_ktx2(f.read_bytes())[3] == levels
    assert [p.name for p in tmp_path.iterdir()] == ["a.ktx2"]


def test_level_offset_beyond_eof_is_rejected_and_the_file_kept(run, tmp_path):
    data, _ = _rgba8()
    bad = bytearray(data)
    struct.pack_into("<Q", bad, 80, len(bad) + 4096)   # level 0 offset past EOF: read_ktx2 returns an empty slice
    f = tmp_path / "a.ktx2"
    f.write_bytes(bytes(bad))
    assert run() == 1
    assert f.read_bytes() == bytes(bad)


@pytest.mark.parametrize("field,value", [(28, 1), (32, 2), (36, 6)])   # depth, layers, faces
def test_unsupported_layers_faces_depth_are_rejected(run, tmp_path, field, value):
    data, _ = _rgba8()
    bad = bytearray(data)
    struct.pack_into("<I", bad, field, value)
    f = tmp_path / "a.ktx2"
    f.write_bytes(bytes(bad))
    assert run() == 1
    assert f.read_bytes() == bytes(bad)


def test_level_byte_count_must_match_rgba8(run, tmp_path):
    data, _ = _rgba8()
    f = tmp_path / "a.ktx2"
    bad = texcook.write_ktx2(texcook.VK_RGBA8_UNORM, 4, 4, [bytes(60)])
    f.write_bytes(bad)
    assert run() == 1
    assert f.read_bytes() == bad
