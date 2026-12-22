"""tools/assets: the pack builder's lossless round trip, alias dedupe, gray / PNG-named-TGA conversion, and the tgl sidecar classifier."""
import io
import json
import struct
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


def test_release_tree_details_keep_all_manifest_and_external_consumers(tmp_path):
    levels = [np.full((8, 8, 4), 255, dtype=np.uint8), np.zeros((4, 4, 4), dtype=np.uint8)]
    texture = pa.build_ktx2(levels)
    for name in ("a", "b", "external-glb", "external-gltf"):
        (tmp_path / f"{name}.ktx2").write_bytes(texture + (b"\0" if name == "b" else b""))
    spare = tmp_path / "unlisted/detail/0_normal.ktx2"
    spare.parent.mkdir(parents=True)
    spare.write_bytes(texture)
    for tree in ("unlisted", "other"):
        detail = tmp_path / tree / "detail/0_orm.ktx2"
        detail.parent.mkdir(parents=True, exist_ok=True)
        detail.write_bytes(pa.build_ktx2(levels, kvd=pa.kvd_for("orm")))
    (tmp_path / "metadata.ktx2").write_bytes(pa.build_ktx2(levels, kvd=pa.kvd_for("other")))
    gltf = {"images": [{"uri": "external%2Dglb.png"}]}
    chunk = json.dumps(gltf).encode()
    chunk += b" " * (-len(chunk) % 4)
    (tmp_path / "lod1.glb").write_bytes(struct.pack("<4sIIII", b"glTF", 2, 20 + len(chunk),
                                                    len(chunk), 0x4E4F534A) + chunk)
    (tmp_path / "worn.gltf").write_text(json.dumps({"images": [{"uri": "external-gltf.ktx2"}]}))
    slots = [{"normal": "b.ktx2", "orm": "metadata.ktx2"},
             {"albedo": "b.ktx2", "teamMask": "external-glb.ktx2"}]
    models = {"overrides": [
        {"source": "worn.gltf", "lods": [{"lod": 1, "source": "lod1.glb"}],
         "materials": {"slots": slots}},
        {"source": "lod1.glb", "materials": {"slots": [{"normal": "a.ktx2", "orm": "external-gltf.ktx2"}]}},
    ]}
    manifest = tmp_path / "models.json"
    manifest.write_text(json.dumps(models))

    orm = tmp_path / "other/detail/0_orm.ktx2"
    assert pa.dedupe_release_tree_textures(tmp_path) == 2 * len(texture) + 1 + orm.stat().st_size
    assert not spare.exists()
    assert not (tmp_path / "unlisted/detail/0_orm.ktx2").exists()
    slots[0]["normal"] = slots[1]["albedo"] = "a.ktx2"
    assert json.loads(manifest.read_text()) == models
    assert sorted(path.stem for path in tmp_path.glob("*.ktx2")) == [
        "a", "external-glb", "external-gltf", "metadata"]
    assert (tmp_path / "a.ktx2").read_bytes() == texture


def test_classifier_classes():
    trees = {"a_palm"}
    assert tgl_audit.classify("a_palm", (1024, 1024), (128, 128), trees) == "b"
    assert tgl_audit.classify("a_x", (128, 128), (128, 128), trees) == "a"
    assert tgl_audit.classify("bt_mech", (2048, 2048), None, trees) == "c"
    assert tgl_audit.classify("a_y", (256, 256), (128, 128), trees) == "d"


def test_cached_build_passes_source_index_to_lossy_lookup(tmp_path, monkeypatch):
    src, out = tmp_path / "src", tmp_path / "out"
    (src / "data").mkdir(parents=True)
    (src / "data/lossy.ktx2").write_bytes(b"sidecar")
    index, seen = {"source-index": []}, []
    monkeypatch.setattr(pa, "load_srcindex", lambda _: index)
    monkeypatch.setattr(pa, "read_ktx2_levels", lambda _: (145, False, 8, 8, []))
    monkeypatch.setattr(pa, "find_source", lambda idx, *args: seen.append(idx))
    pa.build(src, out, 1, None, tmp_path / "cache")
    assert seen == [index]
    assert json.loads((out / "pack-manifest.json").read_text())["lossy_only"][0]["path"] == "data/lossy.ktx2"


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


def _stock_inst(path):
    path.mkdir(parents=True)
    (path / "paks").mkdir()
    (path / "data").mkdir()
    buf = io.BytesIO()
    PIL.fromarray(np.random.default_rng(7).integers(0, 255, (8, 8, 4), dtype=np.uint8), "RGBA").save(buf, "TGA")
    with zipfile.ZipFile(path / "paks/stock.mc2pak", "w") as z:
        z.writestr("mc2pak.json", b'{"format":1,"sources":[{"name":"a.fst"}]}')
        z.writestr("data/s.tga", buf.getvalue())
    (path / "data/l.tga").write_bytes(buf.getvalue())


def test_lossless_normal_sidecar_remains_directly_readable(tmp_path):
    inst, out = tmp_path / "inst", tmp_path / "packs"
    _stock_inst(inst)
    tex = inst / "data/textures"
    tex.mkdir()
    pixels = np.random.default_rng(13).integers(0, 255, (8, 8, 4), dtype=np.uint8)
    _tga(tex / "mat0_normal.tga", pixels, "RGBA")
    levels = pa.mip_chain(pixels)
    # A sidecar owns its whole mip chain, even when mip zero agrees with the TGA.
    levels[1][:] = 42
    (tex / "mat0_normal.ktx2").write_bytes(pa.build_ktx2(levels))
    pa.build(inst, out, 1)
    with zipfile.ZipFile(out / "paks/loose.mc2pak") as packed:
        cooked = pa.ktx2_to_levels(pa.zread(packed, "data/textures/mat0_normal.ktx2"))[0]
        assert all(np.array_equal(a, b) for a, b in zip(cooked, levels))


