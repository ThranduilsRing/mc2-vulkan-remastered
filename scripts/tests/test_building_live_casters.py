"""A static building is a caster in the live shadow map, like an animated one (owner 2026-12-04: "it's like only animated
buildings self shadow?"). The registry feed skips Building recipes, so the buildings come from the caster set; they stay
out of the RT mover TLAS and out of the night map.

fog-shadow-fix-3 (owner: "those should be ray traced? so there shouldn't be any pixelation?"): with the ray-traced sun, a
caster the rays can see stays out of the raster map (its texels drew stair-steps under the exact ray edge), and a caster
they cannot see stays in it, so none goes unshadowed. The terrain sun cache answers only where its texel is no wider
than kTerrainSunCacheMaxTexelPx screen pixels, and only where a dilated 4x4 neighbourhood agrees."""
import math
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def _code(rel):
    text = (ROOT / rel).read_text(encoding="utf-8")
    return "\n".join(line.split("//", 1)[0] for line in text.splitlines())


def test_buildings_feed_the_live_map():
    passes = _code("mclib/vk_scene_renderer_passes.cpp")
    assert "appendBuildingLeaves(buildingLeaves)" in passes
    assert re.search(r"mc2_vk_shadow_island_run_movers\([^;]*buildingLeaves\.data\(\)", passes)
    caster_set = _code("GameOS/gameos/static_caster_set.cpp")
    body = caster_set.split("StaticCasterSet::appendBuildingLeaves", 1)[1].split("StaticCasterSet::resolve", 1)[0]
    assert "CasterKind::Building" in body and "CasterKind::Gate" in body


def test_buildings_never_reach_the_rt_mover_tlas_or_the_night_map():
    state = _code("GameOS/gameos/vulkan_mover_shadow.cpp")
    # RT: buildings are traced from the static snapshot, so only the non-RT day map draws them.
    assert re.search(r"if \(!rayTraced && nightShadowFade\(\)<0\.5f\) for \(const auto& prop:buildings\) select\(prop\)", state)
    live = _code("GameOS/gameos/vulkan_shadow_island_live.cpp")
    assert "selected.data(),s->mover.rigidCount()" in live


def test_rt_raster_map_keeps_only_the_casters_no_tlas_places():
    state = _code("GameOS/gameos/vulkan_mover_shadow.cpp")
    prepare = state.split("bool MoverShadowState::prepare", 1)[1].split("void reportDescWrites", 1)[0]
    # Each selected prop goes to the raster map unless the movers TLAS places it.
    assert re.search(r"if \(!rayTraced \|\| !mc2vk::rt::scene::liveLeafTraced\(props_\[i\]\.typeID,props_\[i\]\.flags\)\)", prepare)
    # Mechs stay in the fit while any in-view run is missing from the TLAS.
    assert "if (mechsRaster_ || !rayTraced) rasterSpheres_.insert" in prepare
    assert "frame_.flags[0]=rasterSpheres_.empty()?0:1;" in prepare
    # The map fits the raster set; on RT its region is the camera-altitude one (no growth to far casters).
    assert "fitMoverWindow(rasterSpheres_," in prepare
    assert "rayTraced ? std::span<const MoverSphere>() : std::span<const MoverSphere>(rasterSpheres_)" in prepare
    live = _code("GameOS/gameos/vulkan_shadow_island_live.cpp")
    assert "stage_instances(s,rasterCasters.data()," in live
    assert "s->mover.setMechsRaster(mechsRaster);" in live


def test_rt_prop_faces_turned_from_the_sun_self_shadow():
    # Off the raster map, a building or turret face turned from the sun must still read in shade (fix-2's self-shadow win): the
    # sun rays skip back faces, and the vertex-baked prop light would leave it sunlit.
    csm = _code("shaders/vulkan/screen_shadow_csm.frag")
    rt = csm.split("float treeWeight", 1)[1].split("#endif", 1)[0]
    assert "if (prop && dot(N, moverFrame.sun.xyz) <= 0.0) shadow = min(shadow, sunShadowFloor(0.4));" in rt
    assert rt.index("rtSunShadowFactorCeilMover(") < rt.index("if (prop && dot(N, moverFrame.sun.xyz) <= 0.0)")


def test_live_only_types_get_a_blas_for_the_movers_tlas():
    scene = _code("GameOS/gameos/vk_rt_scene.cpp")
    record = scene.split("void recordMovers(", 1)[1]
    assert "liveTypeWanted(p.flags, hasBlas, s.liveAsked[p.typeId] != 0)" in record
    assert "s.liveTypesWanted.push_back(p.typeId);" in record
    update = scene.split("static void updatePropsNow(", 1)[1].split("void updateProps(", 1)[0]
    assert "(gen == s.propGen || gen == s.propGenFailed) && s.liveTypesWanted.empty()" in update
    assert re.search(r"for \(uint32_t ty : s\.liveTypesWanted\)\s+if \(ty < feed\.typeCount && !s\.propTried\[ty\]", update)
    header = _code("GameOS/gameos/vk_rt_scene.h")
    assert "bool liveLeafTraced(uint32_t typeId, uint32_t instanceFlags);" in header


