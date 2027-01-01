<!-- doc-status: current | reviewed:2026-12-08 -->
# Rendering overview reference

This page is the short map of how one frame is drawn: the passes in order, the files that own them, and where the shaders live. It is for contributors who add a render feature or need to find the code behind something on screen. The renderer is Vulkan only. For the full structure read [render-pipeline-map.md](../render-pipeline-map.md) and [render-contract.md](../render-contract.md); this page points into them.

## Concepts

- **Queue, then flush.** Most of the frame only fills draw lists. `mc2::VkSceneRenderer::renderLists()` is the flush gate: it uploads the uniform buffers and lights, runs the shadow pre-pass, draws everything queued and runs post-processing. Code that needs the finished depth buffer runs after it.
- **Three submission spaces.** Every draw belongs to one: world space (the GPU projects it: terrain, grass, props, mechs), projected space (the CPU projects it on purpose: the legacy water queue, cursor and picking helpers) or screen space (HUD, text, UI). A new feature goes in one of these three. The older bridge paths are being retired; see [render-contract.md](../render-contract.md).
- **Features ship on.** A new `MC2_*` gate is a temporary kill-switch that defaults on, never a way to park unfinished work. A heavy visual feature gets a player graphics option instead of a gate.

## Frame passes

`GameCamera::render()` in `code/gamecam.cpp` draws the 3D view. The mission's own `render()` (`code/mission.cpp`) calls it, then draws the floating help and the HUD (`missionInterface->render()`) on top.

| # | Pass | Code | Notes |
|---|---|---|---|
| 1 | Sky | `GameAdapters::Sky::renderHdri()` | HDRI sky; on by default (`MC2_HDRI_SKY`) |
| 2 | Terrain | `land->render()` | Queued |
| 3 | Ground decals | `renderGroundContactBlobs()`, `Footprints::render()`, `impact_presentation::frame()` | Contact shadows, footprints, weapon impact marks |
| 4 | Objects | `ObjectManager->render()` | Mechs, vehicles, props and effect shapes, queued |
| 5 | Legacy water | `land->renderWater()` | The projected-space queue, drained inside the flush |
| 6 | Shadow casters | `ObjectManager->renderShadows()` | Queued for the shadow pre-pass |
| 7 | Compass | `compass->render(-1)` | Queued in front of everything |
| 8 | **Flush gate** | `mc2::VkSceneRenderer::renderLists()` (`mclib/vk_scene_renderer.cpp`) | Uniform and light upload, shadow pre-pass, all queued draws, post-process |
| 9 | Water | `land->renderWaterFastPath()` | The GPU water path; needs the finished depth |
| 10 | Vegetation cards | `GameAdapters::Vegetation::flush()` | Only with `MC2_VEGETATION_CARDS=1` |
| 11 | GPU particles | `mc2::particles::Batcher::Instance().Flush()` and `FlushNative()` | On by default; `MC2_GPU_PARTICLES=0` turns off the native card draws |
| 12 | Effects | `theClipper->RenderNow()` | gosFX and legacy particle effects |
| 13 | Weather | `weather->render()` | Rain and snow |
| 14 | Overlays | `renderTacticalArcOverlay()`, `renderLetterbox()`, `renderFadeQuad()` | Debug lines, cinematic bars, fades |

## Key source files

| File | What it owns |
|---|---|
| `code/gamecam.cpp` | The pass order above and the camera and light uniforms |
| `mclib/vk_scene_renderer.cpp` | The flush gate: `renderLists()`, the draw arrays, the shadow pre-pass |
| `GameOS/gameos/gameos_graphics.cpp` | Renderer start-up and glue; mesh, water, terrain, shadow and HUD draws are in the `GameOS/gameos/gameos_graphics_*.cpp` files beside it |
| `GameOS/gameos/gos_postprocess.cpp` | Post-process core; each pass is in a `GameOS/gameos/gos_postprocess_*.cpp` file |
| `mclib/terrain.cpp` | Terrain `render()` and which terrain quads are drawn |
| `mclib/mech3d.cpp` | Mech appearance on the engine side |
| `GameOS/gameos/gos_static_prop_batcher.cpp` | The GPU batcher for static props and mechs |
| `GameOS/gameos/gos_terrain_water_stream.cpp` | The GPU water path |

## Shader map

