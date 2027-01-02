<!-- doc-status: current | reviewed:2027-01-01 -->
# Technique: vegetation

## What it draws
Grass tufts with their shadow, depth and shade draws, vegetation cull and prep compute, and the canopy passes for trees and plants (GameOS/gameos/vulkan_vfx_island_vegetation.cpp:118-168; GameOS/gameos/vk_vegetation_state.cpp:259,354; GameOS/gameos/vulkan_canopy_pass.inl:603-711).

## Why this way
- 3 ms target at 4096x2160 (docs/perf/gpu-budget-3ms.json:3-4); the budget gives vegetation 0.05 ms (:16).
- All attachments of the grass pass load existing contents, no clear values (GameOS/gameos/vulkan_vfx_island_vegetation.cpp:118).
- Fixed sun and view from above: NOT CHECKED for this group.

## Passes
Order: the canopy passes are recorded in the prop run (GameOS/gameos/vulkan_color_prop_island.cpp:2298,2317); the grass pass is called from GameOS/gameos/gos_vegetation.cpp:336; the rest NOT CHECKED.
Names as in [INDEX.md](INDEX.md): VKIsl.Vegetation, VKIsl.Vegetation.Shadow, VKIsl.Vegetation.ShadowApply, VKIsl.Vegetation.Depth, VKIsl.Vegetation.Shade, VKIsl.VegCull, VKIsl.VegetationPrep, VKIsl.Canopy.Clear, VKIsl.Canopy.Leaf, VKIsl.Canopy.Tree, VKIsl.Canopy.Seed, VKIsl.Canopy.Numbers, VKIsl.Canopy.Merge, VKIsl.Canopy.Shade, VKIsl.Canopy.Rim.

## Files
C++ (lines): GameOS/gameos/vulkan_vfx_island_vegetation.cpp (203), GameOS/gameos/vk_vegetation_state.cpp (373), GameOS/gameos/vulkan_canopy_pass.inl (727).
Shaders under shaders/vulkan, .slang (lines): grass_tuft.vert (305), grass_tuft.frag (63), grass_tuft_rt.frag (11), grass_shadow.vert (3), grass_shadow.frag (3), grass_prep.comp (126), vegetation_region.comp (90), vegetation_cull.comp (85), vegetation_compact.comp (70), canopy_tree.frag (18), canopy_seed.frag (6), canopy_merge.frag (16), canopy_leaf.comp (161), canopy_resolve.frag (216), canopy_resolve_one.frag (3).

## What it reads and writes
NOT CHECKED: the images and buffers of the grass and canopy passes were not read.

## Switches and options
MC2_GROUND_LAST read at GameOS/gameos/vulkan_canopy_pass.inl:169 (effect NOT CHECKED); MC2_VEGETATION_CARDS is named only by the pass table (RenderCore/RenderPassContract.h:305).

## Budget and last measured ms
Budget from docs/perf/gpu-budget-3ms.json:11-19 (decided 2026-12-17, :7). Last measured: no per-group pass time found in the budget file; NOT CHECKED. Newest dated pass measurement in docs/perf: docs/perf/2026-11-02-census-v3.md (2026-11-02), per-group split NOT CHECKED.

## Truth and error
none yet

## Known faults
NOT CHECKED: docs/known_issues.md and the lane reports were not searched for vegetation.

## Where to start reading
1. GameOS/gameos/gos_vegetation.cpp:336 (caller of the grass run)
2. GameOS/gameos/vulkan_vfx_island_vegetation.cpp:75 (mc2_vk_vfx_vegetation_run)
3. GameOS/gameos/vulkan_canopy_pass.inl:603 (canopy passes)
