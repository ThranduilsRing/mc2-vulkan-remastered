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
    binary = "sunAlphaAt(m.albedoLayer, st, alphaOn) >= m.alphaCut ? 1.0 : 0.0"
    assert f"#ifdef MC2_RT_SUN_BAKE\n    return {binary}" in body
    assert "float footprint = rtSunPixelWorld;" in body
    assert f"if (footprint <= 0.0) return {binary}" in body
    assert body.index("if (footprint <= 0.0)") < body.index("rtSunMetCutout = true;") < body.index("uvArea / max(worldArea, 1e-6)")
    # 1119: the single-size filter of 992 is the whole answer without the ellipse, and the crisp side of the ellipse blend.
    lerp = "mix(" if name.endswith(".glsl") else "lerp("
    clamp = "clamp(g * 64.0, 0.0, 1.0)" if name.endswith(".glsl") else "saturate(g * 64.0)"
    assert f"float w = {lerp}0.02, 0.2, {clamp});" in body
    assert "float crisp = smoothstep(m.alphaCut - w, m.alphaCut + w, a);\n    if (!ellipse) return crisp;" in body
    assert body.count("smoothstep(") == 1 and "smoothstep(m.alphaCut - 0.02" not in body


@pytest.mark.parametrize("name", FILES)
def test_cutout_reads_the_projected_pixel_ellipse(name):
    # 1119: far away at an angle the pixel is a long ellipse. Both pixel vectors slide along the ray onto the hit triangle and become
    # the two texture gradients; the isotropic (g, 0) / (0, g) pair stays for receivers without vectors (water) and the arm off.
    body = _body(name, "sunCutoutOcclusion")
    # Without vectors or on a degenerate triangle the ellipse is off as a whole, so those pixels keep 992's result (no coverage blend).
    assert ("bool ellipse = (MC2_RT_SUN_CUTOUT_ARMS & 1) != 0 && worldArea > 1e-6 && dot(rtSunPixelDx, rtSunPixelDx) + "
            "dot(rtSunPixelDy, rtSunPixelDy) > 0.0;\n    if (ellipse) {") in body
    assert re.sub(r"//[^\n]*", "", body).count("ellipse") == 3   # declared, the projection, the early return of the crisp cut
    assert "dn = (dn < 0.0 ? -1.0 : 1.0) * max(abs(dn), kSunCutoutGrazing * worldArea);" in body   # the length limit near the plane
    assert "rtSunPixelDx - dir * (dot(rtSunPixelDx, n) / dn);" in body and "rtSunPixelDy - dir * (dot(rtSunPixelDy, n) / dn);" in body
    assert "gx = dot(qx, b1) * e1 + dot(qx, b2) * e2;" in body and "gy = dot(qy, b1) * e1 + dot(qy, b2) * e2;" in body
    assert "gx /= max(1.0, length(gx));" in body and "gy /= max(1.0, length(gy));" in body
    # The gradients are read after the projection, not the isotropic pair alone.
    grad = "textureGrad(sunAlphaOn0, tc, gx, gy)" if name.endswith(".glsl") else "sunAlphaOn0.SampleGrad(tc, gx, gy)"
    assert body.index("gy /= max(1.0, length(gy));") < body.index(grad)
    assert "float sunCutoutOcclusion(uint row, uint prim, " in _text(name) and re.search(r"float sunCutoutOcclusion\([^)]*, (vec3|float3) dir\)", _text(name))
    assert re.search(r"(static )?const float kSunCutoutGrazing = 0\.125;", _text(name))


@pytest.mark.parametrize("name", FILES)
def test_cutout_goes_from_the_crisp_cut_to_plain_coverage(name):
    # 1119 B: the smoothstep turned the mip average back into yes or no. Under one texel the crisp cut of 992 stays; from two texels on
    # the plain coverage, with one scale for mip alpha against the share of texels that pass and no second threshold.
    body = _body(name, "sunCutoutOcclusion")
    lerp = "mix(" if name.endswith(".glsl") else "lerp("
    # Texels are counted on the bound bucket's own base mip, not a fixed 64 (other bucket sizes, Potato's rebased base).
    vec2 = "vec2" if name.endswith(".glsl") else "float2"
    assert f"{vec2} size = sunAlphaSize(b, alphaOn);\n    float texels = max(length(gx * size), length(gy * size));" in body
    assert "64.0" not in body.split("float crisp =", 1)[1]
    assert "float coverage = clamp(a * kSunCutoutCoverageScale, 0.0, 1.0);" in body
    assert f"return {lerp}crisp, coverage, clamp(texels - 1.0, 0.0, 1.0));" in body
    assert body.index("if (!ellipse) return crisp;") < body.index("sunAlphaSize(") < body.index("float coverage")
    size = _text(name).split(f"{vec2} sunAlphaSize(int b, bool alphaOn) {{", 1)[1].split("\n}\n", 1)[0]
    query = (lambda t: f"textureSize({t}, 0).xy") if name.endswith(".glsl") else (lambda t: f"{t}.GetDimensions(w, h, n);")
    for t in (f"sunAlpha{s}{i}" for s in ("On", "Off") for i in range(4)):
        assert size.count(query(t)) == 1, t
    assert re.search(r"(static )?const float kSunCutoutCoverageScale = [0-9.]+;", _text(name))
    assert "SunMaterialRow { int albedoLayer; uint flags; float alphaCut; int materialId; float uvScaleX; float uvScaleY; uint firstIndex; uint packet;" in _text(name)


