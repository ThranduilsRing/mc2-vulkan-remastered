<!-- doc-status: current | reviewed:2027-01-01 -->
# Technique: post

## What it draws
The frame-wide passes after the scene: HZB build and cull for the prop cull, fog and atmosphere, cloud shadow and shoreline, motion vectors, FSR and the spatial AA modes (GameOS/gameos/vulkan_post_hzb_native.cpp:799-875; GameOS/gameos/vulkan_post_fog_native.cpp:1156-1247; GameOS/gameos/vulkan_spatial_aa.cpp:430).

## Why this way
- 3 ms target at 4096x2160 (docs/perf/gpu-budget-3ms.json:3-4); the budget gives post 0.45 ms (:12).
- The AA scratch images are shared across frame slots on one queue, so each AA pass orders itself after earlier reads (GameOS/gameos/vulkan_spatial_aa.cpp:432).
- Fixed sun and view from above: NOT CHECKED for this group.

## Passes
Order: the HZB passes run from the prop run (GameOS/gameos/vulkan_color_prop_island.cpp:2883); the fog inject, screen effects and fog follow at GameOS/gameos/gos_postprocess.cpp:450-455; the rest NOT CHECKED.
Names as in [INDEX.md](INDEX.md): VKIsl.Post.HzbBuild, VKIsl.Post.HzbCull, VKIsl.Post.HzbHandoff, VKIsl.Post.FroxelInject, VKIsl.Post.CloudShore, VKIsl.Post.AtmosphereLuts, VKIsl.Post.Fog, VKIsl.Post.AtmosphereComposite, VKIsl.Post.FroxelComposite, VKIsl.Post.ValleyFog, VKIsl.Post.MotionVectors, VKIsl.Post.FsrAA, VKIsl.AA.Off, VKIsl.AA.SMAA1x, VKIsl.AA.FXAA, VKIsl.AA.CMAA2.

## Files
C++ (lines): GameOS/gameos/vulkan_post_hzb_native.cpp (1015), GameOS/gameos/vulkan_post_fog_native.cpp (1383), GameOS/gameos/vulkan_post_screenfx_native.cpp (1159), GameOS/gameos/vulkan_motion_vectors.cpp (310), GameOS/gameos/vulkan_spatial_aa.cpp (454), Platform/win32/FsrProvider.cpp (269).
Shaders under shaders/vulkan, .slang (lines): hzb_reduce.comp (179), hzb_cull.comp (191), volumetric_fog.comp (57), volumetric_fog.frag (192), atmosphere_luts.comp (153), edge_fog.frag (37), fog_oob.frag (79), valley_fog.frag (149), cloud_shadow.frag (114), motion_vectors.frag (89), aa_fxaa.frag (63), aa_smaa_edges.frag (14), aa_smaa_weights.frag (18), aa_smaa_blend.frag (28), fullscreen_tri.vert (21).

## What it reads and writes
Shared scene colour and normal are named at GameOS/gameos/vulkan_post_fog_native.cpp:583,1145 and vulkan_post_hzb_native.cpp:446-447; the HZB mask buffer is returned at vulkan_post_hzb_native.cpp:668; the rest NOT CHECKED.

## Switches and options
MC2_VK_POST_SCREENFX and _CLOUD (GameOS/gameos/vulkan_post_screenfx_native.cpp:765,768); the AA mode picks one of four names (vulkan_spatial_aa.cpp:430); others NOT CHECKED, see INDEX.md.

## Budget and last measured ms
Budget from docs/perf/gpu-budget-3ms.json:11-19 (decided 2026-12-17, :7). Last measured: the source line names Fog 0.21 ms (docs/perf/gpu-budget-3ms.json:8); the other post passes NOT CHECKED. Newest dated pass measurement in docs/perf: docs/perf/2026-11-02-census-v3.md (2026-11-02), per-group split NOT CHECKED.

## Truth and error
none yet

## Known faults
NOT CHECKED: docs/known_issues.md and the lane reports were not searched for post.

## Where to start reading
1. GameOS/gameos/gos_postprocess.cpp:450 (the call order)
2. GameOS/gameos/vulkan_post_fog_native.cpp:944 (runVkPostFogNative)
3. GameOS/gameos/vulkan_spatial_aa.cpp:427 (SpatialAA::record)
