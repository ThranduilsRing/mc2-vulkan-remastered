"""Source contract: the RT terrain-sun visibility buffer is allocated by the terrain load prewarm and reused in place by the first bake.

Allocating it in the first drawn frame cost ~8 ms. The mover sun is unknown at load, so the prewarmed buffer is unkeyed and a buffer no dispatch has touched
(batch == 0) is reset in place instead of being retired and recreated.
"""
from pathlib import Path

GAMEOS = Path(__file__).resolve().parents[2] / "GameOS" / "gameos"


def test_terrain_prewarm_allocates_sun_visibility():
    run = (GAMEOS / "vulkan_terrain_island_run.cpp").read_text(encoding="utf-8")
    assert "prewarmTerrainSunVisibility(feed, s->visualHeightReady)" in run
    hdr = (GAMEOS / "vk_rt_scene.h").read_text(encoding="utf-8")
    assert "void prewarmTerrainSunVisibility(" in hdr


def test_untouched_buffer_is_reset_in_place():
    text = (GAMEOS / "vk_rt_scene.cpp").read_text(encoding="utf-8")
    body = text.split("static bool ensureSunVisibility(", 1)[1].split("mc2_hitch2::Scope hitchAlloc", 1)[0]
    assert "bake.batch == 0" in body
    assert "bake.ready.assign(count, 0)" in body
