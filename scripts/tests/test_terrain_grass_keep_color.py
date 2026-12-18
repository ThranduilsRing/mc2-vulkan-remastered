"""TERRAIN-30 slice 1: grass keeps its detail texture's own colour behind spec constant 39 (MC2_TERRAIN_GRASS_KEEP_COLOR).
Static checks: ships OFF, the OFF path is today's turf line unchanged, and the live and cache-bake pipelines read the same gate
(a cached ground that disagreed with the live near field would show a seam at the cache edge)."""
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GATES = ROOT / "Gates/gate_table.json"
FRAG = ROOT / "shaders/vulkan/terrain_tier1_baked.frag.slang"
LIVE = ROOT / "GameOS/gameos/vulkan_terrain_island_island.cpp"
BAKE = ROOT / "GameOS/gameos/vulkan_terrain_cache.cpp"
INTERNAL = ROOT / "GameOS/gameos/vulkan_terrain_island_internal.h"

TODAY = "baseColor *= lerp(float3(1.0), clamp(turf / max(mean.rgb, float3(0.01)), 0.35, 1.65), grass);"


def _code(path):
    return "\n".join(line.split("//", 1)[0] for line in path.read_text(encoding="utf-8").splitlines())


def test_gate_defaults_off():
    rows = json.loads(GATES.read_text(encoding="utf-8"))["gates"]
    assert next(r for r in rows if r["name"] == "MC2_TERRAIN_GRASS_KEEP_COLOR")["default"] == 0


def test_off_path_is_todays_turf_line():
    code = _code(FRAG)
    assert re.search(r"\[\[vk::constant_id\(39\)\]\]\s*const int kGrassKeepColorMilli = 0;", code)
    branch = code.find("if (kGrassKeepColorMilli > 0)")
    other = code.find("} else {", branch)
    assert 0 <= branch < other < code.find(TODAY, other), "the keep == 0 branch must be the unchanged turf line"


def test_live_and_bake_pipelines_share_the_gate():
    assert re.search(r'gate::get<"MC2_TERRAIN_GRASS_KEEP_COLOR">\(\).*?add\(39,\s*keep\)', _code(LIVE), re.S)
    bake = _code(BAKE)
    assert 'gate::get<"MC2_TERRAIN_GRASS_KEEP_COLOR">()' in bake and re.search(r"\{39,", bake)


def test_spec_array_has_room():
    m = re.search(r"std::array<VkSpecializationMapEntry,\s*(\d+)>\s*entries", _code(INTERNAL))
    assert m and int(m.group(1)) >= 25   # 23 ids at most before this one
