<!-- doc-status: current | reviewed:2026-12-03 -->
# Debugging Render Issues

How to use the built-in ImGui panels to diagnose rendering problems at runtime.

The game reads the `MC2_*` switches on this page only when `MC2_DEV=1` is set too.

## Opening the overlay

The panels exist only in builds compiled with the `MC2_IMGUI` CMake option (it is off by default and required for the editor). In such a build the overlay itself is on unless `MC2_IMGUI=0` is set before launch.

| Hotkey | Window |
|---|---|
| **Ctrl+Shift+G** | Graphics Options, plus the **GPU Passes** window (rolling per-pass GPU milliseconds) |
| **Ctrl+Shift+F** | Renderer Features (read-only gate table plus the scene debug view) |
| **Ctrl+Shift+I** | Object Inspector |
| **Ctrl+Shift+P** | Frame Inspector (per-pass ms, draws, instances) |
| **Ctrl+Shift+T** | Tune Mode (viewport plus docked tunable panels; Escape exits) |
| **Ctrl+Shift+LMB** | Pick the object under the cursor (feeds the Object Inspector) |

The object-ID buffer behind picking is controlled by `MC2_OBJECT_ID_BUFFER` (default on) and the inspector by `MC2_IMGUI_INSPECTOR` (default on).

## Graphics Options panel (`Ctrl+Shift+G`)

Source: `GuiRuntime/GraphicsOptionsWindow*.cpp`. The panel is a list of collapsing sections. The ones useful for diagnosis:

### Post-Process section

Exposure slider, the anti-aliasing mode (Off, SMAA 1x, FXAA, CMAA2, FSR 3.1 native AA), texture quality, and checkboxes for Shadows, Shadow Debug, Motion Vectors, Screen Shadows and Shorelines (some appear only when the feature is available). Switching AA off and the debug checkboxes on and off isolates whether an artifact comes from the scene pass or the composite.

### Terrain section

Terrain Draw, Terrain Wireframe and a surface debug-mode list. Switch to wireframe to separate geometry or tessellation problems from material and splat problems.

### Draw Packets section

Shows the static-prop draw-packet integrity counters: frame, packets **Emitted** versus **Expected**, distinct types, invalid ranges, overflow and material mismatches, plus a Type Inspector and a Selected Prop inspector (Ctrl+Shift+click a prop). If static props vanish, check that Emitted equals Expected and that nothing is flagged red; a mismatch points at the packet emission or batcher flush rather than a shader.

### Render Passes section

Pass switches rather than timing: Shadow Pass, Cloud Shadows, Draw Mechs and a Static Props Debug Mode selector. For per-pass milliseconds use the GPU Passes window or the Frame Inspector.

### GBuffer Preview section

A readiness readout only (scene target size, HDR colour, world normals, object IDs). It does not cycle through buffers; use the scene debug view in Renderer Features (below) and the Terrain surface debug modes instead.

### Env Gates section

Read-only table of a short, fixed list of gates (GPU driven, GPU cull, GPU cull substrate, GPU particles, material GPU, object-ID buffer, HDRI sky, render-pass-contract assert, ImGui) with an `[ON]`/`[off]` state. It confirms which of those fired on startup, which helps with "I set the var but it did nothing" shell-inheritance mistakes. It is not a list of every `MC2_*` variable.

### Debug Overlays section

Contains the Advance ProjectZ Overlay button, which cycles the ProjectZ overlay. It shows which objects use CPU-side depth projection versus GPU-derived depth. Anything in the hot zone that should not be there indicates a bridge path that escaped retirement.

### Terrain Tuning section (collapsed by default)

A large set of live terrain controls: tessellation, Phong smoothing, displacement, normal maps, material tint colours, per-material normal boost and tiling, POM, colour and tinting, cell-bomb noise, normals-from-height and the material colour classifier. Changes take effect immediately; no restart is needed. To keep a tuned look, use the Visual Tuning Profile section (Set as Mission Defaults) or Tune Mode, which write `data/visual_tuning.json`; see [the ImGui editing example](examples/imgui-editing/README.md).

## Renderer Features panel (`Ctrl+Shift+F`)

Source: `GuiRuntime/EditorInspector_sections.cpp` (`drawFeaturesWindow`).

A read-only four-column table: feature, env var, default and status. It has no checkboxes. Gates are read at startup, so to change one set it in the environment and relaunch. Retired names show greyed out.

Above the table is the **scene debug view**: a combo (Lit, Untextured clay, Albedo only, Normals, Lighting only, Wireframe) plus per-category visibility toggles (terrain, water, props and buildings, trees and foliage, mechs and vehicles, sky, fog and post). This is the fastest way to tell which category an artifact belongs to.

## Object Inspector panel (`Ctrl+Shift+I`)