@pytest.mark.parametrize("byte_limit", [False, True])
def test_loose_pack_cache_evicts_least_recently_used(tmp_path, monkeypatch, byte_limit):
    inst, cache = tmp_path / "inst", tmp_path / "pack-convert"
    source = inst / "data" / "fonts" / "ui" / "variant.ttf"
    source.parent.mkdir(parents=True)
    monkeypatch.delenv("MC2_PAK_CACHE_MAX_ENTRIES", raising=False)
    monkeypatch.delenv("MC2_PAK_CACHE_MAX_GB", raising=False)
    entries = []

    def build(variant, output):
        source.write_text(f"variant={variant}\n")
        pa.build(inst, tmp_path / output, 1, None, cache)
        return cache / "loose" / pa.loose_cache_key(inst, pa.pack_units(inst), None)

    entries.append(build(0, "first"))
    if byte_limit:
        size = sum(path.stat().st_size for path in entries[0].rglob("*") if path.is_file())
        monkeypatch.setenv("MC2_PAK_CACHE_MAX_GB", str(2.5 * size / 2**30))
    keep = 2 if byte_limit else 4
    for variant in range(1, keep):
        entries.append(build(variant, f"out-{variant}"))
    build(0, "hit")
    newest = build(keep, "new")

    assert {p for p in newest.parent.iterdir() if p.name != ".locks"} == {
        entries[0], *entries[2:], newest,
    }


def test_pack_cache_reuses_unchanged_stock_and_loose_packs(tmp_path, capsys):
    inst, cache = tmp_path / "inst", tmp_path / "cache"
    _stock_inst(inst)
    pa.build(inst, tmp_path / "o1", 1, None, cache)
    first = capsys.readouterr().out
    assert "reused" not in first
    pa.build(inst, tmp_path / "o2", 1, None, cache)
    second = capsys.readouterr().out
    assert "loose packs reused" in second and "stock.mc2pak reused" in second
    for rel in ("paks/loose.mc2pak", "paks/stock.mc2pak", "pack-manifest.json"):
        assert (tmp_path / "o1" / rel).read_bytes() == (tmp_path / "o2" / rel).read_bytes()
    (inst / "data/l.tga").write_bytes(b"x" * 0 + (inst / "data/l.tga").read_bytes() + b"\0")   # a changed loose input misses
    pa.build(inst, tmp_path / "o3", 1, None, cache)
    third = capsys.readouterr().out
    assert "loose packs reused" not in third and "stock.mc2pak reused" in third


@pytest.mark.parametrize('change', ['none', 'texture', 'pack', 'converter', 'fst'])
def test_deploy_skips_repack_only_for_identical_inputs(tmp_path, monkeypatch, change):
    import deploy_payload as dp
    inst = tmp_path / 'inst'
    _stock_inst(inst)
    original = (inst / 'data/l.tga').read_bytes()
    monkeypatch.setenv('MC2_LANE_SCRATCH', str(tmp_path))
    monkeypatch.setattr(dp, 'PAK_CACHE_ROOT', tmp_path / 'cache')
    monkeypatch.setattr(dp, 'pack_tools', lambda root: (pa, __import__('apply_pack')))
    monkeypatch.setattr(dp, 'kit_payload_jobs', lambda: 1)
    monkeypatch.setattr(dp, 'stock_pak_key', lambda *a: 'stock')
    hashes = {}
    assert dp.pack_target(str(inst), inst, hashes).startswith('OK packed')
    (inst / 'data/l.tga').parent.mkdir(exist_ok=True)
    (inst / 'data/l.tga').write_bytes(original + (b'changed' if change == 'texture' else b''))
    if change == 'pack':
        (inst / 'paks/loose.mc2pak').write_bytes(b'corrupt')
    elif change == 'converter':
        monkeypatch.setattr(pa, 'converter_fingerprint', lambda: 'new')
    elif change == 'fst':
        monkeypatch.setattr(dp, 'stock_pak_key', lambda *a: 'changed')
    if change == 'none':
        monkeypatch.setattr(dp, '_mc2pak_python', lambda: pytest.fail('seeded stock pack was rebuilt'))
        assert 'repack skipped' in dp._ensure_stock_pak(str(inst), inst, hashes)
    def build(*a):
        if change == 'none':
            pytest.fail('unchanged install repacked')
        raise ValueError('repack required')
    monkeypatch.setattr(pa, 'build', build)
    status = dp.pack_target(str(inst), inst, hashes)
    assert ('repack skipped' in status) == (change == 'none')
    assert (inst / 'data/l.tga').exists() == (change != 'none')


def test_apply_replaces_hardlinked_pack_and_manifest(tmp_path):
    import apply_pack as ap
    src, install, seed = (tmp_path / n for n in ('packs', 'install', 'seed'))
    for path in (src, install / 'paks', seed): path.mkdir(parents=True)
    payload = b'new pack'
    (src / 'paks').mkdir()
    (src / 'paks/loose.mc2pak').write_bytes(payload)
    for name in ('loose.mc2pak', 'pack-manifest.json'):
        (seed / name).write_bytes(b'old seed')
        __import__('os').link(seed / name, install / 'paks' / name)
    (src / 'pack-manifest.json').write_text(json.dumps(dict(remove={}, units={
        'paks/loose.mc2pak': dict(bytes=len(payload), sha256=ap.sha256(src / 'paks/loose.mc2pak'))})))
    assert ap.main([str(install), str(src)]) == 0
    ap.atomic_copy(src / 'pack-manifest.json', install / 'paks/pack-manifest.json')
    assert (install / 'paks/loose.mc2pak').read_bytes() == payload
    assert all(p.read_bytes() == b'old seed' for p in seed.iterdir())


