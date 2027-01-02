# Toy scene: GPU cost stand-in for the game

WHAT: `tools/toy_scene/measure.py` runs the toy (or the game, off-screen, through `scripts/run_smoke.py`) at fixed poses and prints per-pass GPU milliseconds
from the engine's `[VK_GPU_PASSES v1]` timestamp lines (median over 120-frame windows, with min/max/MAD). `tools/toy_scene/compare.py game.json toy.json`
prints the per-toggle equivalence table (terrain, shadow resolve, SMAA, water, frame total; STRICT: a scope, toggle or pose missing from either side fails, `--optional SCOPE` allows a scope absent from both). WHY: a perf lane can iterate on a terrain shader in seconds instead of a ~2 minute game run.

```
py -3 tools/toy_scene/measure.py --gpu 2070 --poses inland_low,inland_mid --toggle hex_off --toggle detail_off --out toy.json
py -3 tools/toy_scene/measure.py --target game --install G:/mc2-installs/<lane> --gpu 2070 --poses inland_low --toggle hex_off --out game.json
py -3 tools/toy_scene/measure.py --ab base hex_off --repeat 3         # A B A B A B, delta with noise bounds
py -3 tools/toy_scene/measure.py --watch                              # one toy kept open: save a shader, the next window prints its ms
```
Per-pass report (PERF-17.1 done test: shadows, post, water within 15% on the bookmark set inland_low, close, inland_mid, shore_low):
`py -3 tools/toy_scene/toy_cost.py --commands --install <install>` prints the two measure.py runs; `toy_cost.py game.json toy.json --optional water --md toy_cost.md`
gates each pass on its cost (the ms its own toggle removes: shadows_off, post_off, water_refl_off) and prints the absolute base ms as INFO only.

Toggles: shader text patches (`detail_off`, `hex_off`, `pom_off`, `albedo_only`, `shadows_off`; compiled with the build's glslang + spirv-opt flags into a
private SPIR-V copy selected through `MC2_VULKAN_SPV_DIR`, the shipped shaders are never touched), options (`rt_sun_off`, `rt_tree_off`, `ground_ao_off`,
`aniso0`, `water_refl_off`, `water_detail_off`, `post_off`) through `MC2_OPTIONS_OVERRIDE`, `opt:Key=Value`, `ENV:NAME=VALUE`. A game run needs
`whose_mc2.py == 0` for the XTX; with the owner in a game use `--gpu 2070` for BOTH sides (the table below is all 2070 SUPER).

## Calibration

