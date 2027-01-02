<!-- doc-status: current | reviewed:2027-01-01 -->
# Pass table drift

A list only. `RenderCore/RenderPassContract.h` (the table, 11 rows: :164-353, frame order :381-395) is compared with [INDEX.md](INDEX.md) on origin/main 61ef55b30d. The table has lanes, the index has profiler names, so a row is matched to names by its owner file. The table is not edited here. Line numbers below are in RenderPassContract.h unless another file is named.

## Rows with no profiler name of their own
- TerrainDecal (:312): no scope of that name. The decal shaders are loaded in GameOS/gameos/vulkan_terrain_island_overlay.cpp:214-224 and the only scope in that file is VKIsl.Terrain.Overlay (:522). Whether the decal draws sit inside it: NOT CHECKED.
- UI (:340): nearest names VKIsl.Present.Hud (engine_present_vk.cpp:1791) and VKIsl.Present.ImGui (engine_present_vk_imgui.cpp:303). The frame order puts UI before PostProcess (:393); the order of those present functions: NOT CHECKED.
- VegetationCards (:298) is gated by MC2_VEGETATION_CARDS (:305); the index row VKIsl.Vegetation (vulkan_vfx_island_vegetation.cpp:118) shows no such gate in its file: NOT CHECKED whether the gate still reaches it.

## Passes of today missing in the table
The table has no row for: VKIsl.SceneClear, VKIsl.Sky, VKIsl.LightLists, VKIsl.ActorCull, VKIsl.Canopy.* (8 names), VKIsl.Legacy, VKIsl.ImpactDecals, VKIsl.Water.Reflection* and the wave-field and FFT compute (7 names), VKIsl.Post.Hzb* (3), the atmosphere, froxel and valley fog passes, VKIsl.Post.MotionVectors, VKIsl.Post.FsrAA, VKIsl.AA.* (4), VKIsl.Present.Composite, .Upscale, .Cockpit, .Compass, .ShadowDebug, RT.TerrainSun.Bake, VKIsl.RT.Mover*, RT.BLAS.Build, RT.TLAS.Build. Each is in INDEX.md with its file and line. Most of these have existed since the Vulkan move; the table header still says "SHIPPED state at branch tip 1d7b9ea6" (:150).

## Passes in the table that no longer exist
None by name: every row maps to a current file. Two owner strings point at a GL-era path:
- Water owner "quad.cpp / renderWaterFastPath" (:262); the native water pass is GameOS/gameos/vulkan_water_island_run.cpp:995 and its caller GameOS/gameos/gameos_graphics_water.cpp:327.
- Shadow owner "gosPostProcess + per-lane shadow programs" (:215) and "Three shadow lanes (terrain/mech/static-prop)": the index shows bake, dyn, local, skin and RT passes (INDEX.md, shadows). Whether the three lanes still exist: NOT CHECKED.

## Reads or writes that look wrong
- Shadow (:213): reads and writes are empty (:226), yet the row comment says the depth map is sampled later (:229-231). The shadow map has no RenderResourceId to name; NOT CHECKED whether one exists.
- StaticPropOpaque (:166): reads empty (:177), but the prop cull samples the HZB pyramid (GameOS/gameos/vulkan_color_prop_island.cpp:2185-2186); RenderResourceRegistry.h:28 already has HzbPyramid = 18 and the row does not list it.
- Water (:260): reads MainDepth only (:271); the reflection targets WaterReflectionColor and WaterReflectionDepth (RenderResourceRegistry.h:17-18) are not listed, while VKIsl.Water.Reflection* records them (vulkan_water_island_run.cpp:98-306).
- Terrain (:182): reads empty (:191); it writes MainColor, MainDepth, MainNormal, no MainObjectId although MC2_OBJECT_ID_BUFFER and the shared object id are read in vulkan_terrain_island_run.cpp:1081. Whether terrain writes the id: NOT CHECKED.
- Barrier and layout fields still speak GL: BarrierKind (:74-82) and the comment at :132. The Vulkan barriers live in the island files; the fields are descriptive only (:133).
- barrierAfter values and load/store ops were not compared with the island code: NOT CHECKED.

## Frame order
kFramePassOrder (:381-395) lists Shadow first and Terrain after MechOpaque; the comment above it (:366-380) says the real terrain draw fires before the props. The code order seen in this work: terrain then sky (gos_terrain_lod_chunk_draw.cpp:67-68), props flush (gos_static_prop_batcher_flush.cpp:8), water (gameos_graphics_water.cpp:327). The table is not current in name coverage; its order note is a logical order and says so.