def test_changed_loose_input_reconverts_only_that_texture_and_parallel_verify(tmp_path, monkeypatch):
    inst, cache = tmp_path / "inst", tmp_path / "cache"
    _stock_inst(inst)
    rgba = np.random.default_rng(9).integers(0, 255, (8, 8, 4), dtype=np.uint8)
    _tga(inst / "data/m.tga", rgba, "RGBA")
    monkeypatch.setattr(pa, "ProcessPoolExecutor", _InlinePool)
    pa.build(inst, tmp_path / "o1", 1, None, cache)
    calls = []
    real = pa._convert
    monkeypatch.setattr(pa, "_convert", lambda job: calls.append(job["src"]) or real(job))
    _tga(inst / "data/m.tga", rgba[::-1].copy(), "RGBA")      # one changed texture: the loose-pack key misses
    pa.build(inst, tmp_path / "o2", 1, None, cache)
    assert [Path(c).name for c in calls] == ["m.tga"]        # l.tga came from the per-texture cache
    assert {"data/l.tga", "data/m.tga"} <= set(json.loads((tmp_path / "o2/pack-manifest.json").read_text())["converted"])
    monkeypatch.undo()
    assert pa.verify(inst, tmp_path / "o2", 3) == 0
    assert pa.verify(inst, tmp_path / "o2", 1) == 0


class _InlinePool:
    def __init__(self, *a, **k):
        pass

    def __enter__(self):
        return self

    def __exit__(self, *a):
        return False

    def map(self, fn, *its, chunksize=1):
        return map(fn, *its)


def test_only_vfs_readable_content_is_packed():
    """Native-path readers (beauty sidecars, mod content, tuning json) cannot see pack members, so they stay loose."""
    assert pa.packable("data/tgl/128/T.tga") and pa.packable("data/tgl/m.glb") and pa.packable("data/textures/a.ktx2")
    assert not pa.packable("data/missions/mc2_01.beauty/shoreline_mask.png")
    assert not pa.packable("data/missions/mc2_01.beauty/visual_height_4x.r32")
    assert not pa.packable("data/model_overrides/tree/detail/0_orm.ktx2")
    assert not pa.packable("data/visual_tuning.json") and not pa.packable("mods/k/data/x.tga")


def test_release_campaign_pack_excludes_flagged_assets(tmp_path):
    from release_asset_guard import scan

    art = tmp_path / "data/art"
    art.mkdir(parents=True)
    (art / "timberwolf_hud_25x30.tga").write_bytes(b"flagged name")
    (art / "stock.tga").write_bytes(b"stock pixels")
    result = pa.pack_release_data(tmp_path, "mod.mc2pak", "mco-compat")
    assert result["mod.mc2pak"]["members"] == ["data/art/stock.tga"]
    assert not (art / "timberwolf_hud_25x30.tga").exists()
    assert not scan(tmp_path)


def test_release_splits_loose_pack_and_keeps_clean_aliases(tmp_path, monkeypatch):
    from release_asset_guard import pack_members, scan

    source, stage = tmp_path / "source", tmp_path / "stage"
    clean = b"stock pixels"
    pa.pack_zip(source / "stock.mc2pak", [("data/art/stock.tga", clean, None)], "stock")
    pa.pack_zip(source / "loose.mc2pak", [
        ("data/tgl/first.tga", clean, None),
        ("data/tgl/second.tga", b"different pixels", None),
        ("data/tgl/chrtxrmech_test.tga", b"excluded pixels", None),
    ], "data", carried_aliases=[
        "data/tgl/first_alias.tga\tdata/tgl/first.tga\tdata\n",
        "data/tgl/removed_alias.tga\tdata/tgl/chrtxrmech_test.tga\tdata\n",
        "data/tgl/chrtxrmech_alias.tga\tdata/tgl/first.tga\tdata\n",
    ])
    descriptor = stage / "data/tgl/example.package.json"
    descriptor.parent.mkdir(parents=True)
    descriptor.write_bytes(b'{"texture":"chrTxrMech_example"}')
    monkeypatch.setattr(pa, "RELEASE_PAK_LIMIT", 2000)
    pa.pack_release_base(stage, source)
    assert (stage / "paks/stock.mc2pak").read_bytes() == (source / "stock.mc2pak").read_bytes()
    assert not descriptor.exists()
    assert not scan(stage)
    with zipfile.ZipFile(stage / "paks/loose.mc2pak") as pack:
        assert {name: pack.read(entry) for name, entry in pack_members(pack)
                if not name.startswith("mc2pak.")} == {
                    "data/tgl/first.tga": clean, "data/tgl/first_alias.tga": clean}
    with zipfile.ZipFile(stage / "paks/loose-2.mc2pak") as pack:
        assert pack.read("data/tgl/second.tga") == b"different pixels"