Needs `MC2_OBJECT_ID_BUFFER` (default on) for picking. Ctrl+Shift+click an object to select it.

Source: `GuiRuntime/EditorInspector.cpp` and `EditorInspector_sections.cpp`. The window has a Copy All button and a camera-bookmark save.

### Object-ID section

Displays the object-ID pixel under the pick. The ID maps to a slot in the RenderWorld object table.

### Render Explain section

Given the picked object:
- Object type (static prop, mech, terrain tile, FX node)
- Mesh handle, material index, pipeline ID
- Draw-call slot, packet index, instance offset

If an object renders black or wrong, this section identifies which pipeline descriptor and material GPU table slot it used, narrowing the fix to one shader variant or one material row.

### StaticProp section

For static-prop hits: type index, type name, instance offset, texture layer, LOD level. Confirms the correct albedo is bound and the instance is in the expected slot.

### Render Spine section

Shows the DrawPacket chain for the selected object: sorted slot, global packet index, pipeline ID, material index, base instance. Compare against expected values when debugging dispatch ordering or multi-draw instancing issues.

### Mech section

For mech hits: mech index, node count, LOD, batcher slot. Shows whether the mech goes through the GPU batcher path or the legacy per-draw path. Experimental Mech Normals, Mech Lighting and Mech Snapshot sections follow it.

### Terrain section

For terrain hits: world position, tile row/column, cell row/column and terrain type. The Terrain Pass section below it shows the view-uniform binding state and the water debug mode.

### Shadow Pass, VFX Pass and Render Pass Contracts sections

Read-outs of the shadow pass, the VFX pass and the pass-contract state for the current frame.

### Material Inventory and Material sections

Material shows the GPU material table row for the selected object (albedo, normal/roughness/metallic handles and the KTX sidecar path when one is loaded). Material Inventory lists the loaded materials.

### Lookup section

Shows the lookup result for the current pick (mesh handle to material handle). It has no input box: select an object in the world to resolve it.

### Env Gates section (in inspector)

A short list showing `MC2_IMGUI`, `MC2_IMGUI_INSPECTOR` and `MC2_OBJECT_ID_BUFFER`.

## Common diagnostic workflows

### Object is invisible

1. Open the Object Inspector, Ctrl+Shift+click where the object should be.
2. If Object-ID returns 0: nothing was drawn there. Check the Draw Packets Emitted/Expected counters.
3. If Object-ID returns a valid ID but the object is black: shader or material issue. Check Render Explain, then the pipeline ID.
4. If Render Explain shows a wrong material index: material GPU table mismatch.

### Terrain flickering or seams

1. Renderer Features, scene debug view: switch to Normals, then Wireframe. Seams in normals or visible cracks in the wireframe point to a tessellation or adjacency issue.
2. Terrain section in Graphics Options: try the surface debug modes and Terrain Wireframe.
3. Terrain section in the Inspector: check the tile and cell under the seam.

### Shadow artifact (acne / peter-panning)

1. Post-Process: enable Shadow Debug to overlay the shadow debug map (or launch with `MC2_SHADOW_DEBUG_MODE`; see the gate table for values).
2. Toggle Shadow Pass in Render Passes to confirm the artifact is shadow related.
3. Adjust the shadow controls in Tune Mode (Ctrl+Shift+T) while watching the scene.

### Static props flicker or pop

1. Draw Packets section: watch the Emitted and Expected counters over several frames. They should be stable.
2. Launch with `MC2_STATIC_PROP_TRACE=1` (it is read at startup; the Renderer Features panel cannot toggle it) and check the log for admission and eviction churn.
3. Object Inspector, StaticProp: check the LOD level. If it thrashes, check the camera distance threshold.

### Performance regression

1. Open the GPU Passes window (Ctrl+Shift+G) or the Frame Inspector (Ctrl+Shift+P) to find the expensive pass.
2. Use the pass switches in Render Passes and the scene debug view categories to confirm which sub-pass changed.
3. Open Tracy for zone detail (compiled in by default; connect the Tracy profiler to the running process).

## Environment variable quick-set

Set before launching the exe (PowerShell):

```powershell
$env:MC2_DEV = "1"
$env:MC2_IMGUI_INSPECTOR = "1"
$env:MC2_RENDER_PASS_CONTRACT_ASSERT = "1"   # non-fatal render-pass scope tracker
.\mc2.exe
```

`MC2_RENDER_PASS_CONTRACT_ASSERT` reports pass nesting, ownership and missing-end violations as `[RENDER_PASS_CONTRACT v1]` lines. It does not abort. `MC2_RENDER_CONTRACT_ASSERT` is registered but nothing reads it any more.

See `docs/modding/renderer-feature-flags.md` for the flag list.
