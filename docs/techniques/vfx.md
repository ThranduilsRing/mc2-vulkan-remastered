<!-- doc-status: current | reviewed:2027-01-01 -->
# Technique: vfx

## What it draws
Particles and indexed effect meshes, the salvo expand compute, and impact decals (GameOS/gameos/vulkan_vfx_island.cpp:884,1211; GameOS/gameos/vulkan_impact_decals.cpp:456).

## Why this way
- 3 ms target at 4096x2160 (docs/perf/gpu-budget-3ms.json:3-4); the budget gives vfx 0.05 ms (:18).
- All attachments load existing contents, no clear values (GameOS/gameos/vulkan_vfx_island.cpp:1211).
- Fixed sun and view from above: NOT CHECKED for this group.

## Passes
Order: the particle bridge calls the VFX run (GameOS/gameos/gos_particle_bridge.cpp:156); impact decals: caller NOT CHECKED.
Names as in [INDEX.md](INDEX.md): VKIsl.Vfx.SalvoExpand, VKIsl.Vfx, VKIsl.ImpactDecals.

## Files
C++ (lines): GameOS/gameos/vulkan_vfx_island.cpp (1331), GameOS/gameos/vulkan_impact_decals.cpp (504).
Shaders under shaders/vulkan, .slang (lines): vfx_particle.vert (292), vfx_particle.frag (369), vfx_indexed.vert (4), vfx_indexed.frag (4), salvo_expand.comp (303), impact_decal.vert (44), impact_decal.frag (97).

## What it reads and writes
Shared scene colour and depth: GameOS/gameos/vulkan_vfx_island.cpp:43-45; impact decals use shared colour and normal at vulkan_impact_decals.cpp:216-217; the rest NOT CHECKED.

## Switches and options
MC2_VFX_DEFER_STATIC_SHADOW (GameOS/gameos/vulkan_vfx_island.cpp:395), MC2_VK_SHARED_GBUFFER (:13); effects NOT CHECKED.

## Budget and last measured ms
Budget from docs/perf/gpu-budget-3ms.json:11-19 (decided 2026-12-17, :7). Last measured: no per-group pass time found in the budget file; NOT CHECKED. Newest dated pass measurement in docs/perf: docs/perf/2026-11-02-census-v3.md (2026-11-02), per-group split NOT CHECKED.

## Truth and error
none yet

## Known faults
NOT CHECKED: docs/known_issues.md and the lane reports were not searched for vfx.

## Where to start reading
1. GameOS/gameos/gos_particle_bridge.cpp:156 (caller)
2. GameOS/gameos/vulkan_vfx_island.cpp:1270 (mc2_vk_vfx_island_run)
3. GameOS/gameos/vulkan_impact_decals.cpp:456 (ImpactDecals)
