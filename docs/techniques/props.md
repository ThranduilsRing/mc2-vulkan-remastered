<!-- doc-status: current | reviewed:2027-01-01 -->
# Technique: props

## What it draws
Static props: the HZB-driven compaction, a small-triangle filter for tree packets, and the opaque, core, fringe and late draws, in the main view and the embedded reflection view; plus the CPU-lit legacy shapes (GameOS/gameos/vulkan_color_prop_island.cpp:2185-2320,3230; GameOS/gameos/vulkan_legacy_shape_island.cpp:644).

## Why this way
- 3 ms target at 4096x2160 (docs/perf/gpu-budget-3ms.json:3-4); the budget gives props 0.15 ms (:14).
- Compaction orders itself after the HZB compute writes, then the draws read the compacted slots (GameOS/gameos/vulkan_color_prop_island.cpp:2185-2186).
- Fixed sun and view from above: NOT CHECKED for this group.

## Passes
Order: the prop run fires from the static prop flush (GameOS/gameos/gos_static_prop_batcher_flush.cpp:8); inside it, source-line order of vulkan_color_prop_island.cpp:2188-3230, nesting NOT CHECKED.
Names as in [INDEX.md](INDEX.md): VKIsl.Props.Cull, VKIsl.Props.Refl.Cull, VKIsl.Props.SmallTri, VKIsl.Props, VKIsl.Props.Refl, VKIsl.Props.Opaque, VKIsl.Props.Core, VKIsl.Props.Refl.Core, VKIsl.Props.Core.Depth, VKIsl.Props.Core.Q0, VKIsl.Props.Core.Q1, VKIsl.Props.Core.Q2, VKIsl.Props.Core.Q3, VKIsl.Props.Fringe, VKIsl.Props.Late, VKIsl.Legacy.

## Files
C++ (lines): GameOS/gameos/vulkan_color_prop_island.cpp (3400), GameOS/gameos/vulkan_legacy_shape_island.cpp (817).
Shaders under shaders/vulkan, .slang (lines): color_prop_tier1.vert (364), color_prop_tier1.frag (596), color_prop_tier1_rt.frag (2), color_prop_cull.comp (70), tree_smalltri_cull.comp (109), legacy_shape_tier1.vert (41), legacy_shape_tier1.frag (57).

## What it reads and writes
Shared scene colour 0, normal and object id: GameOS/gameos/vulkan_color_prop_island.cpp:1276-1279; the compaction writes slots and indirect counts (:2185-2186); the rest NOT CHECKED.

## Switches and options
MC2_TREE_SMALLTRI_CULL (GameOS/gameos/vulkan_color_prop_island.cpp:1458), MC2_GROUND_LAST (:1148), MC2_VK_PROP_* gates (:157,292,594,991,1260) with effect NOT CHECKED.

## Budget and last measured ms
Budget from docs/perf/gpu-budget-3ms.json:11-19 (decided 2026-12-17, :7). Last measured: the source line names Props 0.25 ms (docs/perf/gpu-budget-3ms.json:8). Newest dated pass measurement in docs/perf: docs/perf/2026-11-02-census-v3.md (2026-11-02), per-group split NOT CHECKED.

## Truth and error
none yet

## Known faults
NOT CHECKED: docs/known_issues.md and the lane reports were not searched for props.

## Where to start reading
1. GameOS/gameos/gos_static_prop_batcher_flush.cpp:8 (caller)
2. GameOS/gameos/vulkan_color_prop_island.cpp:2176 (record_props_cmds)
3. GameOS/gameos/vulkan_color_prop_island.cpp:3146 (mc2_vk_color_prop_island_run)
