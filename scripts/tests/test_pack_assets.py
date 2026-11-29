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


def _served(z):
    """Every logical name a pack serves: stored members plus mc2pak.aliases rows, '<name>.tga.ktx2' read as '<name>.tga'."""
    names = [n for n in z.namelist() if not n.startswith("mc2pak.")]
    if "mc2pak.aliases" in z.namelist():
        names += [ln.split("\t")[0] for ln in z.read("mc2pak.aliases").decode().splitlines()]
    return {n.lower()[:-5] if n.lower().endswith((".tga.ktx2", ".png.ktx2", ".jpg.ktx2")) else n.lower() for n in names}


def test_stock_rebuild_serves_every_source_name(tmp_path):
    """The rebuilt stock pack serves every name the FST mirror did, its duplicate-content aliases included (they fell to the FSTs)."""
    src = tmp_path / "inst"
    (src / "paks").mkdir(parents=True)
    rgba = np.random.default_rng(5).integers(0, 255, (8, 8, 4), dtype=np.uint8)
    buf = io.BytesIO()
    PIL.fromarray(rgba, "RGBA").save(buf, "TGA")
    with zipfile.ZipFile(src / "paks/stock.mc2pak", "w") as z:
        z.writestr("mc2pak.json", b'{"format":1,"sources":[{"name":"tgl.fst"}]}')
        z.writestr("data/tgl/A.tga", buf.getvalue())
        z.writestr("data/x.fit", b"FITini\n")
        z.writestr("mc2pak.aliases", "data/tgl/b.tga\tdata/tgl/a.tga\ttgl.fst\ndata/y.fit\tdata/x.fit\ttgl.fst\n")
    man = {"skipped": [], "converted": {}, "units": {}}
    pa.build_stock(src, tmp_path / "out", man, 1)
    with zipfile.ZipFile(src / "paks/stock.mc2pak") as a, zipfile.ZipFile(tmp_path / "out/paks/stock.mc2pak") as b:
        assert _served(a) <= _served(b)
        assert pa.zread(b, "data/tgl/b.tga.ktx2") == b.read("data/tgl/A.tga.ktx2")
        assert pa.zread(b, "data/y.fit") == b"FITini\n"


def test_packed_install_declared_assets_are_owned_by_the_pack(tmp_path):
    """A declared intentional asset the pack superseded is not 'absent': capture and parity accept the packed install."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    import asset_parity
    (tmp_path / "paks").mkdir()
    (tmp_path / "paks/pack-manifest.json").write_text('{"remove": {"data/art/x.tga": "loose superseded"}}')
    assert asset_parity.packed_superseded(tmp_path) == {"data/art/x.tga"}
    asset_parity.owned_paths(tmp_path, {}, {"data/art/x.tga": "0" * 64})
    with pytest.raises(ValueError):
        asset_parity.owned_paths(tmp_path, {}, {"data/art/y.tga": "0" * 64})
