"""PERF-32 census: pins the per-file count of pipeline creation sites so a new inline creation site cannot appear unseen (update the table, and the PERF-32 island plan, when a site is added or moved)."""
import pathlib
import re
import unittest

SRC = pathlib.Path(__file__).resolve().parents[2] / "GameOS" / "gameos"
INFRA = re.compile(r"infra::(?:graphics|compute)\s*\(")
RAW = re.compile(r"vkCreate(?:Graphics|Compute)Pipelines")

INFRA_SITES = {
    "engine_present_vk.cpp": 7, "vk_compute_pipeline.cpp": 1, "vk_depth_caster_pipeline.cpp": 1,
    "vk_rt_scene.cpp": 1, "vk_rt_selftest.cpp": 1, "vulkan_color_prop_island.cpp": 5,
    "vulkan_impact_decals.cpp": 1, "vulkan_legacy_shape_island.cpp": 1, "vulkan_mech_island.cpp": 7,
    "vulkan_motion_vectors.cpp": 1, "vulkan_post_fog_native.cpp": 3, "vulkan_post_hzb_native.cpp": 2,
    "vulkan_post_screenfx_native.cpp": 1, "vulkan_sky_island.cpp": 1, "vulkan_spatial_aa.cpp": 2,
    "vulkan_terrain_cache.cpp": 1, "vulkan_terrain_island_island.cpp": 1,
    "vulkan_terrain_island_overlay.cpp": 1, "vulkan_vfx_island.cpp": 3,
    "vulkan_water_island_images.cpp": 3, "vulkan_water_island_init.cpp": 2,
    "vulkan_water_reflect_bake.cpp": 1, "vulkan_water_wave_field.cpp": 1,
}
RAW_SITES = {
    "vk_compute_pipeline.cpp": 1, "vk_pipeline_warm.cpp": 2, "vk_render_infra.cpp": 5,
    "vulkan_color_prop_island.cpp": 2, "vulkan_post_fog_native.cpp": 1, "vulkan_post_hzb_native.cpp": 1,
    "vulkan_post_screenfx_native.cpp": 1, "vulkan_shadow_island_live.cpp": 1,
    "vulkan_terrain_island_island.cpp": 4, "vulkan_water_island_init.cpp": 1,
}


def census(pattern):
    out = {}
    for path in sorted(SRC.glob("*.cpp")):
        n = len(pattern.findall(path.read_text(encoding="utf-8", errors="replace")))
        if n:
            out[path.name] = n
    return out


class PipelineSiteCensus(unittest.TestCase):
    def check(self, pattern, pinned, what):
        have = census(pattern)
        self.assertEqual(have, pinned, "PERF-32: %s creation-site census drifted; update the pinned table (and the island plan) in scripts/tests/test_pipeline_site_census.py" % what)

    def test_infra_sites(self):
        self.check(INFRA, INFRA_SITES, "infra::graphics/compute")

    def test_raw_sites(self):
        self.check(RAW, RAW_SITES, "vkCreate*Pipelines")


if __name__ == "__main__":
    unittest.main()
