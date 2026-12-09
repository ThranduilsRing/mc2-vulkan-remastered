"""Mission-start hitch guard: pipelines the first drawn frames used to compile must be built by the load prewarm.

Frame 2-5 after mission start used to create rt_terrain_sun_bake.comp, water_fft.comp, water_wave_packets.comp, light_lists.comp
(and, at the first smoke or weapon fire, the plain vfx_particle graphics pipelines) inside the draw phase. Each was moved into a
prewarm entry point; this contract fails if one of those entry points stops building its pipeline, or the prewarm call is dropped.
"""
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[2] / "GameOS" / "gameos"


def src(name: str) -> str:
    return (ROOT / name).read_text(encoding="utf-8", errors="replace")


def body(text: str, signature: str) -> str:
    """Text from the function signature to the next top-level closing brace."""
    start = text.index(signature)
    end = text.index("\n}\n", start)
    return text[start:end]


def test_terrain_prewarm_builds_sun_bake_and_light_lists():
    fn = body(src("vulkan_terrain_island_run.cpp"), 'extern "C" int mc2_vk_terrain_island_prewarm')
    assert "prewarmTerrainSun()" in fn
    assert "lightLists.prewarm(" in fn


def test_sun_bake_prewarm_creates_pipeline_and_every_slot_set():
    text = src("vk_rt_scene.cpp")
    helper = body(text, "static bool ensureSunBakeSlot(")
    assert "rt_terrain_sun_bake.comp.spv" in helper and "slot.set.create(" in helper
    warm = body(text, "bool prewarmTerrainSun()")
    assert re.search(r"for \(auto& slot : bake\.slots\)", warm) and "ensureSunBakeSlot" in warm
    # The draw path shares the helper, so the prewarmed objects are the ones it finds.
    assert "ensureSunBakeSlot(*ctx, bake, slot)" in body(text, "void bakeTerrainSun(")


def test_water_prewarm_builds_fft_and_wave_packets():
    fn = body(src("vulkan_water_island_run.cpp"), 'extern "C" int mc2_vk_water_island_prewarm')
    assert "ensure_shore_fft(s)" in fn
    assert "prepare_wave_packets(" in fn
    assert "ensure_shore_fft(s)" in body(src("vulkan_water_island_images.cpp"), "bool prepare_shore_fft(")


def test_light_lists_prewarm_matches_stage_pipeline():
    text = src("vk_light_lists.h")
    assert text.count("shaders/vulkan/light_lists.comp.spv") == 2   # stage() and prewarm() build the same pipeline
    assert "bool prewarm(VulkanContext& ctx)" in text


def test_vfx_plain_pipes_built_at_load_on_every_device():
    text = src("vulkan_vfx_island.cpp")
    assert "if (!s->indexed && !ensure_plain_pipes(s))" not in text
    assert re.search(r"if \(!ensure_plain_pipes\(s\)\)", text)
