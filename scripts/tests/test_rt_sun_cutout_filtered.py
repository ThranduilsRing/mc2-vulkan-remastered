"""Pin: the static-prop sun ray takes a footprint-filtered, fractional cutout test (fence shimmer on camera turn, lane 649a)."""
import re
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
INC = ROOT / "shaders" / "vulkan" / "include"
FILES = ("receiver_sun_shadow.slang", "rt_sun_shadow.slang", "rt_sun_shadow.glsl")


def _text(name):
    return (INC / name).read_text(encoding="utf-8")


def _body(name, function):
    text = _text(name)
    assert f"float {function}(" in text, f"{name}: missing {function}"
    return text.split(f"float {function}(", 1)[1].split("\n}\n", 1)[0]


@pytest.mark.parametrize("name", FILES)
def test_cutout_occlusion_is_footprint_filtered(name):
    body = _body(name, "sunCutoutOcclusion")
    grad = "textureGrad" if name.endswith(".glsl") else "SampleGrad"
    assert body.count(grad) == 8  # all four buckets, alpha-on and alpha-off
    assert "smoothstep(m.alphaCut - w, m.alphaCut + w, a)" in body
    binary = "sunAlphaAt(m.albedoLayer, st, alphaOn) >= m.alphaCut ? 1.0 : 0.0"
    assert f"#ifdef MC2_RT_SUN_BAKE\n    return {binary}" in body
    assert "float footprint = rtSunPixelWorld;" in body
    assert f"if (footprint <= 0.0) return {binary}" in body
    assert body.index("if (footprint <= 0.0)") < body.index("uvArea / max(worldArea, 1e-6)")


@pytest.mark.parametrize("name", FILES)
def test_ray_commits_only_when_transmittance_is_gone(name):
    t = _text(name)
    assert "float transmittance = 1.0;" in t
    assert "transmittance *= 1.0 - sunCutoutOcclusion(" in t
    commit = "rayQueryConfirmIntersectionEXT(query)" if name.endswith(".glsl") else "query.CommitNonOpaqueTriangleHit()"
    assert f"if (transmittance < 0.02) {commit};" in t
    assert "? 1.0 : 1.0 - transmittance;" in t


@pytest.mark.parametrize("name", FILES)
def test_ring_sums_fractional_occlusion(name):
    ring = _body(name, "rtSunVisibilityRing")
    assert "float blocked = 0.0;" in ring and "blocked += rtSunRayOcclusion(" in ring
    assert "k == 3 && (blocked == 0.0 || blocked == 4.0)" in ring
    assert "if (k >= 3 &&" in ring and "(float(k + 1) - blocked) / float(kSunRays)" in ring
    assert "return 1.0 - blocked / float(kSunRays);" in ring
    assert "rtSunRayBlocked" not in ring
    assert re.search(r"singleRay \? 1\.0 - rtSunRayOcclusion\(g\.origin, g\.L\)", _text(name))


def _canonical(body):
    body = re.sub(r"//[^\n]*", "", body)
    body = re.sub(r"^\s*RT_CENSUS[^\n]*", "", body, flags=re.MULTILINE)
    body = re.sub(r"\bvec([234])\b", r"float\1", body).replace("fract(", "frac(").replace("mix(", "lerp(")
    body = body.replace("sunParams.sunVboStride", "sunVboStride").replace("SUN_VBO_F(", "sunVboLoad(")
    body = body.replace("clamp(g * 64.0, 0.0, 1.0)", "saturate(g * 64.0)")
    body = re.sub(r"textureGrad\((sunAlpha\w+), tc, gx, gy\)", r"\1.SampleGrad(tc, gx, gy)", body)
    body = re.sub(r"o2w \* (float4\([^;]+\));", r"mul(o2w, \1);", body)
    return re.sub(r"\s+", "", body)


