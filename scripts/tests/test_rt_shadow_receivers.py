"""Static guard: receivers keep their shadow terms and sun rays trace props, movers and trees.

Lost once in the GL retirement (overlay, decal and vegetation had no RT or mover term) and once in a revert (the mover bit of the sun ray mask).
"""
import math
import ast
import re
from pathlib import Path

SHADERS = Path(__file__).resolve().parents[2] / "shaders" / "vulkan"


def test_shadow_edit_grader_requires_successful_drain():
    # Execute the shipping grader without importing the editor launcher and its
    # host dependencies. This tests behavior, not the spelling of its checks.
    source = SHADERS.parents[1] / "scripts" / "run_editor_smoke.py"
    tree = ast.parse(source.read_text(encoding="utf-8"))
    function = next(node for node in tree.body
                    if isinstance(node, ast.FunctionDef) and node.name == "grade_shadow_edits")
    namespace = {"re": re}
    exec(compile(ast.Module(body=[function], type_ignores=[]), str(source), "exec"), namespace)
    grade = namespace["grade_shadow_edits"]

    def transcript(failed_stage=None):
        lines = []
        for stage in range(6):
            lines.append(f"[EDITOR_CLI v1] event=shadow_edit stage={stage} ok=1 frame={stage + 1}")
            if stage in (3, 5):
                lines.append("[EDITOR_CLI v1] event=shadow_delete recipe=7 tracked_recipe=7 undo_index=1 found=1")
            if stage >= 2:
                lines.append(f"[SHADOW_BAKE] caster event: {'added' if stage % 2 == 0 else 'removed'}")
            lines.append(f"[SHADOW_BAKE] dirty queue drained: drained={int(stage != failed_stage)} sub_tiles=1")
        return "\n".join(lines)

    assert grade(transcript()) == ""
    assert grade(transcript().replace("drained=1", "drained=true")) == ""
    for stage in range(6):
        assert grade(transcript(stage)) == f"shadow edits: stage {stage} did not drain"
        assert grade(transcript(stage).replace("drained=0", "drained=false"))
    assert grade(transcript().replace("drained=1", "drained=10"))
    assert grade(transcript().replace("drained=1 ", ""))

RECEIVERS = {
    "terrain_tier1.frag.slang": "terrainDynamicShadow",
    "terrain_overlay_tier1.frag.slang": "terrainDynamicShadow",
    "terrain_decal_tier1.frag.slang": "terrainDynamicShadow",
    "vfx_vegetation.frag.slang": "terrainDynamicShadow",
    "screen_shadow_csm.frag.slang": "moverVisibilityEx",
}


def test_ground_receivers_keep_rt_and_mover_terms():
    for name, mover_term in RECEIVERS.items():
        text = (SHADERS / name).read_text(encoding="utf-8")
        assert ("receiver_sun_shadow.slang" if name == "terrain_tier1.frag.slang" else "rt_sun_shadow.slang" if name.startswith("screen_shadow") else "rt_sun_shadow.glsl") in text, name
        applied = len(re.findall(r"rtSunShadowFactor(?:Ex|Ceil|CeilEx|CeilMover)?\(", text))
        assert applied == 1, (name, applied)   # the sun ray is applied once per receiver (a second call doubles the cost and the shadow)
        assert mover_term in text, name


def test_sun_rays_trace_props_movers_and_trees():
    text = (SHADERS / "include" / "rt_sun_shadow.glsl").read_text(encoding="utf-8")
    assert re.search(r"sunPropTlas, gl_RayFlagsTerminateOnFirstHitEXT, (0x0C|RT_SUN_PROP_MASK)", text)   # props: the static snapshot TLAS, never rebuilt per frame
    assert re.search(r"sunMoverTlas, gl_RayFlagsTerminateOnFirstHitEXT, mask, origin, 0\.5, dir, kSunMoverRayReach\)", text)   # movers: the small movers-only TLAS, per ray kind
    assert float(re.search(r"const float kSunMoverRayReach = ([0-9.]+);", text).group(1)) >= 2048.0   # a low-sun shadow never ends at the ray's reach
    assert "0x20u : 0u" in text and "rtSunMoverRayBlockedMask(g.origin, g.L, mask)" in text   # live props (0x20) share the mech's ONE hard ray (owner 12-05)
    assert "rtSunLivePropVisibility" not in text   # no 16-ray ring for turrets
    assert "rtSunMoverRayBlockedMask(origin, dir, 0x22u)" in text   # the fog's hard ray sees both
    assert re.search(r"sunPropTlas, gl_RayFlagsTerminateOnFirstHitEXT, 0x10", text)   # trees: a dedicated query into the static snapshot
    assert len(re.findall(r"rayQueryInitializeEXT\(", text)) == 5   # sun: props, movers, trees; night lamps: props, movers
    assert "sunMoversPresent == 0u" in text   # no mover in the TLAS: the mover ray is skipped
    assert "sunMoversPresent & 4u" not in text   # the moon traces the sun's casters: no night mask swap (owner 12-08)
    assert "(sunMoversPresent & 1u) != 0u" in text and "(sunMoversPresent & 2u) != 0u" in text   # each ray kind skips an absent set
    assert "moverShadowFloor(0.4)" in text   # a mover keeps the moon at night like the raster mover shadow
    assert "sunCutoutKeeps(" in text   # alpha-cutout props (fence, windows) run the alpha test



