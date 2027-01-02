# Headless mission load: presentation dependencies and the seam

Lane claude/arch-headless-load. Design context: .claude/cleanup/sim-kernel-design.md, "Presentation dependencies and the headless runner".
Status: stage 1 is built and proven. `--headless` (smoke mode only) boots a stock mission with no window, GPU device or audio, runs it to
`--ticks N` and exits 0. Proof (windowed run a vs headless run b, `tools/sim_determinism.py run <m> --duration 60 --ticks 900 --headless`):
mc2_03 and mc2_10 SIMID chains identical over 901 frames (graded/visual/strict, rng and animrng counts). Headless load took 14 s and the 900 ticks
1.3 s. The runner's gate verdict for run b is FAIL (vegetation/heartbeat checks are windowed render gates); the SIMID stream is still compared.

## 1. Where the boot touches presentation today

Order in gameosmain.cpp main(): `create_window` -> `initVulkanBackend` -> `gos_CreateRenderer` (gosRenderer, gosPostProcess, VK scene-readback
self-test) -> `GuiRuntime::Init` -> `gos_CreateAudio` -> `AssetScale::init` -> `Environment.InitializeGameEngine` (fonts, main-menu widgets,
textures) -> frame loop (`ExtractRenderSnapshot`, `draw_screen`, present). Mission load is `Mission::init` (code/mission_init*.cpp, mission.cpp),
run from the logic phase of the frame loop. Dependencies, by phase:

| Phase (Mission::init) | Presentation dependency | Does the sim read it? |
|---|---|---|
| initCoreSystems: `initTGLForMission` | TG pools, registers shape types with the render batchers | pool sizes only |
| initGameSystem*, initMissionFile, initTeams*, initPathfinding | FIT/ABL parse, no gos graphics | yes, all of it |
| initSkyAndTeamReset | sky number; skybox GenericAppearanceType (gamecam.cpp) | no |
| initTerrain | `land->init`: pak parse is sim (height, cost, overlays); terrain textures via gos_New*Texture, terrain-indirect and lighting-GPU buffers | height/cost/overlay yes; textures and lighting buffers no |
| initSpawnActors / initTerrainObjectsLoad | `appearanceTypeList->getAppearance` -> `*AppearanceType::init` loads TG_TypeMultiShape/TG_Shape, textures (mcTextureManager -> gos_NewTextureFromMemory/File), GPU batcher `registerType`; per object `Appearance::init` | yes, see section 2 |
| initGpuAndLighting | `gpu_cull::substrate_init/compute_init/readback_init`, `gos_terrain_lighting::mission_init`, `frameJobsInit` | no |
| initWeatherCamera | `Weather::init` (lightning/rain timers) and `GameCamera::init` (eye, light profile, sky) | weather deadlines yes; camera no, but `eye` is read by sim code (section 3) |
| initInterface | `MissionInterfaceManager::init`, tac map, mission screen FIT, widgets/fonts/textures, mouse cursor | selection and order ingress live here today: needed as a data object, not as widgets |
| initFinalizeGeometry | `refreshSimPose`, `snapshotMoverPoses`, `extractRenderSnapshots`; then `StaticProp::finalizeGeometry`, `GpuMechBatcher::finalizeGeometry`, light-bake prewarm, static shadow casters | first three yes (they seed the pose the sim reads); the rest no |
| Audio, any phase | `soundSystem->...` (objmgr_io 18 refs, missionbegin 9, mission.cpp 6, pause/resume in the clock path), `gos_CreateAudio`, Betty samples, video decoder | logical media completion must come from ticks (design doc), not the device |
| Per tick (not load) | `VkSceneRenderer::beginFrame` in `updateFrontEnd`, `userInput->update`, `eye->update` | camera/input feed `missionInterface->update` |

## 2. What the sim actually reads from appearances

Bounding box and radius (collision, selection, LOS); part/node layout and hardpoint positions (weapon origin, hit nodes, cockpit); animation
gesture durations and frame counts (gesture state machines, damage/fall timing); terrain footprint and `markMoveMap`/`markTerrain`;
`setObjectParameters`; `simPose`/`refreshSimPose`; `simulationOwned()`/`simulationAnimation()` (already split out by the sim-kernel work and
already hashed by SIMID under replay). It does NOT read texture handles, GPU vertex data, paint schemes, lighting, shadows, effects or decals.
Textures matter only indirectly: shape load can fail or substitute when a texture name cannot be resolved, so a data-only stub must keep the
same shape/FIT parse and skip only the texture/GPU half.