The toy draws 1.6x the game's pixel count (`--toy-pixel-scale 1.6`: a 1920x1080 game size runs the toy at 2432x1368). Without it the toy's terrain
deltas are 0.60-0.66 of the game's at every pose (detail_off -1.30 vs -2.07 ms, hex_off -0.81 vs -1.22 at inland_low), with it they are 0.92-1.01. This is a
cost scale, not a look match: the game view is a letterboxed band (the mission's cinematic bars) with forest and buildings, the toy a bare patch.

## Equivalence (RTX 2070 SUPER, 1080p game size, terrain pass = `VKIsl.Terrain.Patches`, delta = toggle minus base, ms)

| pose | toggle | game base | game delta | toy base | toy delta | toy/game | verdict |
| --- | --- | --- | --- | --- | --- | --- | --- |
| inland_low | hex_off | 3.905 | -1.220 | 2.399 | -1.228 | 1.01 | match |
| inland_low | detail_off | 3.905 | -2.066 | 2.399 | -1.897 | 0.92 | match |
| inland_mid | hex_off | 3.818 | -0.914 | 2.244 | -0.893 | 0.98 | match |
| inland_mid | detail_off | 3.818 | -1.756 | 2.244 | -1.632 | 0.93 | match |
| shore_low | detail_off | 3.855 | -1.978 | 2.376 | -1.871 | 0.95 | match |
| inland_low | ground_ao_off (frame span) | 6.470 | -0.361 | 4.303 | -0.440 | 1.22 | outside 15% |
| inland_mid | ground_ao_off (frame span) | 6.012 | -0.194 | 4.202 | -0.257 | 1.33 | outside 15% |
| inland_low | rt_sun_off (terrain) | 3.905 | -1.241 | 2.399 | +0.049 | -0.04 | cannot match |
| inland_low | shadows_off (terrain) | 3.905 | -1.663 | 2.399 | -0.043 | 0.03 | cannot match |
| inland_low | post_off (frame span) | 6.470 | -0.991 | 4.303 | -0.384 | 0.39 | does not match |
| shore_low | water_refl_off / water_detail_off | 5.902 | -0.233 / -0.127 | 4.274 | +0.013 / -0.003 | - | not measurable |

Game run to run noise on the base pass: 3.905 vs 3.965 (1.5%). Raw JSON and the per-scope diff were kept under G:/mc2-proofs/toy-cost-1.

## Shoreline parity (PERF-17.1 slice 5)

The old toy `shore_low` used a synthetic 64-world-unit grid and yaw 200. The normal static-shadow feed in
`tools/toy_scene/main.cpp` publishes heights and casters only on its 128-world-unit grid, so that shoreline never supplied
a static bake. The cost commands now read the mission patch at the game bookmark and yaw, from the same install.
The 49-vertex patch size is chosen so the patch stays inside the stock mission grid at the shore center; this was not
confirmed by a toy run in this slice. measure.py fails loudly if the mission terrain does not load at shore_low, so a run cannot
silently fall back to the synthetic scene.

Measured rerun (RTX 2070 SUPER, 1080p game size, toy pixel scale 1.6, HEAD e4b80ce407, mc2_01 install A:/mc2-seed/slot07; one run per variant;
[e4b80ce407, MEASURED], raw: E:/mc2-live/proofs/perf-17-1-rerun/{game,toy}.json, report toy_cost.md). A toy exe built before the engine moved
crashes (0xC0000005) at every pose: rebuild `mc2_toy_scene` (`py -3 scripts/ninja_build.py mc2_toy_scene`) before a measure run.

| pass (toggle) | inland_low | close | inland_mid | shore_low | verdict |
| --- | --- | --- | --- | --- | --- |
| post (post_off, post group), toy/game | 1.01 | 1.19 | 0.93 | 1.65 (-0.089 vs -0.054 ms, inside the 0.05 ms floor) | PASS |
| shadows (shadows_off, terrain pass), toy/game | 0.85 | 1.34 | 1.04 | 1.02 | FAIL at close only |
| shadows (shadow group) | no signal | no signal | no signal | no signal | NO SIGNAL both sides |
| water (water_refl_off, water group), toy/game | no signal | no signal | no signal | no signal (base 0.349 toy vs 0.238 game) | exception below |

Shadows root cause: `shadows_off` only patches the terrain shader's shadow term, so the shadow-map pass (the "shadow" group, 0.11-0.23 ms game, 0.09-0.17
toy) never moves under it on either side; the gate has nothing to compare there. The terrain-side saving matches at 3 of 4 poses; `close` is 1.34x (toy -0.438
vs game -0.328 ms) because the toy terrain base is 1.81x the game's there (toy 0.942 vs game 0.521 ms: the toy draws a full bare patch where the game's view is
letterboxed). Not fixed: the missing piece is a toggle that disables the shadow-map pass itself (a game-side option), not a toy input.

Water: the toy's water pass now costs 0.349 ms at shore_low against the game's 0.238 (1.47x; slice 4 had 0.022 vs 0.310), but neither side's
`water_refl_off` removes measurable time (-0.009 toy, -0.017 game), so the cost gate has no signal. The toy log still prints
`hdri DUMMY import` and `shore import: height=DUMMY mask=DUMMY versions=0/0`.

Water remains a named exception. `PatchWater::load` reads the mission's terrain and FIT water settings. The toy
`runPatch` feed still lacks the mission's high-resolution shore height and mask fields, the HDRI generation,
and the corresponding coast-derived wave-packet input. It can render water from its local recipes and fallbacks.
The earlier slice 4 `shore_low` water measurement was 0.022 ms toy vs 0.310 ms game. That result predates the
mission patch change. Water remains visible in the report with its measured verdict when both sides supply timings.

## What does not match, and why

