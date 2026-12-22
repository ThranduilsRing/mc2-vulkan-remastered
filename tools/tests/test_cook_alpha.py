"""tools/menu_planet/cook_alpha.py: re-cooking a frame never truncates the existing KTX2 first (Astra #117)."""
import ast
import os
import sys
import threading
import types
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
np = pytest.importorskip("numpy")
PIL = pytest.importorskip("PIL.Image")
from content_pipeline import texcook  # noqa: E402


def _load_writer_functions():
    """cook_alpha.py is an operator script that reads its G: inputs at import, so only write_atomic and one() are executed here."""
    path = ROOT / "tools" / "menu_planet" / "cook_alpha.py"
    tree = ast.parse(path.read_text(encoding="utf-8"))
    wanted = [n for n in tree.body if isinstance(n, ast.FunctionDef) and n.name in ("write_atomic", "one")]
    mod = types.ModuleType("cook_alpha_writers")
    mod.__dict__.update(os=os, threading=threading, np=np, Image=PIL, texcook=texcook)
    exec(compile(ast.Module(wanted, []), str(path), "exec"), mod.__dict__)
    return mod


ca = _load_writer_functions()


@pytest.fixture
def frame(monkeypatch, tmp_path):
    out = tmp_path / "frames_out"
    out.mkdir()
    src = tmp_path / "carver_01.png"
    PIL.fromarray(np.zeros((8, 8, 4), np.uint8), "RGBA").save(src)
    monkeypatch.setattr(ca, "out", str(out), raising=False)
    monkeypatch.setattr(ca, "dbg", str(tmp_path), raising=False)
    monkeypatch.setattr(ca, "rekey", lambda a: a, raising=False)
    monkeypatch.setattr(ca, "gpu_bc7", lambda rgba: (texcook.VK_BC7_UNORM, [bytes(4 * 16)]), raising=False)
    return src, out / "mcl_menu_planet_anim_01.ktx2"


def test_serialisation_failure_keeps_the_existing_frame(monkeypatch, frame):
    src, dest = frame
    dest.write_bytes(b"valid old frame")

    def boom(*a, **k):
        raise RuntimeError("serialise failed")
    monkeypatch.setattr(texcook, "write_ktx2", boom)
    with pytest.raises(RuntimeError):
        ca.one(str(src))
    assert dest.read_bytes() == b"valid old frame"


def test_interrupted_write_keeps_the_existing_frame_and_no_temp(monkeypatch, frame):
    src, dest = frame
    dest.write_bytes(b"valid old frame")
    monkeypatch.setattr(ca.os, "fsync", lambda fd: (_ for _ in ()).throw(OSError("disk full")))
    with pytest.raises(OSError):
        ca.one(str(src))
    assert dest.read_bytes() == b"valid old frame"
    assert [p.name for p in dest.parent.iterdir()] == [dest.name]


def test_recook_replaces_the_frame(frame):
    src, dest = frame
    dest.write_bytes(b"old")
    assert ca.one(str(src)) == dest.name
    assert texcook.read_ktx2(dest.read_bytes())[1:3] == (8, 8)
