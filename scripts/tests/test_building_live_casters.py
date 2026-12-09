"""A static building is a caster in the live shadow map, like an animated one (owner 2026-12-04: "it's like only animated
buildings self shadow?"). The registry feed skips Building recipes, so the buildings come from the caster set; they stay
out of the RT mover TLAS and out of the night map.

fog-shadow-fix-3 (owner: "those should be ray traced? so there shouldn't be any pixelation?"): with the ray-traced sun, a
caster the rays can see stays out of the raster map (its texels drew stair-steps under the exact ray edge), and a caster
they cannot see stays in it, so none goes unshadowed. The terrain sun cache answers only where its texel is no wider
than the MC2_VK_SUN_CACHE_PX tunable of screen pixels, and only where a dilated 4x4 neighbourhood agrees (reduced to one cell word)."""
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
    # Owner 12-09 ("relax to 2 to 4 pixels"): the footprint limit is a tunable (the bake's header word 6, MC2_VK_SUN_CACHE_PX, default
    # 3 px: coarsest with no visible change vs 1 px, 12-09 captures), no longer the fixed 1 px of 12-04. At most 4: past it the agreement test would certify wrong answers for texels spanning
    # many pixels (a thin caster between lit samples, a sunlit gap between dark ones).
    cache = _code("shaders/vulkan/include/rt_terrain_sun_cache.glsl")
    assert "kTerrainSunCacheMaxTexelPx" not in cache
    body = cache.split("float terrainSunVisibility", 1)[1]
    assert "if (rtSunPixelWorld <= 0.0 || kTerrainSunTexelWorld > uintBitsToFloat(terrainSun[6]) * rtSunPixelWorld) return -1.0;" in body
    assert "const uint kTerrainSunHeader = 7u;" in cache
    # The footprint gate comes before the sun-key compare, every cache read and the cell word.
    assert body.index("uintBitsToFloat(terrainSun[6])") < body.index("floatBitsToUint(sun)") < body.index("terrainSunCellBase")
    scene = _code("GameOS/gameos/vk_rt_scene.cpp")
    assert "constexpr uint32_t kSunChunkQuads = 20, kSunChunkSamples = 1025, kSunHeaderWords = 7;" in scene
    assert "std::bit_cast<uint32_t>(sunCachePx)" in scene
    assert 'std::clamp(mc2::gate::get<"MC2_VK_SUN_CACHE_PX">(), 0.5f, 8.0f)' in scene
    row = re.search(r'P\("MC2_VK_SUN_CACHE_PX", Float, ([0-9.]+),.*clampRange\(([0-9.]+), ([0-9.]+)\)', (ROOT / "Gates/gate_rows_4.inc").read_text())
    assert row and 1.0 <= float(row.group(1)) <= 4.0 and float(row.group(3)) <= 8.0


KCELLS = 1024
H_BASE, H_STEP = -1024.0, 0.125


def _cell_word(lit, hmin, hmax):
    # Mirror of terrainSunCellWord (rt_terrain_sun_cache.glsl).
    if math.isnan(hmin) or math.isnan(hmax):
        return 0   # GLSL: floor(NaN) is NaN and the range comparison is false
    lo = math.floor((hmin - H_BASE) / H_STEP)
    hi = math.ceil((hmax - H_BASE) / H_STEP)
    if not (lo >= 0 and hi <= 32767):
        return 0
    return 1 | (2 if lit else 0) | (lo << 2) | (hi << 17)


def _unpack(word):
    return word & 1, (word >> 1) & 1, ((word >> 2) & 0x7FFF) * H_STEP + H_BASE, (word >> 17) * H_STEP + H_BASE