Shaders live in `shaders/vulkan/`, as Slang (`*.slang`; the names in the table below are the files), and compile to SPIR-V in `shaders/spv/`. Shared code is in `shaders/include/` (`.hglsl`) and `shaders/vulkan/include/` (`.glsl`, `.slang`).

| Subsystem | Shaders in `shaders/vulkan/` |
|---|---|
| Terrain | `terrain_tier1.vert.slang`, `terrain_tier1.frag.slang`, `terrain_tier1_skirt.vert.slang`, `terrain_decal_tier1.*`, `terrain_overlay_tier1.*`, `terrain_lighting.comp.slang` |
| Shadows | `shadow_terrain_static.vert.slang`, `shadow_prop.*`, `shadow_mech.*`, `cloud_shadow.*`, `screen_shadow_csm.*` |
| Static props | `color_prop_tier1.*`, `color_prop_cull.comp`, `legacy_shape_tier1.*` |
| Mechs | `mech_tier1.*`, `mech_depth.*`, `mech_skin.comp` |
| Water | `water_geom.*`, `shoreline.*`, `water_*.comp.slang` |
| Particles and vegetation | `vfx_particle.*`, `vfx_vegetation.*`, `vegetation_*.comp` |
| Sky and fog | `hdri_sky.*`, `edge_fog.*`, `fog_oob.*`, `valley_fog.frag.slang`, `volumetric_fog.*` |
| Post-process and anti-aliasing | `fullscreen_tri.vert.slang`, `postprocess_visual.frag.slang`, `aa_fxaa.frag.slang`, `aa_smaa_*.frag.slang`, `present_encode.frag.slang` |
| HUD | `hud_color.*`, `hud_tex.*` |
| Debug lines | none: drawn on the ImGui overlay, projected to the window, not depth-tested |

Shared include files:

| File | What it holds |
|---|---|
| `shaders/include/material_gpu.hglsl` | The GPU material table layout |
| `shaders/include/render_contract.hglsl` | How the normal and the post-process shadow mask are packed into the second G-buffer target |
| `shaders/include/mech_shading.hglsl`, `surface_material.hglsl` | Shared shading helpers |
| `shaders/include/terrain_mat_layers.hglsl`, `water_*.hglsl` | Terrain material layers and water |
| `shaders/vulkan/include/lighting_vk.glsl`, `environment_ubo_vk.glsl` | Lighting and the environment uniform block |

## Adding a render feature

1. Pick the submission space. Geometry displaced like the legacy water goes in projected space; everything else in the world goes in world space.
2. Add the shaders in `shaders/vulkan/`. Use the frame and environment uniform blocks in `shaders/vulkan/include/` for the camera.
3. Queue the draws in `GameCamera::render()`: before the flush gate, or after it if they need the finished depth.
4. If the change is risky, add an `MC2_*` kill-switch that defaults on. Follow the checklist in [tier1_env_vars.md](../tier1_env_vars.md#adding-a-new-mc2_-gate-checklist): add the row to `Gates/gate_rows_*.inc`, give a renderer feature an `order` so it appears in the read-only **Renderer Features** panel, and ask the maintainers to regenerate the gate tables. Gates are read at start-up.
5. Before you merge, start a mission and read the log for errors.

## Examples

The flush gate in `code/gamecam.cpp`. Everything above it queued; the water after it reads the finished depth:

```cpp
		if (!drawOldWay)
		{
			ZoneScopedN("GameCamera::render textureManagerRenderLists");
			mc2::VkSceneRenderer::renderLists(mc2::renderSubmissions());			//This sends triangles down to the card.  All "rendering" to this point has been setting up tri lists
			endFrameTexResolve();              // close the per-frame window — clears frameActive,
			...
			if (land) {
				ZoneScopedN("GameCamera::render waterFastPath");
				land->renderWaterFastPath();
				...
			}
```

## Related

- [render-pipeline-map.md](../render-pipeline-map.md): the current pass and subsystem map
- [render-contract.md](../render-contract.md): the submission spaces and the retiring bridge paths
- [tier1_env_vars.md](../tier1_env_vars.md): every `MC2_*` gate and the add-a-gate checklist
- [renderer-feature-flags.md](renderer-feature-flags.md): the switches and debug views a modder can use
- [debugging-render-issues.md](debugging-render-issues.md): find a render problem with the ImGui panels
