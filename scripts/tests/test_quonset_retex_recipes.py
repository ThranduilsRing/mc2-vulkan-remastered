"""LIGHTING-03.2 slice 1: the two owner-A/B quonset recipes and cook.py --texture-root.
Both rusty quonset types (plain + antenna) get the same treatment, keep their own lit-window node out of the cook, and differ
between options A and B only in relief strength and roughness range. Static checks; the cook itself runs in the lane."""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.content_pipeline import cook  # noqa: E402

RECIPES = ROOT / "tools/content_pipeline/recipes"


def _load(label):
    return json.loads((RECIPES / f"quonset_retex_{label}.json").read_text(encoding="utf-8"))


def test_both_rusty_types_share_one_treatment():
    for label in ("a", "b"):
        recipe = _load(label)
        props = {a["prop"]: a for a in recipe["assets"]}
        assert set(props) == {"quonset", "quonset2"}
        assert props["quonset"]["excludeNodes"] == ["LitWin_Quonset"]
        assert props["quonset2"]["excludeNodes"] == ["LitWin_Quonset2"]
        assert props["quonset"]["slots"] == props["quonset2"]["slots"]
        for slot in props["quonset"]["slots"]:
            assert slot["stockAlbedo"] == "A_Quonset.tga" and slot["metallic"] == 0 and slot["reviewed"]
            assert slot["license"] == "CC0" and "\\Metal\\" in slot["normal"]


def test_options_differ_only_in_relief():
    a, b = (_load(x)["assets"][0]["slots"][0] for x in ("a", "b"))
    diff = {k for k in a if a[k] != b[k]}
    assert diff <= {"normalStrength", "roughnessRange", "reviewNote"}
    assert a["normalStrength"] < b["normalStrength"]


def test_texture_root_flag_prepends(tmp_path):
    mod_root = str(tmp_path / "mod" / "textures")
    recipe = {"texture_roots": [mod_root]}
    out = cook.with_texture_roots(recipe, [tmp_path / "install/data/tgl/128"])
    assert out["texture_roots"][0].endswith("128") and out["texture_roots"][1] == mod_root
    assert recipe["texture_roots"] == [mod_root]   # the loaded recipe is not mutated
    assert cook.with_texture_roots(recipe, []) is recipe


def test_no_authored_lod1(tmp_path):
    """713: 242's override carried the stock 10-face LOD1 (QuonsetL1) as an authored LOD; the engine switched to it at day
    poses (alt 350-650, even at distance 5000), drawing a flat box with dark faces. Stock draws LOD0 there, so the retex
    packs carry no LOD1."""
    import pytest
    recipe = _load("a")
    if not Path(recipe["srcdata"]).is_dir() or not Path(recipe["assets"][0]["slots"][0]["normal"]).is_file():
        pytest.skip("srcdata or CC0 source textures not on this host")
    out = cook.cook(cook.with_texture_roots(recipe, [Path(recipe["srcdata"]) / "128"]), tmp_path / "pkg", compress=False)
    models = json.loads((out / "data/model_overrides/models.json").read_text(encoding="utf-8"))
    assert len(models["overrides"]) == 2
    for rec in models["overrides"]:
        assert not rec.get("lods"), rec["replaces"]
