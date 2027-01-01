# Vegetation link edges

`mc2_vegetation` is an OBJECT library (GameOS/gameos/CMakeLists.txt) of three translation units: `gos_vegetation.cpp`,
`vk_vegetation_state.cpp` and `vulkan_vfx_island_vegetation.cpp` (the grass draw). This lists every symbol those objects need
from outside the library. The list is the entry a reloadable or patchable grass unit would have to provide or import; splitting
the library does not shrink it.

How it was counted: `dumpbin -symbols` of the three objects of the split build, every `External` symbol with section `UNDEF`,
minus the symbols any of the three objects defines (including the template instantiations they share). 215 undefined, 11
defined inside the group, 204 left.

| Group | Count | What |
| --- | ---: | --- |
| Vulkan loader | 30 | `vk*` entry points the code calls through volk (below) |
| Device context | 38 | `mc2vk::` context, owned buffers and images, frame ring, compute pipeline helpers, pipeline registry (`infra::`), ray-query scene, render pass timer |
| Effects state (`VfxIsland`) | 13 | `mc2vfx::` in `vulkan_vfx_island.cpp` |
| Options and switches | 10 | `mc2::gate` slots and resolver, terrain biome globals |
| Ground light set | 1 | `mc2_vk_ground_lighting_frame` |
| Other | 12 | tracy client (5), texture decode and downsample, KTX loader, post process handle, terrain matrix, diagnostic tag, overlap owner check |
| C and C++ runtime | 100 | compiler helpers, CRT, STL locale and formatting tables, `operator new` and `delete` |
| Total | 204 | |

Without the runtime group (what a separate unit would have to be handed by the engine): 104.

## Vulkan loader (30)

vkAllocateDescriptorSets, vkBeginCommandBuffer, vkCmdBeginRendering, vkCmdBeginRenderingKHR, vkCmdBindDescriptorSets,
vkCmdCopyBuffer, vkCmdDispatch, vkCmdDispatchIndirect, vkCmdDraw, vkCmdDrawIndirect, vkCmdEndRendering, vkCmdEndRenderingKHR,
vkCmdFillBuffer, vkCmdPipelineBarrier2, vkCmdPipelineBarrier2KHR, vkCmdUpdateBuffer, vkCreateDescriptorPool,
vkCreateDescriptorSetLayout, vkCreateImageView, vkCreatePipelineLayout, vkCreateShaderModule, vkDestroyDescriptorPool,
vkDestroyDescriptorSetLayout, vkDestroyImageView, vkDestroyPipelineLayout, vkDestroyShaderModule, vkEndCommandBuffer,
vkGetPhysicalDeviceProperties, vkResetCommandPool, vkUpdateDescriptorSets.

## Device context (38)

- Engine context: `getOrCreateEngineVulkanContext`, `engineVulkanContextValid`, `engineVulkanContextIfValid`,
  `VulkanContext::submit`, `VulkanContext::wait`, `VulkanContext::retireIsland`, `submitOneShot`, `cmdBarrier` (8)
- Owned resources: `OwnedBuffer::createDeviceLocal`, `createFilled`, `createHostWritable`, `read`, `reset`;
  `OwnedImage::create`; `FrameRing::alloc` (7)
- Compute: `ComputePipeline::create`, `ComputePipeline::bind`, `ComputeSets::create`, `ComputeSets::write` (4)
- Pipeline registry: `infra::admit`, `adoptPipeline`, `bind`, `currentPipeline`, `defer`, `destroyOwnedPipeline`, `forgetShader`,
  `graphics`, `headroom`, `setSceneViewport`, `shader` (11)
- Ray-query scene: `rt::scene::sunShadowTlas`, `rt::scene::writeSunCutouts`, `rt::RayQuerySet::writeTlas` (3)
- GPU timing: `gpuprof::Scope::Scope`, `gpuprof::Scope::end`, `vk_render_pass_timer::Begin`, `Cancel`, `End` (5)

## Effects state (13)

`mc2vfx::acquire_island`, `take_slot`, `get_page`, `make_pipeline`, `load_spv`, `spv_dir`, `prepare_shadow_descriptors`,
`write_ring_bindings`, `fill_frame_params`, `setFallback`, `vlog`, and the data `g_health` and `vegetationAtlas`. The grass draw
file is the half of the vfx island that moved out; it reaches back into the island for its slots, pages and pipelines.

## Options and switches (10)

`mc2::gate::detail::resolve`, `mc2::gate::detail::strRead`, six `mc2::gate::detail::SlotOf<...>` (one per gate the three
objects read), and the globals `g_terrainBiomeActive` and `g_terrainBiomeGrass`.

## Ground light set (1)

`mc2_vk_ground_lighting_frame` (returns `Mc2GroundLightingFrame`).

## Other (12)

`tracy::GetProfiler`, `tracy::rpmalloc`, `tracy::InitRpmalloc`, a tracy queue producer and `___tracy_RtlWalkFrameChain` (the
zone macros); `mc2tex::decodeFile`, `mc2tex::boxDownsampleRgba8`; `RenderCore::ktxLoadRgba8`; `getGosPostProcess`;
`gos_GetTerrainMVPMat4`; `mc2_diag::tagRequested`; `mc2::overlap::requireOwner`.

## Callers of the library

Four files outside the library call `GosVegetation`: `GameAdapters/GroundScatter.cpp`, `GameAdapters/VegetationAdapter.cpp`,
`GameOS/gameos/vulkan_terrain_island_run.cpp`, `GameOS/gameos/vulkan_vfx_island.cpp`. `cmake/CheckVegetationCallers.cmake` runs
with every build (beside the simulation rules check) and fails when any file outside its list names `GosVegetation`. It is a
text search, so a comment, a string or an alias counts too; the library's own files and tests do not. The list also holds three
files that only name it (two headers and a gate row file) and the header that uses its `Instance` type.