## 3. Suspected presentation reads inside the sim (firewall candidates)

By reading, not yet proven by a run; each needs a headless digest diff to confirm.
- `eye` (GameCamera) is a global read by sim code (update ordering in `Mission::updateFrontEnd`; weather/lightning use camera distance).
  Headless needs a camera object, or these reads must go through Environment (the design doc already says so for weather).
- `appearance->setObjectParameters(..., drawFlags, team, relation)` at load takes render-owned `drawFlags`.
- Anything keyed on render `frameLength` outside the tick clock (`frameRate < SMALL -> 4.0`); Mission::update banks it into fixed ticks, UI does not.
- Sound-driven state: `soundSystem->setIsPaused/clearIsPaused` in the clock path, `playBettySample` in MPlayer paths.

## 4. Proposed seam

Two stages. Stage 1 proves equality before stage 2 removes code.

Stage 1, null presentation (`--headless`, read once in main): skip `create_window`, `initVulkanBackend`, `gos_CreateRenderer`, `GuiRuntime`,
`gos_CreateAudio` and the draw/present half of the frame loop. Device access funnels through a few choke points to stub:
`gos_New*Texture`/`gos_DestroyTexture`/`gos_LockTexture` (counter handle; LockTexture returns a scratch buffer), `gos_CreateBuffer` and vertex
declarations, `gos_LoadFont` (glyph metrics for UI layout only), the `g_gos_renderer` pointer (guard or null-object), the
`GpuMechBatcher`/`StaticProp`/`gpu_cull`/`gos_terrain_*` init and finalize entry points (no-ops), and `soundSystem` (null object whose logical
durations come from asset headers). Appearances then run their normal `init`, so every value the sim reads is real and the digest cannot differ
by construction. Cost: tens of guard sites; the risk is stray `g_gos_renderer`/VK-context dereferences, found by running.

Stage 2, data-only appearance: once stage 1 is green, `getAppearance` under a load-mode flag creates the type with shape/FIT parse but no
texture/GPU/batcher registration. This removes the device dependency for real and is where the S1/S4 split (`simulationOwned()`,
`extractRenderSnapshots`) already points. No dummy bounds or hardpoints.

HUD: `MissionInterfaceManager` must split into an ingress/selection data part (stays) and a widget part (skipped headless). Largest single item;
overlaps the UI lanes.

Exit (done): `--ticks N` quits after N sim ticks, emits the clean summary and exits 0; `--duration` stays only the harness timeout.
Needs the fixed clock (`MC2_SMOKE_FIXED_TIMESTEP=1`, already set by the determinism runs). The budget is checked once per frame: exact at one
tick per frame (the harness clock), may overshoot under `--sim-speed N`. Run it via `run_smoke.py --ticks N`.

## 5. Remaining steps

1-3. DONE (stage 1, section 6).
4. Stage 2 data-only appearance; split MissionInterfaceManager; Environment-owned weather; logical media completion from ticks.
5. Harness capability proving presentation never initialized, before dropping the desktop/GPU lease.

## 6. What stage 1 actually needed (the stubs were fewer than the survey feared)

- main(): no `create_window`, `initVulkanBackend`, `gos_CreateRenderer`, GuiRuntime, `gos_CreateAudio`; no render half of the frame loop; no
  `GuiRuntime::NewFrame`/`gos_RendererHandleEvents`; no window/Vulkan/GUI teardown.
- `gos_CreateRendererHeadless`: a state-only `gosRenderer` (texture list, screen mode). Textures decode CPU-side and upload lazily at bind, so
  textures, shapes and appearances needed no stub at all: the normal appearance init ran and the digests match by construction.
- `gosAudio_*`: early returns when there is no `g_sound_engine` (CreateResource gives a null handle; channel play mode reads as stopped).
- Not yet proven: the other stock missions, saves, and that no sim state reads the stubbed audio play mode (mc2_03/mc2_10 never diverged).
- Gotcha: `GameOS/gameos/gos_smoke.cpp` contains NUL bytes, so Edit/Write refuse it and git calls it binary (`git diff --text`). Change it with a
  byte-level script (open 'rb'/'wb'), and write a backslash as `bytes([92])`; heredoc Python mangles `
` and ` ` in the replacement text.

