"""A static building is a caster in the live shadow map, like an animated one (owner 2026-12-04: "it's like only animated
buildings self shadow?"). The registry feed skips Building recipes, so the buildings come from the caster set; they stay
out of the RT mover TLAS and out of the night map.

fog-shadow-fix-3 (owner: "those should be ray traced? so there shouldn't be any pixelation?"): with the ray-traced sun, a
caster the rays can see stays out of the raster map (its texels drew stair-steps under the exact ray edge), and a caster
they cannot see stays in it, so none goes unshadowed. The terrain sun cache answers only where its texel is no wider
than kTerrainSunCacheMaxTexelPx screen pixels, and only where a dilated 4x4 neighbourhood agrees."""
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
    assert m and 0.0 < float(m.group(1)) <= 8.0
    body = cache.split("float terrainSunVisibility", 1)[1]
    assert "if (rtSunPixelWorld <= 0.0 || kTerrainSunTexelWorld > kTerrainSunCacheMaxTexelPx * rtSunPixelWorld) return -1.0;" in body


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
        assert re.search(r"rtSunPixelWorld\s*=", _code(rel)), rel