def test_sun_cache_answers_only_at_or_under_x_pixels_per_texel():
    cache = _code("shaders/vulkan/include/rt_terrain_sun_cache.glsl")
    m = re.search(r"const float kTerrainSunCacheMaxTexelPx = ([0-9.]+);", cache)
    # At most 1: an agreement test may never pick the cache for a magnified texel (one spanning more than a pixel). Agreeing samples
    # can certify the wrong answer either way (a thin caster between lit samples, a sunlit gap between dark ones), so every magnified
    # cell is traced (adversarial review 12-04).
    assert m and 0.0 < float(m.group(1)) <= 1.0
    body = cache.split("float terrainSunVisibility", 1)[1]
    assert "if (rtSunPixelWorld <= 0.0 || kTerrainSunTexelWorld > kTerrainSunCacheMaxTexelPx * rtSunPixelWorld) return -1.0;" in body
    # The footprint gate comes before every cache read and the agreement test.
    assert body.index("kTerrainSunCacheMaxTexelPx * rtSunPixelWorld") < body.index("terrainSun.length()") < body.index("lit || dark")


def _sigma_min(dx, dy):
    # Mirror of rtSunFinestPixelWorld (rt_terrain_sun_cache.glsl).
    t = dx[0] ** 2 + dx[1] ** 2 + dy[0] ** 2 + dy[1] ** 2
    d = abs(dx[0] * dy[1] - dx[1] * dy[0])
    s_max = math.sqrt(0.5 * (t + math.sqrt(max(t * t - 4.0 * d * d, 0.0))))
    s_min = d / s_max if s_max > 0.0 else 0.0
    return 0.0 if (math.isnan(s_min) or math.isinf(s_min)) else s_min


def test_footprint_is_the_most_magnified_direction_at_any_azimuth():
    cache = _code("shaders/vulkan/include/rt_terrain_sun_cache.glsl")
    fn = cache.split("float rtSunFinestPixelWorld(vec2 dx, vec2 dy)", 1)[1].split("\n}", 1)[0]
    for line in ("float t = dot(dx, dx) + dot(dy, dy);", "float d = abs(dx.x * dy.y - dx.y * dy.x);",
                 "float sMax = sqrt(0.5 * (t + sqrt(max(t * t - 4.0 * d * d, 0.0))));", "float sMin = sMax > 0.0 ? d / sMax : 0.0;",
                 "return (isnan(sMin) || isinf(sMin)) ? 0.0 : sMin;"):
        assert line in fn, line
    # A 10 degree elevation view: 1 wu/px across the view, 1/sin(10) = 5.76 wu/px along it, at 360 azimuths and a 30 degree screen
    # skew. The most magnified direction is always the 1 wu/px one; per-axis min(|dx|, |dy|) overstates it once the view turns.
    worst_axis = 1.0
    for az in range(0, 360, 5):
        a = math.radians(az)
        across, along = (math.cos(a), math.sin(a)), (-math.sin(a), math.cos(a))
        stretch = 1.0 / math.sin(math.radians(10.0))
        for skew in (0.0, math.radians(30.0)):
            # Screen x and y mix the two ground directions (a rolled / skewed footprint).
            dx = tuple(math.cos(skew) * across[i] + math.sin(skew) * stretch * along[i] for i in range(2))
            dy = tuple(-math.sin(skew) * across[i] + math.cos(skew) * stretch * along[i] for i in range(2))
            assert abs(_sigma_min(dx, dy) - 1.0) < 1e-6, (az, skew)
            worst_axis = max(worst_axis, min(math.hypot(*dx), math.hypot(*dy)))
    assert worst_axis > 1.5   # the old per-axis metric would read the cache on texels up to 1.5x+ wider than X pixels
    # Degenerate (edge-on ground) and non-finite footprints trace.
    assert _sigma_min((1.0, 0.0), (2.0, 0.0)) == 0.0
    assert _sigma_min((0.0, 0.0), (0.0, 0.0)) == 0.0


def test_sun_cache_only_answers_where_a_dilated_4x4_agrees():
    cache = _code("shaders/vulkan/include/rt_terrain_sun_cache.glsl")
    body = cache.split("float terrainSunVisibility", 1)[1]
    assert "for (uint y = ij.y - 1u; y <= ij.y + 2u; ++y)" in body
    assert "for (uint x = ij.x - 1u; x <= ij.x + 2u; ++x)" in body
    assert "if (!(lit || dark)) return -1.0;" in body
    # Border cells have no neighbours in the chunk: traced.
    assert "if (any(equal(ij, uvec2(0u))) || any(equal(ij, uvec2(kTerrainSunIntervals - 1u)))) return -1.0;" in body


def test_every_cache_receiver_reports_its_pixel_footprint():
    for rel in ("shaders/vulkan/terrain_tier1.frag", "shaders/vulkan/terrain_decal_tier1.frag",
                "shaders/vulkan/terrain_overlay_tier1.frag", "shaders/vulkan/vfx_vegetation.frag",
                "shaders/vulkan/water_geom.frag"):
        # The Jacobian's smallest singular value of continuous world.xy derivatives (never a fract()ed chunk coordinate).
        assert re.search(r"rtSunPixelWorld = rtSunFinestPixelWorld\((dFdx\((v_)?[Ww]orldPos\.xy\)|cdWpDx|shoreDx)", _code(rel)), rel
