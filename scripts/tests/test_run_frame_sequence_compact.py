"""compact_sequence: seq PNGs become q92 JPGs (the box proofs held 136 GB of 1080p PNG frames); MC2_SEQ_KEEP_PNG=1 keeps them."""
import os
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
pytest.importorskip("PIL")
from PIL import Image  # noqa: E402
import run_frame_sequence as rfs  # noqa: E402


def _frames(tmp_path):
    out = []
    for i in range(2):
        p = tmp_path / f"seq_{i:04d}.png"
        Image.effect_noise((256, 256), 60).convert("RGB").save(p)
        out.append(p)
    return out


def test_default_keeps_pngs_for_ab_and_metrics(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_SEQ_ARCHIVE_JPG", raising=False)
    monkeypatch.delenv("MC2_SEQ_KEEP_PNG", raising=False)
    pngs = _frames(tmp_path)
    assert rfs.compact_sequence(pngs) == 0 and all(p.exists() for p in pngs)


def test_archive_replaces_pngs_with_smaller_jpgs(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_SEQ_ARCHIVE_JPG", "1")
    monkeypatch.delenv("MC2_SEQ_KEEP_PNG", raising=False)
    pngs = _frames(tmp_path)
    before = sum(p.stat().st_size for p in pngs)
    freed = rfs.compact_sequence(pngs)
    assert freed > 0 and freed < before
    assert not any(p.exists() for p in pngs) and all(p.with_suffix(".jpg").exists() for p in pngs)


def test_keep_png_env_leaves_frames_alone(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_SEQ_ARCHIVE_JPG", "1")
    monkeypatch.setenv("MC2_SEQ_KEEP_PNG", "1")
    pngs = _frames(tmp_path)
    assert rfs.compact_sequence(pngs) == 0 and all(p.exists() for p in pngs)


def test_a_picture_is_complete_only_with_its_closing_chunk(tmp_path):
    whole, _ = _frames(tmp_path)
    assert rfs.png_complete(whole)
    cut = tmp_path / "cut.png"
    cut.write_bytes(whole.read_bytes()[:-1])
    empty = tmp_path / "empty.png"
    empty.write_bytes(b"")
    assert not rfs.png_complete(cut) and not rfs.png_complete(empty) and not rfs.png_complete(tmp_path / "none.png")