def test_lamp_rays_trace_props_and_movers_only_where_enabled():
    text = (SHADERS / "include" / "rt_sun_shadow.glsl").read_text(encoding="utf-8")
    lamp = text[text.index("float lpa_rtLampVisibility("):]
    lamp = lamp[:lamp.index("\n}\n")]
    assert "sunLampShadows == 0u" in lamp   # option off or daytime: no lamp ray at all
    assert re.search(r"sunPropTlas, gl_RayFlagsTerminateOnFirstHitEXT, (0x0C|RT_SUN_PROP_MASK)", lamp)
    assert re.search(r"sunMoverTlas, gl_RayFlagsTerminateOnFirstHitEXT, sunLampMoverMask", lamp)
    attenuation = (SHADERS.parent / "include" / "light_pool_attenuation.hglsl").read_text(encoding="utf-8")
    assert "lpa_rtLampVisibility(" in attenuation and "!mover" in attenuation   # mech lamps keep their atlas tile, never a lamp ray


def test_penumbra_ray_set_is_full_and_early_out_spans_it():
    text = (SHADERS / "include" / "rt_sun_shadow.glsl").read_text(encoding="utf-8")
    order = [int(v) for v in re.search(r"kSunRayOrder\[16\] = int\[16\]\(([^)]*)\)", text).group(1).split(",")]
    assert sorted(order) == list(range(16))   # every one of the 16 rays is traced for a penumbra pixel, none dropped or doubled
    radii = [math.sqrt((i + 0.5) / 16) for i in order[:4]]   # the four early-out rays decide lit / shadowed
    assert min(radii) < 0.5 and max(radii) > 0.95 and sorted(radii)[2] > 0.7, radii   # inner to outer: no narrowed outer ring
    angles = sorted((2.39996323 * i) % (2 * math.pi) for i in order[:4])   # the Vogel angle of each early-out ray
    gaps = [(angles[(j + 1) % 4] - angles[j]) % (2 * math.pi) for j in range(4)]
    assert max(gaps) < math.radians(120), [math.degrees(g) for g in gaps]   # no wedge of the disk left unsampled: a one-sided early-out truncates penumbrae
    # Only the static-prop ring: 16 rays and the early out. Movers (mechs, live props) are one hard ray, never a ring.
    assert len(re.findall(r"for \(int k = 0; k < kSunRays; \+\+k\)", text)) == 1 and "const int kSunRays = 16;" in text
    assert len(re.findall(r"k == 3", text)) == 1
    assert "? 0x02u : 0u) |" in text   # mechs: ONE hard unjittered ray along the true sun direction (owner 11-28)


def test_surface_penumbra_is_a_fixed_pattern_fog_keeps_cell_rotation():
    # fog-shadow-fix-3: a rotation per 2 wu world cell drew the penumbra as 2 wu blocks (owner: blotchy stair-stepped edges); surfaces take a
    # fixed 16-ray pattern (rot 0.0) and only the fog's far-apart beam samples rotate per cell.
    text = (SHADERS / "include" / "rt_sun_shadow.glsl").read_text(encoding="utf-8")
    assert "floor(worldPos * 0.5)" in text
    assert len(re.findall(r"rtSunRing\(worldPos, N, sun, 0\.0, moverFrame\.sun\.w\)", text)) == 2
    assert len(re.findall(r"rtSunRing\(worldPos, Nf, sun, 0\.0, moverFrame\.sun\.w\)", text)) == 1   # the mover ray off the facet normal
    assert "rtSunCellRotation(lit)" in (SHADERS / "valley_fog.frag.slang").read_text(encoding="utf-8")
    # self-shadow-pop-1 (owner 12-08): the object receiver's mover ray leaves the facet normal Nf and fades over the facet terminator.
    assert "rtSunShadowFactorCeilMover(worldPos,N,Nf,moverWeight,moverFrame.sun.xyz,true,shadow,u.soften.x>0.5)" in (SHADERS / "screen_shadow_csm.frag.slang").read_text(encoding="utf-8")


def test_trees_and_water_trace_movers():
    for name, variants in {"color_prop_tier1.frag.slang": ["color_prop_tier1_rt"], "water_geom.frag.slang": ["water_geom_rt", "water_geom_early_rt"]}.items():
        text = (SHADERS / name).read_text(encoding="utf-8")
        assert ("receiver_sun_shadow.slang" if name.startswith("water") else "rt_sun_shadow.slang") in text and "rtMoverSunVisibility(" in text, name   # mechs are RT-only: these receivers must trace them
        for v in variants:
            wrapper = (SHADERS / f"{v}.frag.slang").read_text(encoding="utf-8")
            assert "#define MC2_RT_SUN_SHADOWS 1" in wrapper
            assert "#define MC2_SUN_TLAS_SET 2" in (wrapper if name.startswith("water") else text)
            assert f'#include "{name}"' in wrapper
            assert ("#define WATER_EARLY_TESTS 1" in wrapper) == ("early" in v)