def test_release_base_drops_only_fully_shadowed_sky_and_burnin_groups(tmp_path):
    source, stage = tmp_path / 'source', tmp_path / 'stage'
    sky = 'data/hdr/sky.ktx2'
    burnin = 'data/textures/ready.burnin.jpg'
    empty = 'data/textures/empty.burnin.jpg'
    rejected = 'data/textures/rejected.burnin.jpg'
    alias = 'data/textures/fallback.burnin.jpg.ktx2'
    aliased = 'data/textures/aliased.burnin.jpg'
    tier = 'data/tgl/1024/paint.ktx2'
    unused_height = 'data/missions/test.beauty/visual_height_16x.r32'
    used_height = 'data/missions/test.beauty/visual_height_4x.r32'
    pack = source / 'loose.mc2pak'
    pa.pack_zip(source / 'stock.mc2pak', [(sky, b'loose sky', None)], 'stock')
    pa.pack_zip(pack, [
        (sky, b'packed sky', None), (burnin + '.ktx2', b'packed burn-in', None),
        (empty + '.ktx2', b'fallback for empty file', None),
        (rejected + '.ktx2', b'fallback for rejected file', None),
        (aliased + '.ktx2', b'fallback for missing alias', None),
        (tier, b'packed tier', None),
    ], 'data', carried_aliases=[f'{alias}\t{aliased}.ktx2\tdata\n'])
    for name, content in [(sky, b'loose sky'), (burnin, b'loose JPEG'), (empty, b''),
                          (rejected, b'PK\x03\x04nested archive'),
                          (aliased, b'loose JPEG'), (tier, b'loose tier'),
                          (unused_height, b'16x'), (used_height, b'4x')]:
        path = stage / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)

    savings = pa.pack_release_base(stage, source)

    with zipfile.ZipFile(pack) as before, zipfile.ZipFile(stage / 'paks/loose.mc2pak') as after:
        # Owner 12-04: no HDRI sky ships, loose or packed.
        assert savings[pa.EXCLUDED_SKY] == before.getinfo(sky).compress_size + len(b'loose sky')
        assert savings['shadowed burn-in pak'] == before.getinfo(burnin + '.ktx2').compress_size
        assert sky not in after.namelist()
        assert burnin + '.ktx2' not in after.namelist()
        assert after.read(empty + '.ktx2') == b'fallback for empty file'
        assert after.read(rejected + '.ktx2') == b'fallback for rejected file'
        assert after.read(aliased + '.ktx2') == b'fallback for missing alias'
        assert alias.encode() in after.read('mc2pak.aliases')
        assert tier not in after.namelist()   # the different loose file at that key is the one the VFS serves
    assert (stage / tier).read_bytes() == b'loose tier'
    assert not (stage / sky).exists()
    assert (stage / burnin).read_bytes() == b'loose JPEG'
    assert not (stage / rejected).exists()
    assert savings['unused 16x heights'] == 3
    assert not (stage / unused_height).exists()
    assert (stage / used_height).read_bytes() == b'4x'


def _stored_ktx2(data):
    """The same texture without supercompression (what the cooks leave loose)."""
    levels = pa.read_ktx2_levels(data)[4]
    dfd, dfds, kvd, kvds = struct.unpack_from("<4I", data, 48)
    head = bytearray(data[:80])
    meta = 80 + 24 * len(levels)
    struct.pack_into("<I", head, 44, 0)
    struct.pack_into("<4I", head, 48, meta, dfds, meta + dfds, kvds)
    index, body = b"", b""
    for level in levels:
        index += struct.pack("<QQQ", meta + dfds + kvds + len(body), len(level), len(level))
        body += level
    return bytes(head) + index + data[dfd:dfd + dfds] + data[kvd:kvd + kvds] + body


def test_release_base_ships_one_copy_of_a_loose_file_and_its_packed_twin(tmp_path):
    """A loose file wins its key over the pack (vfs_index.cpp mountPack). The release keeps the pack member when it serves
    the loose file's exact content (lossless legacy pack of a TGA / PNG, the same KTX2 levels) and drops the loose file;
    it keeps the loose file and drops the never-served pack member when they differ or the source is a JPEG."""
    import shutil

    rng = np.random.default_rng(7)
    src, source, stage = tmp_path / "src", tmp_path / "source", tmp_path / "stage"
    rgba = rng.integers(0, 255, (16, 16, 4), dtype=np.uint8)
    tga, tier, changed = "data/tgl/128/T.tga", "data/tgl/256/T.tga", "data/tgl/128/changed.tga"
    png, jpg, stored = "data/art/map.png", "data/textures/random_maps/r.jpg", "data/textures/n.ktx2"
    for name in (tga, tier, changed, png, jpg, stored):
        (src / name).parent.mkdir(parents=True, exist_ok=True)
    for name in (tga, tier):
        _tga(src / name, rgba, "RGBA")
    _tga(src / changed, rgba[::-1].copy(), "RGBA")
    PIL.fromarray(rgba[..., :3].copy(), "RGB").save(src / png)
    PIL.fromarray(rgba[..., :3].copy(), "RGB").save(src / jpg)
    (src / stored).write_bytes(_stored_ktx2(pa.build_ktx2(pa.mip_chain(rgba))))
    pa.build(src, source, 1)
    pa.pack_zip(source / "paks/stock.mc2pak", [("data/art/stock.tga", b"stock", None)], "stock")
    shutil.copytree(src, stage)
    _tga(stage / changed, 255 - rgba, "RGBA")
    twins = sum((stage / name).stat().st_size for name in (tga, tier, png))

    savings = pa.pack_release_base(stage, source / "paks")

    assert savings["loose source → lossless pak twin"] == twins
    assert savings["loose KTX2 → Zstd pak twin"] == (src / stored).stat().st_size
    assert savings["shadowed loose pak"] > 0
    assert not any((stage / name).exists() for name in (tga, tier, png, stored))
    assert (stage / changed).is_file() and (stage / jpg).read_bytes() == (src / jpg).read_bytes()
    with zipfile.ZipFile(stage / "paks/loose.mc2pak") as pack:
        served = {name.lower() for name in _served(pack)}
    assert {tga.lower(), tier.lower(), png, stored} <= served
    assert changed not in served and jpg not in served


