"""Contract: a full-screen blended post pass leaves a pixel unwritten (discard) where its output would be the blend identity.

The multiply passes (cloud, shoreline, screen shadow) blend DST_COLOR/ZERO, so a factor of 1.0 is the identity; the valley fog pass blends
SRC_ALPHA/ONE_MINUS_SRC_ALPHA, so zero alpha is. Writing the identity still costs a full-resolution read-modify-write of the scene color,
which is what the discard removes at no change to a single pixel. If a blend state or the term-target clear changes, the discard stops
being the identity. The exact predicates are pinned: a loosened one (`factor <= 1.0`) would drop real darkening.
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHADERS = ROOT / "shaders" / "vulkan"
GAMEOS = ROOT / "GameOS" / "gameos"


def shader(stem):
    for suffix in (".frag.slang", ".frag"):
        path = SHADERS / (stem + suffix)
        if path.exists():
            return path.read_text(encoding="utf-8")
    raise AssertionError(stem)


def flat(text):
    return re.sub(r"\s+", "", text)


def discards(text):
    return len(re.findall(r"\bdiscard\s*;", text))


def test_cloud_shadow_discards_sky_and_unit_factor():
    text = shader("cloud_shadow")
    assert discards(text) >= 2
    assert "if(depth<=0.0001)discard;" in flat(text)
    assert "if(factor==1.0)discard;" in flat(text)
    assert "FragColor=vec4(1.0)" not in flat(text)


def test_shoreline_discards_non_water_and_no_shore():
    text = shader("shoreline")
    assert discards(text) >= 2
    assert "if(!isWater)discard;" in flat(text)
    assert "if(landNeighbors==0)discard;" in flat(text)
    assert "FragColor=vec4(1.0)" not in flat(text)


def test_screen_shadow_discards_sky_own_shadow_and_unit_shadow():
    text = shader("screen_shadow_csm")
    assert discards(text) >= 2
    assert "if(depth<=0.0001||rc_pixelHandlesOwnShadow(normalData))discard;" in flat(text)
    assert "if(shadow==1.0)discard;" in flat(text)
    assert "FragColor=vec4(1.0)" not in flat(text)


def test_valley_fog_discards_its_three_zero_alpha_exits():
    text = shader("valley_fog")
    flat_text = flat(text)
    assert discards(text) >= 3
    assert "if(rawDepth<=0.0||fog.layer.x<=0.0)discard;" in flat_text
    assert "if(min(eye.z,surface.z)>maxTop)discard;" in flat_text
    assert "if(alpha<1e-3)discard;" in flat_text
    assert "outFog=vec4(0.0)" not in flat_text


def test_multiply_blend_and_lit_term_clear_keep_the_identity_valid():
    screenfx = (GAMEOS / "vulkan_post_screenfx_native.cpp").read_text(encoding="utf-8")
    assert "cba.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;" in screenfx
    assert "cba.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;" in screenfx
    assert "cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_DST_ALPHA;" in screenfx
    assert "cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;" in screenfx
    # The blend-off term pipes (shadowTermPipe, sunTermPipe) leave a discarded pixel at the cleared value: lit.
    assert "VkClearValue lit{}; lit.color = {{1.0f, 1.0f, 1.0f, 1.0f}};" in screenfx
    assert "if (!blend) cba.blendEnable = VK_FALSE;" in screenfx


def test_valley_fog_alpha_blend_keeps_zero_alpha_the_identity():
    fog = (GAMEOS / "vulkan_post_fog_native.cpp").read_text(encoding="utf-8")
    # The blend state is built once (fog_fill_pipeline) from a source-factor argument; the alpha-blend pipes (edge, oob, valley, valley RT sun) take the SRC_ALPHA default.
    assert "b.cba.srcColorBlendFactor = srcColorFactor;" in fog
    assert "VkBlendFactor srcColor = VK_BLEND_FACTOR_SRC_ALPHA" in fog
    assert "b.cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;" in fog
    assert "b.cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;" in fog
    assert "b.cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;" in fog
    # Only the froxel and atmosphere composites pass ONE; the valley pipes are made without it (the alpha-blend pipes).
    assert "valleyPipe, \"postfog.valleyPipe\")" in fog
    assert "valleySunPipe, \"postfog.valleySunPipe\")" in fog
    assert "s->froxelComposite, \"postfog.froxelComposite\", VK_BLEND_FACTOR_ONE)" in fog
    assert "s->atmosphereComposite, \"postfog.atmosphereComposite\", VK_BLEND_FACTOR_ONE)" in fog