def test_cell_word_round_trips_and_only_widens_the_height_range():
    cache = _code("shaders/vulkan/include/rt_terrain_sun_cache.glsl")
    for line in ("const float kTerrainSunCellHeightBase = -1024.0;", "const float kTerrainSunCellHeightStep = 0.125;",
                 "float lo = floor((heightMin - kTerrainSunCellHeightBase) / kTerrainSunCellHeightStep);",
                 "float hi = ceil((heightMax - kTerrainSunCellHeightBase) / kTerrainSunCellHeightStep);",
                 "if (!(lo >= 0.0 && hi <= 32767.0)) return 0u;",
                 "return 1u | (lit ? 2u : 0u) | (uint(lo) << 2) | (uint(hi) << 17);",
                 "float heightMin = float((cell >> 2) & 0x7FFFu) * kTerrainSunCellHeightStep + kTerrainSunCellHeightBase;",
                 "float heightMax = float(cell >> 17) * kTerrainSunCellHeightStep + kTerrainSunCellHeightBase;"):
        assert line in cache, line
    for lit in (True, False):
        for hmin, hmax in ((0.0, 0.0), (12.3, 14.9), (-1024.0, 3071.8), (500.01, 500.01)):
            ok, got_lit, lo, hi = _unpack(_cell_word(lit, hmin, hmax))
            assert ok == 1 and bool(got_lit) == lit
            assert lo <= hmin and hi >= hmax and hmin - lo < H_STEP and hi - hmax < H_STEP   # conservative, within one step
    # Heights outside the representable range (and NaN) are never cached: word 0 traces.
    for hmin, hmax in ((-1024.2, 0.0), (0.0, 3072.5), (float("nan"), 1.0)):
        assert _cell_word(True, hmin, hmax) == 0
    assert _cell_word(False, 1.0, 2.0) & 1 == 1   # a shadowed cell is still a cache answer: bit 0 is "cached", bit 1 is "lit"


def test_cell_word_is_one_load_and_reproduces_the_edge_agreement_test():
    cache = _code("shaders/vulkan/include/rt_terrain_sun_cache.glsl")
    body = cache.split("float terrainSunVisibility", 1)[1]
    assert body.count("terrainSun[") == 9   # seven header words, the chunk ready flag and exactly ONE cell word (no per-sample reads)
    assert "uint cell = terrainSun[terrainSunCellBase(side * side, chunk) + ij.x + ij.y * kTerrainSunIntervals];" in body
    assert "if ((cell & 1u) == 0u) return -1.0;" in body
    assert "for (uint y" not in body   # no per-sample loop at the receiver
    bake = _code("shaders/vulkan/rt_terrain_sun_bake.comp")
    # The bake's reduction is the former receiver test: the 4x4 samples around the cell (ij-1 .. ij+2), all lit or all shadowed, the same
    # 0.999 / 0.001 thresholds, chunk-border cells traced.
    for line in ("for (uint y = ij.y - 1u; y <= ij.y + 2u; ++y)", "for (uint x = ij.x - 1u; x <= ij.x + 2u; ++x)",
                 "lit = lit && v.x > 0.999;", "dark = dark && v.x < 0.001;",
                 "if (all(greaterThan(ij, uvec2(0u))) && all(lessThan(ij, uvec2(kTerrainSunIntervals - 1u)))) {",
                 "if (lit || dark) word = terrainSunCellWord(lit, heightMin, heightMax);",
                 "if (x >= ij.x && x <= ij.x + 1u && y >= ij.y && y <= ij.y + 1u) {"):
        assert line in bake, line
    # Cell pass runs once per finished chunk, after its last sample strip and before the ready flag.
    scene = _code("GameOS/gameos/vk_rt_scene.cpp")
    run = scene.split("vkCmdDispatch(cb, kSunChunkGroups, groups, 1);", 1)[1]
    assert run.index("cells.pass = 1;") < run.index("vkCmdDispatch(cb, kSunCellGroups, kSunCellGroups, 1);") < run.index("const uint32_t ready = 1;")
    assert "static_assert(sizeof(SunChunkPush) == 48);" in scene
    assert "uint pass;" in bake


def test_bake_order_follows_the_camera_between_chunks():
    scene = _code("GameOS/gameos/vk_rt_scene.cpp")
    assert "static void sortSunOrder(" in scene
    body = scene.split("void bakeTerrainSun(", 1)[1]
    # Re-sorted only when no chunk is part-way through its strips and the camera chunk changed; the ready flags decide what bakes next.
    assert "if (!bake.firstGroup) {" in body and "sortSunOrder(bake, feed, side);" in body
    assert body.index("sortSunOrder(bake, feed, side);") < body.index("bake.ready[bake.order[bake.next]]")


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


def test_every_cache_receiver_reports_its_pixel_footprint():
    for rel in ("shaders/vulkan/terrain_tier1.frag", "shaders/vulkan/terrain_decal_tier1.frag",
                "shaders/vulkan/terrain_overlay_tier1.frag", "shaders/vulkan/vfx_vegetation.frag",
                "shaders/vulkan/water_geom.frag"):
        # The Jacobian's smallest singular value of continuous world.xy derivatives (never a fract()ed chunk coordinate).
        assert re.search(r"rtSunPixelWorld = rtSunFinestPixelWorld\((dFdx\((v_)?[Ww]orldPos\.xy\)|cdWpDx|shoreDx)", _code(rel)), rel
