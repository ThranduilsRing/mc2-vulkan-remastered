<!-- doc-status: current | reviewed:2027-01-01 -->
# Technique: shadows

## What it draws
Baked and live shadow maps (terrain march, PCSS, resolve, BC4), dynamic and local casters, mech skin casters, RT sun bake and mover acceleration structures, and the screen-space resolve and soften (GameOS/gameos/vulkan_shadow_bake.cpp:1002-1827; GameOS/gameos/vulkan_shadow_island_live.cpp:862-1128; GameOS/gameos/vulkan_post_screenfx_native.cpp:922-940).

## Why this way
- 3 ms target at 4096x2160 (docs/perf/gpu-budget-3ms.json:3-4); the budget gives shadows 0.10 ms (:15), and ShadowResolve measured 0.47 in the source line (:8).
- Bakes are cached and marked dirty (Shadow.BakeDirty, GameOS/gameos/vulkan_shadow_bake.cpp:1407).
- Fixed sun and view from above: NOT CHECKED for this group.

## Passes
Order: bake and live passes at load and per frame: NOT CHECKED; the screen resolve is called from GameOS/gameos/gos_postprocess.cpp:452.
Names as in [INDEX.md](INDEX.md): VKIsl.Shadow.Bake, VKIsl.Shadow.BakeDirty, VKIsl.Shadow.BakeObjectMap, VKIsl.Shadow.Dyn, VKIsl.Shadow.LocalBake, VKIsl.Shadow.LocalLive, VKIsl.Shadow.Skin, RT.TerrainSun.Bake, VKIsl.RT.MoverBLAS, VKIsl.RT.MoverTLAS, VKIsl.Post.ShadowResolve, VKIsl.Post.ShadowSoften.

## Files
C++ (lines): GameOS/gameos/vulkan_shadow_bake.cpp (1884), GameOS/gameos/vulkan_shadow_island_live.cpp (1564), GameOS/gameos/vulkan_shadow_mech_casters.cpp (414), GameOS/gameos/vk_rt_scene.cpp (2856), GameOS/gameos/vulkan_post_screenfx_native.cpp (1159).
Shaders under shaders/vulkan, .slang (lines): shadow_bake_terrain_march.comp (63), shadow_bake_pcss.comp (117), shadow_bake_resolve.comp (102), shadow_bake_bc4.comp (50), shadow_prop.vert (97), shadow_prop_alpha.frag (54), shadow_terrain_static.vert (33), shadow_mech.vert (65), rt_terrain_sun_bake.comp (123), screen_shadow_csm.frag (127), screen_shadow_rt.frag (2), screen_shadow_soften.frag (118).

## What it reads and writes
NOT CHECKED: the images and buffers of the shadow maps were not read.

## Switches and options
MC2_SHADOW_ENABLE (GameOS/gameos/vulkan_shadow_bake.cpp:293, vulkan_shadow_island_live.cpp:774, vulkan_post_screenfx_native.cpp:788), MC2_VK_POST_SCREENFX_SHADOW (vulkan_post_screenfx_native.cpp:769), MC2_SHADOW_MECH_SOFT (:845).

## Budget and last measured ms
Budget from docs/perf/gpu-budget-3ms.json:11-19 (decided 2026-12-17, :7). Last measured: the source line names ShadowResolve 0.47 ms (docs/perf/gpu-budget-3ms.json:8). Newest dated pass measurement in docs/perf: docs/perf/2026-11-02-census-v3.md (2026-11-02), per-group split NOT CHECKED.

## Truth and error
none yet

## Known faults
NOT CHECKED: docs/known_issues.md and the lane reports were not searched for shadows.

## Where to start reading
1. GameOS/gameos/vulkan_shadow_bake.cpp:1002 (Shadow.Bake)
2. GameOS/gameos/vulkan_shadow_island_live.cpp:862 (Shadow.Dyn)
3. GameOS/gameos/vulkan_post_screenfx_native.cpp:922 (screen resolve)
