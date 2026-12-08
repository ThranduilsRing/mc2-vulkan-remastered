"""The ShadowSoften pass (owner 12-08): the terrain writes its shadow term into GBuffer1.a and screen_shadow_soften.frag reads it back."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHADERS = ROOT / "shaders" / "vulkan"
SOFTEN = (SHADERS / "screen_shadow_soften.frag").read_text(encoding="utf-8")
TREE_CLASS, WATER_CLASS = 0.96875, 0.875   # color_prop_tier1.frag, water_geom.frag: the classes the terrain band must stay clear of


def test_terrain_class_band_matches_the_reader_and_clears_other_classes():
    for name in ("terrain_tier1.frag", "terrain_tier1_baked.frag.slang"):
        m = re.search(r"GBuffer1 = (?:vec4|float4)\(gbufN \* 0\.5 \+ 0\.5, ([0-9.]+) \+ ([0-9.]+) \* gbufShadow\)", (SHADERS / name).read_text(encoding="utf-8"))
        assert m, name
        base, span = float(m.group(1)), float(m.group(2))
        assert base > TREE_CLASS and base + span <= 1.0, name   # above trees and water, and the >0.75 terrain / >0.5 own-shadow thresholds
        assert f"(a - {m.group(1)}) * (1.0 / {m.group(2)})" in SOFTEN                      # the reader decodes the same band
        assert float(re.search(r"kGroundMin = ([0-9.]+);", SOFTEN).group(1)) > TREE_CLASS   # trees are never read as ground
        assert base > WATER_CLASS


def test_pass_is_spatial_and_the_option_is_not_an_env_gate():
    assert "sampler2D" in SOFTEN and SOFTEN.count("sampler2D ") == 2   # depth and normal only: no history image
    assert "MC2_" not in SOFTEN
    cpp = (ROOT / "GameOS" / "gameos" / "vulkan_post_screenfx_native.cpp").read_text(encoding="utf-8")
    assert "options::current().shadowSoften" in cpp and 'gate::get<"MC2_SHADOW_SOFTEN' not in cpp
    assert "bool shadowSoften = true;" in (ROOT / "Gates" / "render_options.h").read_text(encoding="utf-8")   # ships on
