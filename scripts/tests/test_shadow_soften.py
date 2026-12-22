"""The ShadowSoften pass (owner 12-08): ground receivers write their shadow term into GBuffer1.a, object receivers into the resolve's term target, and screen_shadow_soften.frag.slang reads both back."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHADERS = ROOT / "shaders" / "vulkan"
SOFTEN = (SHADERS / "screen_shadow_soften.frag.slang").read_text(encoding="utf-8")
TREE_CLASS, WATER_CLASS = 0.96875, 0.875   # color_prop_tier1.frag.slang, water_geom.frag: the classes the terrain band must stay clear of


def test_terrain_class_band_matches_the_reader_and_clears_other_classes():
    # a = (248 + 7 * term) / 255 on an 8-bit target: the lowest level (248) stays above trees (247 / 255) and water.
    for name in ("terrain_tier1.frag.slang", "terrain_tier1_baked.frag.slang"):
        m = re.search(r"GBuffer1 = (?:vec4|float4)\(gbufN \* 0\.5 \+ 0\.5, \(([0-9.]+) \+ ([0-9.]+) \* gbufShadow\) / 255\.0\)", (SHADERS / name).read_text(encoding="utf-8"))
        assert m, name
        base, span = float(m.group(1)), float(m.group(2))
        assert round(base) > round(TREE_CLASS * 255) and base + span <= 255.0, name
        assert f"(a * 255.0 - {m.group(1)}) * (1.0 / {m.group(2)})" in SOFTEN               # the reader decodes the same band
        assert eval(re.search(r"kGroundMin = ([0-9.]+ / 255\.0);", SOFTEN).group(1)) * 255 > round(TREE_CLASS * 255)   # trees are never read as ground
        assert base / 255 > WATER_CLASS


def test_overlay_and_decal_carry_the_same_band():
    overlay = (SHADERS / "terrain_overlay_tier1.frag.slang").read_text(encoding="utf-8")
    assert "GBuffer1 = float4(0.5, 0.5, 1.0, 1.0);" in overlay  # unlit mine sprites
    for name, var in (("terrain_overlay_tier1.frag.slang", "shadow"), ("terrain_decal_tier1.frag.slang", "decalTerm")):
        text = (SHADERS / name).read_text(encoding="utf-8")
        assert "out float4 GBuffer1 : SV_Target1" in text
        assert len(re.findall(r"\bGBuffer1\s*=", text)) == (2 if var == "shadow" else 1)
        assert f"GBuffer1  = float4(0.5, 0.5, 1.0, (248.0 + 7.0 * {var}) / 255.0);" in text, name


def test_pass_is_spatial_and_the_option_is_not_an_env_gate():
    assert SOFTEN.count("Sampler2D<float4> ") == 3   # depth, normal and the object term of this frame: no history image
    assert "[[vk::binding(0, 1)]] Sampler2D<float4> objTermTex" in SOFTEN
    assert "MC2_" not in SOFTEN
    cpp = (ROOT / "GameOS" / "gameos" / "vulkan_post_screenfx_native.cpp").read_text(encoding="utf-8")
    assert "options::current().shadowSoften" in cpp and 'gate::get<"MC2_SHADOW_SOFTEN' not in cpp
    assert "bool shadowSoften = false;" in (ROOT / "Gates" / "render_options.h").read_text(encoding="utf-8")   # ships off (owner 2026-12-09), player option