def test_release_base_excludes_updated_trees_content(tmp_path):
    """Owner 12-04: no Updated Trees content in the base. Tree records and the model folders only they use go; another
    class's record, its files and every mod's tree stay, so the option finds nothing and the stock trees remain."""
    source, stage = tmp_path / "source", tmp_path / "stage"
    pa.pack_zip(source / "stock.mc2pak", [("data/art/stock.tga", b"stock", None)], "stock")
    pa.pack_zip(source / "loose.mc2pak", [("data/tgl/a.tga", b"a", None)], "data")
    body = b'{"asset":{"version":"2.0"}} '
    glb = struct.pack("<4sIIII", b"glTF", 2, 20 + len(body), len(body), 0x4E4F534A) + body
    # Shipped record shape: the class is the "replaces" prefix; material slots carry their own unrelated "class".
    building = {"type": "model", "replaces": "staticProp:hangar", "renderOnly": True, "fallback": "stock",
                "source": "hangar/intact.glb", "materials": {"slots": [{"class": "metal"}]}}
    tree = {"type": "model", "replaces": "tree:oak", "renderOnly": True, "fallback": "stock",
            "source": "oak/pristine_intact_lod0.glb",
            "lods": [{"lod": 1, "source": "oak/pristine_intact_lod1.glb"}],
            "materials": {"slots": [{"class": "wood", "normal": "oak/detail/0_normal.ktx2"}]}}
    root = "data/model_overrides/"
    gone = {root + "oak/pristine_intact_lod0.glb": glb, root + "oak/pristine_intact_lod1.glb": glb,
            root + "oak/detail/0_normal.ktx2": b"detail", root + "oak/detail/cook.json": b"{}"}
    kept = {root + "hangar/intact.glb": glb, "mods/kit/" + root + "oak/pristine_intact_lod0.glb": glb}
    files = {root + "models.json": json.dumps({"overrides": [tree, building]}).encode(), **gone, **kept}
    for name, payload in files.items():
        (stage / name).parent.mkdir(parents=True, exist_ok=True)
        (stage / name).write_bytes(payload)

    savings = pa.pack_release_base(stage, source)

    assert savings[pa.EXCLUDED_TREES] == sum(map(len, gone.values()))
    assert not (stage / root / "oak").exists()
    assert all((stage / name).read_bytes() == payload for name, payload in kept.items())
    assert json.loads((stage / root / "models.json").read_text(encoding="utf-8"))["overrides"] == [building]
    assert not (stage / "paks/loose-2.mc2pak").exists()


def test_release_base_excludes_tree_atlases_of_unused_tgl_tiers(tmp_path):
    """Owner 12-04: the engine reads object textures from data/tgl/128 only, so the tree atlases (cp_*, a_cp_*, cook.json)
    of tgl 256/512/1024 do not ship, loose or packed; tgl/128 and non-tree textures in those tiers stay."""
    source, stage = tmp_path / "source", tmp_path / "stage"
    pa.pack_zip(source / "stock.mc2pak", [("data/art/stock.tga", b"stock", None)], "stock")
    gone = {f"data/tgl/{tier}/{name}": b"x" * 7 for tier in (256, 512, 1024)
            for name in ("cp_oak_0.tga", "a_cp_oak_1.tga", "cook.json")}
    packed_gone = "data/tgl/1024/cp_pine_0.tga"
    kept = {"data/tgl/128/cp_oak_0.tga": b"k128", "data/tgl/128/cook.json": b"{}",
            "data/tgl/1024/mech_diffuse.tga": b"mech", "data/tgl/512/a_treeclump1.tga": b"clump"}
    pa.pack_zip(source / "loose.mc2pak", [(packed_gone, b"pk", None), ("data/tgl/a.tga", b"a", None)], "data")
    for name, payload in {**gone, **kept}.items():
        (stage / name).parent.mkdir(parents=True, exist_ok=True)
        (stage / name).write_bytes(payload)

    savings = pa.pack_release_base(stage, source)

    assert savings[pa.EXCLUDED_TREE_TIERS] >= sum(map(len, gone.values()))
    assert not any((stage / name).exists() for name in gone)
    assert all((stage / name).read_bytes() == payload for name, payload in kept.items())
    with zipfile.ZipFile(stage / "paks/loose.mc2pak") as pack:
        assert packed_gone not in {name.lower() for name in _served(pack)}


def test_release_base_packing_preserves_campaign_layers(tmp_path):
    source, stage = tmp_path / "source", tmp_path / "stage"
    a, b = "data/tgl/a.tga", "data/tgl/b.tga"
    pa.pack_zip(source / "stock.mc2pak", [(a, b"a", None), (b, b"b", None)], "stock")
    pa.pack_zip(source / "loose.mc2pak", [(a, b"a", None), ("data/tgl/c.tga", b"c", None)], "data")
    for owner, name, payload in [
        (stage, "data/tgl/c.tga", b"c"),
        (stage, b, b"loose b"),
        (stage / "mods/one", a, b"a"),
        (stage / "mods/one", b, b"loose b"),
        (stage / "mods/two", b, b"override"),
    ]:
        path = owner / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(payload)
    savings = pa.pack_release_base(stage, source)
    assert savings["loose pak → stock pak"] == 1
    assert savings["disk data → pak"] == 1
    assert (stage / "mods/one" / a).read_bytes() == b"a"
    assert (stage / "mods/one" / b).read_bytes() == b"loose b"
    assert (stage / "mods/two" / b).read_bytes() == b"override"


def test_release_shared_packs_keep_the_original_owners(tmp_path):
    from release_asset_guard import pack_members, scan

    mods = [tmp_path / "mods" / name for name in ("one", "two", "three")]
    rel = "data/art/shared.tga"
    for mod, payload in zip(mods, (b"same", b"same", b"override")):
        path = mod / rel
        path.parent.mkdir(parents=True)
        path.write_bytes(payload)
        mission = mod / "data/missions/shared.pak"
        mission.parent.mkdir()
        mission.write_bytes(b"mission")
    packs, mounts = pa.pack_shared_release_data(tmp_path, mods)
    assert mounts == {"one": ["paks/shared-1.mc2pak"], "two": ["paks/shared-1.mc2pak"]}
    assert all((mod / "data/missions/shared.pak").read_bytes() == b"mission" for mod in mods)
    assert not any((mod / rel).exists() for mod in mods[:2])
    assert (mods[2] / rel).read_bytes() == b"override"
    archive = tmp_path / "mc2-campaigns-pt2.zip"
    with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED) as outer:
        for name in packs:
            outer.write(tmp_path / name, name)
    assert not scan(archive)
    with zipfile.ZipFile(tmp_path / "paks/shared-1.mc2pak") as pack:
        assert dict(pack_members(pack))[rel].file_size == 4
        assert pack.read(rel) == b"same"


