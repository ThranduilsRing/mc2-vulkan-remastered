"""tools/assets: the pack builder's lossless round trip, alias dedupe, gray / PNG-named-TGA conversion, and the tgl sidecar classifier."""
import io
import sys
import zipfile
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "assets"))
pytest.importorskip("compression.zstd")
np = pytest.importorskip("numpy")
PIL = pytest.importorskip("PIL.Image")
import pack_assets as pa  # noqa: E402
import tgl_audit  # noqa: E402


def _tga(path, arr, mode):
    PIL.fromarray(arr, mode).save(path)


def test_classifier_classes():
    trees = {"a_palm"}
    assert tgl_audit.classify("a_palm", (1024, 1024), (128, 128), trees) == "b"
    assert tgl_audit.classify("a_x", (128, 128), (128, 128), trees) == "a"
    assert tgl_audit.classify("bt_mech", (2048, 2048), None, trees) == "c"
    assert tgl_audit.classify("a_y", (256, 256), (128, 128), trees) == "d"


def test_lossless_roundtrip_gray_png_named_tga_and_alias(tmp_path):
    rng = np.random.default_rng(3)
    src, out = tmp_path / "src", tmp_path / "packs"
    (src / "data/tgl/512").mkdir(parents=True)
    (src / "data/tgl/1024").mkdir(parents=True)
    rgba = rng.integers(0, 255, (16, 16, 4), dtype=np.uint8)
    _tga(src / "data/tgl/512/T.tga", rgba, "RGBA")
    _tga(src / "data/tgl/1024/T.tga", rgba, "RGBA")           # the 512 / 1024 tier duplicate
    _tga(src / "data/mask.tga", rng.integers(0, 255, (8, 8), dtype=np.uint8), "L")   # 8-bit gray TGA
    buf = io.BytesIO()
    PIL.fromarray(rgba, "RGBA").save(buf, "PNG")
    (src / "data/menu.tga").write_bytes(buf.getvalue())       # a PNG named .tga
    pa.build(src, out, 1)
    assert pa.verify(src, out) == 0
    man = __import__("json").loads((out / "pack-manifest.json").read_text())
    assert set(man["converted"]) >= {"data/mask.tga", "data/menu.tga", "data/tgl/512/T.tga"} and not man["skipped"]
    with zipfile.ZipFile(out / "paks/loose.mc2pak") as z:
        tiers = [n for n in z.namelist() if n.lower().endswith("t.tga.ktx2")]
        assert len(tiers) == 1                                 # stored once; the other tier rides mc2pak.aliases
        other = ({"data/tgl/1024/T.tga.ktx2", "data/tgl/512/T.tga.ktx2"} - set(tiers)).pop()
        assert other.lower() in z.read("mc2pak.aliases").decode()   # the engine keys are lowercase
        assert pa.zread(z, other) == z.read(tiers[0])
        kind = [pa.read_ktx2_levels(z.read(n))[0] for n in z.namelist() if n.endswith(".ktx2")]
    assert set(kind) == {37}                                   # lossless RGBA8 only, never BCn
