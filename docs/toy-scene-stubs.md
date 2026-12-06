# Toy scene

The default-build `mc2_toy_scene` developer target uses the GameOS Vulkan device, shared scene buffers, and postprocess. It links the engine objects and owns a local orbit camera and frame loop. It does not construct a mission or simulate actors. It is excluded from release packages.

Run with stock data and compiled shaders in the working directory. For an off-screen capture, run `scripts/run_smoke.py --exe <path-to-mc2_toy_scene>` with `MC2_TOOL_CAPTURE` set to a PPM path. A data-free run uses a flat preview surface. `startup_scene_ms` measures time to first present.

| Feature | Scene input |
| --- | --- |
| Material preview | Sphere and plane through the Vulkan static-prop material pipeline. The picker lists loose KTX2 and TGA files under data and mods and accepts typed paths. Atlas BC5 normal and ORM maps load when installed. |
| P0 terrain | A 5 x 5 height patch from the mc2_01 shoreline with a constant preview colormap. |
| P1 mech | Stock Atlas TGL and its walk AGL feed the production mech and mover shadow passes. |
| P2 prop | Stock pine1 TGL feeds the static-prop and mover shadow passes. |
| Shader reload | Shader tuning opens the existing Tune Mode panel. Compilation uses `glslangValidator` from `PATH`. |
| P3 water | Stock mission water level and alpha bands feed the native cull and water draw over the patch. The patch omits the full-map shoreline sidecars and planar reflections. |

## Fast iteration (toy-scene-2)

One-line picture from a build directory with stock data: `./mc2_toy_scene --capture out.png --preset day|dusk|night --camera low|cinematic|mid|high|yaw,elev,dist [--frames N]`. It prints `startup_scene_ms` (start to first present) and writes a PNG. The scene is a mc2_01 shoreline patch with the Atlas mech, an autocannon turret, a searchlight, a lamp post and a tree, drawn by the production terrain, water, prop, mech and shadow passes with the mission lighting, fog and out-of-map shading.

Box: `py -3 tools/box_run.py --gpu auto -- toy:night:low` (row `toy:<preset>[:<camera>]`; the PNG lands in the run's report directory).

Shader hot reload: `--reload Water|Terrain --reload-at N` (implies `--tune`; the in-game tune panel also reloads). It needs `glslangValidator` on PATH and the GLSL next to the exe (`shaders/vulkan`).

## Look scenes (toy-scene-3)

Box row `scene:<patch|nightlamp|shoreline|detail>[:<camera|->[:<day|dusk|night|->[:<extra args, + for spaces>]]]`, e.g. `scene:nightlamp:lamp-low:night`, `scene:shoreline:shore-grazing:day:--phase+0`, `scene:detail:detail-grazing:day:--debug-view+10`. Bookmarks: lamp-low/grazing/pulled/top/mech, shore-low/grazing/mid/high, detail-near/mid/grazing/far. Options: `--time S` (scene clock), `--phase P` (shoreline swash step), `--yaw-rate`, `--no-glow`, `--mech auto|<name>`, `--mech-mode 0|1|2`, `--debug-view N`, `--fog-extent N` (0 = fog off), `--env NAME=VALUE`, `--no-eye` (crashes with a mech; do not use).
The scenes register a ToyCamera as the mission `eye` so the light pool, lamp shadows and tint producers run as in a mission; lamps register through the mission's own building/mover lamp paths and queue the cone glow, drawn by `VkSceneRenderer::renderLegacyGlow()`.
Known differences: box installs have no paks, props bind 1x1 placeholder textures (cyan), the colormap is synthetic, no field-store sidecars, no planar reflections, the RT lamp visibility path is not in this base, and on the box the day terrain renders much darker than the same ground in a mission (open, see lane report).
