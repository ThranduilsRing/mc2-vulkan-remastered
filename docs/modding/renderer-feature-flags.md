<!-- doc-status: current | reviewed:2026-12-08 -->
# Renderer feature flags reference

This page lists the `MC2_*` environment variables a modder or tester is most likely to need for the renderer: the features you can switch off to compare, the debug views, the logging switches and RenderDoc capture. Every default here was checked against [the gate table](../../Gates/gate_table.json), the list of every switch the engine reads. Names in [the retired list](../../Gates/retired_names.json) do nothing. The full list, with implementation notes, is [tier1_env_vars.md](../tier1_env_vars.md).

## Concepts

- **Set before start.** The game reads these once, when it starts. Set them in a Command Prompt in the game folder, then start `mc2.exe` from the same window. A `set` lasts only for that window.

  ```bat
  set MC2_DEV=1
  set MC2_SHADOW_ENABLE=0
  mc2.exe
  ```

- **`MC2_DEV=1` comes first.** In a normal start the game ignores almost every switch on this page. It reads them only when `MC2_DEV=1` is set too, which also turns on the developer and cheat keys. `MC2_LOG`, `MC2_DEBUG_KEYS` and `MC2_ACTIVE_MOD` work without it.
- **How a value is read.** Switches that are on by default turn off with `0` (any value that starts with `0`). Switches that are off by default turn on with `1`. A few turn on when set to anything at all; the tables say which.
- **Features ship on.** A switch that is on by default is a kill-switch for comparing or for working around a problem, not a setting to play with. Turning one off is not a supported way to play.
- **The panels show, they do not switch.** The **Renderer Features** panel (Ctrl+Shift+F) lists each feature, its variable, its default and its state, read-only. The **Env Gates** section of **Graphics Options** (Ctrl+Shift+G) and of the **Object Inspector** (Ctrl+Shift+I) shows a short list. Release builds include these panels.

## Visual features

| Variable | Default | What it does |
|---|---|---|
| `MC2_SHADOW_ENABLE` | on | Shadow maps on terrain and objects |
| `MC2_HDRI_SKY` | on | The HDRI sky |
| `MC2_GPU_PARTICLES` | on | GPU card and card-cloud effects; `0` stops these draws |
| `MC2_VEGETATION_CARDS` | off | Instanced ground vegetation patches; `1` turns them on |

## GPU-driven rendering

| Variable | Default | What it does |
|---|---|---|
| `MC2_GPU_CULL_SUBSTRATE` | on | The per-frame GPU frustum-cull data |
| `MC2_GPU_CULL` | on | Culling on the GPU |
| `MC2_GPU_DRIVEN` | on | GPU-driven terrain and water paths |
| `MC2_MATERIAL_GPU` | on | The GPU material table |
| `MC2_MATERIAL_GPU_SAMPLE` | on | Shaders sample the GPU material table |
| `MC2_OBJECT_ID_BUFFER` | on | The per-pixel object-id buffer that the Object Inspector picks from |
| `MC2_TERRAIN_INDIRECT` | on | Indirect terrain drawing |
| `MC2_TERRAIN_LIGHTING_GPU` | on | Terrain lighting on the GPU |

## Debug overlay and views

| Variable | Default | What it does |
|---|---|---|
| `MC2_IMGUI` | on | The Dear ImGui overlay: Graphics Options (Ctrl+Shift+G), Renderer Features (Ctrl+Shift+F), Frame Inspector (Ctrl+Shift+P), Tune Mode (Ctrl+Shift+T) |
| `MC2_IMGUI_INSPECTOR` | on | Click-to-pick in the Object Inspector |
| `MC2_SHADOW_DEBUG_MODE` | empty | Shadow debug view without ImGui: `1`, `2`, `s` or `d` show the shadow cascades, `m` shows motion vectors. Any other value prints `[SHADOW_DEBUG] ... (unrecognized, using OFF)`. The **Shadow Debug** control in Graphics Options does the same while the game runs. |
| `MC2_WATER_DEBUG_MODE` | `0` | Water debug view, by number |
| `MC2_VFX_DEBUG_MODE` | `0` | Particle billboard debug view, `0` to `5` |

## Logging and counters