def test_release_sound_pack_dedupes_bytes_without_flattening_overrides(tmp_path, monkeypatch):
    name = "data/sound/stock.wav"
    mod = tmp_path / "mods/Campaign"
    base = tmp_path / "paks"
    base.mkdir()
    pa.pack_zip(base / "stock.mc2pak", [(name, b"stock", None)], "stock")
    manifest = base / "pack-manifest.json"
    manifest.write_text(json.dumps({"units": {"paks/stock.mc2pak": {"members": [name]}}, "loose": []}))
    (mod / name).parent.mkdir(parents=True)
    (mod / name).write_bytes(b"override")
    (mod / name).with_name("repeat.wav").write_bytes(b"override")

    oversized = "data/sound/large.wav"
    large = tmp_path / oversized
    large.parent.mkdir(parents=True)
    large.write_bytes(b"larger than limit")
    doc = json.loads(manifest.read_text())
    doc["loose"] = [oversized]
    manifest.write_text(json.dumps(doc))
    monkeypatch.setattr(pa, "MAX_PAK_MEMBER", len(b"override"))
    sound = pa.pack_release_sound(tmp_path, [mod])
    # The base manifest owns the pack now, and the caller still sees it to declare it (rel01 review, Astra 2).
    assert list(sound) == ["paks/sound.mc2pak"]
    assert "mods/campaign/" + name in sound["paks/sound.mc2pak"]["members"]
    assert json.loads(manifest.read_text())["units"]["paks/sound.mc2pak"] == sound["paks/sound.mc2pak"]
    assert large.read_bytes() == b"larger than limit"
    assert json.loads(manifest.read_text())["loose"] == [oversized]
    assert not (mod / name).exists()
    with zipfile.ZipFile(base / "stock.mc2pak") as archive:
        assert name not in archive.namelist()
    with zipfile.ZipFile(base / "sound.mc2pak") as archive:
        assert pa.zread(archive, "stock/stock/" + name) == b"stock"
        assert pa.zread(archive, "mods/campaign/" + name) == b"override"
        assert pa.zread(archive, "mods/campaign/data/sound/repeat.wav") == b"override"
        assert sum(not entry.startswith("mc2pak.") for entry in archive.namelist()) == 2


def test_ui_fonts_roundtrip(tmp_path):
    src, out = tmp_path / "src", tmp_path / "packs"
    rel = "data/fonts/ui/Roboto-Medium.ttf"
    font = Path(__file__).resolve().parents[2] / rel
    (src / rel).parent.mkdir(parents=True)
    (src / rel).write_bytes(font.read_bytes())
    pa.build(src, out, 1)
    with zipfile.ZipFile(out / "paks/loose.mc2pak") as packed:
        assert pa.zread(packed, rel) == font.read_bytes()
    assert pa.verify(src, out) == 0


def test_campaign_ktx2_equality_covers_every_level_and_colour_space():
    """rel01 review GLM B5 / Astra 8: KTX2 twins match only on the full identity, never on mip 0 alone."""
    rng = np.random.default_rng(5)
    mip0 = rng.integers(0, 256, (8, 8, 4), np.uint8)
    chain = pa.mip_chain(mip0)
    plain = pa.build_ktx2(chain)
    assert pa.campaign_match(plain, ".ktx2", pa.build_ktx2(chain), ".ktx2") == "byte-identical"
    authored = [chain[0], 255 - chain[1], *chain[2:]]  # same mip 0, different distance mip
    assert pa.campaign_payload_key(plain, ".ktx2") == pa.campaign_payload_key(pa.build_ktx2(authored), ".ktx2")
    assert pa.campaign_match(plain, ".ktx2", pa.build_ktx2(authored), ".ktx2") is None
    assert pa.campaign_match(plain, ".ktx2", pa.build_ktx2(chain, srgb=True), ".ktx2") is None
    assert pa.campaign_match(plain, ".ktx2", pa.build_ktx2(chain, kvd=b"\x04\0\0\0a\0b\0"), ".ktx2") is None
    a = pa.ColormapSource("a", "data/textures/x.tga", lambda: plain, True)
    assert pa.same_colormap(a, pa.ColormapSource("b", "data/textures/x.tga", lambda: plain, True))
    assert not pa.same_colormap(a, pa.ColormapSource("b", "data/textures/x.tga", lambda: pa.build_ktx2(chain, srgb=True), True))


