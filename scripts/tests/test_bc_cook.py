"""tools/assets/bc_cook.py and its pack_assets wiring: format choice (colour / normal / data, sRGB flag), the quality gate, the BC KTX2
container, the stock.mc2pak bytes-source regression and determinism. The encoder binary (tools/assets/bcenc, Linux) is optional: tests
that need it skip without it."""
import struct
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "assets"))
pytest.importorskip("compression.zstd")
np = pytest.importorskip("numpy")
import bc_cook as bc  # noqa: E402
import pack_assets as pa  # noqa: E402

needs_encoder = pytest.mark.skipif(not bc.encoder_path().is_file(), reason="bcenc binary not built (tools/assets/bcenc/build.sh)")


@pytest.mark.parametrize("rel, role", [
    ("data/textures/mat5_normal.tga.ktx2", "normal"),
    ("data/terrain_layers/dirt_sand_normal.ktx2", "normal"),
    ("data/tgl/x/detail/0_normal.ktx2", "normal"),
    ("data/textures/mat1_displacement.tga.ktx2", "data"),
    ("data/textures/128overlays/rough0000.tga.ktx2", "data"),
    ("data/textures/128mask/mask000000.tga.ktx2", "data"),
    ("data/textures/vehicle_pbr/aerospotter_orm.png.ktx2", "data"),
    ("data/textures/mc2_14.burnin.jpg.ktx2", "color"),
    ("data/tgl/128/cp_island_tree_02_0.tga.ktx2", "color"),
    ("data/textures/abnormality.tga", "color"),   # 'normal' inside a word is not a normal map
])
def test_role_from_name(rel, role):
    assert bc.classify(rel) == role


@pytest.mark.parametrize("role, srgb, vk", [("color", False, 145), ("color", True, 146), ("data", False, 145),
                                            ("data", True, 146), ("normal", False, 141), ("normal", True, 141)])
def test_format_follows_role_and_the_lossless_srgb_flag(role, srgb, vk):
    assert bc.vk_for(role, srgb) == vk


def test_only_scene_textures_are_offered():
    assert bc.eligible("data/textures/a.tga.ktx2") and bc.eligible("mods/m/data/tgl/128/a.tga.ktx2")
    assert not bc.eligible("data/art/ui/a.tga.ktx2") and not bc.eligible("data/multiplayer/insignia/a.png.ktx2")
    small = [np.zeros((32, 32, 4), np.uint8)]
    assert "under" in bc.recook(small, "data/textures/a.tga", False)["reason"]
    assert "ui-or-system" in bc.recook(small, "data/art/a.tga", False)["reason"]


def test_terrain_normals_stay_rgba8_because_their_loader_has_no_bc5_z_rebuild():
    big = [np.zeros((128, 128, 4), np.uint8)]
    for rel in ("data/terrain_layers/dirt_sand_normal.ktx2", "data/textures/mat2_normal.tga.ktx2"):
        assert "RGBA8" in bc.recook(big, rel, False)["reason"]


def test_bc_ktx2_container_round_trips_through_the_pack_reader():
    blocks = [bytes([5]) * 16 * 4, bytes([9]) * 16]   # 8x8 then 4x4: 4 blocks, 1 block
    data = bc.build_ktx2(bc.VK_BC7_SRGB, 8, 8, blocks, bc.recook_marker("color", 146) + pa.kvd_for("tga 4 8"))
    fmt, sc, w, h, raws = pa.read_ktx2_levels(data)
    assert (fmt, sc, w, h) == (146, 0, 8, 8) and raws == blocks
    assert bc.is_recook(data[:4096]) and pa.kvd_marker(pa.ktx2_kvd(data)) == "tga 4 8"
    assert not bc.is_recook(pa.build_ktx2([np.zeros((4, 4, 4), np.uint8)]))


