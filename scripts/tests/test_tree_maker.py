"""Exercise authoring contracts and real binary measurements without starting Blender."""
import copy
import json
import struct
import sys
import zipfile
from pathlib import Path

import pytest
from PIL import Image

TOOL = Path(__file__).resolve().parents[2] / "tools" / "blender_pipeline" / "tree_maker"
sys.path.insert(0, str(TOOL))
import budget  # noqa: E402
import cook  # noqa: E402
import textures  # noqa: E402


def test_stock_mapping_preserves_tree_families():
    path = TOOL.parents[2] / "data" / "tree_maker" / "mapping.json"
    mapping = json.loads(path.read_text(encoding="utf-8"))
    families = [
        ({"conifer", "fir", "open_pine", "redwood"},
         "fir spruce pine1 pine2 pine3 pine1dead pine2dead pine3dead pineclump pinetree "
         "smallpinetree mediumsizepinetree redwood1 redwood2 redwood3 redwood1dead redwood2dead redwood3dead"),
        ({"palm"}, "alienpalmtree alienpalmtree2 palm palm1 palm2 palms palmtree1"),
        ({"jungle_shrub"}, "junglebush1 junglebush2"),
        ({"broadleaf", "willow"},
         "birch1 birch2 birch3 birch1dead birch2dead birch3dead birchclump1 birchclump1dead "
         "oak1 oak2 oak3 oak1dead oak2dead oak3dead oakclump maple maple1 maple2 maple3 maple1dead "
         "maple2dead maple3dead jungletree1 jungletree2 tc1_1 tc1_2 tc1_3 tc1_4 tc2_1 tc2_2 "
         "deadwillowtree deadwillowtree2 willowdead1 willowdead2 willowdead3 "
         "willowgrassytree willowtree willowtree2 willowtree3 willow1 willow2 willow3"),
        ({""}, "cattails cattails2 dummytree volcanocrater"),
    ]
    assert set(mapping) == {name for _, names in families for name in names.split()}
    for species, names in families:
        assert all(mapping[name] in species for name in names.split())


def preset():
    return json.loads((TOOL / "presets" / "broadleaf.json").read_text())


@pytest.mark.parametrize("path", sorted((TOOL / "presets").glob("*.json")), ids=lambda p: p.stem)
def test_presets(path):
    budget.validate_preset(json.loads(path.read_text()))


@pytest.mark.parametrize(("key", "value"), [
    ("species", "../outside"), ("seed", True), ("form", "unknown"),
    ("target_triangles", [4000, 8000, 1000, 4]), ("target_triangles", [4000, 2000, 1000, 6]),
    ("texture_sizes", {"bark": 64, "leaf": 513, "far": 32}),
])
def test_invalid_presets(key, value):
    with pytest.raises(ValueError):
        budget.validate_preset({**preset(), key: value})


def textured_glb(path, tris, png):
    indices = struct.pack("<3H", 0, 1, 2) * tris
    positions = struct.pack("<9f", 0, 0, 0, 1, 0, 0, 0, 1, 0)
    binary = positions + indices + png
    views = [{"buffer": 0, "byteOffset": start, "byteLength": size} for start, size in [
        (0, len(positions)), (len(positions), len(indices)), (len(positions) + len(indices), len(png))]]
    doc = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
           "buffers": [{"byteLength": len(binary)}], "bufferViews": views, "accessors": [
               {"bufferView": 0, "count": 3, "type": "VEC3", "componentType": 5126,
                "min": [0, 0, 0], "max": [1, 1, 0]},
               {"bufferView": 1, "count": 3*tris, "type": "SCALAR", "componentType": 5123}],
           "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1, "material": 0}]}],
           "images": [{"bufferView": 2, "mimeType": "image/png"}], "textures": [{"source": 0}],
           "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}]}
    js = json.dumps(doc).encode()
    js += b" " * (-len(js) % 4)
    binary += b"\0" * (-len(binary) % 4)
    path.write_bytes(struct.pack("<4sIII4s", b"glTF", 2, 28 + len(js) + len(binary), len(js), b"JSON")
                     + js + struct.pack("<I4s", len(binary), b"BIN\0") + binary)


@pytest.fixture
def package(tmp_path):
    cfg = dict(preset(), texture_sizes={"bark": 32, "leaf": 32, "far": 32},
               target_triangles=[60, 30, 12, 4])
    textures.bake(cfg, tmp_path)
    for i in range(2):
        Image.new("RGBA", (32, 32), (48, 95, 43, 255)).save(tmp_path / "textures" / f"far_view{i}.png")
    textures.far_mips(tmp_path)
    for i, tris in enumerate(cfg["target_triangles"]):
        size = (32 >> i) if i < 3 else 32
        png = (tmp_path / "textures" / f"leaf_albedo_{size}.png").read_bytes()
        textured_glb(tmp_path / f"lod{i}.glb", tris, png)
    manifest = budget.inspect_package(tmp_path, cfg)
    (tmp_path / "manifest.json").write_text(json.dumps(manifest))
    return tmp_path, cfg, manifest


