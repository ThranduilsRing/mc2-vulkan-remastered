<!-- doc-status: current | reviewed:2027-01-01 -->
# Technique: other

## What it draws
What fits no other group: the sky, the actor cull compute, ray tracing acceleration builds, and the present passes (HUD, compass, composite, upscale, ImGui, cockpit, debug overlays) (GameOS/gameos/vulkan_sky_island.cpp:411; GameOS/gameos/vk_actor_cull_native.cpp:157; GameOS/gameos/engine_present_vk.cpp:1791-2995).

## Why this way
- 3 ms target at 4096x2160 (docs/perf/gpu-budget-3ms.json:3-4); the budget gives other 0.15 ms (:19).
- The sky draws after the terrain run only if it ran (GameOS/gameos/gos_terrain_lod_chunk_draw.cpp:67-68).
- Fixed sun and view from above: NOT CHECKED for this group.

## Passes
Order: sky right after the terrain run (GameOS/gameos/gos_terrain_lod_chunk_draw.cpp:68); present passes in source-line order of engine_present_vk.cpp, the rest NOT CHECKED.
Names as in [INDEX.md](INDEX.md): VKIsl.Sky, VKIsl.ActorCull, VKIsl.Present.Hud, VKIsl.Present.Compass, VKIsl.Present.Composite, VKIsl.Present.Upscale, VKIsl.Present.ShadowDebug, VKIsl.Present.ImGui, VKIsl.Present.Cockpit, VKIsl.Present.MotionVectorsDebug, RT.BLAS.Build, RT.TLAS.Build.

## Files
C++ (lines): GameOS/gameos/vulkan_sky_island.cpp (448), GameOS/gameos/vk_actor_cull_native.cpp (270), GameOS/gameos/vk_rt_acceleration.cpp (621), GameOS/gameos/engine_present_vk.cpp (3678), GameOS/gameos/engine_present_vk_imgui.cpp (312), GameOS/gameos/vulkan_cockpit_interior.cpp (353).
Shaders under shaders/vulkan, .slang (lines): hdri_sky.vert (25), hdri_sky.frag (80), vk_actor_cull.comp (61), postprocess_visual.frag (263), present_encode.frag (40), hud_color.vert (38), hud_color.frag (14), hud_tex.vert (50), hud_tex.frag (94), shadow_debug_overlay.frag (35), motion_vectors_debug.frag (23).

## What it reads and writes
Shared scene colour 0, object id and normal into the composite: GameOS/gameos/engine_present_vk.cpp:620,738,1448; the rest NOT CHECKED.

## Switches and options
MC2_HDR_FORCE (GameOS/gameos/engine_present_vk.cpp:307), MC2_RENDER_SCALE (:2134), MC2_VSYNC (:222), MC2_VK_PRESENT_NATIVE_STRICT (:135); effects NOT CHECKED.

## Budget and last measured ms
Budget from docs/perf/gpu-budget-3ms.json:11-19 (decided 2026-12-17, :7). Last measured: no per-group pass time found in the budget file; NOT CHECKED. Newest dated pass measurement in docs/perf: docs/perf/2026-11-02-census-v3.md (2026-11-02), per-group split NOT CHECKED.

## Truth and error
none yet

## Known faults
NOT CHECKED: docs/known_issues.md and the lane reports were not searched for other.

## Where to start reading
1. GameOS/gameos/engine_present_vk.cpp:2304 (Present.Composite)
2. GameOS/gameos/vulkan_sky_island.cpp:350 (mc2_vk_sky_island_run)
3. GameOS/gameos/vk_actor_cull_native.cpp:157 (ActorCull)