def test_gate_bar_accepts_exact_and_refuses_damaged_levels():
    rng = np.random.default_rng(3)
    base = rng.integers(0, 255, (64, 64, 4), dtype=np.uint8)
    base[..., 3] = 255
    levels = pa.mip_chain(base)
    exact = bc.measure(levels, levels, "color")
    assert bc.judge(exact) is None and exact["ssim"] == 1.0
    noisy = [np.clip(l.astype(int) + rng.integers(-40, 40, l.shape), 0, 255).astype(np.uint8) for l in levels]
    assert "psnr" in bc.judge(bc.measure(levels, noisy, "color"))
    cutout = base.copy()
    cutout[..., 3] = np.where(rng.random((64, 64)) > 0.5, 255, 0)
    moved = cutout.copy()
    moved[:8, :8, 3] ^= 255   # 64 texels (1.6 %) cross the alpha-test threshold
    assert "cutout" in bc.judge(bc.measure([cutout], [moved], "color"))


def test_normals_judged_by_angle_and_non_unit_source_is_kept_lossless():
    yy, xx = np.mgrid[0:64, 0:64]
    nx, ny = 0.3 * np.sin(xx / 5.0), 0.3 * np.cos(yy / 7.0)
    nz = np.sqrt(1 - nx * nx - ny * ny)
    unit = np.stack([(nx + 1) * 127.5, (ny + 1) * 127.5, (nz + 1) * 127.5, np.full_like(nx, 255)], -1).round().astype(np.uint8)
    # BC5 only keeps R and G: its decode (B = 0) is judged by the rebuilt Z
    assert bc.judge(bc.measure([unit], [unit], "normal")) is None
    short = unit.copy()
    short[..., :3] = (127 + (short[..., :3].astype(int) - 127) // 2).astype(np.uint8)   # vectors about half length: Z cannot be rebuilt
    assert "ang" in bc.judge(bc.measure([short], [short], "normal"))


def test_stock_member_bytes_convert_through_the_cached_path(tmp_path, monkeypatch):
    """stock.mc2pak members arrive as bytes; the cached converter used to call Path(bytes).read_bytes() and skipped ~2,267 textures."""
    import io
    import shutil
    # The pak cache keeps a 30 GiB host floor (test_deploy_disk_space pins it); this test is about the bytes path, not the host's free space.
    monkeypatch.setattr(shutil, "disk_usage", lambda p: type("Usage", (), {"free": 100 * 2**30, "total": 200 * 2**30, "used": 100 * 2**30})())
    from PIL import Image
    buf = io.BytesIO()
    Image.fromarray(np.arange(8 * 8 * 4, dtype=np.uint8).reshape(8, 8, 4), "RGBA").save(buf, "PNG")
    job = {"src": buf.getvalue(), "ext": ".png", "dst": str(tmp_path / "out" / "a.png.ktx2"), "legacy_alias": True,
           "tex_cache": str(tmp_path / "cache"), "conv_fp": "t", "key": "data/tgl/128/a.png", "bc": False}
    first = pa.convert_one(job)
    assert "skip" not in first and first["format"] == "rgba8"
    again = pa.convert_one(dict(job, dst=str(tmp_path / "out" / "b.png.ktx2")))   # the second call is a cache hit with the same bytes
    assert again["ktx2_sha256"] == first["ktx2_sha256"]
    assert (tmp_path / "out" / "b.png.ktx2").read_bytes() == (tmp_path / "out" / "a.png.ktx2").read_bytes()


@needs_encoder
def test_recook_is_deterministic_and_matches_the_source():
    rng = np.random.default_rng(11)
    yy, xx = np.mgrid[0:128, 0:128]
    img = np.stack([xx * 2, yy * 2, (xx + yy), np.full_like(xx, 255)], -1).astype(np.uint8)
    img[..., :3] = np.clip(img[..., :3].astype(int) + rng.integers(-2, 3, img[..., :3].shape), 0, 255)
    levels = pa.mip_chain(img)
    a = bc.recook(levels, "data/tgl/128/x.tga.ktx2", False)
    b = bc.recook(levels, "data/tgl/128/x.tga.ktx2", False)
    assert a["accepted"] and a["ktx2"] == b["ktx2"] and a["vk"] == 145
    assert bc.recook(levels, "data/tgl/128/x.tga.ktx2", True)["vk"] == 146
    fmt, sc, w, h, raws = pa.read_ktx2_levels(a["ktx2"])
    assert (fmt, sc, w, h) == (145, 0, 128, 128) and len(raws) == len(levels)
    assert bc.judge(a["stats"]) is None and a["stats"]["bytes_bc"] < a["stats"]["bytes_rgba"] // 3