def test_release_loose_keeps_aliases_whose_stored_name_is_excluded(tmp_path):
    """rel01 review Astra 4: excluding the stored name (a tree tier) re-homes the payload under a surviving alias;
    an alias whose payload the content guard refuses still goes."""
    source, stage = tmp_path / "source", tmp_path / "stage"
    stage.mkdir()
    pa.pack_zip(source / "stock.mc2pak", [("data/art/stock.tga", b"stock", None)], "stock")
    pa.pack_zip(source / "loose.mc2pak", [
        ("data/tgl/1024/cp_oak_0.tga", b"oak", None),
        ("data/tgl/1024/cp_elm_0.tga", b"elm", None),
        ("data/tgl/chrtxrmech_test.tga", b"excluded pixels", None),
    ], "data", carried_aliases=[
        "data/tgl/128/cp_oak_0.tga\tdata/tgl/1024/cp_oak_0.tga\tdata\n",
        "data/tgl/64/cp_oak_0.tga\tdata/tgl/1024/cp_oak_0.tga\tdata\n",
        "data/tgl/512/cp_elm_0.tga\tdata/tgl/1024/cp_elm_0.tga\tdata\n",
        "data/tgl/removed_alias.tga\tdata/tgl/chrtxrmech_test.tga\tdata\n",
    ])
    pa.pack_release_base(stage, source)
    with zipfile.ZipFile(stage / "paks/loose.mc2pak") as pack:
        from release_asset_guard import pack_members
        served = {name.lower(): pack.read(entry) for name, entry in pack_members(pack) if not name.startswith("mc2pak.")}
    assert served == {"data/tgl/128/cp_oak_0.tga": b"oak", "data/tgl/64/cp_oak_0.tga": b"oak"}


def test_release_trees_keep_directories_a_retained_record_names(tmp_path):
    """rel01 review Astra 6: a tree-only directory goes; one a retained record also names (any file type, padded path)
    stays."""
    directory = tmp_path / "data/model_overrides"
    tree = {"replaces": "tree:oak", "source": "shared/tree.glb",
            "lods": [{"lod": 1, "source": " pines/lod1.glb "}]}
    prop = {"replaces": "staticProp:hut", "source": "hut/hut.glb",
            "materials": {"slots": [{"class": "wood", "normal": "shared/bark.tga"}]}}
    for rel in ("shared/tree.glb", "shared/bark.tga", "pines/lod1.glb", "hut/hut.glb"):
        (directory / rel).parent.mkdir(parents=True, exist_ok=True)
        (directory / rel).write_bytes(b"x")
    (directory / "models.json").write_text(json.dumps({"overrides": [tree, prop]}))
    assert pa.prune_release_updated_trees(directory) == 1
    assert not (directory / "pines").exists()
    assert (directory / "shared/bark.tga").is_file() and (directory / "shared/tree.glb").is_file()
    assert (directory / "hut/hut.glb").is_file()


def test_release_sky_rule_keeps_cooked_tiers_and_drops_masters():
    # Owner 12-08 ("yes B and D"): the picked skies ship as cooked 4K/8K BC6H tiers; masters, EXR and licences stay out.
    keep = ['data/hdr/pizzo_pernice_puresky_8k.ktx2', 'data/hdr/NightSkyHDRI007_4k.ktx2', 'data/hdr/DaySkyHDRI063B_4K.ktx2',
            r'data\hdr\mud_road_puresky_8k.ktx2']
    drop = ['data/hdr/pizzo_pernice_puresky_16k.ktx2', 'data/hdr/pizzo_pernice_puresky_16k.exr', 'data/hdr/DaySkyHDRI063B_4K.exr',
            'data/hdr/DaySkyHDRI063B_LICENSE.txt', 'data/hdr/sky.ktx2', 'data/hdr/sub/x_8k.ktx2']
    assert not any(pa.is_release_excluded_sky(rel) for rel in keep)
    assert all(pa.is_release_excluded_sky(rel) for rel in drop)
    assert not pa.is_release_excluded_sky('data/tgl/128/a.tga')


def _loose_install(tmp_path, bad_checksum=False):
    import apply_pack as ap
    src, install = tmp_path / 'packs', tmp_path / 'install'
    (src / 'paks').mkdir(parents=True); install.mkdir()
    (src / 'paks/loose.mc2pak').write_bytes(b'new pack')
    (install / 'data').mkdir()
    (install / 'data/a.tga').write_bytes(b'loose')
    digest = '0' * 64 if bad_checksum else ap.sha256(src / 'paks/loose.mc2pak')
    (src / 'pack-manifest.json').write_text(json.dumps(dict(
        remove={'data/a.tga': ap.sha256(install / 'data/a.tga')},
        units={'paks/loose.mc2pak': dict(bytes=8, sha256=digest)})))
    return ap, src, install


def test_apply_keeps_loose_files_when_the_guard_refuses(tmp_path, monkeypatch):
    ap, src, install = _loose_install(tmp_path)
    import pak_pin
    def refuse(what, target=''):
        raise pak_pin.PakRewriteRefused('[PAK_PIN] REFUSED')
    monkeypatch.setattr(pak_pin, 'guard_write', refuse)
    assert ap.main([str(install), str(src)]) == 1
    assert (install / 'data/a.tga').read_bytes() == b'loose'
    assert not (install / 'paks').exists()


def test_apply_keeps_loose_files_when_a_pack_fails_its_checksum(tmp_path):
    ap, src, install = _loose_install(tmp_path, bad_checksum=True)
    assert ap.main([str(install), str(src)]) == 1
    assert _install_files(install) == {'data/a.tga': b'loose'}


def test_apply_removes_the_loose_files_after_good_packs(tmp_path):
    """The control of the tests around it: the same install does lose its superseded file when nothing is wrong."""
    ap, src, install = _loose_install(tmp_path)
    assert ap.main([str(install), str(src)]) == 0
    assert _install_files(install) == {'paks/loose.mc2pak': b'new pack'}


def _install_files(install):
    return {p.relative_to(install).as_posix(): p.read_bytes() for p in install.rglob('*') if p.is_file()}


