<!-- doc-status: current | reviewed:2027-01-01 -->
# Technique: terrain

## What it draws
The ground: patch and skirt draws, the optional depth prepass, stones, the late ground colour, and overlay and decal quads, plus the scene clear that starts the shared colour, normal and depth images (GameOS/gameos/vulkan_terrain_island_run.cpp:790-865,1858; GameOS/gameos/vulkan_terrain_island_overlay.cpp:522).

## Why this way
- 3 ms target at 4096x2160 for the whole frame (docs/perf/gpu-budget-3ms.json:3-4); terrain holds the largest share (:11).
- The colour can wait behind a depth-only pass (MC2_GROUND_LAST, GameOS/gameos/vulkan_terrain_island_run.cpp:741,799).
- Fixed sun and view from above: NOT CHECKED for this group.

## Passes
Order: the terrain run is called first (GameOS/gameos/gos_terrain_lod_chunk_draw.cpp:67); inside it, source-line order of vulkan_terrain_island_run.cpp, nesting NOT CHECKED.
Names as in [INDEX.md](INDEX.md): VKIsl.SceneClear, VKIsl.Terrain.CullCompute, VKIsl.LightLists, VKIsl.Terrain.CacheBake, VKIsl.Terrain.DepthPrepass, VKIsl.Terrain, VKIsl.Terrain.Refl, VKIsl.Terrain.Patches, VKIsl.Terrain.Refl.Patches, VKIsl.Terrain.Skirts, VKIsl.Terrain.Stones, VKIsl.Terrain.Late, VKIsl.Terrain.Overlay.

## Files
C++ (lines): GameOS/gameos/vulkan_terrain_island_run.cpp (1968), GameOS/gameos/vulkan_terrain_island_overlay.cpp (662), GameOS/gameos/vulkan_terrain_stones_pass.inl (436), GameOS/gameos/vulkan_terrain_cache.cpp (452), GameOS/gameos/vk_native_producers.cpp (496).
Shaders under shaders/vulkan, .slang (lines): terrain_stones.vert (77), terrain_stones.frag (163), terrain_stones_rt.frag (5), terrain_overlay_tier1.vert (1), terrain_overlay_tier1.frag (120), terrain_decal_tier1.vert (1), terrain_decal_tier1.frag (65), terrain_cache_bake.vert (49), terrain_lighting.comp (142).

## What it reads and writes
Shared scene colour 0, normal and object id are named at GameOS/gameos/vulkan_terrain_island_run.cpp:254-255,1081; per-pass reads and writes: NOT CHECKED.

## Switches and options
See the switch column of INDEX.md for each pass. Also read in the run file, effect NOT CHECKED: MC2_TERRAIN_CLIFF_DISPLACE (:2), MC2_TERRAIN_LEAN (:25), MC2_TERRAIN_TAP_CULL (:510), MC2_TERRAIN_SPEC (:1452), MC2_VK_TERRAIN_PERF (:1714).

## Budget and last measured ms
Budget from docs/perf/gpu-budget-3ms.json:11-19 (decided 2026-12-17, :7). Last measured: the source line of the budget names Terrain 3.32 ms of a 5.52 ms mean frame (docs/perf/gpu-budget-3ms.json:8). Newest dated pass measurement in docs/perf: docs/perf/2026-11-02-census-v3.md (2026-11-02), per-group split NOT CHECKED.

## Truth and error
none yet

## Known faults
NOT CHECKED: docs/known_issues.md and the lane reports were not searched for terrain.

## Where to start reading
1. GameOS/gameos/gos_terrain_lod_chunk_draw.cpp:67 (who calls the run)
2. GameOS/gameos/vulkan_terrain_island_run.cpp:814 (record_terrain_cmds)
3. GameOS/gameos/vulkan_terrain_island_overlay.cpp:377 (mc2_vk_overlay_run)
