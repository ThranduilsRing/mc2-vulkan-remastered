from dataclasses import replace

import numpy as np
import pytest

from tools.blender_pipeline.map_roundtrip import __main__ as cli
from tools.blender_pipeline.map_roundtrip import contract as mc2


@pytest.fixture
def edit():
    side = 60
    sim = np.arange(side ** 2, dtype="<f4").reshape(side, side)
    visual = np.zeros((237, 237), dtype="<f4")
    visual[2, 3] = 35.5
    material = np.ones_like(sim, dtype="<u4")
    textures = np.full_like(material, 0xFF001002)
    prop = mc2.Placement(0, 17, (-64, 128, 7), 37.5)
    return mc2.MapEdit("mc2_01", "1" * 64, "2" * 64, sim, visual, material, textures,
                       350.5, (prop, replace(prop, record_index=1)))


def validate(edit):
    edit.validate(source_side=60, height_range_wu=(-16, 4000), object_types={17}, record_count=2)


def test_layers_and_repeated_object_types(edit):
    validate(edit)
    assert int(edit.texture_data[0, 0]) >> 16 == 0xFF00


@pytest.mark.parametrize("field,invalid", [
    ("visual_height_wu", np.zeros((240, 240))), ("sim_height_wu", np.zeros((59, 60))),
    ("water_elevation_wu", np.inf), ("terrain_type", np.zeros((60, 60), dtype="u1")),
    ("schema", "mc2-map-edit/2"), ("base_fit_sha256", "untracked"),
])
def test_bad_layers(edit, field, invalid):
    with pytest.raises(ValueError):
        validate(replace(edit, **{field: invalid}))


@pytest.mark.parametrize("bad", [float("nan"), -17, 4001])
def test_height_range(edit, bad):
    edit.visual_height_wu[0, 0] = bad
    with pytest.raises(ValueError, match="height"):
        validate(edit)


@pytest.mark.parametrize("change", [{"record_index": 0}, {"obj_type_num": 99},
                                     {"rotation_deg": float("nan")}])
def test_bad_placement(edit, change):
    first, second = edit.placements
    with pytest.raises(ValueError):
        validate(replace(edit, placements=(first, replace(second, **change))))


def test_no_stock_writes_or_overwrite(tmp_path):
    source = tmp_path / "install"
    blend = tmp_path / "edited.blend"
    with pytest.raises(ValueError, match="outside"):
        mc2.import_to_mc2(source, blend, source / "data" / "missions")
    with pytest.raises(ValueError, match="outside"):
        mc2.export_from_mc2(source, "mc2_01", source / "data" / "copy.blend")
    package = tmp_path / "existing-mod"
    package.mkdir()
    with pytest.raises(ValueError, match="new output"):
        mc2.import_to_mc2(source, blend, package)
    assert list(package.iterdir()) == []
    assert not source.exists()


def test_headless_cli_uses_shared_operations(tmp_path, monkeypatch):
    calls = []
    monkeypatch.setattr(cli, "export_from_mc2", lambda *args: calls.append(args))
    monkeypatch.setattr(cli, "import_to_mc2", lambda *args: calls.append(args))
    install, blend, mod = (tmp_path / p for p in ("install", "map.blend", "my-map"))
    assert cli.main(["export", str(install), "mc2_01", str(blend)]) == 0
    assert cli.main(["import", str(install), str(blend), str(mod)]) == 0
    assert calls == [(install, "mc2_01", blend), (install, blend, mod)]


@pytest.mark.xfail(strict=True, raises=NotImplementedError, reason="map-blender-roundtrip: Blender scene I/O")
def test_saved_scene_preserves_mc2_layers_and_placement_identity(tmp_path, edit):
    blend = tmp_path / "map.blend"
    mc2.write_scene(edit, blend)
    restored = mc2.read_scene(blend)
    validate(restored)
    for field in vars(edit):
        np.testing.assert_equal(getattr(restored, field), getattr(edit, field))
