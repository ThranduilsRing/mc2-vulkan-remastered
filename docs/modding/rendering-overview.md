<!-- doc-status: stale | reviewed:2026-12-03 -->
# MC2 — Rendering Overview

> **Partly stale.** The OpenGL backend was removed and the renderer is Vulkan only. The pass order below is still a useful outline (it follows `GameCamera::render()`), but some function names such as `gos_SetWorldToClipGL` are historical; see [../render-pipeline-map.md](../render-pipeline-map.md) and [../render-contract.md](../render-contract.md) for the current structure.

Target audience: contributors adding new render features or understanding how a frame is produced.

## Frame pipeline (in order)

Each frame runs the following passes:

| # | Pass | Code entry point | Notes |
|---|------|-----------------|-------|
| 1 | Camera/light uniforms | `GameCamera::render()` (`code/gamecam.cpp`) | MVP, `gos_SetWorldToClipGL()` |
| 2 | Skybox | `GameAdapters::Sky::renderHdri()` | HDRI (`MC2_HDRI_SKY`, default on) or black |
| 3 | Terrain solid | `land->render()` | Tessellated quads, PCF shadow |
| 4 | Ground decals | `gos_PushDecal` (ground contact blobs) | Decal batch |
| 5 | Objects (queue) | `ObjectManager->render()` | Mechs, static props, FX shape nodes — queued here, drawn at flush |
| 6 | Water surface (queued) | `land->renderWater()` | `projectZ()`-displaced legacy queue, drained inside `renderLists` |
| 7 | Shadow queue | `ObjectManager->renderShadows()` | Shadow geometry queued for pre-pass |
| 8 | **Flush gate** | `mc2::VkSceneRenderer::renderLists(mc2::renderSubmissions())` (`mclib/vk_scene_renderer.cpp`) | Uploads UBOs + light SSBO; shadow pre-pass; all master-node draws; post-process composite |
| 9 | Water surface (GPU path) | `land->renderWaterFastPath()` | Always on (`MC2_RENDER_WATER_FASTPATH` is retired); runs after depth is ready |
| 10 | GPU particles | `mc2::particles::Batcher::Instance().Flush()` / `FlushNative()` | On by default (`MC2_GPU_PARTICLES=0` suppresses the native card draws) |
| 11 | Legacy FX | `theClipper->RenderNow()` | MLR particles, gosFX; post-shadow |
| 12 | Weather | `weather->render()` | Rain/snow overlay |
| 13 | HUD | screen-space batch | Post-process darkening applied |

The flush gate at step 8 is where all previously-queued geometry actually reaches the GPU. Code that submits draws before this point is queuing; code that must observe final depth must run after it.

## Render contract

Every render path belongs to one of three authoritative submission spaces:

- **World-space (Bucket A):** GPU projects via clipPos. Terrain (A1), grass (A2), static props, mechs.
- **Projected-space (Bucket B):** CPU `projectZ()` by design. Water (B1), cursor/picking helpers (B2).
- **Screen-space (Bucket C):** HUD/text/UI (C1).

Bridge paths (Bucket D) are active but being retired. New render features must land in A, B, or C — not bridge. See `docs/render-contract.md` for the full contract and exit criteria for remaining D paths.

## Key source files

| File | Purpose |
|------|---------|
| `code/gamecam.cpp` | Frame loop, render-call sequence, camera/light uniform upload |
| `GameOS/gameos/gameos_graphics.cpp` | Renderer lifecycle and glue; mesh, water, terrain-bridge, shadow and HUD draws live in the sibling `gameos_graphics_*.cpp` files |
| `GameOS/gameos/gos_postprocess.cpp` | Post-process core; the other passes are in the `gos_postprocess_*.cpp` files |
| `mclib/vk_scene_renderer.cpp` | Flush gate: `renderLists()`, master-node arrays, shadow pre-pass |
| `mclib/terrain.cpp` | Terrain `render()`, slim reduction loop, quad admission |
| `mclib/mech3d.cpp` | Mech appearance rendering (engine side) |
| `GameOS/gameos/gos_static_prop_batcher.cpp` | GPU static-prop + mech batcher, instance SSBO |
| `GameOS/gameos/gos_terrain_water_stream.cpp` | Water fast-path SSBO orchestration |

## Shader map

Vulkan shaders live in `shaders/vulkan/` (GLSL and Slang, compiled to SPIR-V under `shaders/spv/`). Shared library code is in `shaders/include/` (`.hglsl`) and `shaders/vulkan/include/` (`.glsl`).

| Subsystem | Shaders (`shaders/vulkan/`) |
|-----------|-----------------------------|
| Terrain | `terrain_tier1.vert/.frag`, `terrain_tier1_skirt.vert`, `terrain_decal_tier1.*`, `terrain_overlay_tier1.*`, `terrain_lighting.comp.slang` |
| Shadows | `shadow_terrain_static.vert`, `shadow_prop.*`, `shadow_mech.*`, `cloud_shadow.*`, `screen_shadow_csm.*` |
| Static props | `color_prop_tier1.*`, `color_prop_cull.comp`, `legacy_shape_tier1.*` |
| Mechs | `mech_tier1.*`, `mech_depth.*`, `mech_skin.comp` |
| Water | `water_geom.*`, `shoreline.*`, `water_*.comp.slang` |
| Particles and vegetation | `vfx_particle.*`, `vfx_vegetation.*`, `vegetation_*.comp` |
| Sky, fog | `hdri_sky.*`, `edge_fog.*`, `fog_oob.*`, `valley_fog.frag` |
| Post-process and AA | `postprocess.vert`, `postprocess_visual.frag`, `aa_fxaa.frag`, `aa_smaa_*.frag`, `present_encode.frag` |
| HUD | `hud_color.*`, `hud_tex.*` |
| Debug prims | (none: drawn on the ImGui overlay; world-space lines projected to the window, not depth-tested) |

Key include files:
- `material_gpu.hglsl`: GPU material table contract
- `render_contract.hglsl`: GBuffer1 encoding helpers (normal plus post-process shadow mask)
- `mech_shading.hglsl`, `surface_material.hglsl`: shared shading helpers
- `terrain_mat_layers.hglsl`, `water_*.hglsl`: terrain material and water support
- `shaders/vulkan/include/lighting_vk.glsl`, `environment_ubo_vk.glsl`: lighting and the environment uniform block

## Where to add a new effect

1. Decide the submission space (A/B/C). Water-displaced geometry → B. Everything else → A.
2. Add a shader pair in `shaders/vulkan/`. Reuse the existing frame/environment uniform blocks under `shaders/vulkan/include/` for camera uniforms.
3. Queue draws in `GameCamera::render()` before the flush gate, or after if depth is needed.
4. Register a `MC2_*` feature gate (see `docs/modding/renderer-feature-flags.md`) and default it off.
5. Add the gate to `Gates/gate_rows_*.inc` (then `py -3 tools/gate_gen.py --write`) with a feature `order` so the generated `RenderCore::kFeatureTable` (`RenderCore/RendererFeatureRegistry.h`) lists it in the read-only "Renderer Features" panel. Gates are read at startup.
6. Run the tier-1 smoke gate (`scripts/run_smoke.py --tier tier1 --duration 30`) before merging.

## Further reading

- `docs/render-contract.md` — render contract design + bucket definitions
- `docs/render-pipeline-map.md` — current pass and subsystem map
- `docs/tier1_env_vars.md` — full MC2_* env var reference for contributors
- `docs/modding/debugging-render-issues.md` — using ImGui panels to diagnose problems
- `docs/modding/renderer-feature-flags.md` — feature flag quick-reference for modders