- RT sun (PERF-17.1 slice 1, `toy-props-registry`): the toy now feeds its props through `GpuStaticPropRegistry` (submit + syncStaticProp on the first frame, then
  markVisibleChecked + flush each frame, as the mission's Tree/Bldg appearances do) and `--forest N` scatters N fixed-seed pines (`--forest-tree FILE` picks the type).
  `rt::scene::demanded()` is true in the toy, the TLAS is built (`[VK_RT_SCENE] publish tlas_instances=1007 ... live_no_blas=0`); `noteTerrain` is reached but only
  samples terrain for the SelfTest consumer, in the game too (`terrain_tiles=0` on both sides). Calibration: mc2_01 publishes 1004-1008 TLAS instances, so `--forest 1000`
  (+7 leaves of the 4 stock props) matches the count. The delta does NOT match yet: rt_sun_off moves the toy's terrain pass -0.31 ms (inland_low) / -0.28 (close) at any N
  (1000, 4000, 12000), the game's -0.70 / -1.41 (one noisy base run each; game rt_sun_off 1.04 vs hex_off/detail_off 2.17 at inland_low). The game TLAS is a different population:
  of its 1008 props only 275 are sun props (142 cutout, 48 alpha-cutout material rows) and 733 are sway trees (`dead_sway`), the toy has 1007 opaque sun props, 0 cutout rows
  (palm1/oak1 as forest tree also give cutout_rows=0). Next: make the toy trees take the alpha-cutout material route (and sway) so the any-hit cost exists.
  Shadow bake (`shadowReady`) is still missing: the terrain shadow term and `shadows_off` stay "cannot match" until slice 2 (toy-shadow-bake). Game numbers moved since the
  table above (HEAD d3171d1fb1, one run per variant, shared 2070: inland_low terrain 1.74 base, 2.19 hex_off, 2.17 detail_off, i.e. the toggles no longer separate from noise),
  so repeat both sides (`--ab`, `--repeat`) before reusing the table.
- Ground AO: right order of magnitude, 22-33% high on the frame span (the game spreads part of it outside the terrain scope).
- Post: SMAA1x matches (-0.24 vs -0.27 ms at 1080p) but the game's PostCAS/composite saving (about -0.7 ms, unscoped) is not reproduced.
- Water: the shoreline pose has no water in the game view (water pass 0.01 ms), so no water toggle was measurable; no water numbers are claimed. compare.py now compares `VKIsl.Water` and FAILS when a scope is missing (the strict gate); a pose that draws no water on both sides needs `--optional VKIsl.Water`.
- Props, mechs, VFX, fog: the toy has 7 props and 1 mech against hundreds in a mission; per-pass numbers for them are not comparable.
- Frame span: the game's GPU span overlaps async work, so it moves less than the pass delta (detail_off: pass -2.07, span -1.57); judge by the pass scope.

## Iteration time (measured on this box)

- Shader hot reload (`measure.py --watch`, edit `terrain_tier1.frag`, save): change detected 0.7 s after the save, first window with the new number about 2 s.
  Needs glslangValidator on the toy's PATH (measure.py adds the Vulkan SDK bin).
- One toy run for a number (`measure.py`, 4 windows, no game): 9-17 s wall; a full toggle set of 8 runs is about 90 s.
- Game run for the same number: 105-210 s each (E2E: deploy once, then one run per toggle).
- Toy C++ edit (touch tools/toy_scene/main.cpp, `scripts/ninja_build.py mc2_toy_scene`): 47 s compile+link, then a 10-17 s run.

- RT sun slice 1b (`toy-props-registry`, MEASURED, 2070, --forest 1000): the toy now loads stock props like a mission (`a_` textures are alpha, `SetTextureAlpha`), so the RT scene shows cutout_rows=2 / cutout_props=1002 (was 0). The toy `rt_sun_off` terrain delta did not move: -0.31 ms at 12 deg, -0.28 ms at 25 deg, identical for `--forest-radius` 1500 and 600 (logs G:/mc2-proofs/toy-props-1/toy_r1500-run.log, toy_r600-run.log). So neither cutouts nor tree density near the camera explains the game's larger delta (single noisy game runs about -0.7 / -1.4 ms; a quiet-GPU `--ab --repeat` game spread is NOT RUN, an owner game held the host). Sway stays 0 in the toy (game dead_sway 733) and is the remaining untested candidate.

## The `open` scene: no game file

- `mc2_toy_scene --scene open` starts with no game archive, no game texture and no mission tuning profile; it needs only the build and its compiled shaders.
- It is the shoreline-style synthetic patch (land, a beach, water) through the same terrain, water and shadow islands as `patch`; the sphere is the shadow caster.
- The ground colours are made in memory at start: height bands, a fixed checker and a fixed-seed noise (`generatedImage`), so two runs give the same pixels.
- After the first frame it prints `[TOY_OPEN v1] game_files=<n> generated=<n>`. `game_files` counts every open the engine's file layer served plus any game archive the toy opened.
- If `game_files` is above 0 the toy exits with code 4, so a public run cannot pass with a game file behind it.
- What it cannot show: the game's look. There are no game textures, detail normals, trees, mechs or props.
- Its pictures compare techniques with each other (a shader change, a shadow setting, a filter), never with the game.
- Use `patch` in a game install when the question is "does this match the game".
- Files opened by loose readers outside the engine's file layer (for example shader sources) are the build's own and are not counted.
- Run: `mc2_toy_scene.exe --scene open --headless --frames 12 --capture out.png` from a folder that holds only the exe and its shaders.
