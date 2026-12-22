"""tools/assets/pack_assets.py: sound extraction publishes only after the shared pack, self-lossless recook keeps its MC2SRC marker,
and the legacy round-trip check reads the OUTPUT's marker (Astra #69, #70, #71)."""
import json
import sys
import zipfile
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "assets"))
pytest.importorskip("compression.zstd")
np = pytest.importorskip("numpy")
PIL = pytest.importorskip("PIL.Image")
import pack_assets as pa  # noqa: E402


def _sound_tree(tmp_path):
    name = "data/sound/stock.wav"
    base = tmp_path / "paks"
    base.mkdir()
    pa.pack_zip(base / "stock.mc2pak", [(name, b"stock", None), ("data/other.txt", b"keep", None)], "stock")
    manifest = base / "pack-manifest.json"
    manifest.write_text(json.dumps({"units": {"paks/stock.mc2pak": {"members": [name, "data/other.txt"]}}, "loose": []}))
    return name, base / "stock.mc2pak", manifest


def test_sound_pack_over_budget_leaves_every_original_pack_untouched(tmp_path, monkeypatch):
    name, stock, manifest = _sound_tree(tmp_path)
    before, doc = stock.read_bytes(), manifest.read_text()
    monkeypatch.setattr(pa, "RELEASE_PAK_LIMIT", 1)
    with pytest.raises(ValueError, match="exceeds release budget"):
        pa.pack_release_sound(tmp_path, [])
    assert stock.read_bytes() == before
    assert manifest.read_text() == doc
    assert not (tmp_path / "paks/sound.mc2pak").exists()


def test_sound_pack_write_failure_leaves_every_original_pack_untouched(tmp_path, monkeypatch):
    name, stock, manifest = _sound_tree(tmp_path)
    before = stock.read_bytes()

    def fail(*a, **k):
        raise OSError("disk full")
    monkeypatch.setattr(pa, "pack_zip", fail)
    with pytest.raises(OSError):
        pa.pack_release_sound(tmp_path, [])
    assert stock.read_bytes() == before
    with zipfile.ZipFile(stock) as z:
        assert name in z.namelist()


def test_sound_pack_success_still_strips_the_source_pack(tmp_path):
    name, stock, manifest = _sound_tree(tmp_path)
    sound = pa.pack_release_sound(tmp_path, [])
    assert list(sound) == ["paks/sound.mc2pak"]
    with zipfile.ZipFile(stock) as z:
        assert name not in z.namelist() and "data/other.txt" in z.namelist()
    assert json.loads(manifest.read_text())["units"]["paks/stock.mc2pak"]["members"] == ["data/other.txt"]


def _img(h=8, w=8):
    rng = np.random.default_rng(3)
    return rng.integers(0, 255, (h, w, 4), dtype=np.uint8)


def test_loose_lossless_ktx2_recook_carries_the_mc2src_marker(tmp_path):
    src, out = tmp_path / "src", tmp_path / "packs"
    rel = "data/art/foo.tga.ktx2"
    (src / rel).parent.mkdir(parents=True)
    (src / rel).write_bytes(pa.build_ktx2(pa.mip_chain(_img()), kvd=pa.kvd_for("tga 32 8")))
    pa.build(src, out, 1)
    with zipfile.ZipFile(out / "paks/loose.mc2pak") as z:
        member = [n for n in z.namelist() if n.endswith("foo.tga.ktx2")]
        assert member
        assert pa.kvd_marker(pa.ktx2_kvd(pa.zread(z, member[0]))) == "tga 32 8"


def _tga32(path, arr, desc=8):
    h, w = arr.shape[:2]
    rows = arr if desc & 0x20 else arr[::-1]
    px = rows[..., [2, 1, 0, 3]]
    path.write_bytes(bytes([0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, w & 255, w >> 8, h & 255, h >> 8, 32, desc]) + px.tobytes())


def test_legacy_roundtrip_accepts_a_correct_marker(tmp_path):
    arr = _img()
    tga = tmp_path / "a.tga"
    _tga32(tga, arr)
    rgba, marker = pa.load_source(tga, ".tga")
    ktx = pa.build_ktx2(pa.mip_chain(rgba), kvd=pa.kvd_for(marker))
    assert pa.legacy_roundtrip(ktx, tga, rgba)


@pytest.mark.parametrize("kvd", [b"", pa.kvd_for("tga 24 8"), pa.kvd_for("tga 32 0"), pa.kvd_for("bmp 32 8"), pa.kvd_for("tga 0 0")],
                         ids=["missing", "wrong-bpp", "wrong-descriptor", "unknown-kind", "zero-channels"])
def test_legacy_roundtrip_fails_when_the_output_marker_is_missing_or_wrong(tmp_path, kvd):
    arr = _img()
    tga = tmp_path / "a.tga"
    _tga32(tga, arr)
    rgba, _ = pa.load_source(tga, ".tga")
    assert not pa.legacy_roundtrip(pa.build_ktx2(pa.mip_chain(rgba), kvd=kvd), tga, rgba)


def test_legacy_roundtrip_checks_png_sources_too(tmp_path):
    arr = _img()
    png = tmp_path / "a.png"
    PIL.fromarray(arr, "RGBA").save(png)
    rgba, marker = pa.load_source(png, ".png")
    assert marker == "png 4 0"
    assert pa.legacy_roundtrip(pa.build_ktx2(pa.mip_chain(rgba), kvd=pa.kvd_for(marker)), png, rgba)
    assert not pa.legacy_roundtrip(pa.build_ktx2(pa.mip_chain(rgba)), png, rgba)
    assert not pa.legacy_roundtrip(pa.build_ktx2(pa.mip_chain(rgba), kvd=pa.kvd_for("png 3 0")), png, rgba)


def test_legacy_roundtrip_fails_when_pixels_differ(tmp_path):
    arr = _img()
    tga = tmp_path / "a.tga"
    _tga32(tga, arr)
    rgba, marker = pa.load_source(tga, ".tga")
    other = rgba.copy()
    other[0, 0, 0] ^= 255
    assert not pa.legacy_roundtrip(pa.build_ktx2(pa.mip_chain(other), kvd=pa.kvd_for(marker)), tga, rgba)