## Two missions in one process
- `--then <stem>` (with `--ticks N`, `--duration` above 0 and the fixed clock; not with `--host`/`--join`): after N ticks of `--mission` the same process tears it down and loads `<stem>`, which gets its own N ticks and ready mark.
- It prints `[SMOKE v1] event=mission_change from=<a> to=<b>` and, once the second mission runs, `[SECOND_LOAD v1] from=<a> to=<b> ms=<n>` (from just before init through `Mission::start`; the first mission's teardown is not in it).
- B's `[SIMID v1]` rows are the rows after the `mission_change` line; a fresh `--mission <b> --ticks N` start is what they are compared with. Without `--then` nothing changes.

## The [HEADLESS v1] receipt
- A `--headless` run that ends by its tick budget prints, after `[SMOKE v1] event=tick_budget`: `[HEADLESS v1] mission=<stem> ticks=<done>/<asked> windows=<n> devices=<n> audio=<n> exit=<code>`. A windowed or shipped start never prints it; a run that ends any other way prints none, and the runner treats a missing line as a failure.
- The three counts are process-lifetime observations, not constants: `windows` counts the window handle the startup got plus every SDL or fatal dialog shown (`Platform/Dialog.cpp`); `devices` counts Vulkan devices born (`VulkanContext::init`, also the lazy path); `audio` counts opened audio streams (`gameos_sound.cpp`).
- The hidden window of the `sdlcheck` input-script command counts too (`gos_input.cpp`).
- Limits: the SDL window call in `gos_render.cpp` is seen through the handle it returns; the Windows crash dialog (`Crash.cpp`) is not counted, but it opens only in a crash, and a crashed run prints no receipt. The gamepad and joystick subsystems count as a window (SDL opens a message-only helper window for them; `gos_gamepad.cpp`, `gos_joystick.cpp`). SDL file and folder pickers (they need ImGui) and the default mixer open inside `MIX_CreateMixerDevice` are not counted: none runs in a headless start. The claim covers the tracked engine paths only.

## 7. Valid missions

Measured 2027-01-01 at commit 174f5ed243 (the install's mc2.exe was built from it), on DESKTOP-P1N69B5 (AMD Ryzen 9 5900XT, 16 cores, 64 GB), install pc-lane-04, stock data only. Tool: `tools/sim_determinism.py run <m> --duration 60 --ticks 900 --headless-both` (mc2_24: 2600 ticks), run a against run b, both without a window. Pass A uses `run`, not `check`: only 5 stock missions carry a committed pin, so the pin comparison is a separate question. Load s = engine `mission_ready` time, run s = `mission_quit` minus `mission_ready` (engine clock), mean of the two starts a and b of the pass-A pair. Pass B = one windowed run a against windowless run b (`--headless`).

| mission | pass A | pass B | waits-for-sound | media calls (playvideo / movie mode) | load s | run s |
|---|---|---|---|---|---|---|
| mc2_01 | PASS | PASS | waits-for-sound | 3 / 4 | 9.4 | 1.0 |
| mc2_02 | PASS | - | - | 1 / 0 | 19.6 | 1.7 |
| mc2_03 | PASS | PASS | waits-for-sound | 2 / 4 | 21.6 | 3.3 |
| mc2_04 | PASS | - | - | 5 / 0 | 22.0 | 3.1 |
| mc2_05 | PASS | - | - | 2 / 0 | 8.1 | 2.1 |
| mc2_06 | PASS | - | - | 0 / 0 | 5.8 | 1.9 |
| mc2_07 | PASS | - | - | 0 / 0 | 36.2 | 2.6 |
| mc2_08 | PASS | - | - | 0 / 4 | 53.9 | 3.9 |
| mc2_09 | PASS | - | - | 4 / 0 | 22.3 | 3.7 |
| mc2_10 | PASS | - | - | 8 / 4 | 12.2 | 3.9 |
| mc2_11 | PASS | - | waits-for-sound | 2 / 0 | 16.5 | 4.1 |
| mc2_12 | PASS | - | - | 0 / 0 | 14.6 | 3.3 |
| mc2_13 | PASS | - | - | 4 / 0 | 11.3 | 2.6 |
| mc2_14 | PASS | - | - | 2 / 0 | 14.5 | 4.7 |
| mc2_15 | PASS | - | - | 0 / 0 | 16.0 | 4.7 |
| mc2_16 | PASS | - | - | 0 / 0 | 8.7 | 2.2 |
| mc2_17 | PASS | PASS | - | 5 / 4 | 8.1 | 2.3 |
| mc2_18 | PASS | - | - | 0 / 4 | 13.6 | 4.3 |
| mc2_19 | PASS | - | - | 1 / 0 | 12.5 | 3.8 |
| mc2_20 | PASS | - | - | 0 / 0 | 9.1 | 1.9 |
| mc2_21 | PASS | - | waits-for-sound | 1 / 0 | 13.4 | 3.0 |
| mc2_22 | PASS | - | - | 0 / 0 | 16.8 | 5.8 |
| mc2_23 | PASS | - | - | 0 / 0 | 19.0 | 4.3 |
| mc2_24 | PASS | - | - | 5 / 0 | 14.3 | 12.3 |

Pass A: 24 of 24 stock missions PASS (identical SIMID chains over 901 frames, mc2_24 over 2601). Pass B: mc2_17, mc2_03, mc2_01 PASS (identical over 901 frames). Pass B missions are the three with the largest mission `.abl` of the passing ones (mc2_17 34862 bytes, mc2_03 27716, mc2_01 25369; source resolved: the stock `mc2_NN.abl` from the install's `mission.fst`, the corebrain and warrior libraries not followed).

Sound search: builtins `isplayingvoiceover` (asks whether the voice channel still plays; the only one of the script builtins that asks), and for film `playvideo`, `setmoviemode`, `endmoviemode`, `forcemovieend` (the table counts these; a movie-mode call is an unreviewed media dependency, not a proven wait). Also listed, not asks: `playspeech`, `playbetty`, `playsoundeffect`, `playdigitalmusic`, `playwave`, `stopvoiceover`, `setradio`. `isplayingvoiceover` occurs in mc2_01 (11), mc2_03 (5), mc2_11 (1), mc2_21 (1). Library sources reached only by name (warriors) were not followed.

Imported missions: UNTESTED. The install holds no mission from an import tool except the terrain fixture `gaea_peaks_01`, which is not a playable import; the player's own imported files are not in this install.

Valid: 0 of 24 stock, 0 of 0 imported. Repeatable (pass A, no sound wait; windowless repeats itself, not yet shown equal to the windowed game): 20 of 24 stock. A mission is `headless-valid` only with a matched windowed comparison and reviewed media dependencies: mc2_17 passed B but calls movie mode and `playvideo` (media dependency unknown), mc2_01 and mc2_03 wait for sound. mc2_10 has the windowed proof at the top of this document from another commit; it is not re-measured here and it calls movie mode.

Seconds (900 steps, windowless, starts a and b of each run, n = 3 starts per mission (the first three of the four a and b starts that the runs gave; the fourth is dropped, not selected by value); VSync does not apply; same machine):

| mission | load s per start | median load s | run s per start | median run s |
|---|---|---|---|---|
| mc2_01 | 10.9 / 8.0 / 7.8 | 8.0 | 0.8 / 1.2 / 0.9 | 0.9 |
| mc2_10 | 11.6 / 12.8 / 10.7 | 11.6 | 3.6 / 4.2 / 3.2 | 3.6 |
| mc2_24 | 13.6 / 11.2 / 12.2 | 12.2 | 5.3 / 6.0 / 5.5 | 5.5 |

Load seconds differ by up to 6 times between the two starts of one mission in pass A; the cause was not examined.

The run s of mc2_24 in the first table is for 2600 steps, in the seconds table for 900.

Machine-readable lines (`headless-valid` is empty for now; the tools read only these lines):

headless-repeatable: mc2_02
headless-repeatable: mc2_04
headless-repeatable: mc2_05
headless-repeatable: mc2_06
headless-repeatable: mc2_07
headless-repeatable: mc2_08
headless-repeatable: mc2_09
headless-repeatable: mc2_10
headless-repeatable: mc2_12
headless-repeatable: mc2_13
headless-repeatable: mc2_14
headless-repeatable: mc2_15
headless-repeatable: mc2_16
headless-repeatable: mc2_17
headless-repeatable: mc2_18
headless-repeatable: mc2_19
headless-repeatable: mc2_20
headless-repeatable: mc2_22
headless-repeatable: mc2_23
headless-repeatable: mc2_24
