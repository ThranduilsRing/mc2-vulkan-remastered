"""Static guard: receivers keep their shadow terms and sun rays trace props, movers and trees.

Lost once in the GL retirement (overlay, decal and vegetation had no RT or mover term) and once in a revert (the mover bit of the sun ray mask).
"""
import math
import re
from pathlib import Path

SHADERS = Path(__file__).resolve().parents[2] / "shaders" / "vulkan"
RECEIVERS = {
    "terrain_tier1.frag": "terrainDynamicShadow",
    "terrain_overlay_tier1.frag": "terrainDynamicShadow",
    "terrain_decal_tier1.frag": "terrainDynamicShadow",
    "vfx_vegetation.frag": "terrainDynamicShadow",
    "screen_shadow_csm.frag": "moverVisibilityEx",
}


def test_ground_receivers_keep_rt_and_mover_terms():
    for name, mover_term in RECEIVERS.items():
        text = (SHADERS / name).read_text(encoding="utf-8")
        assert "rt_sun_shadow.glsl" in text, name
        applied = len(re.findall(r"rtSunShadowFactor(?:Ex|Ceil)?\(", text))
        assert applied == 1, (name, applied)   # the sun ray is applied once per receiver (a second call doubles the cost and the shadow)
        assert mover_term in text, name


def test_sun_rays_trace_props_movers_and_trees():
    text = (SHADERS / "include" / "rt_sun_shadow.glsl").read_text(encoding="utf-8")
    assert re.search(r"sunPropTlas, gl_RayFlagsTerminateOnFirstHitEXT, (0x0C|RT_SUN_PROP_MASK)", text)   # props: the static snapshot TLAS, never rebuilt per frame
    assert re.search(r"sunMoverTlas, gl_RayFlagsTerminateOnFirstHitEXT, sunMoverMask", text)
    assert re.search(r"sunPropTlas, gl_RayFlagsTerminateOnFirstHitEXT, 0x10", text)   # trees: a dedicated query into the static snapshot
    assert len(re.findall(r"rayQueryInitializeEXT\(", text)) == 5   # sun: props, movers, trees; night lamps: props, movers
    assert "sunMoverMask == 0u" in text   # no mover in the TLAS: the mover ray is skipped


def test_lamp_rays_trace_props_and_movers_only_where_enabled():
    text = (SHADERS / "include" / "rt_sun_shadow.glsl").read_text(encoding="utf-8")
    lamp = text[text.index("float lpa_rtLampVisibility("):]
    lamp = lamp[:lamp.index("\n}\n")]
    assert "sunLampShadows == 0u" in lamp   # option off or daytime: no lamp ray at all
    assert re.search(r"sunPropTlas, gl_RayFlagsTerminateOnFirstHitEXT, (0x0C|RT_SUN_PROP_MASK)", lamp)
    assert re.search(r"sunMoverTlas, gl_RayFlagsTerminateOnFirstHitEXT, sunLampMoverMask", lamp)
    attenuation = (SHADERS.parent / "include" / "light_pool_attenuation.hglsl").read_text(encoding="utf-8")
    assert "lpa_rtLampVisibility(" in attenuation and "!mover" in attenuation   # mech lamps keep their atlas tile, never a lamp ray
    assert "moverShadowFloor(0.4)" in text   # a mover keeps the moon at night like the raster mover shadow
    assert "sunCutoutKeeps(" in text   # alpha-cutout props (fence, windows) run the alpha test


def test_penumbra_ray_set_is_full_and_early_out_spans_it():
    text = (SHADERS / "include" / "rt_sun_shadow.glsl").read_text(encoding="utf-8")
    order = [int(v) for v in re.search(r"kSunRayOrder\[8\] = int\[8\]\(([^)]*)\)", text).group(1).split(",")]
    assert sorted(order) == list(range(8))   # every one of the 8 rays is traced for a penumbra texel, none dropped or doubled
    radii = [math.sqrt((i + 0.5) / 8) for i in order[:4]]   # the four early-out rays decide lit / shadowed
    assert min(radii) < 0.5 and max(radii) > 0.95 and sorted(radii)[2] > 0.7, radii   # inner to outer: no narrowed outer ring
    angles = sorted((2.39996323 * i) % (2 * math.pi) for i in order[:4])   # the Vogel angle of each early-out ray
    gaps = [(angles[(j + 1) % 4] - angles[j]) % (2 * math.pi) for j in range(4)]
    assert max(gaps) < math.radians(120), [math.degrees(g) for g in gaps]   # no wedge of the disk left unsampled: a one-sided early-out truncates penumbrae
    assert len(re.findall(r"for \(int k = 0; k < 8; \+\+k\)", text)) == 1   # the static-prop penumbra loop, 8 rays
    assert len(re.findall(r"k == 3", text)) == 1
    assert "rtSunMoverRayBlocked(g.origin, g.L)" in text   # movers: ONE hard unjittered ray along the true sun direction (owner 11-28: sharp mech shadows)


def test_penumbra_rotation_is_cell_anchored_not_per_pixel():
    text = (SHADERS / "include" / "rt_sun_shadow.glsl").read_text(encoding="utf-8")
    assert "floor(worldPos * 0.5)" in text   # 2 world-unit cells (>= one pixel at play zoom), not the old sub-pixel half-unit cell
    assert "objectAnchored ? 0.0" in text   # mech receivers: no world pattern slides over a moving object
    assert "rtSunShadowFactorCeil(worldPos,N,moverFrame.sun.xyz,!prop,shadow)" in (SHADERS / "screen_shadow_csm.frag").read_text(encoding="utf-8")


def test_trees_and_water_trace_movers():
    cmake = (SHADERS.parents[1] / "GameOS" / "gameos" / "CMakeLists.txt").read_text(encoding="utf-8")
    for name, variants in {"color_prop_tier1.frag": ["color_prop_tier1_rt"], "water_geom.frag": ["water_geom_rt", "water_geom_early_rt"]}.items():
        text = (SHADERS / name).read_text(encoding="utf-8")
        assert "rt_sun_shadow.glsl" in text and "rtMoverSunVisibility(" in text, name   # mechs are RT-only: these receivers must trace them
        for v in variants:
            assert f"MC2_VK_SHADER_DEFINES_{v}_frag" in cmake and v in cmake, v
