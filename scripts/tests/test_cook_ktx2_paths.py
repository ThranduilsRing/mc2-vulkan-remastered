"""cook_ktx2_textures: embedded image names must not escape _ktxtmp / --deploy."""
from __future__ import annotations

import json
import sys
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "bt2018_import"))
import cook_ktx2_textures as cook  # noqa: E402


def _run(tmp_path, monkeypatch, image_name):
    conv, deploy = tmp_path / "conv", tmp_path / "deploy"
    conv.mkdir(); deploy.mkdir()
    (conv / "m.glb").write_bytes(b"x")
    (tmp_path / "manifest.json").write_text(json.dumps([{"btname": "m"}]), encoding="utf-8")
    ktx = tmp_path / "ktx.exe"; ktx.write_bytes(b"")
    victim_tga = tmp_path / "outside-alb.tga"; victim_tga.write_bytes(b"keep")

    class FakeGLTF:
        def load(self, _p):
            return SimpleNamespace(images=[SimpleNamespace(name=image_name)])

    def fake_cook(_ktx, png, out_ktx2, tmp_uastc):
        Path(out_ktx2).write_bytes(b"cooked")
        return True

    monkeypatch.setattr(cook, "GLTF2", FakeGLTF)
    monkeypatch.setattr(cook, "img_png_bytes", lambda g, im: b"png")
    monkeypatch.setattr(cook, "cook_one_png", fake_cook)
    monkeypatch.setattr(sys, "argv", ["cook", "--manifest", str(tmp_path / "manifest.json"),
                                      "--conversions", str(conv), "--deploy", str(deploy / "tgl"),
                                      "--ktx", str(ktx)])
    cook.main()
    return victim_tga


def test_traversal_image_name_cannot_write_or_delete_outside(tmp_path, monkeypatch):
    victim = _run(tmp_path, monkeypatch, "../../outside-alb.png")
    assert victim.read_bytes() == b"keep"
    assert not (tmp_path / "outside-alb.ktx2").exists()
    assert not (tmp_path / "conv" / "outside-alb.png").exists()
    assert not list(tmp_path.rglob("outside-alb.png"))


def test_safe_stem_rejects_escapes():
    for bad in ("../x-alb.png", "..\\x-alb.png", "a/b-alb.png", "C:x-alb.png", "/abs-alb.png", "..", ""):
        assert cook.safe_stem(bad) is None, bad
    assert cook.safe_stem("ChrTxrMech_A-ALB.png") == "chrtxrmech_a-alb"


def test_normal_name_still_cooks(tmp_path, monkeypatch):
    _run(tmp_path, monkeypatch, "Mech-alb.png")
    assert (tmp_path / "deploy" / "tgl" / "mech-alb.ktx2").read_bytes() == b"cooked"
    assert (tmp_path / "deploy" / "tgl" / "128" / "mech-alb.ktx2").is_file()