@pytest.mark.parametrize('fault', ['checksum', 'missing'])
def test_apply_changes_no_pack_when_a_later_one_is_bad(tmp_path, fault):
    ap, src, install = _loose_install(tmp_path)
    (install / 'paks').mkdir()
    (install / 'paks/loose.mc2pak').write_bytes(b'old pack')
    man = json.loads((src / 'pack-manifest.json').read_text())
    (src / 'paks/zz.mc2pak').write_bytes(b'second')
    man['units']['paks/zz.mc2pak'] = dict(bytes=6, sha256='0' * 64 if fault == 'checksum' else ap.sha256(src / 'paks/zz.mc2pak'))
    if fault == 'missing':
        (src / 'paks/zz.mc2pak').unlink()
    (src / 'pack-manifest.json').write_text(json.dumps(man))
    assert ap.main([str(install), str(src)]) == 1
    assert _install_files(install) == {'data/a.tga': b'loose', 'paks/loose.mc2pak': b'old pack'}


def test_apply_never_removes_a_pack_it_just_added(tmp_path):
    ap, src, install = _loose_install(tmp_path)
    (install / 'paks').mkdir()
    (install / 'paks/loose.mc2pak').write_bytes(b'new pack')   # an earlier pack with the same bytes, listed as superseded
    man = json.loads((src / 'pack-manifest.json').read_text())
    man['remove']['paks/loose.mc2pak'] = ap.sha256(install / 'paks/loose.mc2pak')
    (src / 'pack-manifest.json').write_text(json.dumps(man))
    assert ap.main([str(install), str(src)]) == 0
    assert _install_files(install) == {'paks/loose.mc2pak': b'new pack'}


def test_apply_refuses_a_manifest_that_removes_files_and_adds_no_pack(tmp_path, capsys):
    ap, src, install = _loose_install(tmp_path)
    man = json.loads((src / 'pack-manifest.json').read_text())
    (src / 'pack-manifest.json').write_text(json.dumps(dict(man, units={})))
    assert ap.main([str(install), str(src)]) == 1
    assert _install_files(install) == {'data/a.tga': b'loose'}
    assert 'FAIL' in capsys.readouterr().out


def test_apply_clone_with_a_bad_pack_leaves_no_partial_clone(tmp_path):
    ap, src, seed = _loose_install(tmp_path, bad_checksum=True)
    (seed / 'data/b.ini').write_bytes(b'b')
    clone = tmp_path / 'clone'
    assert ap.main([str(clone), str(src), '--clone-from', str(seed)]) == 1
    assert _install_files(clone) == {}
    assert _install_files(seed) == {'data/a.tga': b'loose', 'data/b.ini': b'b'}


@pytest.mark.parametrize('fault', ['unlistable', 'linked'])
def test_apply_clone_fails_when_it_would_leave_a_folder_out(tmp_path, monkeypatch, capsys, fault):
    """os.walk says nothing about a folder that it cannot list or does not enter: the clone lacked its files and was called applied."""
    import os
    ap, src, seed = _loose_install(tmp_path)
    folder, clone = seed / 'mods', tmp_path / 'clone'
    if fault == 'linked':
        (tmp_path / 'elsewhere').mkdir()
        (tmp_path / 'elsewhere/mod.json').write_bytes(b'{}')
        if os.name == 'nt':
            import _winapi
            _winapi.CreateJunction(str(tmp_path / 'elsewhere'), str(folder))
        else:
            folder.symlink_to(tmp_path / 'elsewhere', target_is_directory=True)
    else:
        folder.mkdir()
        real = os.scandir

        def scandir(path='.'):
            if Path(path) == folder:
                raise PermissionError(13, 'denied', str(path))
            return real(path)
        monkeypatch.setattr(os, 'scandir', scandir)
    assert ap.main([str(clone), str(src), '--clone-from', str(seed)]) == 1
    out = capsys.readouterr().out
    assert 'FAIL' in out and 'mods' in out and 'applied' not in out
    assert not (clone / 'paks/loose.mc2pak').exists()


def test_apply_does_not_call_a_file_absent_that_it_may_not_look_at(tmp_path, monkeypatch, capsys):
    """Path.is_file says False for it: the loose file was counted as absent, stayed, and overrode the new pack."""
    import os
    ap, src, install = _loose_install(tmp_path)
    loose, real_stat, real_is_file = install / 'data/a.tga', os.stat, Path.is_file

    def stat(path, *a, **k):
        if str(path) == str(loose):
            raise PermissionError(13, 'denied', str(path))
        return real_stat(path, *a, **k)
    with monkeypatch.context() as denied:
        denied.setattr(os, 'stat', stat)
        denied.setattr(Path, 'is_file', lambda self, **k: self != loose and real_is_file(self, **k))
        assert ap.main([str(install), str(src)]) == 1
    out = capsys.readouterr().out
    assert 'KEEP   data/a.tga' in out and '0 already absent' in out and 'FAIL   1 superseded' in out
    assert _install_files(install) == {'data/a.tga': b'loose', 'paks/loose.mc2pak': b'new pack'}


def test_apply_dry_run_and_clone_print_what_they_did(tmp_path, capsys):
    ap, src, seed = _loose_install(tmp_path)
    (seed / 'data/b.ini').write_bytes(b'b')
    clone = tmp_path / 'clone'
    add = f"ADD    paks/loose.mc2pak  8 bytes  sha256={ap.sha256(src / 'paks/loose.mc2pak')[:16]}\n"
    assert ap.main([str(clone), str(src), '--clone-from', str(seed), '--dry-run']) == 0
    assert capsys.readouterr().out == add + 'REMOVE data/a.tga\ndry run: 1 adds, 1 removes\n'
    assert not clone.exists()
    assert ap.main([str(clone), str(src), '--clone-from', str(seed)]) == 0
    assert capsys.readouterr().out == add + 'applied: 1 packs added, 0 removed, 0 kept (modified), 1 already absent\n'
    assert _install_files(clone) == {'data/b.ini': b'b', 'paks/loose.mc2pak': b'new pack'}
    assert _install_files(seed) == {'data/a.tga': b'loose', 'data/b.ini': b'b'}
