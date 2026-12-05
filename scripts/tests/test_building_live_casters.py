"""A static building is a caster in the live shadow map, like an animated one (owner 2026-12-04: "it's like only animated
buildings self shadow?"). The registry feed skips Building recipes, so the buildings come from the caster set; they stay
out of the RT mover TLAS and out of the night map."""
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
    assert re.search(r"if \(nightShadowFade\(\)<0\.5f\) for \(const auto& prop:buildings\) select\(prop\)", state)
    live = _code("GameOS/gameos/vulkan_shadow_island_live.cpp")
    assert "selected.data(),s->mover.rigidCount()" in live


def test_sun_cache_only_answers_for_cells_whose_corners_agree():
    cache = _code("shaders/vulkan/include/rt_terrain_sun_cache.glsl")
    body = cache.split("float terrainSunVisibility", 1)[1]
    assert re.search(r"if \(!\(all\(greaterThan\(corners, vec4\(0\.999\)\)\) \|\| all\(lessThan\(corners, vec4\(0\.001\)\)\)\)\) return -1\.0;", body)
