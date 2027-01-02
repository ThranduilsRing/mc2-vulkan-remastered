<!-- doc-status: current | reviewed:2027-01-01 -->
# Technique: water

## What it draws
The water surface from wave-field and FFT compute, a planar reflection with coverage, mask, depth copy and mips, and the absorb and colour draw (GameOS/gameos/vulkan_water_island_run.cpp:98-306,995,1044; GameOS/gameos/vulkan_water_wave_field.cpp:134-161).

## Why this way
- 3 ms target at 4096x2160 (docs/perf/gpu-budget-3ms.json:3-4); the budget gives water 0.20 ms (:13).
- The reflection mask has a fast staged path and a legacy 4-dispatch chain (GameOS/gameos/vulkan_water_island_run.cpp:132).
- Fixed sun and view from above: NOT CHECKED for this group.

## Passes
Order: water runs after the props (GameOS/gameos/gameos_graphics_water.cpp:327); inside it, source-line order, nesting NOT CHECKED.
Names as in [INDEX.md](INDEX.md): VKIsl.Water.WaveField, VKIsl.Water.WaveField.Direct, VKIsl.Water.WaveField.Rows, VKIsl.Water.WaveField.Columns, VKIsl.Water.FFT, VKIsl.Water.Bake, VKIsl.Water.Reflection, VKIsl.Water.Reflection.Coverage, VKIsl.Water.Reflection.Mask, VKIsl.Water.Reflection.DepthCopy, VKIsl.Water.Reflection.Mips, VKIsl.Water, VKIsl.Water.Mode0, VKIsl.Water.Mode1, VKIsl.Water.Mode2, VKIsl.Water.Mode3, VKIsl.Water.Mode4, VKIsl.Water.Mode5, VKIsl.Water.Mode6, VKIsl.Water.Mode7, VKIsl.Water.Idle, VKIsl.Water.Absorb.

## Files
C++ (lines): GameOS/gameos/vulkan_water_island_run.cpp (1154), GameOS/gameos/vulkan_water_island_images.cpp (619), GameOS/gameos/vulkan_water_wave_field.cpp (168), GameOS/gameos/vulkan_water_reflect_bake.cpp (386).
Shaders under shaders/vulkan, .slang (lines): water_wave_field.comp (46), water_wave_fft.comp (137), water_fft.comp (67), water_wave_packets.comp (29), water_shore_surface.comp (57), water_reflection_mask.comp (48), water_reflection_mask_fast.comp (118), water_reflect_bake_mips.comp (24).

## What it reads and writes
Shared scene colour 0 and normal at GameOS/gameos/vulkan_water_island_images.cpp:265-266; the depth copy feeds the reflection (vulkan_water_island_run.cpp:268); the rest NOT CHECKED.

## Switches and options
MC2_VK_WATER_MASK (GameOS/gameos/vulkan_water_island_run.cpp:94), MC2_WATER_WAKE (:809), MC2_WATER_REFLECTION_HOLD (:790), MC2_PERF_WAVES_OFFSHORE_LOD (:952); effects other than the mask NOT CHECKED.

## Budget and last measured ms
Budget from docs/perf/gpu-budget-3ms.json:11-19 (decided 2026-12-17, :7). Last measured: the source line names Water 0.33 ms (docs/perf/gpu-budget-3ms.json:8). Newest dated pass measurement in docs/perf: docs/perf/2026-11-02-census-v3.md (2026-11-02), per-group split NOT CHECKED.

## Truth and error
none yet

## Known faults
NOT CHECKED: docs/known_issues.md and the lane reports were not searched for water.

## Where to start reading
1. GameOS/gameos/gameos_graphics_water.cpp:327 (caller)
2. GameOS/gameos/vulkan_water_island_run.cpp:459 (run_water)
3. GameOS/gameos/vulkan_water_island_run.cpp:64 (record_reflection)