These print to the game's output. To keep it, start `mc2.exe >stderr.log 2>&1` after `set MC2_LOG=1` (see [the how-to conventions](../howto/README.md#before-you-start-read-this-once)). Switch on only the one you need; several at once print too much to read.

| Variable | Default | What it prints |
|---|---|---|
| `MC2_MECH_BATCHER_STATS` | off; on when set to anything | Mech batcher instance counts each frame |
| `MC2_STATIC_PROP_TRACE` | off | Static props admitted and evicted |
| `MC2_FX_TRACE` | off | Particle effect events |
| `MC2_ABL_TRACE` | off; on when set to anything | The mission script interpreter |

For time per pass, use the Frame Inspector (Ctrl+Shift+P) or the GPU passes view in Graphics Options (Ctrl+Shift+G).

## RenderDoc capture

These work only when the game runs under RenderDoc, so that `renderdoc.dll` is loaded.

| Variable | Default | What it does |
|---|---|---|
| `MC2_RDC_CAPTURE_FRAME` | `0` (no capture) | Frame number to capture |
| `MC2_RDC_CAPTURE_PATH` | empty | Where to write the `.rdc` file |
| `MC2_RDC_EXIT_AFTER` | off; on when set to anything | Quit after the capture is written |

## Start-up and frame rate

| Variable | Default | What it does |
|---|---|---|
| `MC2_EDITOR_MODE` | off | Starts the editor interface. Must be exactly `1`. Cannot change while the game runs. |
| `MC2_VSYNC` | off | `1` turns vertical sync on |
| `MC2_FPS_CAP` | `90` | Frame-rate cap |

## Shaders

The renderer is Vulkan only. There is no supported way for a mod to replace shaders: the old OpenGL shader files are gone, and `MC2_SHADER_HOT_RELOAD` is a developer tool for the engine's own shaders, not a mod interface. Keep the game's `shaders` folder as it was installed.

## Retired names

These were removed and do nothing: `MC2_RENDER_WATER_FASTPATH` (the GPU water path is always on), `MC2_DISABLE_GOSFX`, `MC2_GPU_TRAIL_DISABLE`, `MC2_TERRAIN_CULL_WIDE`, `MC2_DEBUG_SHADOW_FRUSTUM`, `MC2_DEBUG_SHADOW_ZRANGE`, `MC2_DEBUG_SHADOW_STATIC` (use `MC2_SHADOW_DEBUG_MODE`), `MC2_LIGHT_COST_SPLIT`, `MC2_TERRAIN_COST_SPLIT`, `MC2_TOBJ_COST_SPLIT`, `MC2_MECH_LOD_TRACE`, `MC2_MECH_NODE_TRACE`, `MC2_TEX_LIFECYCLE_TRACE` and `MC2_WATER_DEBUG` (use `MC2_WATER_DEBUG_MODE`).

## Name patterns

| Pattern | Meaning |
|---|---|
| `MC2_*_TRACE` | Prints one line per event or per frame |
| `MC2_*_PARITY`, `MC2_*_PARITY_CHECK` | Checks that two code paths give the same result; for debugging only |
| `MC2_*_SELFTEST` | Runs a self-test once at start-up and prints PASS or FAIL |
| `MC2_*_LEGACY` | Goes back to the old code path; a temporary escape hatch |

## Examples

Compare a scene with and without shadows: start the game twice from the game folder, once as installed and once with:

```bat
set MC2_DEV=1
set MC2_SHADOW_ENABLE=0
mc2.exe
```

Capture frame 60 into `captures\scene.rdc` and quit, with the game started under RenderDoc:

```bat
mkdir captures
set MC2_DEV=1
set MC2_RDC_CAPTURE_FRAME=60
set MC2_RDC_CAPTURE_PATH=captures\scene.rdc
set MC2_RDC_EXIT_AFTER=1
```

## Related

- [tier1_env_vars.md](../tier1_env_vars.md): every `MC2_*` switch, and how to add one
- [rendering-overview.md](rendering-overview.md): the passes these switches control
- [debugging-render-issues.md](debugging-render-issues.md): find a render problem with the ImGui panels
- [Gates/gate_table.json](../../Gates/gate_table.json): the authority for every default
