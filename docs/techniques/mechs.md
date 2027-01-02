<!-- doc-status: current | reviewed:2027-01-01 -->
# Technique: mechs

## What it draws
Mech meshes: optional compute pre-skin outside the render pass, then the mech draw in the shared scene images, and the mech preview (GameOS/gameos/vulkan_mech_island.cpp:916,926,1326).

## Why this way
- 3 ms target at 4096x2160 (docs/perf/gpu-budget-3ms.json:3-4); the budget gives mechs 0.05 ms (:17).
- Skinning is a compute pass before the render pass (GameOS/gameos/vulkan_mech_island.cpp:916).
- Fixed sun and view from above: NOT CHECKED for this group.

## Passes
Order: the mech run follows the static prop flush (GameOS/gameos/gos_mech_batcher.cpp:58); inside it the skin compute comes first (vulkan_mech_island.cpp:916,926).
Names as in [INDEX.md](INDEX.md): VKIsl.Mech.Skin, VKIsl.Mech, VKIsl.MechPreview.

## Files
C++ (lines): GameOS/gameos/vulkan_mech_island.cpp (1613).
Shaders under shaders/vulkan, .slang (lines): mech_tier1.vert (330), mech_tier1.frag (261), mech_depth.vert (60), mech_depth.frag (25), mech_tier1_pull.vert (3), mech_depth_pull.vert (3), mech_preview.frag (4), mech_backdrop.vert (20), mech_backdrop.frag (78).

## What it reads and writes
Shared scene colour 0, normal and motion vectors: GameOS/gameos/vulkan_mech_island.cpp:471-472,516; the rest NOT CHECKED.

## Switches and options
MC2_VK_MECH_MATERIAL, MC2_VK_MECH_LIGHTING (GameOS/gameos/vulkan_mech_island.cpp:18), MC2_MECH_VERTEX_PULL (:207); effects NOT CHECKED.

## Budget and last measured ms
Budget from docs/perf/gpu-budget-3ms.json:11-19 (decided 2026-12-17, :7). Last measured: no per-group pass time found in the budget file; NOT CHECKED. Newest dated pass measurement in docs/perf: docs/perf/2026-11-02-census-v3.md (2026-11-02), per-group split NOT CHECKED.

## Truth and error
none yet

## Known faults
NOT CHECKED: docs/known_issues.md and the lane reports were not searched for mechs.

## Where to start reading
1. GameOS/gameos/gos_mech_batcher.cpp:58 (caller note)
2. GameOS/gameos/vulkan_mech_island.cpp:904 (record_mech_cmds)
3. GameOS/gameos/vulkan_mech_island.cpp:1317 (record_mech_preview)