@pytest.mark.skipif(not cook.texcook.TEXCONV.is_file(), reason="texconv unavailable")
def test_cooked_tree_is_reproducible(package, tmp_path_factory, monkeypatch):
    source, _, _ = package
    cache = tmp_path_factory.mktemp("tree-cache")
    first = tmp_path_factory.mktemp("tree-first")
    second = tmp_path_factory.mktemp("tree-second")
    measured = cook.cook([source], first, cache)
    assert cook.cook([source], second, cache) == measured
    assert (first / "SHA256SUMS").read_bytes() == (second / "SHA256SUMS").read_bytes()
    mesh = next(first.glob("*_l0.glb"))
    doc, binary = cook.read_glb(mesh)
    [image] = doc["images"]
    assert b"\x89PNG" not in binary
    [scene_root] = doc["scenes"][0]["nodes"]
    assert doc["nodes"][scene_root]["scale"] == [5.01] * 3
    fmt, width, height, levels = cook.texcook.read_ktx2((first / image["uri"]).read_bytes())
    assert (fmt, width, height, len(levels)) == (cook.texcook.VK_BC7_SRGB, 32, 32, 6)
    assert [len(level) for level in levels] == [1024, 256, 64, 16, 16, 16]
    monkeypatch.setattr(cook, "SPECIES_BYTES", 1)
    with pytest.raises(ValueError, match="bytes exceed"):
        cook.cook([source], tmp_path_factory.mktemp("tree-over-budget"), cache)


@pytest.mark.skipif(not cook.texcook.TEXCONV.is_file(), reason="texconv unavailable")
def test_release_guard_checks_cooked_and_raw_trees(package, tmp_path_factory):
    from release_asset_guard import scan

    source, cfg, _ = package
    root = tmp_path_factory.mktemp("tree-release")
    pack = root / "data/tree_maker"
    cook.cook([source], pack)
    (pack / "mapping.json").write_text(json.dumps({"*": cfg["species"]}))
    assert scan(root) == []

    archive = tmp_path_factory.mktemp("tree-archive") / "sample.zip"
    with zipfile.ZipFile(archive, "w") as z:
        for file in pack.iterdir():
            z.write(file, file.relative_to(root).as_posix())
    assert scan(archive) == []

    mesh = next(pack.glob("*_l0.glb"))
    mesh.write_bytes((source / "lod0.glb").read_bytes())
    assert any("source image" in issue for issue in scan(root))


def test_measured_manifest(package):
    root, cfg, manifest = package
    assert budget.verify(root, cfg) == manifest
    assert [item["triangles"] for item in manifest["lods"]] == [60, 30, 12, 4]
    assert manifest["asset_bytes"] == sum(p.stat().st_size for p in root.rglob("*")
                                          if p.is_file() and p.name != "manifest.json")


def test_manifest_schema_matches_measured_fields(package):
    _, _, manifest = package
    schema = json.loads((TOOL / "manifest.schema.json").read_text())
    assert set(schema["required"]) == set(manifest)
    for key in ("lods", "textures"):
        item_schema = schema["properties"][key]["items"]
        assert all(set(item_schema["required"]) == set(item) for item in manifest[key])
    assert schema["properties"]["preset"]["$ref"] == "preset.schema.json"


def test_leaf_pattern_is_seeded():
    cfg = preset()
    def pixels(seed):
        return textures.leaf_maps(dict(cfg, seed=seed), 64)[0].tobytes()
    assert pixels(7) == pixels(7)
    assert pixels(7) != pixels(8)


@pytest.mark.parametrize("fault", ["path", "hash", "bytes", "triangles"])
def test_reject_manifest_falsification(package, fault):
    root, cfg, manifest = package
    item = manifest["lods"][0]
    if fault == "path":
        item["path"] = "../other.glb"
    elif fault == "hash":
        item["sha256"] = "0"*64
    else:
        item[fault] += 1
    (root / "manifest.json").write_text(json.dumps(manifest))
    with pytest.raises(ValueError, match="differs"):
        budget.verify(root, cfg)


def test_reject_oversized_geometry_and_bytes(package):
    root, cfg, _ = package
    limits = copy.deepcopy(cfg)
    limits["max_bytes"] = 1024
    with pytest.raises(ValueError, match="asset bytes"):
        budget.inspect_package(root, limits)
    png = (root/"textures/leaf_albedo_32.png").read_bytes()
    textured_glb(root/"lod0.glb", 62, png)
    with pytest.raises(ValueError, match="62 triangles"):
        budget.inspect_package(root, cfg)


def test_reject_wrong_mip_dimensions(package):
    root, cfg, _ = package
    Image.new("RGBA", (2, 4)).save(root/"textures"/"leaf_albedo_4.png")
    with pytest.raises(ValueError, match="square pixels"):
        budget.verify(root, cfg)


def test_reject_missing_mip(package):
    root, cfg, _ = package
    missing = root / "textures" / "far_view0_opacity_16.png"
    # Preserve the original bytes to make the fault explicit.
    missing.rename(root/"misplaced.png")
    with pytest.raises(FileNotFoundError):
        budget.verify(root, cfg)


def test_reject_wrong_embedded_size(package):
    root, cfg, _ = package
    textured_glb(root/"lod0.glb", 60, (root/"textures/leaf_albedo_4.png").read_bytes())
    with pytest.raises(ValueError, match="Embedded texture dimensions"):
        budget.inspect_package(root, cfg)