@pytest.mark.parametrize("name", FILES)
def test_cutout_math_and_ring_match_reference(name):
    for function in ("sunCutoutOcclusion", "rtSunVisibilityRing"):
        body, reference = (_body(n, function) for n in (name, "rt_sun_shadow.slang"))
        if function == "sunCutoutOcclusion":
            # Descriptor bounds and matrix types differ between the bridge and native Slang.
            body, reference = (b[b.index("SunMaterialRow m ="):] for b in (body, reference))
        assert _canonical(body) == _canonical(reference)


def test_bake_keeps_the_binary_ray():
    bake = (INC.parent / "rt_terrain_sun_bake.comp.slang").read_text(encoding="utf-8")
    assert "rtSunRayBlocked(o, ring.L)" in bake
    assert "bool rtSunRayBlocked(" in _text("rt_sun_shadow.slang")
    assert "bool rtSunRayBlocked(" not in _text("rt_sun_shadow.glsl")   # the bake includes the Slang copy; the GLSL bridge keeps no binary prop ray
    # Disagreeing sub-texel probes force the dilated cell into the traced class.
    assert "if (rtSunRayBlocked(o, ring.L) != wantBlocked) { visibility = 0.5; break; }" in bake
    assert "lit = lit && v.x > 0.999;" in bake and "dark = dark && v.x < 0.001;" in bake
    assert "uint word = 0u;" in bake and "if (lit || dark) word = terrainSunCellWord(" in bake


def test_sun_sampler_exposes_linear_mip_chain():
    host = (ROOT / "GameOS/gameos/vk_rt_scene.cpp").read_text(encoding="utf-8")
    sampler = host.split("if (!s.sunSampler) {", 1)[1].split("\n    }", 1)[0]
    assert "sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;" in sampler
    assert "sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;" in sampler
    assert "sci.maxLod = VK_LOD_CLAMP_NONE;" in sampler


def test_ground_footprints_overlays_and_bushes_supply_footprint():
    for name in ("terrain_tier1_baked.frag.slang", "terrain_tier1.frag.slang", "terrain_decal_tier1.frag.slang",
                 "terrain_overlay_tier1.frag.slang", "vfx_vegetation.frag.slang"):
        receiver = (INC.parent / name).read_text(encoding="utf-8")
        assert "rtSunPixelWorld = rtSunFinestPixelWorld(" in receiver, name
    assert "float rtSunPixelWorld = 0.0;" in _text("rt_terrain_sun_cache.glsl")


def test_prop_arrays_rebase_resident_mips_for_low_quality():
    upload = (ROOT / "GameOS/gameos/vulkan_color_prop_island.cpp").read_text(encoding="utf-8")
    for statement in ("baseQuality == 0 && a->levels.size() > 1 ? 1u : 0u", "a->levels.size()) - firstMip",
                      "mc2tex::mipExtent(a->width, firstMip)", "mc2tex::mipExtent(a->height, firstMip)",
                      "image.mipCount = static_cast<int>(mips)", "sourceMip = m + firstMip",
                      "image.pixels.insert(image.pixels.end(), a->levels[sourceMip].begin(), a->levels[sourceMip].end())"):
        assert statement in upload


def test_cutout_geometry_reports_each_primitive_once():
    # The sun ray multiplies one transmittance per any-hit candidate; a duplicated report of a half-covered wire would darken it twice.
    text = (ROOT / "GameOS" / "gameos" / "vk_rt_acceleration.cpp").read_text(encoding="utf-8")
    assert "g.opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR" in text
    assert "static_cast<uint32_t>(VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR)" in text
    assert "g.proceduralBounds ? 0u : g.opaque" in text


def test_cutout_classes_are_off_while_the_sun_ray_filters():
    # Opaque/Transparent classes are proved for the nearest mip-0 read only; a filtered read lets partial light past an all-fail triangle.
    host = (ROOT / "GameOS" / "gameos" / "vk_rt_scene.cpp").read_text(encoding="utf-8")
    assert "constexpr bool kClassifyCutouts = false;" in host
    assert "kClassifyCutouts ? alphaFor(row) : nullptr" in host
    assert "const AlphaCoverage* alpha = alphaFor(row);" not in host