def _slide_gradients(p0, p1, p2, e1, e2, d, dx):
    """Mirror of the shader's slide and dual-edge step (sunCutoutOcclusion): texture gradient of one pixel vector."""
    sub = lambda a, b: [a[i] - b[i] for i in range(3)]
    dot = lambda a, b: sum(a[i] * b[i] for i in range(3))
    cross = lambda a, b: [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
    n = cross(sub(p1, p0), sub(p2, p0))
    area = dot(n, n) ** 0.5
    dn = dot(d, n)
    dn = (-1.0 if dn < 0.0 else 1.0) * max(abs(dn), 0.125 * area)
    q = [dx[i] - d[i] * (dot(dx, n) / dn) for i in range(3)]
    b1 = [c / (area * area) for c in cross(sub(p2, p0), n)]
    b2 = [c / (area * area) for c in cross(n, sub(p1, p0))]
    return [dot(q, b1) * e1[i] + dot(q, b2) * e2[i] for i in range(2)]


def test_slide_mirror_matches_the_geometry():
    # A fence in the plane x = 0 (u along y, v along z, one st unit per 10 wu), the sun 45 degrees up from +x.
    p0, p1, p2 = [0.0, 0.0, 0.0], [0.0, 10.0, 0.0], [0.0, 0.0, 10.0]
    e1, e2 = [1.0, 0.0], [0.0, 1.0]
    d = [2 ** -0.5, 0.0, 2 ** -0.5]
    # A ground step along y stays along y on the fence: 1 wu is 0.1 st along u.
    assert _slide_gradients(p0, p1, p2, e1, e2, d, [0.0, 1.0, 0.0]) == pytest.approx([0.1, 0.0])
    # A ground step along x (toward the fence) slides up the fence by the same length at 45 degrees: 0.1 st along v.
    assert _slide_gradients(p0, p1, p2, e1, e2, d, [1.0, 0.0, 0.0]) == pytest.approx([0.0, -0.1])
    # A ray nearly in the fence plane stretches the step at most 8 times (the sampler's anisotropy limit).
    flat = [0.001, 2 ** -0.5, 2 ** -0.5]
    g = _slide_gradients(p0, p1, p2, e1, e2, flat, [1.0, 0.0, 0.0])
    assert (g[0] ** 2 + g[1] ** 2) ** 0.5 <= 8 * 0.1 * 2 ** 0.5 + 1e-9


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
    assert "float blocked = 0.0;" in ring and "blocked += rtSunRayOcclusion(origin, rtSunRayDir(g, kSunRayOrder[k]));" in ring
    # 1119 arm D: four equal rays decide the pixel unless the origins are spread and a ray met a cutout.
    assert ("if (k == 3 && (blocked == 0.0 || blocked == 4.0)) {\n            extra = spread && rtSunMetCutout;\n"
            "            if (!extra) return blocked == 0.0 ? 1.0 : 0.0;\n        }") in ring
    assert "if (k >= 3 &&" in ring and "(float(k + 1) - blocked) / float(kSunRays)" in ring
    assert "return 1.0 - blocked / float(kSunRays);" in ring
    assert "rtSunRayBlocked" not in ring
    assert re.search(r"singleRay \? 1\.0 - rtSunRayOcclusion\(g\.origin, g\.L\)", _text(name))


@pytest.mark.parametrize("name", FILES)
def test_ring_spreads_origins_over_the_pixel_patch(name):
    ring = _body(name, "rtSunVisibilityRing")
    assert ("bool spread = (MC2_RT_SUN_CUTOUT_ARMS & 2) != 0 && dot(rtSunPixelDx, rtSunPixelDx) + dot(rtSunPixelDy, rtSunPixelDy) > 0.0;") in ring
    assert "int px = ((k & 1) << 1) | ((k >> 2) & 1), py = (k & 2) | ((k >> 3) & 1);" in ring
    assert "origin += (float(px) * 0.25 - 0.375) * rtSunPixelDx + (float(py) * 0.25 - 0.375) * rtSunPixelDy;" in ring
    if name != "receiver_sun_shadow.slang":   # the census copies count the extra rays
        assert "RT_CENSUS_IF(extra, RT_CENSUS_SUN_RING_CUTOUT_RAYS);" in ring


def test_patch_pattern_is_a_full_grid_and_the_first_four_take_one_quarter_each():
    cells = [(((k & 1) << 1) | ((k >> 2) & 1), (k & 2) | ((k >> 3) & 1)) for k in range(16)]
    assert sorted(cells) == [(x, y) for x in range(4) for y in range(4)]
    assert {(x // 2, y // 2) for x, y in cells[:4]} == {(0, 0), (1, 0), (0, 1), (1, 1)}
    offsets = [(x * 0.25 - 0.375, y * 0.25 - 0.375) for x, y in cells]
    assert all(-0.5 < o < 0.5 for xy in offsets for o in xy) and sum(x for x, _ in offsets) == 0.0


def test_quad_average_is_gated_and_runs_after_the_sun_branch():
    # 1119 arm E: the 2x2 quad average sits in uniform flow after the branch of the sun call, only where a ray met a cutout.
    for inc in ("rt_terrain_sun_cache.glsl", "rt_terrain_sun_cache.slang", "receiver_sun_shadow.slang"):
        fn = _body(inc, "rtSunCutoutQuadAverage")
        assert "if ((MC2_RT_SUN_CUTOUT_ARMS & 4) == 0) return v;" in fn
        assert "return m > 0.0 ? (v + mx * vx + my * vy + md * vd) / (1.0 + mx + my + md) : v;" in fn
        assert "#define MC2_RT_SUN_CUTOUT_ARMS 1" in _text(inc)
    for name in ("terrain_tier1_baked.frag.slang", "terrain_tier1.frag.slang"):
        text = (INC.parent / name).read_text(encoding="utf-8")
        # Only the ray term is averaged: the static mask and the tree shadow must not get softer (arm off: min(staticS, 1.0) as before).
        call = "\n        staticS=min(staticS,rtSunCutoutQuadAverage(sunRay));"
        sun = "sunRay=rtSunShadowFactorCeil(v_worldPos,shadowN,moverFrame.sun.xyz,false,min(staticS,dynS));"
        tree = "staticS=rtSunTerrainTreeShadow(v_worldPos,shadowN,staticS,1.0);"
        assert text.index(tree) < text.index("float sunRay=1.0;") < text.index(sun) < text.index(call) < text.index("float shadow = min(lerp(staticS")
        assert "staticS=rtSunCutoutQuadAverage(staticS);" not in text


def test_ring_globals_reach_the_bake():
    # The bake includes rt_sun_shadow.slang with MC2_RT_SUN_BAKE; its ring sits outside the bake guard and reads the new globals.
    cache = _text("rt_terrain_sun_cache.slang")
    for decl in ("static float3 rtSunPixelDx = float3(0.0);", "static bool rtSunMetCutout = false;", "#define MC2_RT_SUN_CUTOUT_ARMS 1"):
        assert cache.index(decl) < cache.index("#ifndef MC2_RT_SUN_BAKE"), decl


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
    # 1119: anisotropy for the long side of the footprint, at most 8 and the device's limit; the plain sampler without the feature.
    assert 'sci.anisotropyEnable = ctx->featureEnabled("samplerAnisotropy") ? VK_TRUE : VK_FALSE;' in sampler
    assert "sci.maxAnisotropy = sci.anisotropyEnable ? std::min(8.0f, props.limits.maxSamplerAnisotropy) : 1.0f;" in sampler


def test_ground_footprints_overlays_and_bushes_supply_footprint():
    for name in ("terrain_tier1_baked.frag.slang", "terrain_tier1.frag.slang", "terrain_decal_tier1.frag.slang",
                 "terrain_overlay_tier1.frag.slang", "vfx_vegetation.frag.slang"):
        receiver = (INC.parent / name).read_text(encoding="utf-8")
        assert "rtSunPixelWorld = rtSunFinestPixelWorld(" in receiver, name
        # 1119: the two pixel vectors beside the one number, set where it is set (uniform flow).
        at = receiver.index("rtSunPixelWorld = rtSunFinestPixelWorld(")
        assert re.match(r"[^\n]*\n\s*rtSunPixelDx = ddx\((v_worldPos|WorldPos)\); rtSunPixelDy = ddy\(\1\);", receiver[at:]), name
    assert "float rtSunPixelWorld = 0.0;" in _text("rt_terrain_sun_cache.glsl")
    # Water stays at zero (the single-size path); the object receiver has no footprint and keeps the binary test.
    for name in ("water_geom.frag.slang", "screen_shadow_csm.frag.slang"):
        assert "rtSunPixelDx =" not in (INC.parent / name).read_text(encoding="utf-8"), name
    for inc, decl in (("rt_terrain_sun_cache.glsl", "vec3 rtSunPixelDx = vec3(0.0);"),
                      ("rt_terrain_sun_cache.slang", "static float3 rtSunPixelDx = float3(0.0);"),
                      ("receiver_sun_shadow.slang", "static float3 rtSunPixelDx = float3(0.0);")):
        assert decl in _text(inc) and decl.replace("Dx", "Dy") in _text(inc), inc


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
