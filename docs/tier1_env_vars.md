# Tier-1 instrumentation env vars

Dev preview capture: `MECH_PREVIEW_CHASSIS=<name substring>` selects the purchased chassis in mechbay/loadout harness runs; it does not replace its model or recipe. It is read once on first use and shared with the comma-separated chassis selection for the lance harness; set it before launch. `MECH_PREVIEW_CAPTURE=<chassis tgl stem>` selects the preview model, pauses rotation at 30 degrees and advances it at 1/60 s per update. With `MC2_SHOT_SCREEN`, `MECH_PREVIEW_FRAMES=N` (1..120, default 1) saves N frames spaced 15 updates (0.25 s) apart; subsequent paths append `.1.tga`, `.2.tga`, etc. Launch through `scripts/run_visual_capture.py --screen mechbay@60` or `--screen loadout@60`. These are capture controls, not feature gates.

> s68/P9: Retired GL sources are cited with Git object syntax (`8064c6930:path`) so the historical implementation remains inspectable.

> **STATUS: Re-audited 2026-12-05 against `Gates/gate_table.json` (409 rows) and `Gates/retired_names.json`: retired and nonexistent gate names pruned; defaults below follow the gate table. The table is the authority; this file is a Tier-1 subset. Bump this date whenever gates are added or edited below. Last edit 2026-12-22: MC2_TERRAIN_CLIFF_DISPLACE and _AMP.**

## Adding a new MC2_* gate (checklist)

Features ship ON. An `MC2_*` gate is only a temporary kill-switch for a risky change (default ON, `=0` turns it off), never a place to park unfinished work; a heavy visual feature ships ON with a player-facing graphics option instead of a gate (`CONTRIBUTING.md`, "Env-gate checklist").

1. Add a row to the typed gate table (`Gates/gate_rows_*.inc`, included by `Gates/gate_table.cpp`): rows are one per line, sorted by name, with a doc string of at most 160 characters. Renderer feature gates also register in `RenderCore/RendererFeatureRegistry.h` (`kFeatureTable` for a feature gate, `kAuxEnvVars` for a trace/aux var).
2. Read it with `gate::get<"MC2_X">()` (`Gates/gate.h`); a name that is not in the table does not compile. Use `gate::ScopedOverride` to set one from a test driver (`Gates/README.md`).
3. Run `py -3 tools/gate_gen.py --sync-verified` (marks rows verified iff a `gate::get<>` reader exists, rebuilds `gate_dump`, rewrites `Gates/gate_table.json` and the derived files, writes the new gate's own header `Gates/own/MC2_X.h` and includes it in the readers), then `py -3 tools/gate_gen.py --check`. Commit the new header too. `--write` alone only re-derives from the committed JSON.
4. Mark the gate `passthrough` in its `Gates/gate_table.cpp` row; `scripts/run_smoke.py` generates its passthrough list from those rows (the parent environment is inherited anyway, see below).
5. Document it here in `docs/tier1_env_vars.md`: default value, polarity, one-line effect.
6. Prove it with the one cheapest check that shows the change, and a single smoke-lite run if only runtime pixels can show it: `py -3 scripts/run_smoke.py --lite ...` (agent runs are off-screen). Merge readiness is SLIM PROOF (lane-rules §7) and `lane_merge.py --lint HEAD`.

## Player-path harness input (PLAYER-PATH-1)

- `MC2_INPUT_SCRIPT=<file>` — scripted input player for `scripts/run_player_path.py` (`tests/player_path/*.pp`). **Default: unset = inert** (one cached string test per frame). Set, the engine tails the file every frame and feeds mouse position/buttons and keys into the SAME state `gos_GetMouseInfo` / `gos_GetKeyStatus` / `gos_GetKey` report (`GameOS/gameos/gos_input.cpp` `ScriptPlayer`, `gameos_input.cpp` `gos_GetMouseInfo`), so the real GUI hit-testing and button handlers run. No OS input (no SendInput, cursor or focus), so it works unfocused, minimised or parked off-screen. Commands: `wait N`, `move X Y`, `down/up [l|r]`, `click X Y [l|r]` (800x600 canvas pixels), `key NAME`, `keydown/keyup NAME` (SDL key names), `shot PATH.tga` (Vulkan present readback), `mark TEXT`; each logs `[INPUT_SCRIPT v1] frame=N cmd=...`. Used with NO `MC2_SMOKE_MODE` and NO `MC2_BOOT_TO_*` shortcut, so movies decode and the front end is real.
- `MC2_SAVE_DIR=<dir>` — player-path harness only: replaces `~/.mechcommander2/savegame` (campaign saves AND the in-mission quick save `testgame.ims`) so a scripted run never touches the player's saves (`code/mechcmd2.cpp`). Default unset = the real folder. `scripts/run_player_path.py` always sets it to `<out>/<scenario>/savegame`, refuses to run otherwise, and FAILS the run if a `[SAVELOAD]` path is outside it or the real folder changed.

## Live data-contract guards (MC2-VERIFY-LIVE-1)

- `MC2_VERIFY_MODE` — mode for the live `MC2_VERIFY` guard family (`docs/verify-primitive.md`). `log` (**default**): shadow-log `[VERIFY]` lines to stderr + crash-bundle ring, continue; `[VERIFY] mission-end fires=N` counter at Mission::destroy. `fatal`: STOP with message + crash bundle + hard terminate (exit 0xE0564631). `off`: exactly-legacy (silent, guarded degradations skipped). Smoke-allowlisted.

## Cursor / focus hands-off for automation (SMOKE-NO-CURSOR-STEAL-1)

- `MC2_NO_CURSOR_GRAB` — suppress **all** OS-cursor manipulation by the engine: the window-creation mouse grab (`SDL_SetWindowMouseGrab` + Win32 `ClipCursor` clamp to the client rect, re-asserted on every `FOCUS_GAINED`/resize/move), and every pointer warp through `gos_SetMousePosition` → `SDL_WarpMouseInWindow` (notably the tutorial `guiFrozen` path in `missiongui.cpp`, which recenters the pointer **every frame**). Also sets `SDL_HINT_WINDOW_NO_ACTIVATION_WHEN_SHOWN=1` so the game window does not steal keyboard focus on show.
  **Default: suppression is ON whenever `MC2_SMOKE_MODE` is set** — i.e. every agent-driven smoke / visual_verify / capture / screenshot harness gets it for free (they all set `MC2_SMOKE_MODE=1`; `scripts/smoke_lib/runner.py:83`). Interactive launches (neither var set) keep exactly the legacy behavior.
  `=1` forces suppression on even for an interactive launch; `=0` forces it **off** even under smoke (escape hatch, e.g. reproducing a grab-dependent bug headlessly). Evaluated once and cached (`gos_CursorControlSuppressed()`, `GameOS/gameos/gameos_input.cpp`).
  **Scope, stated so it cannot drift again (META4-CLOSE-1):** this flag governs the **cursor and show-time activation only**. It does *not* remove the taskbar button or the Alt-Tab entry, does not make the window refuse keyboard focus, and does not suppress the crash dialog. Those are keyed on `gos_NoUserPresentRequested()` — `MC2_WINDOW_OFFSCREEN` or `MC2_SMOKE_MODE` — because there is no window a user could be looking at in those cases. Between `ffebf5e87` and `META4-CLOSE-1` the union was used, and an interactive `=1` launch really did lose all four; that is fixed, and this paragraph is the contract.

## Window never on the visible desktop (NOFOCUS-HARDEN-1)

- `MC2_WINDOW_OFFSCREEN` — create the SDL window **hidden at (-32000,-32000)** and keep it there, so an agent-launched engine window never occupies visible desktop area at *any* point in its lifetime.
  **Default: OFF** for `MC2_WINDOW_OFFSCREEN` — the engine-side polarity is opt-in, and unset means exactly-legacy interactive behaviour.
  Reader: `window_offscreen_requested()` in `GameOS/gameos/gos_render.cpp` (`e && e[0] && e[0] != '0'`, evaluated a single time and cached). `=1` enables; `=0` disables.
  **Why not the old poller.** The previous design created the window at `options.cfg` size in the middle of the desktop and relied on an external 250 ms Python poller (`smoke_lib/nofocus.park_window_offscreen`) to move it away *afterwards* — which guarantees a multi-second desktop-covering flash on every launch, measured live at 1719x995 on a 1707x960 desktop. Post-hoc repositioning is the wrong shape: the only way a window is never seen is for it never to be created anywhere visible. The poller is now a **backstop only**, for deployed exes built before this change (where the var is inert).
  **What it does:** position is correct at `SDL_CreateWindow` time (`SDL_WINDOW_HIDDEN` + explicit offscreen origin, so the `CreateWindowEx` HWND never lands on a visible pixel); re-asserted immediately before the single `SDL_ShowWindow`; re-asserted **synchronously** from `resize_window()` and `set_window_fullscreen()` — the path `prefs.applyPrefs()` → `gos_SetScreenMode` takes during boot, which is what used to undo a one-shot park; and **fullscreen is refused outright**, because a fullscreen window has no position that hides it.
  **No pixel effect.** The GL drawable keeps its full size, so `glReadPixels`/FBO readback — the golden visual-capture path — is unaffected, unlike minimizing (which makes SDL throttle and can zero the drawable). Golden capture resolution is preserved, so window *size* stops mattering.
  **Harness side:** `scripts/smoke_lib/nofocus.py` applies it via `OFFSCREEN_ENV` from `apply_env(offscreen=True)`, which is the parameter's default for agent launches. Three delivery paths do **not** go through `apply_env` and set it themselves, because a var the launcher never delivers is the same as no fix at all (NOFOCUS-FINISH-1): `smoke_lib/runner.FORCED_ENV` (the tier-1 smoke path — its own `STARTUPINFO` + `Popen`), `run_visual_capture.py` (env built by `mc2_env_pin.build_pinned_env`, so the var is also in `mc2_env_pin.HARNESS_CONTROL` or the deny-by-default scrub removes it), and `tools/tracy_capture_compare.py` (own `Popen`). `scripts/check-background-launch.py` RULE 2 and RULE 8 fail the build if any of them stops delivering it.
  **`show_window` is orthogonal.** An offscreen window is neither `SDL_WINDOW_MINIMIZED` nor `SDL_WINDOW_HIDDEN`, and `gameosmain.cpp`'s 10 ms background throttle keys on exactly those two flags — so a perf capture can be offscreen *and* unthrottled. `nofocus.spawn`/`run` therefore keep `offscreen` at `True` even when `show_window=True`; the old `offscreen = not show_window` coupling silently put perf-run and menu-oracle windows back on the user's desktop.
  > **CAVEAT — desktop-composite harnesses.** Any harness that screenshots the **desktop composite** (`pyautogui`/`mss`/`PIL.ImageGrab`) rather than reading the engine FBO gets *no pixels* from an offscreen window and would capture the user's wallpaper — a confident wrong visual verdict, which is worse than a visible window. Those call sites are enumerated in `check-background-launch.COMPOSITE_CAPTURE_FILES` (8 today) and must pass `offscreen=False`; RULE 6/RULE 7 keep the list honest in both directions. Declaring it is not being granted it: `nofocus.apply_env` raises `DesktopOccupancyRefused` unless the session is user-present (`MC2_HARNESS_ALLOW_FOREGROUND=1`), so an agent run aborts instead of blessing wallpaper. Converting a harness to the engine capture path (`MC2_VISUAL_CAPTURE` / `MC2_SCREENSHOT_PATH` on the Vulkan backend) retires its entry.

## Force all units visible for automated captures (FORCE-ALL-VISIBLE-1)

- `MC2_FORCE_ALL_VISIBLE` — mark **every** unit (mechs, ground vehicles, elementals/infantry, all teams) fully visible and sensed, bypassing sensor/contact gating so nothing in a capture is hidden, blip-only or faded out.
  **Why it exists:** agents repeatedly graded frames in which the unit under test was hidden or mid-fade, producing false negatives — a ghost-cone leak passed verification at four bookmark poses purely because no mover happened to be mid-fade in view, and vehicle-lighting lanes repeatedly captured scenes containing no visible vehicle at all.
  **Hiding is not one mechanism, it is three**, and this gate defeats all of them at their single source in `BattleMech::update` / `GroundVehicle::update` (`mc2_vis::forceVisibleOverride`, `mclib/vis_semantics.h`):
  1. **`alphaValue` faded to 0** — the *actual* hide for blip-only enemies (`code/mech.cpp`, `code/gvehicl.cpp` contact branches), honoured by ordinary leaves via `MC2_DRAWALPHA`. Note that `setVisibility(true,true)` is called on **every** contact branch, so the `visible` flag is **not** the real mechanism.
  2. **`sensorLevel`** — drives the blip-shape draw (`1..4`) and the `sensorLevel == 0 || sensorLevel >= 5` emission predicates. It is written only inside the `isOnGui` arm, so it can otherwise retain a stale value indefinitely. Forced to `5`: the only value satisfying both that predicate and the stricter `sensorLevel > 4` one (`mech3d.cpp` anubis pointLight), and it suppresses the blip shape in favour of the real mesh.
  3. the legacy **`visible`** flag — set for completeness.
  It additionally short-circuits the four `mc2_vis` predicates (`meshDrawn` / `knownToPlayer` / `emitsLight` / `selfLit`) and the `cone_glow.cpp` guards, so a forced-visible unit also emits and is lit.
  **Default: ON whenever `MC2_SMOKE_MODE` is set** — every capture harness gets it for free, since `run_smoke.py`, `run_visual_capture.py`, `capture_baseline.py`, `quick_shot.py`, `mech_shot.py`, `smoke_with_screenshots.py`, `renderdoc_capture.py` and `camera_sweep_smoke.py` all share `scripts/smoke_lib/runner.py`. Same shape as `MC2_NO_CURSOR_GRAB` above.
  `=0` forces it **off** even under smoke; unset + no smoke = normal interactive fog of war, unchanged. Engine-side default is OFF.
  > **CONSEQUENCE — read this before grading a capture.** A smoke capture is **no longer a fog-of-war-accurate frame**. Any test that specifically validates sensor, contact, or visibility behaviour **must** set `MC2_FORCE_ALL_VISIBLE=0`. This applies in particular to lane `VISIBILITY-SEMANTICS-1`, which owns the visibility/emission/self-lit predicate redesign and needs the OFF path for its own verification.

## Crash-soak harness (MC2_SOAK_AUTOWIN)

- `MC2_SOAK_AUTOWIN=1` — with a campaign booted via `MC2_BOOT_TO_BAY`, auto-launches each mission from logistics (no clicks), auto-wins it, lets the campaign auto-advance, and repeats until `campaign-complete`. Emits `[SOAK]` stdout markers (autowin/advance/launch/campaign-complete). Default OFF = byte-identical.
- `MC2_SOAK_WIN_AFTER_SEC=5.0` — scenario-time seconds before auto-win fires (default 5.0). Only consulted when `MC2_SOAK_AUTOWIN` is set.
- `MC2_SOAK_SALVAGE_TRADEMOVER=1` — ISSUE-42a repro fixture. With `MC2_SOAK_AUTOWIN` + `MC2_SOAK_KILL_ENEMY`, runs the REAL mid-mission salvage-craft flow (recover / setStatus(SHUTDOWN,force) / tradeMover / orderPowerUp — the exact missiongui.cpp VTOL sequence) on ONE disabled enemy mech at 80% of the win timer, so the Phase-3 `[SOAK] salvage-in-loadbay` check verifies `LogisticsData::setMissionCompleted`'s recovered-mech carry-over branch instead of the Phase-2 `addMechToInventory` shortcut. Emits `[SOAK] salvage-trademover name=… variant=… pilot=…`. Default OFF = byte-identical.

## ABL compile safety

- `MC2_ABL_COMPILE_FATAL_REPRO=<absolute-path>` — negative-test hook. During ABL initialization, preprocesses the supplied malformed fixture; expected result with default settings is an attributable `[ABL_COMPILE_FATAL]` refusal before mission load.
- `MC2_ABL_SKIP_ERRORED_MODULES=1` — playability escape hatch: permits mission load but skips execution of every module with compile errors. Takes precedence over compile-fatal so bad third-party brains remain contained rather than crashing the VM.

## Feature gates (RendererFeatureRegistry.h kFeatureTable)

- `MC2_COLORMAP_KTX2` — BC7 KTX2 atlas. Default **ON**. Kill=`=0`. Bake: `py -3 scripts/bake_colormap_ktx2.py`.
- `MC2_TERRAIN_CACHE` defaults to **1**. The main Slang terrain pass caches ground material in world space. The images use about 511.5 MiB before allocation overhead. Set **0** for live shading without cache resources or **2** to tint each cache level for debugging. GLSL, reflections, and devices without the required budget or image support use live shading. Missing cache shaders or failed cache setup also fall back to live shading.
- `MC2_TERRAIN_CACHE_DETAIL` defaults to **2** for live near-field normals and material AO. **1** adds only high-frequency detail and **0** uses cached detail alone. `MC2_TERRAIN_CACHE_TEXEL` defaults to **50** hundredths of a world unit at the finest level.
- `MC2_TERRAIN_CLIFF_DISPLACE` defaults to **1** (TERRAIN-CLIFF-DISPLACE S1; on by default since 2026-12-22, owner-approved at amplitude 60; **0** restores the flat cliffs). On gives impassable cliffs within 2500 wu real vertex relief: LOD0 blocks holding cliff cells with nothing to stand on (no walkable ground, road, cement, building or tree beside it) draw a dense mesh (8 wu a vertex, 16 past the UINT16 limit) pushed out along the macro normal by the cliff scan height, fading out at the cliff foot and with the block's own detail level; the cliff POM depth shrinks only by the share the vertices carry, and only when the rock layer has a height. Main view only; sim, MOVE, shadows and RT keep the flat surface.
- `MC2_TERRAIN_CLIFF_DISPLACE_AMP` defaults to **60** (world units, clamped 0..64; 0 = off): the outward cliff relief amplitude of `MC2_TERRAIN_CLIFF_DISPLACE`.
- `MC2_COLORMAP_CPU_RETIRE` — free cpuColorMap after atlas upload. Default **ON**. Side effect: retires the CPU *dirt-displacement* half of `MapData::terrainElevation()` (its GPU counterpart, `gos_terrain.tese`, has had no reachable draw since `75b8ebef`). The *Phong* half of the same block is retired separately by `MC2_CPU_PHONG_RETIRE`.
- **options.cfg `CpuPhongRetire`** (this was the env gate `MC2_CPU_PHONG_RETIRE`, deleted 2026-10-12: the value is now the options.cfg key `CpuPhongRetire`, read once at startup; `=0`/`=1` in the text below means `FALSE`/`TRUE` (or the number); `MC2_OPTIONS_OVERRIDE="CpuPhongRetire=<value>"` sets it for one run without editing the file) — CPU-PHONG-RETIRE-1. Retires the CPU Phong-smoothing term in `MapData::terrainElevation()` (`mclib/mapdata.cpp`). Default **ON** (kill-switch; `=0` restores the exact legacy term). That term existed only to mirror the GPU TES `shaders/gos_terrain.tese:101-108`, which stopped being drawn at `75b8ebef` (2026-06-29) — the ground is now rasterized by `8064c6930:shaders/terrain_lod_chunk.vert`+`.frag`, VS+FS with no TCS/TES, which Phong-smooths nothing. ⚠ **USER-VISIBLE**: unset changes where every object sits on every map wherever the ground curves. Measured offline on the real tier1 `.pak` heightfields: mean |Δ| 0.58–1.35 wu, p99 3.8–6.4 wu, max 12.7–18.9 wu (1 wu = 0.2 m → up to ~3.8 m), 19–49 % of positions over 1 wu; exactly zero on planar ground (flat *and* uniform slope), zero-mean, so objects float on some cells and sink on others. ⚠ **Not smoked** — engine launches were hard-blocked in the authoring lane; needs a tier1 run + click-through before merge. Paired-site drift guarded by `scripts/check-cpu-gpu-cogating.py`.
- `MC2_OPTIONS_OVERRIDE=Key=Value,Key=Value` - test channel for the options.cfg render options (`Gates/render_options.h`; keys: PostCAS, PostCASSharpness 0..1, TonemapMode 0..3, ShadowCSM, ShadowBoundedNearFit, PropShadowReceive 0..1, ShorelineLegacySuppress, CpuPhongRetire, StaticPropAmbient, StaticPropIblSh, StaticPropIblSunRotate, StaticPropIblSunRotateFloor 0..2, StaticPropPbr, SunAxisFix, SunElevationFix, VfxSoftParticles, VfxLitParticles). Applied over the file by `CPrefs::applyPrefs()`, never written back by `CPrefs::save()`; booleans accept TRUE/FALSE/1/0. A garbage, non-finite or out-of-range value (in the file or here) is rejected with one `[OPTIONS v1] event=rejected` line and the default stays. The smoke matrices and capture drivers use it instead of editing the install options.cfg.
- `MC2_OPTIONS_LAYOUT=three|dense` - HUD-UI-10.2 mock layouts of Options > GRAPHICS for the owner's pick (`GuiRuntime/GraphicsPanelLayout.h`): `three` = DISPLAY | QUALITY + PERFORMANCE | EFFECTS + PILOT, `dense` = two columns at a smaller font. Default unset = the shipped two-column layout, unchanged. Dev/capture selector only; retire (retireBy 2027-03-31) when the picked layout becomes the default.
- `MC2_VIEW_UNIFORMS` — ViewUniforms UBO. Default **ON**. Kill=`=0`. Requires restart.
- `MC2_SHADOW_ENABLE=0` — dynamic shadow caster pass. Default **ON** (kill-switch). **Corrected 2026-07-30 (GATE-DEFAULT-TRUTH-1): this line said "Default OFF" and was wrong.** Both GL readers implement default-ON (`gos_static_prop_batcher.cpp:8717`, `gos_mech_batcher.cpp:1112` — `!(v && v[0]=='0')`), so `=1 vs unset` A/Bs were comparing ON against ON. ⚠ **The VK reader disagrees**: `vulkan_post_screenfx_native.cpp:760` is opt-in `== 1`, so a default *Vulkan* session takes no dynamic caster pass. Known parity defect, deliberately not flipped blind.
- `MC2_IMGUI=0` — ImGui overlay. Default **ON** (kill-switch; reader `GuiRuntime/GuiRuntime.cpp:88`).
- `MC2_IMGUI_INSPECTOR=1` — inspector panel. Default **OFF**. Requires `MC2_IMGUI`.

## OpenGL-correctness campaign gates (2026-06-22, RENDER-BACKEND-SEAMS)

All default-OFF/inert unless noted. See `docs/render-backend-seams/opengl-correctness-ledger-1.md`.

- `MC2_STATIC_STALE_DROP_FATAL=1` — opt-in `abort()` on a registry stale-frame drop of an already-drawn range (CI/bisection teeth for the black-tree-bug class).


## Vulkan-prep seam (VULKAN-CONTRACT-MANIFEST-ARC)

Vulkan gates. Readers in `GameOS/gameos/vulkan_*.cpp`; `MC2_VULKAN_SPV_DIR` is read by every VK island loader.

- `MC2_VULKAN_SPV_DIR=<path>` — override the compiled-`.spv` directory the Vulkan islands and the present object load from. Default = `shaders/vulkan`.
- `MC2_VULKAN_VALIDATION=<preset>` — enable the `VK_LAYER_KHRONOS_validation` layer + debug-utils messenger in the Vulkan context and present object, selecting a validation **preset** (VULKAN-VALIDATION-PRESETS-1). Default **OFF**. A Vulkan smoke run with it set grades the layer's messages (`[VK_VALIDATION v1]`, error = red bucket `vk_validation_error`): see `docs/vk-validation.md`. Presets:
  - unset / `0` / `off` — validation OFF (unchanged legacy behavior).
  - `1` / `core` / present-but-empty — core validation only (backward-compatible with the historical bare `=1`).
  - `sync` — core + `VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT`.
  - `gpu-assisted` — core + `VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT` (+ reserve-binding-slot). May need extra plumbing/extensions; fails soft if the layer can't honor it.
  - `best-practices` — core + `VK_VALIDATION_FEATURE_ENABLE_BEST_PRACTICES_EXT` + the 18 BestPractices-AMD checks (the preset sets `VK_LAYER_ENABLES=VALIDATION_CHECK_ENABLE_VENDOR_SPECIFIC_AMD` and `VK_LAYER_DUPLICATE_MESSAGE_LIMIT=200` before `vkCreateInstance`; teardown logs `validation-warning: amd_canary_missing` if neither AvoidImageToImageCopy nor ClearImage-color was reported). May emit best-practice **warnings** (logged as `validation-warning:`, non-failing) — probe still passes.
  - `debug-printf` — core + `VK_VALIDATION_FEATURE_ENABLE_DEBUG_PRINTF_EXT`. May need extra plumbing; fails soft.
  Extra features chain into `VkInstanceCreateInfo.pNext` via `VkValidationFeaturesEXT`. Unknown value → falls back to `core` + warns. Resolved preset name is logged at startup. Only ERROR-severity validation messages fail a probe; WARNING-severity ones are visible but non-failing.
### The VK gate model (VK-P14 GATE-CONSOLIDATION-1)

The VK shared-GBuffer scene arc's gates are organized into four classes. **The default flip (done 2026-10-17, lane 2 session 51) toggled exactly ONE name: `MC2_VK_SHARED_GBUFFER`.**

- **Umbrella** — `MC2_VK_SHARED_GBUFFER` is retired: the Vulkan scene path is unconditional and `=0` is ignored (the engine logs a `[RENDER_BACKEND]` line, `GameOS/gameos/render_backend_select.cpp`).
- **Safety gates (INDEPENDENT — not umbrella members)** — the verification-only gate (`MC2_VK_GPU_TIMESTAMPS`, default-OFF) and the island init-failure policy (no env; `GameOS/gameos/vk_island_fail_policy.h`). A verification/robustness gate stays orthogonal to the feature so it can be toggled during a soak without disarming the path. **Island init failure:** before its readiness gates (VK context / shared GBuffer not born yet) an island retries next frame; past them a failure logs one `[VK_ISLAND_INIT]` line, retries once on a transient VkResult, then is fatal for the required islands (mechs, terrain, props, water, shadows) through `mc2::fatalBackendFailure`, or leaves the optional effect off (fog, screen effects). There is no GL fallback.

- `MC2_VK_SHARED_GBUFFER` — **retired; read only to log that `=0` is ignored.** The shared-GBuffer Vulkan scene path (every island, the direct chain, native post/composite, present tail and HUD) is always on; the gate table row (`Gates/gate_table.json`) keeps the name registered so a stray `=0` is reported rather than silently dropped. Former per-member gates are retired; the history is in `docs/gate-history.md`.
- `MC2_VK_POST_SCREENFX` - **kill switch, ON under the VK umbrella since 2026-10-15** (rung 8.3, VK full-ownership ladder; `=0` turns the VK passes off; with the umbrella off the GL passes run untouched). Renders the **cloud-shadow + shoreline-foam** postprocess passes natively on the shared engine VulkanContext via `vulkan_post_screenfx_native.cpp`: cloud-shadow samples shared scene depth and multiplies into shared scene color0 in place; shoreline samples shared scene normal and brightens foam in place. Zero copies, zero CPU readbacks, no private VkDevice. Per-pass bisect sub-gates `MC2_VK_POST_SCREENFX_CLOUD` / `MC2_VK_POST_SCREENFX_SHORELINE` can force individual passes back to GL. The **screen-shadow** pass (`MC2_VK_POST_SCREENFX_SHADOW`) is part of this gate: it samples the cascades the VK shadow island produces and shades the object pixels (mech bodies in the shadows of the casters). Receipts: `vk_post_screenfx_native` debug-state section (`postscreenfx_used_vulkan`, `cloud_frames`, `shoreline_frames`). **`=0`: the VK passes are off.**
- `MC2_VK_GPU_TIMESTAMPS=1` — **verification-only diagnostic, default OFF** (NOT an umbrella member). Adds `vkCmdWriteTimestamp` GPU timestamp brackets (3 stamps: pass-start / draws-start / pass-end) around the **terrain** and **mech** island render passes so the coarse CPU `draw_us` (which spans record + submit + `vkWaitForFences`) can be split into real **GPU pass execution time** vs **CPU submit/fence-wait**, and within the GPU pass into **setup/clear/load** vs **draws**. VK 1.1 core, **no device feature required** (only the queue-family `timestampValidBits` + `limits.timestampPeriod` gate it — MoltenVK-clean); no pipeline-statistics query (that would need a device feature the shared engine context does not enable). Header-only helper `GameOS/gameos/vk_gpu_timestamps.h`. Emits a `[VK_TERRAIN_ISLAND]`/`[VK_MECH_TIER1] GPU_TIMESTAMPS samples=… gpu_pass_us=… gpu_setup_us=… gpu_draw_us=… (cpu_draw_us=… incl. record+submit+fence-wait)` line at island teardown (EMA over the run). **Gate OFF (or timestamps unsupported) = zero query commands recorded, byte-identical render path.** **VK-GPU-ZONES (always on since vk-gpu-timers; the gate now only arms the two island brackets above):** `GameOS/gameos/vk_gpu_profile.cpp` always arms its per-frame timestamp ring (no env needed; the overlay is the ImGui "GPU Passes" window, Ctrl+Shift+G, which also holds the "Freeze culling camera" debug toggle, `gos_cull_freeze.h`) and brackets EVERY render pass and compute dispatch group (shadow static/dyn, terrain, overlay, mech, props, legacy, water, sky, vfx, post fog/shadow-resolve/cloud-shore/HZB build+cull, actor cull, terrain cull compute, present ImGui/HUD/composite) and logs `[VK_GPU_PASSES v1] frame=N n=120 span_ms= sum_ms= unattributed_ms= | <VKIsl.Pass>=ms(xcalls)...` every 120 frames (span = first stamp to last stamp of the frame, sum = the scopes added, unattributed = the gap). The same scopes feed Tracy GPU zones (one Tracy Vulkan context on the graphics queue, collected once per frame; recorded only while a profiler is connected) and VK_EXT_debug_utils command-buffer labels (instance extension now enabled whenever the loader offers it, so RGP/RenderDoc/Nsight show named passes and the existing object names).
- `MC2_VK_SHADOW_INTEROP` — **kill switch, ON under the VK umbrella since 2026-10-15** (`=0` turns every VK shadow producer off; `MC2_VK_CSM_ARRAY_INTEROP` / `MC2_VK_CSM_FULLMAP_INTEROP` are the same kind of switch for the cascade array and the full-map cascade). Since the same date the island casts the mechs too (`vulkan_shadow_mech_casters.cpp`), records the frame's passes into one command buffer and submits it once with no CPU wait (`mc2_vk_shadow_island_submit_frame`), and the single dynamic map is recorded only when a frame has no cascades; the historical text below describes the first GL-consuming version (VK-P8a). The **second Vulkan GEOMETRY region** and the **first VK-PRODUCES-DEPTH region** (water was GL-produces/VK-consumes; shadow reverses it): renders the **dynamic static-prop shadow-caster depth** in Vulkan (`GameOS/gameos/vulkan_shadow_island_live.cpp`) into an **exportable D32** `VkImageResource`. GL binds that shared D32 in place of `gosPostProcess::getDynamicShadowTexture()` and samples it via the **UNCHANGED** hardware `sampler2DShadow` `calcShadow()` path (`36544d925:shaders/include/shadow.hglsl`) — lighting up the **vk2gl back-channel** (`glVkToGlSem` / `glInteropWaitFromVk`) for the first time on a geometry region: the VK submit **SIGNALS** vk2gl, GL **WAITS** it, then samples (the hardware-compare-over-imported-D32 path proven by the since-deleted `tools/vk_shadow_sampler_probe`; recover from tag `archive/dead-infra-2026-10-09`). **Feed** (VK-P8a STEP 0, `.claude/VK-P8a-STEP0-CASTER-FEED-NOTE.md`): the CPU `GpuStaticPropInstance` vector (`dynShadowSet`, 112B each) the GL path already builds each frame is **memcpy'd** into a VK instance SSBO; the shared static-prop VBO/IBO are copied **ONCE per map** into VK-owned buffers (`mc2_shadow_island_get_geometry_feed`). **Pipeline**: depth-only, **LESS forward-Z** (NOT reverse-Z — matches the GL dynamic shadow map, `glClearDepth(1.0)`), cull **None**, `depthBias` set per-frame to `glPolygonOffset(shadowBiasFactor_, shadowBiasUnits_)` **EXACTLY** (the parity **STOP-watch** — bias divergence = acne/peter-panning). Reproduces `shadow_static_prop.vert` (former GL source, removed in s63) math bit-for-bit (`pos*M` row-vector → Stuff→MC2 swizzle → `lightSpaceMatrix*`). **BORROWS** the shared engine `VulkanContext` (`ensureEngineVulkanContext`) — no second device, no `volkLoadDevice`; **REQUIRES `MC2_RENDER_BACKEND=vulkan`** (**fail-soft to the GL shadow path** when the context is absent/invalid). Depth surface zero-copy; **forbidden DEPTH-readback counters hard-asserted ==0**. Surfaced in the `[VK_SHADOW_INTEROP]` health line + `vulkan_shadow_island` dump section: `interop_active`, `vk2gl_sem_active`, `used_interop`, `inst_records`, `type_runs`, `forbidden_*` (==0). Golden-parity oracle = interop-ON vs the GL shadow baseline on a shadow-visible deterministic bookmark (`MC2_SMOKE_FIXED_TIMESTEP=1`); the VK-produced shadow must match byte-exact or within a documented depth-precision floor (water ±1-LSB / SSAO `highangle_wide` precedent). **P8a scope** = opaque static props, single map (foliage-alpha + tessellated-terrain casters = P8b, bone-skinned mech casters = P12). **Gate OFF = byte-identical GL shadow path.**
- `MC2_SHADOW_DEBUG_MODE=N` — **debug viz, default 0 (off).** One-shot terrain-frag debug view (1 normalLight, 2 sun dir, 3 static shadow, 4 dynamic shadow, 5 combined shadow, 6 albedo, 7 sun N.L, 8 normal) that bypasses the composite; CSM-BLACKOUT-RECON-1. Read in `vulkan_terrain_island.cpp` `fill_frame_ubo` (shared by the terrain and VK-PARITY-OVERLAY-1 overlay passes). **Unset = byte-identical.**
- `MC2_TERRAIN_SNOW_BRIGHTNESS_DAMPEN=<float>` — **default `0.78`**; multiplies detected-snow terrain albedo (`snowBrightnessDampen` in `terrain_lod_chunk.frag`). Single reader `gos_TerrainSnowBrightnessDampen()` in `gos_terrain_lod_chunk.cpp`, shared by the GL uniform upload and the VK terrain feed (VK-PARITY-F3). Pre-existing knob; listed here because the reader moved.
- **VK-PARITY-F1 legacy-shape island (no env var of its own).** `GameOS/gameos/vulkan_legacy_shape_island.cpp` owns the legacy `mcTextureManager::renderLists` CPU-lit `gos_VERTEX` loops (ground vehicles, blob shadows, non-terrain alpha nodes, additive effect/headlight-cone nodes) under the VK umbrella; it is armed exactly when the mech island is (`MC2_VK_MECH_TIER1` + `MC2_VK_SHARED_SCENE_DEPTH`). Gate off = those loops draw through GL byte-identically. Without it vehicles are invisible under VK.

## Top-level render backend selector (VK-P13-SELECTOR-1)

- `MC2_RENDER_BACKEND` (legacy) — **read only to report an ignored value.** The engine renders on Vulkan only: any value, including `gl`/`GL`, is ignored and a `[RENDER_BACKEND]` line says so (`GameOS/gameos/render_backend_select.cpp`; `Gates/gate_table.json`). The MFC editor is Vulkan too and keeps only a private GL context for the host window. With Vulkan, the engine creates the shared `mc2vk::VulkanContext` used by native geometry, native postprocess, and present-tail paths; the retired private-device postprocess islands are no longer part of the dispatch model. A failed context creation is fatal (see "VK init failure policy"). Device-birth proof surfaces in `[VK_ENGINE_CONTEXT]`.
- `MC2_VULKAN_VALIDATION=<preset>` (also documented under the probe seam above) selects the validation preset for the engine `VulkanContext` (`sync` = core + synchronization-validation, used for the `=vulkan` device-birth proof).

### VK present-pixel capture oracle (VK-FIELD-ORACLE-1 / VFX-5/8, all Trace-kind, default OFF)

The OS/PrintWindow grab of a VK swapchain returns only the clear colour, and the GL scene-FBO screenshot is empty under shared-GBuffer — so these are the ONLY true-backbuffer capture path under `MC2_VK_SHARED_GBUFFER`. All require `MC2_VK_PRESENT_VERIFY=1` (the light-cadence readback tick).

- `MC2_VK_PRESENT_DUMP_PPM=<path>` — dumps the FULL composited present image (`sharedImg`, the RGBA8 backbuffer VK blits to the swapchain) to a PPM (P6) on each verify tick. Headless, non-disruptive. `EnginePresentVk::verifyReadbackContent`.
- `MC2_HDR_PROOF_DUMP=<prefix>` — developer Trace knob; in HDR, writes `<prefix>.frame-N.f16.raw` (little-endian bottom-up RGBA16F scene, relative to paper white) and `<prefix>.frame-N.sdr.ppm` (top-down RGB8, output transform mode 0, scene only). Both copies come from frame N in one readback submission; the reference draw samples the same scene with the same viewport and constants. Requires `MC2_OPTIONS_OVERRIDE=SpatialAA=0,TonemapMode=0`, `MC2_RENDER_SCALE=1`, normal view; unsupported configurations log a refusal and produce no pair. `MC2_VK_PRESENT_DUMP_FRAME=N` sets the earliest proof frame. Mode 0's deterministic per-pixel `ignTriangle` dither in `shaders/vulkan/output_transform.slang` is disabled only in the proof pipeline (specialization constant 1); shipped SDR retains its original dither. The reference is stored in F16 before RGB8 quantization. Compare with `py -3 tools/compare_hdr_capture.py <prefix>.frame-N.f16.raw <prefix>.frame-N.sdr.ppm`; exits nonzero if any below-paper-white pixel differs by more than 1/255. HDR harness captures and screenshots now receive an sRGB8 paper-white preview composed with the separate UI layer, without PQ readback.
- `MC2_VK_PRESENT_DUMP_FRAME=N` — static frame pin for the PPM dump: capture once at the first verify tick with `g_mc2FrameCounter >= N`. gameosmain extends the verify-tick window to `[N, N+600)` so a pin past the initial 600-frame verify stretch still fires (an unpinnable pin silently reported "PPM never wrote" on a HEALTHY present path — the 2026-07-12 grey-regression false clue; fixed `8c56eafb`).
- `MC2_VK_PRESENT_DUMP_ON_FIRE=1` — DYNAMIC fire-event pin (VFX-5). With `MC2_FX_FORCE_SPAWN=loop` the fixture's FIRST volley arms the PPM capture ~0.5s (30 frames) after itself (`g_mc2FxFireCaptureFrame`), so the capture always lands mid-volley — no static-pin roulette against a mission's intro/scenario clock. Ignored when `MC2_VK_PRESENT_DUMP_FRAME` is set (static pin wins).
- `MC2_VISUAL_CAPTURE_ON_FIRE=1` — GL twin of the above (VFX-8). The engine visual capture (`MC2_VISUAL_CAPTURE_FRAME/_DIR`, smoke mode) triggers at the same fixture-armed fire frame instead of the static pin, so GL-vs-VK weapon-class pairs capture the same fire-relative instant on both backends.
- **Capture recipe gotchas:** `MC2_LOG=1` or all game stdout/stderr goes to NUL; PPM dump path must be ABSOLUTE (mission load chdirs); never combine `MC2_SMOKE_MODE` with the PPM oracle (VK present never runs under it, and standalone smoke mode needs `--mission` double-dash). For the full HUD headless, `MC2_SCREENSHOT_PATH` (Vulkan backend) reads back the presented frame, HUD included.

### VK init failure policy (owner ruling 2026-10-16; supersedes VK-FAILSOFT-DISARM-1/2)

There is no GL fallback. With the Vulkan backend (the default), a Vulkan context or device that cannot come up, a build without `MC2_VULKAN`, a present path that is not VK-owned, or a present init that keeps failing on a visible drawable for ~60 s calls `mc2::fatalBackendFailure`: it logs `[RENDER_BACKEND] FATAL: ...`, shows a message box (skipped for automated runs: `MC2_SMOKE_MODE`, `MC2_NO_LAUNCHER`, `MC2_SMOKE_SEED`, `MC2_HEARTBEAT`, `MC2_CRASH_FAST_EXIT`) and exits with code 3. `MC2_VK_FORCE_FAIL=1` exercises it. `mc2vkgate::umbrellaOn()` is a read of `MC2_VK_SHARED_GBUFFER` that is false under `MC2_RENDER_BACKEND=gl`.
Present-level transient failures (zero surface extent while minimized, `NATIVE_WINDOW_IN_USE`) still DEFER present init and retry from the frame loop; the session stays VK. Mid-run present failure tears the present stack down and re-enters the deferred-retry path. While deferred the frame loop does NOT GL-swap (a GL SwapBuffers on the shared HWND holds the WSI binding and starves the VK swapchain retry).

## In-mission HUD modernization (IN-MISSION-HUD-IMGUI-SCOPE-1)

- `MC2_HUD_READABILITY_V1=1` — slice A, data-first HUD readability. Substitutes the next-size-up retail D3F font atlas at the single font-resolve choke point (`gui/afont.cpp` `aFont::loadFont`) for the worst-offender in-mission HUD fonts (help / objectives / info-window name+components / vehicle-tab costs / pause window / hotkey overlay), and brightens the disabled vehicle-tab label color (`code/controlgui.cpp` `renderVehicleTab`, stock `0xff7f7f7f`). Text code always renders at scale 1.0 — size lives in the atlas — so no layout/hit-test change. Default **OFF** = byte-identical.
- `MC2_HUD_IMGUI_TABS=1` — slice C, data-driven command-bar tab registry (`code/hudtabregistry.{h,cpp}` + wiring in `code/controlgui.cpp`). Replaces the hardcoded 3-tab model (enum-consecutive `TACMAP_TAB..VEHICLE_TAB` + hand-written cycle table) with an ordered registry: render/update dispatch, help text, isOverTacMap, click mutual-exclusion, and TAB-hotkey cycle all route through it; the stock 3 tabs keep their legacy ControlButton chrome and PRESSED-bit sync. Presence-gated; pin-to-legacy shared with the slice-B helper. Default **OFF** = every legacy branch runs unchanged (registry registered but never consulted).

## Frame-graph executor + backend-iface seam (RENDER-FRAME-GRAPH ARC)

- `MC2_RENDER_PASS_ORDER` — default **OFF** (`=1` enables) resource-order audit.
- `MC2_SNAPSHOT_MECH_EXTRACT` — default **OFF** (`=1` enables) observe-only mech snapshot.
- `MC2_VIEWMODE_FRAMEWORK` — default **OFF** (`=1` enables) presentation controls, initially Visual; `=0` disables them.
- `MC2_TACTICAL_ARC_OVERLAY` — default **OFF** (`=1` enables) selected-unit range/facing overlay.
- `MC2_OVERLAY_TILE_HIRES` — defaults to 256px overlay probes, falling back per file to stock tiles; `=0` selects the stock path.

- `MC2_FRAMEGRAPH_DRYRUN=1` — frame-graph dry-run mode (`render_contract.cpp` `dryrunEnabled()`). Default **OFF**. Value must be `'1'`.

- `MC2_HZB_BUILD` - default ON. Same-frame native Vulkan depth pyramid and render-only static-prop occlusion. Exact MIN footprints, per-object LOD; `=0` keeps every color instance. The GL reducer/probe and separate native opt-in gate are retired. See `docs/hzb-visibility-mvp.md`.

## SPFLUSH cost-split decomposition (SPFLUSH-COST-SPLIT-1)


## Mission interface cost-split (MISSION-INTERFACE-PERF-1)


## TRACKV CPU perf kill-switches (2026-06-03)

- `MC2_STATIC_PROP_SNAPSHOT_FILL_DIRTYONLY` — default **ON** (flipped after Tracy proof). STATICPROP-SNAPSHOT-FILL-DIRTYONLY-1 gate.
  - unset/1: on clean `registryGeneration` AND `cullRecordVersion` (vs cached), skip Fill + WriteLoop and `memcpy` the cached rows into the snapshot arena (`Extract.SP.CleanCopy` zone); per-prop diagnostic counters restored from cache. Dirty frames run the legacy path and refresh the cache. First ~10 frames after mission load rebuild while cullVer settles — win is steady-state. **Tracy (user, mc2-win64-water):** `ExtractRenderSnapshot` median 1.68ms→36.7µs (−97%); `Extract.SP.Fill` 1.15ms + `WriteLoop` 159µs → gone, replaced by `CleanCopy` ~15µs.
  - 0: legacy full rebuild every frame (`fillStaticPropSlots` + per-prop WriteLoop) — kill-switch.

## Shadow tuning

- `MC2_STATIC_PROP_BUILDING_SHADOW_REBAKE_TEST_DESTROY_AT_FRAME=<N>` — deterministic repro hook (test-only): at frame N, inflict lethal damage on the first live building via the real `Building::setDamage` API to drive the rebake trigger above for before/after capture proofs. Unset = no-op.

### Dynamic CSM (reworked 2026-06-16 `8d36b37d`/`b8f764b6`/`13e96cc9`/`ead760df`)

- **options.cfg `ShadowCSM`** (this was the env gate `MC2_SHADOW_CSM`, deleted 2026-10-12: the value is now the options.cfg key `ShadowCSM`, read once at startup; `=0`/`=1` in the text below means `FALSE`/`TRUE` (or the number); `MC2_OPTIONS_OVERRIDE="ShadowCSM=<value>"` sets it for one run without editing the file) — master cascaded-shadow-map toggle. Default **ON** (2026-06-18, `8ff13a36`); opt out with `=0`.
- `MC2_SHADOW_MECH_SOFT` — mech self-shadow softness (wider PCF penumbra + terminator smoothstep so flat low-poly facets fade instead of flip + raised floor). Default **1.0**, clamp [0,4]. Object self-shadow is now per-type via GBuffer1.a mask: terrain skip / static-prop NO self-shadow / mech soft (`3253d582`).

- `MC2_VISUAL_TUNING_FILE` — path to an alternate visual-tuning JSON, consumed by the profile reader (`visual_tuning_profile.cpp:301`). Overrides the built-in profile values for every registered tuning key (`aoRadius`, `aoStrength`, `aoBias`, and the rest), which makes it the **zero-rebuild grading path** for look tuning: set the file, relaunch, confirm the `[VisualTuning] applied N keys` line. Not a renderer gate — a tuning-input path; unset = built-in defaults. Documented and smoke-allowlisted by SSAO-BLUR-1 after it was found to have a live reader but **no registry entry, no docs entry, and no `run_smoke.py` passthrough** — meaning any smoke-driven tuning sweep silently graded the built-in defaults instead of the supplied file.
- `MC2_LIGHT_POS_COLUMN_FIX` — **DEFAULT-ON as of VEHICLE-LIGHTING-PATH-1** (`=0` reverts). Its prior "1/255, sub-perceptual" measurement **no longer characterises this gate**: that was taken at sun-dominated fixture poses, where the only meaningful contributor is the INFINITE sun — which has no position term and is structurally immune to this bug. It measured the one condition under which the fix cannot matter. It is load-bearing now that vehicles carry a populated light row, since vehicles are ground-level movers sitting close to exactly the classes this breaks (POINT explosions/bolts, SPOT turret lamps and guard-tower cones). Needs re-measurement at vehicle-adjacent night poses. LIGHT-POS-COLUMN-1: delivers the object-path light's **world position** to the GPU. `Stuff::AffineMatrix4D` is 3 columns × 4 rows indexed `entries[(column<<2)+row]` (`mclib/stuff/affinematrix.hpp:141`), so `BuildTranslation` puts the world translation at `entries[3]/[7]/[11]`, and `BuildRotation` only rewrites rows 0..2 (`affinematrix.cpp:162-194`) so the producers (`bdactor.cpp:3435`/`:3673`, `carnage.cpp:742`, `turret.cpp:917`, `weaponbolt.cpp:1451`) really do leave a correct position there. `GatherLightsParameters` (`mclib/vk_object_light_gather.cpp`) memcpys those 12 floats — landing translation at GPU floats `[3]/[7]/[11]`, i.e. `m[0].w`/`m[1].w`/`m[2].w` under column-major mat4 — then **explicitly zeroes floats `[12][13][14]`**, which is exactly what every consumer decodes as the light origin (`shaders/include/lighting.hglsl:246,256,274`; `shaders/vulkan/mech_tier1.vert:110,117,124`; `shaders/lightgrid_build.comp:112`). **Net effect in the shipped build: every object-path POINT / SPOT / INFINITEWITHFALLOFF light is evaluated at the world origin**, so its falloff tracks distance-from-origin instead of distance-from-lamp. **Fixed at the upload, not in the shaders**, because `GatherLightsParameters` is the single chokepoint feeding all seven read sites across GLSL, SPIR-V and compute (one edit, no SPIR-V rebake) — and because it *cannot* double-correct: the shipped upload is the constant `(0,0,0)`, which carries no information for any consumer to be compensating with. Unaffected: `lightDir` is gathered separately via `GetLocalForwardInWorld` and was already correct; AMBIENT uploads Identity and returns before reading position; INFINITE has no position term. The CPU mirror (`mclib/msl.cpp:1792`) reads POINT position from the *different* `TG_Light::direction` field, so this gate moves the GPU path **toward** the CPU path. Default **OFF** → zeroing branch taken → upload byte-identical to the shipped build.
- `MC2_CLOUD_SHADOW` — cloud-shadow pass. Default **OFF** (opt in with `=1`). Reader: `GameOS/gameos/gos_postprocess.cpp:502` early-returns false when unset. Documented as **ON** until ENV-DROP-CLOSE-1 (2026-07-30).

## GPU cull readback diagnostics


## Always-on / safety

- `MC2_DESTROY_TRACE=1` — per-destruction lifecycle snapshot
- `MC2_HEARTBEAT=1` — stderr heartbeat per second
- `MC2_XFORM_PARITY_FATAL=1` — abort when F1-3C clip-space parity probe fails (ViewUniforms.worldToClipGL vs legacy terrain MVP, max_diff>1e-5). Default **OFF** = log-only. Host counterpart: `tests/unit/test_xform_convention.cpp` (XFORM-CONVENTION-HARNESS-1).

## Load-phase timing (LOAD-PHASE-FACTS-1)

- Always-on, no gate — cheap wall-clock phase marks recorded during `Mission::init()`/`Mission::start()` (`code/mission.cpp`, `GameOS/gameos/gameosmain.cpp`). Emits per-phase `[MISSION] t=…s phase=…` lines plus one consolidated `[LOAD_PHASES v1] total=…ms phase1=name:ms …` line at `mission_ready`. Phases: `setup_tgl_ready` (TGL pool init), `terrain_ready` (FST/pak parse + terrain load/prime), `actor_spawn_ready` (mover/vehicle/part object init), `texture_prewarm_ready` (terrain-object load + static-prop residency prewarm), `gpu_finalize_ready` (geometry finalize + indirect-buffer build + light-bake prewarm), `mission_ready`.

## Load-time / logistics gates

- `MC2_SMART_LOAD` — **default ON** (SMART-LOAD-DEFAULT-ON-1). Defers mech-bay data (components/pilots/variants CSV + `Object2.pak` parse + first availability pass) until the first mech-bay accessor touches `LogisticsData`, instead of eagerly loading it as part of campaign init. Kill-switch: `MC2_SMART_LOAD=0` restores legacy eager `LogisticsData::init()` (byte-identical to pre-flip behavior). Only affects the interactive splash->logistics->mech-bay flow (`Logistics::initializeLogData()`, `code/logistics.cpp`); smoke/tier1's `justStartMission` direct-mission-start path never touches `LogisticsData`, so this gate has no effect on smoke `mission_ready_ms`.

## Combat / AI gameplay gates + probes (GitHub-issue batch 2026-07-16)

- `MC2_CALLED_SHOT_FIX` — ISSUE-9 called-shot effectiveness (gameplay gate, default **ON** since 11-20; `=0` restores stock). Since combat-rules-1 it is a kill-switch over the live GameRules `CalledShots` rule (read per call from `mc2::rules::current()`): `=0` forces Classic regardless of the rule; otherwise Off (aim dropped for both sides in `Mover::calcAttackChance`, `BattleMech::fireWeapon`, `GroundVehicle::fireWeapon`), Floors (this entry) or Classic (stock). `PilotSkillWeight` (0-200 %, 100 = unchanged) scales the gunnery skill in `calcAttackChance` and `Turret` to-hit. (The FINAL aimed chance has an absolute floor Head 30 / Arm 45 / Leg 50 percent, never above the unaimed chance; balance in `code/called_shot_floor.h`.) S1 (`code/mover_attack.cpp Mover::calcAttackChance`): floors the aimed-shot chance modifiers at Head 0.30 / Arm 0.45 / Leg 0.50 (stock gamesys.fit values 0.08/0.15/0.20 leave a head call at the 5% clamp for most engagements; data value wins if a mod sets it higher). Sharpshooter +20 and the 5–95 clamp are unchanged. S2 (`code/weaponbolt.cpp deliverAimedAreaHit`, single-player only): a successful AIMED area-effect (LRM) hit delivers its located damage to the called location; the splash explosion still plays but is cosmetic (0 damage). Stock behavior replaces located damage with a randomly-located explosion ("Hit or MISS, its the same!").
- `MC2_AIMED_FIRE_FIXTURE=1` — ISSUE-9 headless called-shot probe (`code/warrior.cpp MechWarrior::updateActions`, default OFF = byte-identical). Every home-team mech without an active combat order is issued an aimed-HEAD attack at the nearest live enemy mech via `orderAttackObject` with COMMANDER origin (the only origin that installs the tac order — and the aim location only flows from `curTacOrder`); re-issues as targets die (2 s global throttle). Emits `[AIMED_FIRE v1] event=order wid=… tgt_wid=… dist=… res=…`. Pair with `MC2_DIAG_TAGS=…,COMBAT`: the COMBAT `hit` events now carry `"loc"` (mech body index, 0 = head) so the hit-location distribution can be A/B'd with `MC2_CALLED_SHOT_FIX` on/off.
- `MC2_FIRE_DECISION_TRACE=1` — ISSUE-17 fire-refusal instrumentation (default **OFF** = byte-identical; requires `MC2_DIAG_TAGS=…,COMBAT`). NO behavior change. Two event families in the COMBAT JSONL stream:
  - `nofire` (`code/warrior.cpp combatDecisionTree`): emitted once per combat update (0.25 s cadence) when a combat order is active but no weapon fired. Fields: `wid`, `tgt_wid`, `ord` (tac-order code), `result` (`weaponsStatusResult`), per-gate weapon tallies `rd`/`am`/`rn`/`lk`/`ch`/`hot` (not-ready / out-of-ammo / out-of-range / not-locked / no-chance / too-hot), `los` (direct lineOfSight probe — splits LOS from fire-arc within `lk`), `dist`.
  - `firegate` (`code/mech.cpp fireWeapon`): emitted at each silent non-zero early return — `site` ∈ `status`/`body`/`ready`/`terrain`/`dead_target`/`no_target`/`range`/`shots`/`node_recycle` — i.e. the decision tree said FIRE but the weapon silently skipped.
- `MC2_BRAIN_FREEZE_TRACE=1` — per-tick decision-state stderr trace at the end of `MechWarrior::runBrain` (`code/warrior.cpp`), default **OFF** = byte-identical. One `[BRAIN_FREEZE_TRACE]` line per warrior per brain tick: `wid`, `brainState`, `curTacOrder.code`, `movePath.numSteps`, `moveState`, `hasBrain`, plus the ISSUE-10 stall-classification fields: `orderState` (0=GENERAL/1=PLAYER/2=ALARM — pinned at 2 = escape-tile alarm loop), `mainGoal`/`goalWID` (goal-plan divert target: turret/gate/wall capture that never completes), `genOrder` (`tacOrder[ORDERSTATE_GENERAL].code` — brain/FSM emitted an order vs ABL stall), `pos=(x,y)` (position delta over ticks = path-but-not-moving class) and `lastMoveErr` (`LastMoveCalcErr` — no-path class). High volume: one line per warrior per tick; use short runs.

## META-FIX recurrence-proofing gates (batch 1, 2026-07-16)

- `MC2_LOG_FILE_RESOLVE` — design E tier 3 (`mclib/file.cpp`, parsed at `InitModSearchPaths`), default **OFF** (`0`). `=1`: level-1 stdout tags (`[mod]`/`[mod-miss]`) + shutdown summary `[file-resolve] opens=N misses=M` (opens = successful `File::open` resolutions; misses = full-ladder misses incl. `fileExists` probes). `=2`: level 1 plus a JSONL resolve trace (layer ∈ `mod:<id>`/`base-loose`/`base-strip`/`fastfile`/`cd`/`MISS`) to `MC2_RESOLVE_TRACE_FILE`; `fileExists()` misses also emit MISS records (probe API — the CD-presence check probes absent files by design; the nightly MISS audit check-file-resolve-miss.py and its baseline were retired 2026-10-12, cull wave 1). Promoted from the check-env-registry allowlist to `kAuxEnvVars` in META-FIX-BATCH-1.
- `MC2_RESOLVE_TRACE_FILE=<path>` — output path for the level-2 JSONL resolve trace (opened for append at `InitModSearchPaths`; relative paths resolve against the game CWD = exe dir). Only consulted when `MC2_LOG_FILE_RESOLVE>=2`. Its nightly consumer check-file-resolve-miss.py was retired 2026-10-12, cull wave 1; the trace is read by hand.

## META-FIX recurrence-proofing gates (batch 2, 2026-07-16)

- `MC2_FIXTURE_ORDER_LIVENESS=1` — design F behavioral fixture (`code/mission.cpp` soak namespace; requires `MC2_SOAK_AUTOWIN`), default **OFF** = byte-identical (static-getenv latch). Phases (fractions of `MC2_SOAK_WIN_AFTER_SEC`): 0.2 — COMMANDER-origin unaimed `ATTACK_TO_DESTROY` per armed home mech at the nearest live enemy (PLAYER origin never installs the tac order — the trap that burned the first aimed-fire fixture run); 0.5 — COMMANDER-origin `orderMoveToPoint` per home mech, 300 m toward map center (replaces the attack order → clean 0.4·win displacement window; attack-first is deliberate — the reverse order self-sabotages the move bound when targets spawn in range: measured 1/11 stalled standing-and-firing on stock mc2_24). `[ORDER_FIXTURE] kind=attack|move wid=… tgt=… t=…` per issued order; 0.9 — one self-asserting `ORDER_LIVENESS_SUMMARY issued_move=N moved=N refused=N stalled=N verdict=PASS|FAIL` line (moved = net displacement ≥ 25 m from move-issue; refused = classified `LastMoveCalcErr`; dead/disabled exempt). NOTE for smoke-tier runs: set `MC2_SOAK_WIN_AFTER_SEC` slightly ABOVE `--duration` (e.g. 31 vs 30) — an autowin that ends the mission before the smoke window closes reports `reason=early_exit` and fails the run for an unrelated reason. When this var is set in the **runner** env, `run_smoke.py` hard-fails a missing summary or `verdict=FAIL` (VEG-SMOKE-FLOOR activation pattern — non-fixture runs untouched; absence-is-failure catches the fixture dying silently). Its nightly consumer check-order-liveness.py and the triage playbook ai-order-triage.md were retired 2026-10-12, cull wave 1. Static sibling: `scripts/check-order-gate-coverage.py`.
- `MC2_RES_ASSERT` — design D runtime tier (`RenderCore/ResolutionContract.h`), default **OFF** (unset/`0`) = one static bool test, tier1 byte-identical. `=1`/`log`: one `[RES_ASSERT v1] event=violation site=…` stdout line per violation signature. `=fatal`: log then `abort()` (nonzero exit = red run — the machine oracle for the resolution smoke matrix). Chokepoints: `camera_aspect` (`mclib/camera.cpp` `Camera::setOrthogonal` — projection aspect must equal drawable aspect unless `MC2_CAMERA_ASPECT_NATIVE=0` or inside the mech-preview FBO; issue #45 class), `hud_clamp`/`drawable_stale`/`drawable_nonpositive`/`windowed_size` (`gameosmain.cpp` `draw_screen` per-frame: clamp ⇒ 800x600 logical canvas, cached drawable matches a fresh probe with 3-frame grace, `MC2_WINDOWED`+`MC2_WIDTH`/`MC2_HEIGHT` boots keep the requested drawable — the #49 oracle; desktop-smaller downgrades to `event=note`), `hud_canvas_bounds`/`hud_roundtrip` (`gameos_graphics.cpp` `flushHUDBatch` — canvas box ⊆ drawable; forward remap (hud-scale shrink∘canvas) composed with `gos_HudInverseMousePoint` is identity within 0.5 px). Static sibling: `scripts/check-res-aspect-contract.py`; smoke sibling: `tests/smoke/matrices/resolution.json` (nightly). Passthrough-only companions added to the run_smoke allowlist: `MC2_WIDTH`, `MC2_HEIGHT`, `MC2_WINDOWED`, `MC2_FORCE_43`, `MC2_CAMERA_ASPECT_NATIVE` (all pre-registered/allowlisted in check-env-registry).

## META-FIX recurrence-proofing gates (batch 3, 2026-07-16)

- `MC2_APPEAR_AUDIT=1` — design B PART 4 (`code/mission.cpp` `Mission::start` beside `mission_phase_mark("mission_ready")`), default **OFF**, OBSERVATIONAL-FIRST. One O(N) pass at mission_ready: every existing registered object either has a non-NULL appearance whose base shape loaded, or emits `[APPEAR_AUDIT v1] event=missing reason=appearance_null|base_shape_failed handle= class= part=` (bounded 32 lines) + `summary scanned= missing=`. POSITION-FREE (off-map-staging carve-out, INVIS-VEHICLES-FIX-1: staged movers have valid appearances; no positional/visibility term — pinned by `check-tgl-load-callers.sh`). The `appear_audit` smoke bucket ships ADVISORY-DISARMED; arming it red (and force-setting this gate for tier runs) requires a full 24-map `failed=0` baseline — batch 3 ships the tier1-missions baseline, the 24-map run is a documented follow-up.
- `MC2_MOVER_COHERENCE_AUDIT=1` — design A runtime tier (`code/mission.cpp` `auditMoverCoherence`, ~1 Hz), default **OFF** = one static bool test, byte-identical. Read-only audit that the five per-mover registries (isOnGUI render gate, force-bar roster, selection, tacmap blip, commandability) agree for **home-commander SP** movers: I1 live onGUI mover holds a force-bar icon (I1b bar-full = ADVISORY — `ForceGroupBar::addMech` silently drops the 17th mover in release); I2 off-GUI mover has no icon and no PLAYER-origin tac order (SELF/COMMANDER origin = ADVISORY I2b: auto-powerup and brain orders are legitimate; the #50 invisible-but-commandable signature violates this row); I3 disabled-not-destroyed keeps `getAppearance()!=NULL` (#42b-ADJACENT teardown class — the HISTORICAL #42b guard-shape bug is static rule S4's job); I4 every icon unit is ObjectManager-registered (pointer-identity scan — deliberately not `getWatchID`, which would ASSIGN an id inside a read-only audit); I5 selected ⇒ onGUI. Emits deduped `[MOVER_COHERENCE] VIOLATION|ADVISORY rule=… part=… name=… detail=…` stdout lines (mirrored to the diag sink) + a process-exit `summary checked= violations= advisories= audits=` line. **POSITION-FREE by contract**: off-map staged movers (onGUI=1 at an authored staging position waiting on a mission flag — mc2_10's convoy, INVIS-VEHICLES-FIX-1 census evidence) are a LEGITIMATE mover state; the audit keys on no positional term and static rule S6 (`scripts/check-mover-registry-coherence.sh`) pins the audit region position-free. `run_smoke.py` force-sets `=1` for `--tier` runs (read-only; shipping default stays OFF) and red-flags any VIOLATION via the `mover_coherence` marker bucket (`allow_mover_coherence` manifest override); ADVISORY lines surface as details only. Nightly add-ons for rows tier1 cannot reach: mc2_08 (LINKUP-PENDING, #50) + `MC2_SOAK_SALVAGE_TRADEMOVER` (trade row). Static sibling: `scripts/check-mover-registry-coherence.sh` (S1 write allowlists, S2 pairing windows, S3 read-gate pins, S4 #42b guard shape — SOLE defense, S5 link-up gate shape, S6 staging carve-out).

## RenderWorld arc

- `MC2_OBJECT_ID_BUFFER=1` — R32_UINT MRT attachment-2 (M1.5)
- `MC2_STATIC_PROP_PICK=1` — static-prop pick (M1.6). Requires `MC2_OBJECT_ID_BUFFER=1`.

## Mech import, TechBrain, and misc arc gates

- `MC2_ASSIMP_MECH_IMPORT=1` — BT2018 mech import 1A: route mech geometry through the Assimp GLTF/FBX importer (`mclib/mech3d.cpp`) instead of the legacy MSL loader. Default **OFF**.
- `MC2_BRAIN_POLICY=legacy|techbrain|auto` — brain execution policy override (`code/brain_execution_policy.h`). Unset/`auto` = decided per mission at load: TechBrain when the mission or mod authors brain data (mission.fit `Brain{}`, `<m>_specials.fit`, `<m>_ai.fit`, or `MC2_BRAIN_SPECIAL_FIT`), otherwise stock ABL (Legacy, byte-identical). `legacy` is the kill-switch. Replaces the retired TASKQ/RUNTIME/RUNTIME_APPLY/MISSIONFIT_OPORD/DISPATCH*/INTENT_QUEUE/COMMIT_PHASE/PATROL/ENGAGE/FSM/FLOW/ALIAS/VARIANTOF/SCOPE_GLOBAL/VAR_MISSION/SNAPSHOT/INLINE_EMPTY_SKIP gates.
- `MC2_UNIT_PROFILE_DATA` — UNIT-PROFILE-ARC data-driven unit+equipment definition source (`code/unitprofile.cpp`). Default **LEGACY** (unset/`0` = legacy path); any non-`0` value switches to the generated `UnitProfileData` source.
- `MC2_ACTIVE_MOD=<folder>` — active mod overlay id (`mclib/file.cpp`, `mclib/fx_def_registry.cpp`, `mclib/anim_override_registry.cpp`, `mclib/model_override_registry.cpp`). Unset/empty = stock base-game mode. When set, mounts `<folder>`'s content (and any `MC2_MOD_DEPS` add-on layers) over the stock campaign for mod-cache/asset-override resolution.
- `MC2_EQUIPMENT_ADD` — EQUIP-ADD-FILL-1 (ADD-ladder S2): mod equipment defs with an explicit `LegacyMasterId` on an UNDEFINED compbas ordinal materialize as live MasterComponent + mechlab rows at load (`code/equipment_registry_engine.cpp`). Default **OFF** (unset/`0`); requires `MC2_UNIT_PROFILE_DATA=1` and an active mod (`MC2_ACTIVE_MOD`/`MC2_MOD_DEPS`). Gate-OFF is zero-I/O byte-identical.

## EditorBridge

- `MC2_EDITOR_MODE` — activates `EditorBridge` API. Default `0`. Combine with `MC2_OBJECT_ID_BUFFER=1` for GPU pick.
- `MC2_EDITOR_TRACE=1` — Mission Editor launch/diagnostic trace: writes `editor-startup.log` and logs brain `.abl` opens plus imported patrol waypoints to stderr. Forced on by the editor shell and by `run-editor.bat`.

## Render-contract assert

- `MC2_RENDER_CONTRACT_ASSERT=1` — runtime GL draw-buffer/depth state vs declared expectation. Phase 2 (`137dc70`).

## Pre-commit invariant scripts

- Resolution matrix (nightly): `py -3 scripts/run_smoke_matrix.py resolution` — 5 aspect/windowed entries, `MC2_RES_ASSERT=fatal` machine oracle.
- Object lifecycle: `sh scripts/check-destroy-invariant.sh`
- UI icon atlas: `sh scripts/check-asset-scale-callers.sh`
- Shader ABI: `py -3 scripts/check_shader_interface.py` (or the `shader_schema` target in a Visual Studio tree)
- RenderWorld firewall: `sh scripts/check_boundaries.py`
- VFX no objectId: `sh scripts/check-vfx-no-objectid.sh`

## Material / static prop gates
- `MC2_TREE_DIAG_TRACE` — **TREE-DIAG-REGISTER-1. Default OFF — and the OFF token is UNSET, not `0`.** Diagnostic (2026-05-05) for the "black billboard square" static-prop bug: prints up to 8 lines from each of `GpuStaticPropBatcher::submit()` (dynamic register/replay) and `submitCachedInstance()` (static recipe replay), with every `GpuStaticPropInstance` field formatted identically so a side-by-side grep diff pinpoints which baked field is stale on the static replay. ⚠ The reader is `GameOS/gameos/gos_static_prop_batcher.cpp:115` `(getenv("MC2_TREE_DIAG_TRACE") != nullptr)` — **presence-only, so `MC2_TREE_DIAG_TRACE=0` ENABLES the trace.** Same trap as `MC2_BRIDGE_MOVER_STATE`; do not describe it as an `=0` killswitch. Observation only (no render/gameplay/sim state changes), so ON vs OFF is pixel-identical. **Registered retroactively:** it was engine-read but absent from both the `run_smoke.py` passthrough allowlist and this file, so a smoke run asked to turn it ON had the var dropped at `Popen` and emitted no `[TREE_DIAG]` lines — which reads as "the bug did not reproduce" rather than "the trace never ran".

- `MC2_MATERIAL_GPU` — MaterialGpu table upload + SSBO bind. Default **ON**.
- `MC2_MATERIAL_GPU_SAMPLE` — route albedo through MaterialGpu in frag. Default **ON**.
- **options.cfg `StaticPropAmbient`** (this was the env gate `MC2_STATIC_PROP_AMBIENT_V1`, deleted 2026-10-12: the value is now the options.cfg key `StaticPropAmbient`, read once at startup; `=0`/`=1` in the text below means `FALSE`/`TRUE` (or the number); `MC2_OPTIONS_OVERRIDE="StaticPropAmbient=<value>"` sets it for one run without editing the file) — hemisphere ambient fill in `static_prop.vert`. Default **ON** (flipped 2026-10-13, after a default-equality capture; `=0` restores the old look).
- **options.cfg `StaticPropIblSh`** (this was the env gate `MC2_STATIC_PROP_IBL_SH`, deleted 2026-10-12: the value is now the options.cfg key `StaticPropIblSh`, read once at startup; `=0`/`=1` in the text below means `FALSE`/`TRUE` (or the number); `MC2_OPTIONS_OVERRIDE="StaticPropIblSh=<value>"` sets it for one run without editing the file) — SH-L2 IBL ambient. Default **ON**. Kill=`=0`.
- **options.cfg `StaticPropIblSunRotate`** (this was the env gate `MC2_STATIC_PROP_IBL_SUN_ROTATE`, deleted 2026-10-12: the value is now the options.cfg key `StaticPropIblSunRotate`, read once at startup; `=0`/`=1` in the text below means `FALSE`/`TRUE` (or the number); `MC2_OPTIONS_OVERRIDE="StaticPropIblSunRotate=<value>"` sets it for one run without editing the file) — **IBL-ROTATION-LAND-1. DEFAULT OFF.** Rotates the SH-IBL ambient probe about world-up so its bright lobe lands on the **mission sun**. Today it never is: there is one coefficient set for the whole game (`kIblShSetCount == 1`; `kMissionShMap[]` holds a single `{nullptr,nullptr}` placeholder, so its *count is 1, not 0* — functionally empty, not literally), its bright axis is a constant +0.344° Stuff azimuth, the **median mission misses it by 106°** (worst 176.7° on mc2_14), and on **17 of 24 missions the probe is brighter on the wall facing *away* from the sun**. The swing being mis-aimed is 21.05:1 across the sphere — the often-quoted 7.71:1 is only the +X/−X *pair*. This is an oversight, not a design choice: the **visible skybox drawn from the same HDRI is already sun-synced** (`gos_postprocess.cpp:5201-5218`, `skyYaw = hdriBakedSunAz_ − sunAzGL`); the probe derived from that sky is the one consumer that skips the step. Implemented **CPU-side at the upload site** (`gos_static_prop_batcher.cpp::iblShCoeffsForUpload`) — zero per-vertex cost, `8064c6930:shaders/static_prop.vert` untouched — because rotation about the basis pole is closed form (m=0 `[0]/[1]/[6]` invariant; m=1 pairs `([3],[2])`,`([4],[5])` at *t*; m=2 pair `([8],[7])` at *2t*) and rotating the coefficients is provably identical to counter-rotating the normal (1e-12). OFF returns the same pointer the pre-slice build uploaded ⇒ byte-identical. **Grade on mc2_17** (mean move 0.181, 54.6 % of wall azimuths unclamped) **or mc2_24** (0.231) — **not mc2_10 or mc2_22**, which are ambient-192 *and* sun-192 saturation traps where a full sun-align rotation moves one byte (0.0037 / 0.0123). mc2_05 moves most (0.358) but its sun is below the horizon. Ship it with its floor, below. Contract: `tools/class_light_band_harness` Stage F+G. **NOT VISUALLY VERIFIED** — engine launches are blocked in this lane.
- **options.cfg `StaticPropIblSunRotateFloor`** (this was the env gate `MC2_STATIC_PROP_IBL_SUN_ROTATE_FLOOR`, deleted 2026-10-12: the value is now the options.cfg key `StaticPropIblSunRotateFloor`, read once at startup; `=0`/`=1` in the text below means `FALSE`/`TRUE` (or the number); `MC2_OPTIONS_OVERRIDE="StaticPropIblSunRotateFloor=<value>"` sets it for one run without editing the file) — companion floor for the gate above, in the probe's **irradiance** units. **Default `0.45`**; `=0` gives the bare rotation; junk/negative/NaN → 0.0; clamped to 2.0. Inert unless `MC2_STATIC_PROP_IBL_SUN_ROTATE` is on. A rotation is an *isometry*, so it cannot invent a darker probe value — but once the probe is aimed correctly its dark lobe **coincides** with the `NdotL == 0` wall instead of sitting apart from it. ⚠ **Corrects an inherited figure:** the "shadow-side walls darken hard, maxDown −0.705/−0.704/−0.692" warning is real *as a per-azimuth delta*, but a delta is not a new minimum — on the darkest-wall statistic the bare rotation moves those four missions by −0.012 *or not at all* (0.3076→0.2953 on mc2_12/18; 0.2953→0.2953 on mc2_13/17). The worst darkest-wall regression is **mc2_14 at −0.248**, not one of the four named. (Also: the four are all ambient 31/255, but only mc2_12/18 are near 106° error — mc2_13 is −75.3°, mc2_17 −51.6°.) The floor earns its place for the honest reason: those four sit at **0.295 in the build that ships today**, below terrain's own hard floor of `mix(0.35,1.20,0.02) = 0.367` — a wall darker than the ground it stands on. **Shape:** one *uniform* lift on `L00` (the only isotropic coefficient), so the aim is untouched (bright axis still hits the sun to 1e-9 at every floor value), it can only lift, it stays uniform across R/G/B so the blue-dominant dark end (min 0.232 R / 0.360 G / 0.477 B) is not neutralised, and — the sphere minimum being rotation-invariant — it is searched **once per coefficient table**, numerically rather than baked, so regenerating `IblShCoeffs.h` cannot make it stale. **Why 0.45:** solve `31/255 + F·0.55 ≥ 0.367` ⇒ `F ≥ 0.4462`, giving a guaranteed **0.3691 ≥ 0.367** for every normal (walls over-deliver at 0.4149). **Cost, stated not hidden:** +0.218 irradiance on the bright end too — +4.5 % against a 4.896 maximum, almost all inside the clamp.
- **options.cfg `StaticPropPbr`** (this was the env gate `MC2_STATIC_PROP_PBR_V1`, deleted 2026-10-12: the value is now the options.cfg key `StaticPropPbr`, read once at startup; `=0`/`=1` in the text below means `FALSE`/`TRUE` (or the number); `MC2_OPTIONS_OVERRIDE="StaticPropPbr=<value>"` sets it for one run without editing the file) — per-frag Schlick-Fresnel specular. Default **OFF** (owner ruling 2026-10-13: most props carry no PBR data and the fallback sheen reads as a metallic glint that clusters in one corner; it returns with the material re-authoring arc; `StaticPropPbr=TRUE` turns it on).

- `MC2_SPOTLIGHT_DIRECTION_FIX=1` — **SPOTLIGHT-DIRECTION-1.** Fixes two coordinate-space defects at the building/guard-tower spotlight registration site (`mclib/bdactor.cpp`). **(a)** `TG_Light::direction` was never set, so it kept the `init()` default `(0,0,0)`. Despite the name, `direction` is a **POSITION** for POINT/SPOT lights — `mclib/tgl.h:213` says *"This is the light spot center for POINT and SPOT"*, and `mclib/msl.cpp` reads it as `lightPos = light->direction; shapePosition -= lightPos;`, i.e. it **subtracts** it from a world position to derive the per-vertex light vector. Left at `(0,0,0)` every CPU-baked vertex is lit as though the lamp sat at the **world origin** instead of on its own building. **(b)** `SetLightToWorld()` was built from the **raw** MC2-space `childPos` rather than the swizzled Stuff-space position every other consumer expects. `1` → both fields use the MC2→Stuff position swizzle `(-x, z, y)`, matching the sibling terrain-light site in the same file. Unset/`0` (**default**) → historical behaviour, byte-identical. **Not latent:** measured on the deployed build with the temporary `[FULLBAKE_DIAG v1]` counters — `mc2_10` (night) consumed **4,310,486** active POINT/SPOT lights in the CPU bake over a 15 s run, **3,995,686 (92.7%)** of them with `direction` still `(0,0,0)`; `mc2_01`/`mc2_03`/`mc2_24` measured **0**, because these lights are night-gated (`eye->isNight`). Default-**OFF** because the correction changes default night appearance on `mc2_10`. Single reader: `mclib/cone_glow.cpp` `spot_direction_fix_enabled()`. Resolved once at process start.
- `MC2_CONE_POOL_POLICY=0` — **CONE-SPILL-POLICY-1. DEFAULT-ON (`=1`).** Pool-placement policy for building/beacon spotlight ground pools on the **default** path (the shipped path). Policy `1` (**default**): **(a)** a beam aimed **up** (`aim.z > 0.15`; MC2 world is z-up — the `mc2_23` beacons aim exactly `(0,0,1)`) emits **no** ground pool: it lights the sky, and the legacy unconditional snap-z placement planted a pool at the beacon's own base (the user-reported "cones do not intersect the ground and don't need a spill"); **(b)** a downward/near-horizontal beam places its pool at the **true beam/terrain intersection** (`mc2ConeGroundHit`) searched over an **extended reach** of `MC2_CONE_POOL_REACH × coneLen` — the authored cone length is a *visual* extent, not a physical reach (requiring a hit within it deleted 7 of 9 `mc2_10` pools, the CONE-SPILL-GRADE-1 regression) — and a miss within the extended reach suppresses the pool. `0` = legacy unconditional far-end + snap-z placement with the 200u clamp (killswitch, exact pre-slice behaviour). Constants validated offline by predict_cone_pools.py (retired 2026-10-12, cull wave 1; mc2_10 non-up fixtures all KEPT, mc2_23 straight-up beacons 0 pools). Single reader: `mclib/cone_glow.cpp` `pool_policy()`; consumed in `mclib/bdactor.cpp`. Resolved once at process start.
- `MC2_CONE_POOL_REACH=K` — **CONE-SPILL-POLICY-1** reach multiplier for the extended intersection search (reach = `K × coneLen × MC2_LIGHT_CONE_SPILL`). Default **4**, clamped `[1,16]`. Only read when `MC2_CONE_POOL_POLICY=1`. `4` keeps every non-upward `mc2_10` tower fixture (their near-horizontal beams drop ~15 u over the authored length from ~17 u apexes, needing ~1.2–4× the authored length to meet ground) while still rejecting beams that genuinely land nowhere. Tuned against predict_cone_pools.py (retired 2026-10-12, cull wave 1).
- `MC2_LIGHT_POOL_MAX=N` — tune, default **256** (LIGHT-POOL-CAP-1). Caps how many lights the producer packs into the pool. Was 64 before `5213d257`. Because the shader loops per fragment, this is a **fragment-bound** cost: raising it is measurable only against a visible, unthrottled window (see `docs/tracy-harness.md`).
- `MC2_LIGHT_GRID=0` — killswitch, default **ON** (LIGHT-CLUSTER-PERF-1, `93c22e39`). World-space XY light grid that replaces the linear per-fragment pool loop with a per-cell index list, cutting worst-case iterations at the busy mc2_10 night pose from ~200 to ≤20. `=0` uploads `u_lightGridDim=0` and the shader takes the original linear loop. `MC2_LIGHT_GRID_DIM=N` tunes cells/axis (default 64). Inert below 8 packed lights and whenever `MC2_TERRAIN_LIGHT_POOLS=0`. Exact, not approximate — each cell list is a conservative superset of the true contributors.
- `MC2_LIGHT_REALISM=0` — night lighting realism reshape, **DEFAULT ON since CONE-SPILL-POLICY-1 (2026-08-01)**; `=0` reverts to the legacy hard-edged pools/cones (LIGHT-REALISM-1). The shipped shape is user-approved **variant B** and measured **free** with the default light grid (see cost note below). Widens each pool light's ground falloff (`MC2_LIGHT_REALISM_POOL_SPILL`, default `2.2`, user-approved variant B) with a soft core (`MC2_LIGHT_REALISM_POOL_CORE`, default `0.0`) and softens the spotlight cone billboard (`MC2_LIGHT_REALISM_CONE_OPACITY`, default `0.40`, user-approved variant B). Covers cone transparency, beacon ground discs and pool continuity. OFF = every path skipped = byte-identical. **Cost (PERF-HARNESS-TRUTH-1, mc2_10 busy night pose, 3840×2160):** with `MC2_LIGHT_GRID=1` (the default) it is **free** — p50 `6.405 ms` ON vs `6.454 ms` OFF, within run-to-run noise — because the grid holds the per-fragment loop to `avg_cell 1.70` even though the reshape **triples** grid stamping (`1962 → 6945`, `peak_cell 17 → 33`). With `MC2_LIGHT_GRID=0` the same gate costs **+31%** (`8.732 ms`). The grid is what makes it affordable; do not enable this gate with the grid killswitched.

## Mech PBR lighting (StandardLit GGX path)

- `MC2_MECH_SURFACE_MATERIAL` — surface material profile for mechs. Default **unset** = passthrough (no surface material). Explicit values:
  - `=metal061b` — Metal061B normal+ORM as substrate + PaintedMetal003 paint layer (debug/exposed-metal look; strong PBR)
  - `=painted_subtle` — ORM-only (flat normal, no perturbation) using Metal061B roughness/metalness. Soft defaults: metallic=0.03, roughness 0.65–0.90, wear=0.0, tile_scale=2.0. For "mech catches light better" not "mech looks like raw metal".
- `MC2_MECH_SPECULAR_V1` — Blinn specular sheen (legacy Blinn path only). Default **ON**. Kill=`=0`.
- `MC2_MECH_VIEWUNIFORMS` — mech ViewUniforms block binding (required for StandardLit + specular). Default **ON**. Kill=`=0`.

## Building animation gate (BLDG-TYPE-ANIM-GATE-FIX-1)

- `MC2_BLDG_TYPE_ANIM_STATIC_ELIGIBLE` — Default **ON**. When enabled, buildings with animation TYPE data but `bdAnimationState==-1` are eligible for the static fast path (`touch()` instead of `TransformMultiShape`). Set `=0` to restore legacy behaviour (`bldgTypeHasAnimations` disqualifies the whole type). Gate logic and env-var read in `mclib/bdactor.cpp`; `[ANIM_GATE v1]` summary lines emitted by `g_staticUpdateEmitSummary()` in `code/terrobj.cpp` every 600 frames.

## Debug state dump

- `MC2_DEBUG_STATE_DUMP=1` — JSON render-state snapshot every 300 frames to `debug_state/latest_render_state.json`. Default **OFF**.
- `MC2_DEBUG_STATE_DUMP_DIR=<path>` — override output dir.
- `MC2_DEBUG_STATE_DUMP_HISTORY=1` — rolling 8-slot history ring. Requires `MC2_DEBUG_STATE_DUMP=1`.

## Dev command socket (DEV-SHELL-1)

- `MC2_DEV_SHELL=1` — localhost dev command socket 127.0.0.1:9877 (write half of the debug-state bridge). Default **OFF** (stock byte-identical). Commands: ping / reload_shaders / screenshot / last_screenshot / framegraph / texture_refresh / get_gate / set_gate / quit. Client: `mc2_cmd.py` (removed 2026-12-23). Commands execute on the main thread at the frame-loop poll point.
- `framegraph` command — JSON dump of the pass graph: contract table passes+declared reads/writes, derived producer→consumer edges, last-frame runtime rows (GL state, draw counts, GPU ms). `--collect true` flips the gos_frame_pass_stats + gos_render_pass_timer in-process collect flags live (no env restart).
- `ui_reload` command — re-reads the ACTIVE front-end screen's loose `.fit` from `data/art/` and re-inits it in place (LogisticsScreen::init self-clears). Layout edits (positions/rects/buttons/text defs) apply live; changed `.tga` pixels reload via `texture_refresh`. Single-player grid + main menu; registered from MissionBegin via `gos_dev_shell::registerCommand` (the generic upper-layer extension seam).
- `texture_refresh` command — `--name <substring>` re-reads the loose source file from disk for every txmmgr node whose path contains the substring (case-insensitive), replaces the system-RAM copy (same read/LZ path as loadTexture), and destroys the resident GL texture so the next use re-uploads fresh pixels. Node indices stay stable. Reply `{refreshed, skipped_no_file}`; FST-only textures are skipped — drop a loose copy (loose overrides FST) and refresh again. Caveat: a `.ktx2` BC7 sidecar next to the `.tga` still wins at re-upload (`MC2_TEXMGR_COMPRESSED_UPLOAD`).
- `MC2_DEV_SHELL_PORT=<n>` — port override.

## Front-end direct boot (pre-existing capture harness; pairs with dev shell)

- `MC2_SCREENSHOT_AT_FRAME=-6` + `MC2_SCREENSHOT_PATH=<stem>` — main-menu capture hook: saves `<stem>.menu1/.menu2/.menu3.tga` on the 8th, 20th and 45th main-menu render after the intro movie, logs `[MENU_SHOT]` lines and quits cleanly after the last shot (`[MENU_SHOT] done`). Use `run_smoke.py --menu-shot --exe <install>/mc2.exe [--gpu 2070] [--resolution WxH] [--menu-intro]`; it sets this env, never sets `MC2_BOOT_TO_BAY`, and passes `MC2_USER_DIR` / `MC2_ACTIVE_MOD` through.

- `MC2_BOOT_TO_BAY=<campaign fit basename>` (e.g. `campaign`) — auto-start that campaign from the main menu, no clicks. Note: campaign mission 1 skips logistics (goes straight to mission); pair with `MC2_BOOT_TO_MISSION`. The boot waits for the main-menu intro movie, and the campaign pre-video / briefing videos play, unless `MC2_MENU_CANARY_SKIP_INTRO=1` (every headless harness sets it; `run_smoke.py --via-menu` leaves it unset so videos are paid like a player, `--skip-intro` opts out).
- `MC2_BOOT_TO_MISSION=<mission FileName>` (e.g. `mc2_03`) — jump to that mission's logistics stage.
- `MC2_BOOT_LOAD_SAVE=<save .fit path>` (test hook) — from the main menu, load that save through the normal load path (mod layers mounted from the save, `LogisticsData::load`), then park at `MC2_BOOT_TO_SCREEN` (default bay; `pilots` = deployment team + roster). Point `MC2_SAVE_DIR` at a COPY of the save folder; never at the player's saves.
- `MC2_BOOT_CAREER=<company name>` (test hook, GAMEPLAY-18.5) — with or without a mod (`MC2_ACTIVE_MOD` + `MC2_MOD_DEPS`), the main menu starts a career company on what is mounted (the mod's largest campaign, else the base game's), freezes the first offered contract and launches it through `LogisticsData::launchCareerContract` (the roster-keeping campaign path), then enters the mission (RESTART, or straight to the briefing on the career's own campaign of `allmaps`); after the mission ends it debriefs and settles the contract (GAMEPLAY-18.6, ledger paid once) and launches a second one. A refusal prints `boot-career: FAILED: <reason>` and stays on the menu.
- `MC2_BOOT_CAREER_ORDER=allmaps` (test hook, item 1060) — with `MC2_BOOT_CAREER`, the company is offered every map that can be won alone and takes the first offer, which is always a map of the base game; no mod is needed. `=packs`: the same company takes contracts on the maps of installed packs first (`code/career_trip.h`).
- `MC2_BOOT_CAREER_ORDER=random` (test hook, GAMEPLAY-18.12) — with `MC2_BOOT_CAREER`, the company is started in random order: each board offers up to three qualified missions of the campaign it has not won (seeded by the company name), launched in any campaign stage (`setCurrentMissionAnyStage`); a won contract pays its bonus into the C-bills at settle. Any other value = campaign order.
- `MC2_BOOT_TO_SCREEN=purchase|bay|loadout|launch` — which logistics grid cell to land on (default bay).
- `MC2_SHOT_SCREEN=<id>[@N]` (proof/test knob, not a feature gate; pair with `MC2_BOOT_TO_BAY` + `MC2_BOOT_TO_MISSION` and `MC2_SCREENSHOT_PATH`) — once logistics screen `<id>` (`campaign_missions`, `logistics`/`briefing` with the minimap, `purchase`, `mechbay`/`bay`, `loadout`, `pilots`/`launch`, `load`) has rendered N consecutive frames (default 30), write the screenshot to `MC2_SCREENSHOT_PATH` and exit. Prints one `[SCREEN_SHOT v1] OK|FAIL screen=.. reason=.. imgui_vk_ready=..` line; it FAILs (never saves a black frame) when the screen is never reached, the mission starts first, ImGui is not ready, or the write fails. Use `py -3 scripts/screen_shot.py --screen logistics --exe <mc2.exe> --out-dir <dir>`, `run_visual_capture.py --screen ...`, or the box row `screen:logistics`.
- Verified combo for GUI iteration: `MC2_DEV_SHELL=1 MC2_NO_LAUNCHER=1 MC2_BOOT_TO_BAY=campaign MC2_BOOT_TO_MISSION=mc2_03 MC2_BOOT_TO_SCREEN=bay` then `mc2_cmd.py screenshot --source backbuffer`.
## UI aspect anchor (UI-ASPECT-ANCHOR-1)


## Free window resize (FREE-RESIZE-1) + native camera aspect

- `MC2_CAMERA_ASPECT_NATIVE=0` — restore the legacy stretched 4:3 frustum.
  Default **ON**: the in-mission perspective projection uses the drawable
  aspect (true proportions at any window shape); panel previews keep their
  fixed 4:3 FBO ratio via the preview-scope guard.

## Gameplay camera smoothing (CAMERA-SMOOTHING-1)

- `MC2_CAMERA_SMOOTH=<ms>` — time constant of the frame-rate-independent
  exponential approach the gameplay camera uses for keyboard/edge scroll,
  rotation, and wheel zoom (`mclib/camera.cpp`). Default **100** (unset);
  `0` = legacy verbatim (hard per-frame scroll steps, 11.25-degree rotation
  snaps, fixed 20/s zoom lerp). Clamped [0, 2000]. Input accumulates a GOAL
  pose (goal clamped with `setPosition`'s map-bound rule; altitude clamps
  unchanged on the desired value); `Camera::update()` eases the actual pose
  toward it with `1-exp(-dt/tau)`. Hard-set paths (bookmark apply, scripted
  swoop/intro, target tracking) never arm smoothing, and any externally
  caused pose change drops the goal — captures stay deterministic.
- `MC2_CAM_SMOOTH_TEST=1` — synthetic input driver: frames 120-240 feed
  `moveRight` at 2000 wu/s plus one 11.25-degree `rotateLeft` snap at frame
  150, then input stops. Pair with the trace to prove ramp-in/tail-out.

## ENV-DROP registration sweep (2026-07-07)

Gates found in source but missing from check-env-registry.sh (retired in G8; the gate table is the registry) (now allowlisted, batch 8). All default-OFF unless noted.

- `MC2_UI_DEFS_IGNORE_PACKAGE_VERSION=1` — bypass the UI defs package version check (modder iteration escape hatch).
- `MC2_STATIC_PROP_TRACE=1` — static-prop registry trace and the one-shot registered-types dump. Default **OFF**; set, non-empty and not `0` enables.
- `MC2_FORCE_43=1` — forced 4:3 letterbox composite box (launcher "Force 4:3" toggle; unset = full surface, byte-identical).
- `MC2_HUD_SCALE=<0.2..1.0>` — HUD scale env seed; the ImGui slider wins after startup.
- `MC2_PREVIEW_FBO_SCALE=<1..8>` — camera-preview FBO supersample factor (default **4** = 3200x2400).
- `MC2_SHOT_RESULTS=1` — RESULTS-CAPTURE-1: deterministic AAR screenshots of results screens after 30 settled frames (pairs with `MC2_DEV_SHELL=1`); every mission's salvage/promotion screen plus one mission-start shot under `MC2_SOAK_AUTOWIN` (`scripts/sweep_campaign.py stock --shots --out DIR`).
- `MC2_SOAK_STOP_AT_BAY=1` — soak harness parks at the mech bay instead of auto-advancing (requires `MC2_SOAK_AUTOWIN`).
- `MC2_SOAK_SCRIPTED_RESULTS=1` — with `MC2_SOAK_AUTOWIN` and `MC2_INPUT_SCRIPT`, the soak leaves the salvage screen (and the pilot screen behind it) to the script, which ticks rows and presses Done, and adds no salvage to the inventory itself; off, the soak dismisses both and salvages every disabled enemy. Default OFF = unchanged.
- `MC2_REGFLUSH_GUARD2=1` — static-registry persistent-vanish discriminator: per-typeID stale buckets + consecutive-stale streaks (streak ≥16 frames = real drop, not transient cull). Per-range map cost when on.
- `MC2_BOOKMARK_SAVE_DIR=<dir>` — output dir for the in-game "Save Camera Bookmark" inspector button (default `saved_bookmarks/` under the working dir); files are bookmark-schema JSON directly consumable by `MC2_VISUAL_BOOKMARK_CAPTURE`.

## Terrain fast-path drop log


## Terrain gates

### MC2_LIGHT_BILLBOARD_FACING

- `MC2_LIGHT_BILLBOARD_FACING` unset or `=0` — **DEFAULT: OFF.** Stock
  fixed-orientation light fixtures on the GPU static-prop batcher path. No
  instance carries the flag bit, so the shader block never runs and the frame is
  byte-identical to stock. **This is the clean way to disable the modern
  marker-light treatment entirely.**
- `MC2_LIGHT_BILLBOARD_FACING=1` — opt-in modern treatment: camera-facing
  fixtures with a **capped** minimum screen size.
- `MC2_LIGHT_BILLBOARD_FACING=2` — verification only: renders the flagged cards at
  4x scale so the affected population is unmistakable in a capture.

**Default:** off

> **RUNWAY-MARKER-LIGHTS-1 (default flipped ON → OFF).** This gate shipped
> default-ON in `f412423e` and the user verdict on the result was that the
> runway marker lights were "atrociously hideous" — stark white streaks and
> dashed slashes scattered across the dark terrain at night, brightest exactly
> at map-overview altitude where they should have faded out.
>
> Cause: the shader's minimum-screen-size clamp was `max(1.0, kLbMinNdc/sil)`
> with **no upper bound**. Because `sil` falls off as 1/distance, `k` grew
> without limit and pinned every fixture to a constant ~4-7px hard-edged bright
> triangle at *every* camera distance. Several hundred regularly-spaced runway
> and taxiway fixtures, all refusing to shrink, read as bright dashes over the
> dark valley. A secondary error compounded it: `kLbRefRadius` was set to the
> authored *cap* radius (0.8) when the rigid billboard actually presents the
> local XY cross-section (silhouette radius ~1.2), over-inflating by a further
> ~1.5x.
>
> Fix: the clamp is now `clamp(kLbMinNdc/sil, 1.0, kLbMaxScale)` with
> `kLbMaxScale = 2.5` and the corrected reference radius, so a fixture is still
> guaranteed to survive rasterisation at playable RTS ranges but resumes normal
> 1/distance shrink beyond that and goes sub-pixel at overview altitude on its
> own. The gate default is additionally OFF so stock is what ships.

LIGHT-BILLBOARD-GPU-1 (MASTER-FAIL #8, the comprehensive fix).

**The predecessor lane's diagnosis was wrong on both counts.** These props are
not flat quads, and they are not being backface-culled. Reading
`data/tgl/runwaylight.ase`, each is a 6-vertex / 7-face **truncated triangular
prism** about 2.85 units tall whose only emissive element is a small
**horizontal top-cap triangle**. And they render through the GPU static-prop
batcher, not the legacy `TG_Shape::Render` loop that the predecessor's (since retired) two-sided gate
patched — which is why that gate measured near-null.

The real mechanism, reproduced stock from a fixed camera **position** with only
the pitch varied (mc2_10 night airbase, bookmarks 204753 vs 204907): the cap is
horizontal, so its projected area falls off with view angle, and the whole
fixture already subtends only 1-2 pixels at RTS ranges. At grazing angles the
cap drops below one pixel and is never rasterised — the entire runway light
population disappears at once. This is a **sub-pixel geometry** problem, so the
originally-deferred "two-sided GPU draw bucket" would not have fixed it either.

The cure, in `8064c6930:shaders/static_prop.vert` under per-instance flag **bit 4**
(bit 5 = the exaggeration debug bit), is two parts:

1. **Rigid camera-facing billboard.** The fixture's LOCAL vertex coordinates are
   re-emitted in an eye-facing basis `(R1, U1, toCam)`, rotating the whole prop
   about its own origin so the cap points at the viewer. Both frames are
   right-handed, so shape, scale and triangle winding are preserved and the cap
   additionally can never be back-face culled. Using the per-VERTEX normal here
   instead rotates each vertex differently and tears the prism apart — that was
   measured (the lights vanished entirely), hence the rigid per-instance form.
2. **Minimum screen size.** Even facing the eye the cap is sub-pixel at range,
   so the fixture is uniformly scaled about its origin until its silhouette
   spans at least `kLbMinNdc` (0.0012 NDC) — the clamp is `max(1.0, ...)`, so it
   is inactive at close range and the geometry there is untouched.

Both static-prop instance flag-emission sites emit the bit (the batcher's
`submitMultiShape()` and the persistent-static recipe path in `mclib/bdactor.cpp`)
— they must stay in lockstep or only half the population is fixed. With the gate
at 0 no instance carries the bit, the shader block never executes, and the render
is byte-identical.

Population covered: `runwaylight` + `red/green/bluebeaconlight` and their
damage/LOD variants (node names `*beaconlight*`, 4-6 vertex glow cards). An audit
of every `*light*` node name in the prop library confirms the remaining
candidates are **solid geometry, not cards** — `streetlight` (12 vert / 14 face
pole) and the `Light` lamp head inside `*spotlightcontrol` (10 vert / 16 face) —
so they are correctly excluded, as are the flags and barrels.

**Off (`=0`) = byte-identical stock:** the two-sided OR-term is skipped and edge-light
cards backface-cull as before.

**Verify:** night runway/airbase pose, rotate the camera through top-down — the edge
lights should remain visible at every angle instead of blinking out.

## Terrain debug / visual

- `MC2_TERRAIN_SHORELINE=1` — land-side wet/foam shoreline band (TERRAIN-SHORELINE-V3), placed by **elevation** in the frag (`v_worldPos.z` vs `u_waterElevation` — the same source the water fast path uses) so the band hugs the RENDERED waterline by construction, at any LOD/slope. No sidecar is required. Default **ON** since SHORELINE-SMOOTHING-REVISIT-1 (deferred-sweep); `=0` turns the terrain-side band off. **CORRECTED by SHORELINE-GLOW-1** — this row previously claimed two things that were not true. (a) It said the gate "suppresses the legacy screen-space `runShoreline()` post pass whenever this gate is on". It did not: the suppression's only input, `gos_TerrainLodChunk_IsShorelineMaskActive()`, was a third reader of this variable that kept the pre-flip default-OFF idiom, so on a stock launch the V3 band and the legacy pass both ran. All readers now share one accessor. *(Updated by LEGACY-SHORELINE-MISAIM-1: the suppression is no longer opt-in **and no longer keyed on this variable at all** — it is `MC2_SHORELINE_LEGACY_SUPPRESS` alone, default ON. Setting `MC2_TERRAIN_SHORELINE=0` therefore no longer brings the legacy pass back.)* (b) It described the legacy pass as tracing "the tile-quantized water edge". It cannot reach water at all — see `MC2_SHORELINE_LEGACY_SUPPRESS` for the shader-by-shader reason.
- **options.cfg `ShorelineLegacySuppress`** (this was the env gate `MC2_SHORELINE_LEGACY_SUPPRESS`, deleted 2026-10-12: the value is now the options.cfg key `ShorelineLegacySuppress`, read once at startup; `=0`/`=1` in the text below means `FALSE`/`TRUE` (or the number); `MC2_OPTIONS_OVERRIDE="ShorelineLegacySuppress=<value>"` sets it for one run without editing the file) — **DEFAULT FLIPPED OFF → ON by LEGACY-SHORELINE-MISAIM-1 (2026-07-31).** The legacy screen-space `runShoreline()` post pass is now **suppressed on a default launch**; `=0` is the only revert token and restores it exactly as it shipped. This row previously read "`=1` … Default **OFF**, so stock is byte-identical to the shipped build" — that is no longer true and the sentence is replaced rather than left standing. **Why the flip, against SHORELINE-GLOW-1's own explicit "kept opt-in" note:** the brightness being removed is *animated* — `shoreline.frag` scrolls its fbm by `time` and pulses it with `sin(time*2.0)` — so the shipped behaviour is a shimmer crawling along the silhouette of a **static building**. That is not a brightness judgement call; no grading pass would have kept it. Holding a mis-aimed pass on by default while waiting for a capture that this lane cannot take is the bargain that produced the incapable-fix list this flip comes from. **The pass is NOT deleted, and this gate is not a no-op:** `setShorelineSuppressedByTerrainMask()` is still called only from the LOD-chunk terrain draw, so under `MC2_TERRAIN_LOD_CHUNK=0` the setter never runs and the pass runs **unsuppressed**. **⚠ CORRECTED by SHORELINE-DISPOSITION-1 (2026-07-31):** this sentence used to end "…the legacy terrain shader draws, its continuous `materialAlpha` *does* land in the 0.15–0.35 band, and the pass still runs and still foams water — the one configuration it was written for." **That was false, and it was the stated reason the pass was kept rather than deleted.** `gos_terrain.frag`'s two `GBuffer1` writes (`:1103`, `:1156`) sit inside `#ifdef MRT_ENABLED`; `#define MRT_ENABLED` is injected from **exactly one** C++ site (`gameos_graphics.cpp:495`, `getMaterialVariation()` → `gosRenderMaterial::load()`), so those lines are preprocessed **out** of the thin / surface / mask_solid programs built from the same `.frag`; and the one program that does receive the macro, `terrain_material_`, is created and destroyed but **never `apply()`'d** — its draw was removed by TERRAIN-DEADCODE-DELETE-1 (`75b8ebefe`). **There is therefore NO configuration in which the 0.15–0.35 classifier matches a water pixel.** Under `MC2_TERRAIN_LOD_CHUNK=0` the pass does not foam water; it applies the prop-silhouette rim unsuppressed. `=0` restores that rim, not shoreline foam. Pinned by Census 4 of `scripts/check-render-contract-gbuffer1.sh`. **Disposition: the pass should be deleted** — see that Census 4 block for the reasoning and `gos_TerrainShorelineLegacySuppressOn()` for the retirement note. **Also changed:** the suppression no longer ANDs with `MC2_TERRAIN_SHORELINE`; that coupling meant turning the V3 band off silently restored the prop rim. **Flip-back A/B:** any mission with buildings or fences near terrain (mc2_01, mc2_03) with a **moving** camera — the artifact is temporal and a single still frame understates it. **What the legacy pass actually does, since every prior note about it was wrong:** `shaders/shoreline.frag:22` picks its pixels with `GBuffer1.a > 0.15 && < 0.35`, and on the production path nothing water-like is in that band — the MDI water frag (`gos_terrain_water_mdi.frag`) and the non-MDI water fast-path frag (`gos_tex_vertex.frag`) both write alpha **0.0**, `terrain_lod_chunk.frag` writes alpha **1.0**, and the MRT1 clear is **0.0**. A census of every fragment shader writing attachment 1 leaves only `static_prop.frag` (0.25 solid prop, 0.1875 alpha-test lattice) inside the band, plus `gos_terrain.frag`'s continuous `materialAlpha` — which belongs to the legacy terrain shader and **never reaches a framebuffer in any configuration** (SHORELINE-DISPOSITION-1: this clause used to read "is not drawing while `MC2_TERRAIN_LOD_CHUNK` is default-ON", which wrongly implied it draws when that gate is off — it does not). So the pass applies an animated fbm foam brighten (up to 1.4× multiplicative) to **static-prop pixels within ~6 screen texels of terrain** — a shimmering rim where buildings and fences meet the ground. Suppressing it removes that rim and changes no water pixel. *(Original SHORELINE-GLOW-1 rationale, preserved so the reversal can be judged against it: "Kept opt-in because it removes brightness from prop edges while a dark-props report is open, and no capture has graded it." Both facts are still true; see the flip argument above for why they no longer carry.)*
- `MC2_TERRAIN_SHORELINE_FILE=<path>` — override the OPTIONAL mask sidecar path (default `data/missions/<stem>.beauty/shoreline_mask.png`), offline-cooked by `tools/terrain_beautify/cook_shoreline.py`. When present, its G/B channels MODULATE the elevation bands (wide-beach falloff / basin exclusion); when absent, the gate alone still produces full elevation bands.
- `MC2_TERRAIN_SHORELINE_STRENGTH=F` — wet/damp darken intensity multiplier, clamped [0,2]. Default 1.0.
- `MC2_TERRAIN_SHORELINE_WET_RUN=F` — V3 wet-lobe width as a **horizontal** world-unit run inland from the drawn waterline (the frag converts vertical rise → horizontal run via the macro slope). Default 16.0 (~4.8 m). **UNIT CHANGE** vs the pre-horizontal-fix knob: values are horizontal runs, not vertical heights.
- `MC2_TERRAIN_SHORELINE_FOAM_RUN=F` — V3 foam-rim width, horizontal world-unit run from the waterline. Default 5.0 (~1.5 m). Same unit change as `_WET_RUN`.
- `MC2_TERRAIN_SHORELINE_EDGE_JITTER=F` — V4-STYLE static world-XY fbm jitter amplitude (horizontal wu) added to the band's distance-from-waterline, so the wet/foam lobes stop tracing the mesh waterline's straight diamond segments (the "zigzag" read). Placement-stable (no time term, camera-independent) and leak-proof (the strictly-above-water clamp uses the un-jittered distance — bands are ALWAYS zero at/below the drawn water plane as of V4). Clamped [0,32]; `0` = exact V3 contour. Default 4.0 (~±3 wu wander).
- `MC2_WATER_SHORE_FEATHER=F` — SHORELINE-STAIRCASE-1 (MASTER-FAIL #1). The **water-body outline** (not the land-side wet band above) snaps to the terrain tile grid — ~140 px axis-aligned steps with dead-straight risers at top-down altitudes — because the water FS shore alpha ramp (`shoreBlend = max(alphaDepth, 1)`) is only ~`alphaDepth` world-units wide, i.e. a 1-2 px transition that reads as a hard tile step. This gate sets a **floor (world units) on the effective `alphaDepth`** used by BOTH the FS shore smoothstep (fed through the water bridge — no `gameos_graphics.cpp` change) AND the beach-ring `shoreExt` geometry (which is exactly `alphaDepth*0.5`, the band's land-side extent, so the two stay matched). A wider band dissolves the staircase into a soft gradient that **hugs the rendered waterline by construction** (the band is driven per-fragment by `WaterThickness = waterElevation − interpolated terrain z`, the same principle as V3), so it auto-widens horizontally on flat shores (where the staircase is worst) and stays tight on cliffs. No sidecar required. Default **unset/≤0 = OFF = byte-identical** (`EffAlphaDepth` is the identity). Applies to both the CPU thin-record and GPU-driven water build paths (predicates kept in lockstep). Recommended live value ≈ **20 wu** (taste range 16-28); at 20 the critical mc2_10 top-down inlet's block-staircase structural signature falls below the shore-staircase sentinel's struct threshold while the shore still reads defined, and the flat mc2_01 shore softens without over-washing. The band's *screen* width scales with shore flatness (a fixed wu floor is wider in screen space on flat shores, tighter on cliffs), so very flat maps read softer at the same value. Larger values (e.g. 80) exaggerate for mechanism verification (full dissolve).
- `MC2_WATER_SHORE_MASK=0` — WATER-SHORE-MASK-1. Default-**ON** killswitch. When a mission carries a cooked `data/missions/<stem>.beauty/shoreline_mask.png` sidecar, the water FS (`gos_terrain_water_mdi.frag` `u_hasShoreMask`) feathers the water-side shore band along the mask's smoothed contour distance, and the terrain FS (`terrain_lod_chunk.frag` `u_hasShorelineMask`) uses the same sidecar to modulate the V3 land-side band. Both uniforms are multiplicative-identity when the sidecar is absent. **DATA STARVATION, stated here because the failure is 100% silent at runtime — the loader `fopen()`s, misses, logs one line and carries on:** only **mc2_17 and mc2_24** have a cooked mask in the git-tracked corpus (`tests/terrain/beautify/`, see `docs/beauty-sidecar-inventory.txt`), so on the other 22 shipping missions this default-ON gate is an exact no-op *by missing data, not by code*. It is therefore not a knob to reach for when a shoreline looks wrong on any other map — `MC2_WATER_SHORE_FEATHER` and the V3 `MC2_TERRAIN_SHORELINE*` family need no sidecar and are the levers that exist everywhere. **A SEPARATE, LOUDER PROBLEM FOUND WHILE VERIFYING THE ABOVE (2026-07-31), recorded here because there is no gate that would have caught it:** the `0.4` deploy lane (`A:/Games/mc2-opengl/mc2-win64-v0.4`) carries a **`mc2_01.beauty/shoreline_mask.png`** (470 KB, dated 2026-07-02) that exists in **no git-tracked cook** — `git log --all -- tests/terrain/beautify/mc2_01/shoreline_mask.png` returns nothing — alongside `overlay_v2.png`, `control_map.png` and `visual_height_mips.r32`, all equally untracked. The install shipped 2026-07-30 (`A:/Games/MC2-OpenGL-CURRENT-2026-07-30`) has **none of those four**: its `mc2_01.beauty/` holds only `visual_damp.r32` and `visual_height_4x.r32`. So mc2_01 has *lost* four beauty sidecars relative to the 0.4 install, and the loss is unreproducible because nothing in the repo can re-cook them. `scripts/check-beauty-sidecars.py` cannot see this: it checks cooked→installed in one direction only, so an installed-file-with-no-cook and an install-to-install regression are both outside its contract (and the 2026-07-30 tree is not in its `LANES` list at all). If mc2_01 water or ground looks different from the 0.4 build, this is the first thing to check, and it is a DATA question, not a lighting one. **What would unblock it:** `py -3 tools/terrain_beautify/cook_shoreline.py` per mission (it needs `[Water].Elevation` from the mission `.fit` plus a height source — the hi-res `visual_height_4x.r32` when present, else the coarse pak grid), then `py -3 scripts/check-beauty-sidecars.py --install` to reach the deploy trees. Cooking is an authoring decision that changes what those maps look like on a default launch, so it wants a graded pass per map rather than a bulk cook. Install coverage for what *is* cooked is enforced by `scripts/check-beauty-sidecars.py`.
- `MC2_WATER_SHORE_MODE=N` / `MC2_WATER_SHORE_FEATHER_WU=K` — WATER-SHORE-EDGE-1. Selects how the water FS (`gos_terrain_water_mdi.frag`) computes the shore-edge alpha term, resolved ONCE engine-wide by `gos_WaterShoreMode()` (loader in `mclib/terrain.cpp` and draw path in `gameos_graphics.cpp` cannot disagree). `0` = legacy per-vertex `WaterThickness` ramp only (its iso-line degenerates onto the 128wu tile lattice — at the mc2_17 `shelf_east_wide` pose this is a huge soft fade, on terraced maps a staircase); `1` = the WATER-SHORE-MASK-1 cooked-mask feather (contour still steps ~8wu — the residual staircase the recon graded); `3` = **default** (SHORE-FIELD-1, 2026-10-18) — edge AND deep/shallow depth tint from one smooth field: the cooked `shore_field.r16f` sidecar (`cook_shore_field.py`, removed 2026-12-23: 16x cubic upsample, threshold at the water level, open/close, signed distance field smoothed inside a coastal band, baked as a float16 pseudo-height) else `visual_height_4x.r32`, Catmull-Rom sampled; the water plane is flat and depth-lifted; no sidecar -> falls back to 2/1/0. `2` = per-fragment signed height: the hi-res `visual_height_4x.r32` sidecar is uploaded as an R32F GL_LINEAR texture (`gos_TerrainLodChunk_UploadWaterShoreHeight`) and the FS feathers on `shoreDist = waterElevation - h(WorldPos.xy)` with `shore = smoothstep(-K, K*0.5, shoreDist)`, `K` = `MC2_WATER_SHORE_FEATHER_WU` (default **7** wu), `min()`'d with the depth term so it can only soften the edge, never extend water onto land. **Data-driven fallback**: no height sidecar → mode-1 behaviour; no mask either → mode 0 — missing data always degrades to shipped pixels (loader logs `[WATER_SHORE_EDGE v1]`). Back-compat: `MC2_WATER_SHORE_MASK=0` with `MC2_WATER_SHORE_MODE` unset still means mode 0. The mask sidecar load is now decoupled from `MC2_TERRAIN_SHORELINE` (previously terrain-band OFF silently killed the water feather too).

- `MC2_TERRAIN_LOD_CHUNK_DIAG=41` — LOD-band tint debug view (LOD0..5 = green/cyan/blue/yellow/orange/red). `=42` — geomorph morph-factor heat (black=own band -> white=parent surface). Exact-value escapes like `=40` (shadow tier).

## Water gates

- `MC2_WATER_SKYTINT=1` — camera-independent sky tint on MDI water. Default **OFF**.
- `MC2_WATER_REFLECTION=0` — SH-L2 sky reflection (camera-dependent). Default **ON**; `=0` is the kill.
  - Both readers say so: `gos_GetWaterReflectionGate()` returns `(v && v[0]=='0') ? 0 : 1`, and `gos_GetWaterReflStrength()` resolves an unset value to **1.5**, not 0 (`GameOS/gameos/gameos_graphics.cpp:2885,2898`, WATER-REFL-DEFAULT-ON).
  - This bullet asserted the opposite for the whole life of that flip. BACKEND-DEFAULT-PARITY-1 found it: the gate-default checker attributed a written claim only when *every* reader of the var was classifiable, and the strength resolver is an idiom it cannot read — so one unreadable sibling made the entire variable unauditable. The rule now compares against the classified readers when they agree.
- `MC2_WATER_REFLECTION_RT=1` — mirrored terrain fill into reflection RT. Default **OFF**.
- `MC2_WATER_DEBUG_MODE=N` — Vulkan water: 0=Final (also 1-9; legacy material views are inactive), 10=scene-depth/coverage magenta difference with cull bypass, 11=same difference with shipping cull. Set at startup; debug pipelines are created only for 10/11. Mode 10 versus 11 measures cull holes, not colour or opacity.

## VFX gates

- `MC2_VFX_DEBUG_MODE=N` — GPU particle frag debug (0=Final,1=Albedo,2=Alpha,3=Kind,4=Overdraw).
- **options.cfg `VfxSoftParticles`** (this was the env gate `MC2_VFX_SOFT_PARTICLES`, deleted 2026-10-12: the value is now the options.cfg key `VfxSoftParticles`, read once at startup; `=0`/`=1` in the text below means `FALSE`/`TRUE` (or the number); `MC2_OPTIONS_OVERRIDE="VfxSoftParticles=<value>"` sets it for one run without editing the file) — depth-fade soft particles. Default **OFF**.
- **options.cfg `VfxLitParticles`** (this was the env gate `MC2_VFX_LIT_PARTICLES`, deleted 2026-10-12: the value is now the options.cfg key `VfxLitParticles`, read once at startup; `=0`/`=1` in the text below means `FALSE`/`TRUE` (or the number); `MC2_OPTIONS_OVERRIDE="VfxLitParticles=<value>"` sets it for one run without editing the file) — ambient+sun*0.5 fill on particles. Default **OFF**.
  tri-batch draws (`gosRenderer::drawTris` IsHUD branch) into one `hudBatch_` entry instead
  of one per triangle (gosFX weapon VFX emit one `gos_DrawTriangles` call per triangle via
  `MLRSortByOrder`, `mclib/mlr/mlrsortbyorder.cpp:589-609`; measured peak 251-349 entries/frame
  under forced multi-mech fire vs a ~14-entry quiet floor). Order-preserving (merges only
  ADJACENT same-state records); guards the bottom-band HUD-shrink decision per triangle.
  Independent of `MC2_VK_VFX` — benefits both the VK native HUD tail and GL replay. **DEFAULT
  ON** (verified: draw-count peak 349->109, `[VK_HUD_AUDIT v1]` vertices= bit-identical at
  matching samples, zero declines/fallbacks, fire-capture matches banked VFX-9 reference);
  `=0` restores the legacy per-triangle path.

## Terrain LOD chunk

- `MC2_TERRAIN_LOD_CHUNK_FORCE_LOD=k` — force every chunk block to LOD k (diag).

  The `[CEMENT_CONCRETE v1] event=census` line (family size, family luminance span, per-cell marking fraction) prints **regardless of either gate**, so a map can be judged without enabling anything.


- `MC2_CEMENT_ATLAS_DUMP=<path-prefix>` — diagnostic. Writes the assembled cement catalog atlas as `<prefix>.rgba` (raw BGRA8, `atlasPixelSide²`) plus `<prefix>.csv` (per-cell slot / is_alpha / geometry), so the **art** can be inspected directly instead of inferred from thresholds. This is the instrument that found the baked road tileset. Unset = no dump.

- `MC2_TERRAIN_LOD_CHUNK_DIAG` additions (diagnostic, zero-cost off): `32768` = cement-class viz (**black** baked colormap only, **red** SOLID cement-atlas replacement, **green** TRANSITION cement-atlas, **blue** diag-connect, **yellow** runway-edge dilate, **magenta** authored overlay sidecar); `65536` = cement bypass (skip every cement/overlay override so the raw baked colormap shows through — the A/B oracle for "is the cement override what wipes baked road art?"); `131072` = cement atlas **layer-index hash** (adjacent tiles pulling different catalog cells become obvious); `262144` = **raw (unlit) cement atlas texel**; `524288` = **CPU-side pavement-gap census** (AUDIT-TRUTH-1) — enables the per-tile `getOverlay` walk in `PopulateRecipeCementWords` and prints `[CEMENT_PAVEMENT_GAP v1] event=census mission=… paved_overlay=… paved_no_cement=… any_overlay=… cement_total=…`, the pavement denominator the `[CEMENT_TRANSITION_DROP v1]` census cannot see (paved `&Overlays` tiles laid over a non-cement base are never cement-classified, so they are absent from the drop denominator entirely). **Unset = the walk and the print are both skipped**, byte-identical to the pre-`a25037cf` render. Originally shipped ungated; gated by AUDIT-TRUTH-1 because it ran on every mission load in a default build.
- `MC2_TERRAIN_LOD_CHUNK_DIAG=<bitmask>` — frag viz (zero-cost off): 1 no-GBuffer1,
  4 no-lighting, 8 no-shadow, 16 flat-normal, 32 no-detail, 64 rock-sample,
  128 terrainType, 256 raw-colormap, 512 bypass-tint. (bit 2 dead — depth now in vert.)
- `MC2_BRIDGE_MOVER_STATE` — emit one `[MOVER v2] id=… name=… team=… pos=…` line per live
  mover (`code/mission.cpp:516`), plus `[MOVER v2 begin] t=… count=…`, at a period set by
  `MC2_BRIDGE_MOVER_PERIOD_SEC` (default 2.0s, floor 0.25s). **DEFAULT OFF**;
  diagnostics-only, no gameplay or render effect. Added to the smoke passthrough
  allowlist by DETERMINISM-RATCHET-2 (same ENV_DROP gap). Note `scripts/run_visual_capture.py`
  inherits the full environment (`os.environ.copy()`), so it was never subject to the drop.
- `MC2_SIM_IDENTITY_TRACE` — one `[SIMID v1] simframe=… t=… n=… graded=… visual=… strict=…`
  line per SIM frame to stdout (`code/sim_identity.cpp:85`, called from
  `code/mission.cpp` Mission::update). **DEFAULT OFF**; diagnostics-only. Fixed arity and
  width, so `diff run_a.log run_b.log | head -1` names the FIRST divergent sim frame with
  no tooling — the successor to the ~58k-line per-mover dump above.
- `MC2_SIM_IDENTITY_TRACE_DETAIL` — with the trace on, additionally emit one
  `[SIMID v1 mover]` line per mover per sim frame (`code/sim_identity.cpp:91`).
  **DEFAULT OFF**; very verbose, intended for a narrow frame window once the trace has
  named the frame. All three were added to the smoke passthrough allowlist by
  VERIFY-THE-UNVERIFIED-1; they shipped without it, so a smoke run setting
  `MC2_SIM_IDENTITY_TRACE=1` had it dropped by Popen and got no trace at all.

## Deterministic capture clock

- `MC2_SMOKE_FIXED_TIMESTEP=1` — deterministic capture clock (S9D sim + S9E render-shader + CAPTURE-DETERMINISM-1 `frameLength` motion pin). NOTE: engaging this gate does NOT guarantee reproducible frames — the sidecar's `deterministic` flag only reports that the gate was set. Measured residual on mc2_10: up to 27% of pixels between identical launches. See docs/visual-verify.md "Capture nondeterminism".
  Opt-in, default **OFF** (byte-identical retail/normal smoke). Pins BOTH the sim clock
  (S9D: scenarioTime/frameRate advance a fixed 1/30s per frame) AND every render-shader
  `time` uniform (S9E: water/terrain/overlay/decal/screen-shadow/godray/shoreline, all in
  seconds, driven off the shared S9D fixed sim-frame counter via `SmokeMode::fixedClockSeconds()`),
  so frame N renders identically every run. Makes sim speed fps-proportional → it is a
  CAPTURE/DETERMINISM knob, **NOT** for full-duration regression smokes.
- `MC2_FPS_CAP=<int>` — frame-rate limiter, read once at startup
  (`GameOS/gameos/gameosmain.cpp`). `0` = **uncapped** (render-bound). Unset = the
  build's default limiter. This is the hygienic setting for perf measurement: the
  Tracy baseline/regress harness (`tools/tracy_capture_compare.py`, see
  [tracy-harness.md](tracy-harness.md)) sets `MC2_FPS_CAP=0` **and** runs
  free-timestep (i.e. does NOT set `MC2_SMOKE_FIXED_TIMESTEP`), because fixed
  timestep decouples frame count from wall-clock render cost. Smoke-allowlisted in
  `scripts/run_smoke.py`; a diagnostic knob, not a feature gate.

## Sim clock speed + trace (SIM-CLOCK-SPEED-1 — 2026-07-06)

- `MC2_SIM_SPEED=<float>` — sim-speed multiplier SEED, default **1.0**, clamped `[0.25, 4.0]`.
  Applied at both drivers of gameplay time: `scenarioTime` advance (`code/mission.cpp`,
  wall-clock-driven mission timer) and `frameLength` (`code/mechcmd2.cpp`, drives
  mover/object/GOSFX motion+animation). The two are kept in lockstep so mission timers
  and on-screen motion speed up/slow down together; single source
  `simSpeedGetMultiplier()`/`simSpeedSetMultiplier()` (`code/mission.cpp`, declared in
  `mission.h`). SIM-SPEED-BUTTON-1 made the value runtime-settable: the dev-shell
  `sim_speed [--value V]` drives the same setter; the
  value resets to this env seed at every `Mission::init`. NOT applied on the
  `MC2_SMOKE_FIXED_TIMESTEP` branch (smoke determinism keeps 1x). Unset env, never set =
  no-op (`*1.0`). Allowlisted in `scripts/run_smoke.py` (Popen drops non-allowlisted env).

## Gameplay command channel (UI-COMMAND-CHANNEL-1 / GAMEPLAY-DRIVER-1/2)

- `MC2_UI_COMMAND_FILE=<path>` — default **unset** = byte-identical. Points at a plain
  text file that `MissionInterfaceManager::processUiCommandChannel()` (`code/missiongui.cpp`)
  polls once per frame from `MissionInterfaceManager::update()`. Each line is one verb;
  the file is read-then-truncated (empty = all consumed) and every consumed line is
  appended to `<path>.ack` as `[f=<frame>] <cmd> -> ok|unknown|blocked (reason)`. The
  `[f=]` prefix is the render frame counter (`g_mc2FrameCounter`) — gate on it instead of
  wall-clock guesses. Readback verbs append extra indented lines after their ack line.
  **The channel is mission-only**: nothing outside the mission loop polls it, so the
  first ack doubles as a "mission is live" probe and the AAR/logistics/mechbay screens
  are unreachable from it. Commands are consumed during the intro swoop AND while paused
  (`Mission::update` calls `missionInterface->update()` regardless of pause state).
  Allowlisted in `scripts/run_smoke.py` (Popen drops non-allowlisted env).
  Verbs:
  - UI: `toggle_pause`, `press pause.<BTN>`, `press dialog.YES|NO`, `debugview <0..6>`,
    `screenshot <name> [backbuffer]` (needs `MC2_DEV_SHELL=1`).
  - World (all route through the same dispatchers the mouse/keyboard use, so game rules
    apply): `select <partId|all|lance|class <NAME>|name <substr>>`,
    `order move <x> <y> [run|walk]`, `order attack <targetPartId>`,
    `order stop|hold_fire|powerup|powerdown|withdraw`,
    `camera <x> <y> [rotDeg] [zoomAlt]`, `camera_follow <partId|off>`,
    `time_scale <f>`.
  - Readback (multi-line ack payload): `status` (SELECTED units only),
    `list [all|player|enemy|team <N>|class <NAME>]` (every mover incl. enemies — the only
    way to obtain a target partId), `unit <partId>` (deep readback **including which draw
    path the object took**: appearance type + number, `inView`, static recipe index,
    `screenPos`), `mission_status`, `light_state`.
  - **Renderer-input readback (RENDERER-INPUT-READBACK-1).** Every verb above this
    line reads GAME state — position, hp, gesture, cull verdict. These five read what
    the RENDERER was handed, which is the half that did not exist. Four of five open
    user complaints are wrong-renderer-INPUT defects, and without these the only
    available grade was whole-frame mean luma — the instrument class that produced the
    retracted "+14.8 luma" result. All five are read-only and carry **no extra env
    gate**; see the runbook in [`docs/gameplay-driver.md`](gameplay-driver.md) for the
    exact command and the exact assert each one unlocks.
    - `light_row <partId>` — the per-object light row, produced by the **same**
      `GatherLightsParameters()` the draw path calls (`mclib/vk_object_light_gather.cpp`), fed
      from the **same** list that object's appearance class passes to `SetLightList`.
      Prints `feed=worldLights|NULL`, then per light: type, the **uploaded** origin
      (`lightToWorld[12..14]`, the only slots any shader reads as `m[3].xyz`) beside
      the **source** origin (`[3]/[7]/[11]`, where `BuildTranslation` leaves it), plus
      `atOrigin=1` when those disagree — i.e. that light is evaluated at the world
      origin wherever it actually sits. Then the **baked** row still being replayed
      for a registered static prop, read back through
      `MC_TextureManager::copyLightSlot`. `feed=NULL` is real, not an error:
      `GenericAppearance::SetLightList(NULL, 0)` (`mclib/genactor.cpp:1238`) hands the
      gather nothing, so that whole class gathers zero lights on this path.
    - `draw_path <partId>` — `recipe_replay` | `dynamic_submit` | `legacy_cpu`, plus
      `recipeDrift` = distance between the recipe's **baked** model matrix and the
      object's live position. The batcher replays the baked matrix, never the live
      transform, so a non-zero drift means every pixel for that object is placed from
      an old pose.
    - `shadow_feed <partId>` — membership in the two prop shadow feeds
      (`getBuildingShadowInstances`, `getDynamicPropShadowInstances`), the pose each
      one **submitted**, `shadowDrift` against the live pose, and `staticBldgPass:
      drew=` from `gos_GetStaticBuildingShadowCounts` (zero until
      the static building shadow has drawn). Membership in a feed that never
      drew is not a shadow, which is why the draw receipt is printed alongside.
    - `ground <partId>` / `ground <x> <y>` — terrain elevation, type, normal and
      terrain light under a point; for an object also `objAboveGround`, and for a
      static prop `recipeAboveGround` (baked render pose vs terrain) and `recipeVsObj`.
    - `pixel <x> <y> [z]` / `pixel screen <px> <py>` — one texel of the scene colour
      attachment, at a world point projected through `Camera::projectForScreenXY` or at
      a raw FBO texel. **`srcFrame` is CURRENT-1**: the channel is polled from
      `MissionInterfaceManager::update()`, before this frame renders, so the FBO holds
      the previous frame — a `screenshot` issued on the same line is an end-of-frame
      capture and is one frame AHEAD. Both the Y-down screen coordinate and the Y-up
      FBO texel are printed so a disagreement with a TGA is diagnosable.
  - Lighting: `time_of_day <0..1>` (0.25 noon / 0.5 sunset / 0.75 midnight — full
    sun + ambient + sky + fog recompute via `Camera::setDaylightFraction`) and
    `sun_pitch <deg> [yaw]` (light DIRECTION only, colors unchanged). These make the
    day AND night verdict rule enforceable on ANY mission instead of only on ones that
    ship as night. Verified on mc2_10 from one frozen pose: `time_of_day 0.25` →
    `isNight=0 lightPitch=90`, `0.75` → `isNight=1 lightPitch=270`, with the rendered
    frame measurably darker (mean luma 67.3 → 57.2 on the standard baseline pose;
    2.9x on a close-in lance pose).
    - **Assert on `isNight` / `lightPitch`, NOT on `nightFactor`.** `nightFactor` is
      not purely a function of the sun: `Weather::update` (`code/weather.cpp`) raises
      it to `rainLightLevel / 4` and takes the MAX while it is raining, so a rainy
      DAY reports `nightFactor ≈ 0.8` with `isNight=0`.
    - Engine note behind these verbs: `Camera::update()` re-derives
      `isNight`/`nightFactor`/`lightDirection` from `lightPitch` EVERY frame and
      assumes it is the sun, but `updateDaylight()`'s night branch replaces
      `lightPitch` with the MOON's pitch (`180 - |180 - pitch|`). A midnight moon at
      zenith therefore left `lightPitch == 90`, which `update()` read back one frame
      later as high noon — so the night verdict was silently undone.
      `setDaylightFraction` restores the true sun angle after the colour recompute.
  - `end_mission win|loss|draw` — forces `Mission::forceTerminate`, i.e. the same three
    fields the authored win/loss paths set, so the normal results flow runs.
  - Notes: `time_scale` routes through `simSpeedSetMultiplier()` (see
    **Sim clock speed** above) so `scenarioTime` and `frameLength` stay in lockstep —
    it is clamped `[0.25, 4.0]` and is a **no-op under `MC2_SMOKE_FIXED_TIMESTEP=1`**,
    which pins both clocks to 1x. `camera_follow` is mutually exclusive with
    `MC2_CAMERA_PARK` (the park path deliberately clears `lookTargetObject`).
    **For an A/B capture use `MC2_CAMERA_PARK`, not the `camera` verb**: `camera`
    calls `eye->setPosition(pos, TRUE)` — the SWOOPY goal-seek — and the in-mission
    scripted camera keeps writing the pose afterwards, so two arms end up framing
    different scenes (measured: an unsettled pair reported midnight BRIGHTER than
    noon). `MC2_CAMERA_PARK` does a one-shot hard set plus
    `freezeScriptedCameraForCapture()`, so every arm shares one frozen pose.
- `MC2_TEST_SPAWN=1` — default **unset** = the two fixture verbs ack `blocked`; zero
  behavior change. Arms `spawn <clone|vehicle|infantry|objNum> <x> <y> [team] [variant]`
  (runs `mission->addMover`, the same path reinforcements take; `vehicle` clones an
  existing `GROUNDVEHICLE` so a mech and a vehicle can be posed side by side under
  identical light for a lighting A/B) and `teleport <partId> <x> <y>`
  (`Mover::setTeleportPosition`). Allowlisted in `scripts/run_smoke.py`.
  **KNOWN DEFECT — do not trust a bare `ok`**: a spawned BattleMech (`spawn clone`)
  comes up with a broken status rating. Measured 2026-07-30 on mc2_10: `getStatusRating()`
  returned `-nan(ind)` on three consecutive runs and `1.000` on a fourth, i.e. it is
  uninitialised, not merely zero. (The 2026-07-23 capture recorded the same units at
  `hp=0.000` ignoring group move orders while their authored peers moved ~380 world
  units.) `spawn vehicle` is healthy in the same runs (`hp=1.000`). Spawned units ARE
  added to the GUI roster — `select all` counts them — and they render, so they are
  usable as *lighting / render* subjects for an A/B; do not treat a spawned mech as a
  functional gameplay actor. The spawn ack reports the unit's actual `hp` and appends
  `WARNING:bad hp, spawned unit may be inert`; the test is written `!(hp > 0)` rather
  than `hp <= 0` precisely because every comparison against NaN is false and the `<= 0`
  form let the NaN case ack a clean `ok`. Use `unit <partId>` for the per-unit detail.
  `MC2_TEST_SPAWN=1` **also** arms `animate <partId> <gestureId|damaged|normal>`
  (ANIMATE-BUILDING-1) — see below.
- `animate <partId> <gestureId|damaged|normal>` (verb, gated by `MC2_TEST_SPAWN=1`) —
  forces ONE building off the GPU static-prop batch and onto the per-frame animated
  path. `code/terrobj.cpp`'s own comment notes its `animStartInvalidated` counter "may
  be zero in smoke missions if no registered-static building animates" — that is the
  whole defect class (the black-quad and sunk-turret reports) never being exercised,
  because a passive fly-through never makes a building animate.
  Two **different** routes off the static batch, both exposed on purpose:
  `<gestureId>` calls `setGesture()`, which explicitly calls
  `invalidateStaticRegistration()` on the idle→animated edge; `damaged` calls
  `setObjStatus()`, which swaps in `bldgDmgShape` and does **not** invalidate — the
  stale `staticReg.shape != bldgShape` is dropped a frame *later* from `render()`, and
  that one-frame asymmetry is itself a black-quad candidate.
  Enumerate targets with the **ungated** `list buildings`, which prints each building's
  `animGestures` (which gesture slots actually have animation data), `staticReg`,
  `recipe`, `staticNow` and `eligible`. Requesting a gesture with no animation data is
  acked `blocked` rather than silently doing nothing — `setGesture` would call
  `ClearAnimation()` and leave the object on the static path, which looks like success.
  The ack reports `animStartInvalidated` before→after, so a scenario can assert the
  object really left the static batch.
- Scenario verbs (gated by `MC2_TEST_SPAWN=1`, refused in a network session and during
  command recording; log tag `CMD_VERB`; code/missiongui_uicmd_verbs.cpp):
  `destroy-building <partId|name-substring|nearest>` (real `handleWeaponHit` death path;
  `nearest` = nearest live building to the camera), `kill-generator <partId|nearest>` (same,
  power sources only; the ack reports the terrain `markAll` count before->after),
  `select-object <partId|off>` (a mover: the click path, roster cleared then `setSelected`;
  any other object: selected+targeted flags re-asserted every frame because the extract
  clears them), `walk-unit-offscreen <unit partId|name> <x,y>` (select, WALK order via the
  normal `order move` dispatcher, then an automatic return order when it arrives or after
  6000 frames). Stage with `at +N <verb>`; read the `.ack` for the render frame each ran on.
- `set_light <phase|0..1>` / `set_light alt <deg> [yaw]` (verb, ungated) — one named
  front door for the sun (`dawn`/`morning`/`day`/`noon`/`afternoon`/`dusk`/`sunset`/
  `night`/`midnight`), delegating to the same `Camera::setDaylightFraction` /
  `Camera::setSunPitch` that `time_of_day` and `sun_pitch` use. The standing
  day-AND-night verdict rule was previously enforceable only on whichever missions
  happen to author the sun you need; this makes it expressible in a scenario file on
  any mission. `alt` moves direction only, leaving ambient/sky/fog untouched, which is
  how you isolate a terrain-lighting response from a colour change.
  **Only `day`/`noon` and `night`/`midnight` are guaranteed opposite.** `isNight` comes
  from sun *altitude* vs `NIGHT_LIGHT_PITCH = 10°` (`mclib/camera.cpp:149`), and the
  phase table maps `pitch = fraction*360`, so `dawn` (0°), `dusk` and `sunset` (180°)
  all put the sun on the horizon at altitude 0 and therefore ack `isNight=1`. Asserting
  `is_night: false` after `set_light dusk` will fail — assert `light_pitch` for those.
  Only the day↔night pair has been measured live; the rest is threshold arithmetic.

## Diagnostic JSONL trace (diagnostic_trace.cpp — 2026-06-17)

Structured per-event JSONL output replacing env-gated stderr prints.
Survives normal exits and most crashes better than stderr.
Crash handlers still write to stderr as the last-resort path.

- `MC2_DIAGNOSTIC_TRACE_FILE=<path>` — JSONL output file. Default: `debug_state/diagnostic_trace.jsonl`. Set to `off` to disable.
- `MC2_VK_EXT_DENY=<list>` — test knob (Trace kind, not a feature gate), default empty. Comma list of optional Vulkan extension tier parts to leave unselected (`mesh,fsr,quad,host_copy,pipeline_binary,gpl,dgc,heap,csd`) or `all`; an unknown token adds `deny_unknown_<tok>` to the `[VK_EXT v1]` reason. `MC2_DIAG_TAGS=VK_EXT` also runs the one-shot `[VK_EXT_SELFTEST v1]` per part.
- `MC2_DIAG_TAGS=<list>` — comma-separated tag whitelist. Controls which tags write events.
  - Unset: default high-value whitelist (`GPU_CULL,LIGHTBAKE_PROOF,ANIM_GATE,CONFIG,BUILD,DEVICE,EXIT_REASON,SHADER_COMPILE`).
  - `*` — all registered tags.
  - `none` — disable JSONL output entirely.
  - Unknown tag names in list → startup warning to stderr, tag ignored.

### Per-event format

```json
{"tag":"GPU_CULL","v":1,"session_id":"12345-1718616000000","pid":12345,"tid":6789,"frame":1234,"ts_ms":16234,"written_epoch":1718616016.234,"data":{...}}
```

### Registered tags

| Tag | Source | Replaces |
|---|---|---|
| `ANIM_GATE` | Animation eligibility summary | `MC2_BLDG_TYPE_ANIM_STATIC_ELIGIBLE` stderr |
| `TerrainLOD_prod` | Terrain chunk production telemetry | `[TerrainLOD prod]` stderr |
| `CONFIG` | Feature gate snapshot at startup | (new) |
| `BUILD` | Build identity at startup | (new) |
| `DEVICE` | GPU/driver info at startup | (new) |
| `EXIT_REASON` | Why the frame loop ended (`sdl_quit`, `ralt_escape`, `game_request`); absent after a crash or hard exit | (new) |
| `SHADER_COMPILE` | Shader compile results | (new) |

### MCP query

Sessions query via `get_diagnostic_events(tag, last_n)` instead of reading log files:
```
get_diagnostic_events("GPU_CULL", 20)     → last 20 GPU_CULL events
get_diagnostic_events("*", 50)            → last 50 events of any tag
```
Unknown tag → error with known tag list. Known tag with no events → empty list.

### Rotation

At engine startup, if `diagnostic_trace.jsonl` exceeds 10 MB, it is renamed to `diagnostic_trace.prev.jsonl` and a fresh file is started. Previous run's trace is preserved in `.prev.jsonl`.

### Flush policy

Each event is flushed immediately (`fflush`) for crash-survival on most platforms. `mc2_diag::flush()` may be called from crash handlers (no allocation). Full crash survival (hardware fault, SIGKILL, kernel panic) is not guaranteed without `fsync`/`FlushFileBuffers`, which is too expensive per-event.

### Diagnostic profiles

**Standard smoke** (canonical `MC2_DIAG_TAGS=CONFIG,BUILD,DEVICE`):
```powershell
$env:MC2_DEBUG_STATE_DUMP="1"
$env:MC2_DIAGNOSTIC_TRACE_FILE="debug_state/diagnostic_trace.jsonl"
$env:MC2_DIAG_TAGS="CONFIG,BUILD,DEVICE"
```

**Shader triage** — add `SHADER_COMPILE` to diagnose boot shader failures or missing vegetation card compiles:
```powershell
$env:MC2_DEBUG_STATE_DUMP="1"
$env:MC2_DIAG_TAGS="CONFIG,BUILD,DEVICE,SHADER_COMPILE"
```
Then: `get_diagnostic_events("SHADER_COMPILE", 20)` — each event includes `stage`, `path`, `result`, and `info_log` on failure.

**GPU cull triage** — startup health of substrate/compute/readback init:
```powershell
$env:MC2_DIAG_TAGS="CONFIG,BUILD,DEVICE,GPU_CULL"
```
`get_diagnostic_events("GPU_CULL", 20)` — substrate_init, gl_probe, c1b_cull_ok/fail, compute_selftest, readback_init, readback_selftest per session.

**Light bake stability triage** — bake index permanence/parity proof:
```powershell
$env:MC2_DIAG_TAGS="CONFIG,BUILD,DEVICE,LIGHTBAKE_PROOF"
```
`get_diagnostic_events("LIGHTBAKE_PROOF", 20)` — enabled/first/coverage/UNSTABLE events.

**Fail-open:** Shader compile failures emit `SHADER_COMPILE compile_fail` with `info_log` and do not abort optional shader paths where the existing loader already continues gracefully (e.g. vegetation, optional overlays). Core shaders that call `STOP()` on failure remain fatal — fail-open applies only to paths the loader was already skipping.

---

## `MC2_DIAG_VERBOSE` — the umbrella gate for developer chatter

*(QUIET-DEFAULT-BUILD-1. Appended at end-of-file: `EDGE-LIGHT-EMISSION-1` and
`FORCE-ALL-VISIBLE-1` also claim this file, so this section deliberately does
not touch theirs.)*

**Default OFF.** Set `MC2_DIAG_VERBOSE=1` to restore the engine's internal
`[TAG vN]` diagnostic chatter verbatim.

### What it is for

VERIFY-INTEGRITY-3 measured **83 distinct diagnostic tags printing in a DEFAULT
build** — output a real user sees on a normal launch with no `MC2_*` env set.
Nine repeated every 600 frames forever during play; four announced features
that were switched **OFF**. QUIET-DEFAULT-BUILD-1 routed ~380 call sites across
46 files behind this one gate. A measured default-env `mc2_10` run went from
**79 distinct tags / 439 diagnostic lines to 9 tags / 44 lines**.

### Why one gate and not one per tag

These lines share a single purpose — "show me the engine's internal chatter" —
so they share a single switch. Seventy registry entries nobody would ever set
is not a facility. Anything needing **selective** or **structured** control
keeps using the per-subsystem facilities: `MC2_TERRAIN_LOD_CHUNK_DIAG` bits for
terrain, `MC2_DIAG_TAGS` for the structured JSONL trace.

### What it does NOT gate

Ten tags still print unconditionally, on purpose, because the **verification
harness parses them** — silencing these would blind the smoke gate, which is a
worse failure than being noisy:

`BUILD_FINGERPRINT` `INSTR` `PERF` `TIMING` `TGL_POOL` `ASSET_SCALE`
`ASSET_LOAD` `RENDER_SNAPSHOT` `QUADSETUP_SKIP` `SMOKE`

Each is recorded in `tests/contract/default_build_quiet_baseline.json` with a
`keep` reason naming the harness code that reads it. Moving any of them behind
a gate is a **harness-contract change** and belongs to its own slice.

### Implementation

`GameOS/include/mc2_diag_verbose.h` — header-only, so no CMake change and no
link-order risk (GameOS, mclib, code, RenderWorld and GameAdapters are separate
link units, but `GameOS/include` is on all of their include paths). Four
macros, each a **one-token** replacement for the print call it wraps:

| macro | replaces |
|---|---|
| `MC2_DIAGF` | `printf("[TAG v1] …")` |
| `MC2_DIAGFE` | `fprintf(stderr, "[TAG v1] …")` |
| `MC2_DIAG_PUTS` / `MC2_DIAG_FPUTS` | `puts`/`fputs` sink of an assembled line |

Read once per translation unit (getenv-seeded static), so it cannot drift
mid-run. Default-OFF changes **no** rendering or gameplay behaviour — the only
effect is whether the lines are written.

**Do not wrap a variadic macro's body in these.** Nesting `##__VA_ARGS__` inside
another variadic macro does not expand under MSVC's traditional preprocessor
(this broke `COMPUTE_TRACE` in `gpu_cull_compute.cpp`). Gate such a macro's
*condition* instead.

### The ratchet

`scripts/check-default-build-quiet.py`, wired into `check-contracts.sh` as
`default_build_quiet`. It is a **runtime** check because "is this printf gated?"
is not answerable lexically. It grades the newest smoke run taken with **no
output-affecting `MC2_*` env** (decided from the run manifest's `env_gates`),
looks only at the per-mission stdout logs, and fails on any tag not in the
baseline. It SKIPs (exit 0) when no clean run exists; the contracts row never
launches the game. The fresh launch is the `quiet` stage of `scripts/merge_gate.py`
(`--fresh-smoke --exe <install>/mc2.exe`).

- `MC2_VEHICLE_LIT_PATH` — **VEHICLE-LIGHTING-PATH-1, default ON** (`=0` restores the shipped unlit-vehicle output). Puts GROUND VEHICLES on the same lighting path as every other object class. **The bug:** every other class populates its per-object light row via `CacheGpuLightData()` before drawing — `mech3d.cpp:5614`, `bdactor.cpp:3144/:3181/:4821` (buildings), `:6566` (trees), `genactor.cpp:1256` (generic props). `GVAppearance` called **neither** `CacheGpuLightData()` **nor** `submitMultiShape()`, yet renders unconditionally through the legacy `TG_Shape::Render` path, which consumes `lightData_` at `tgl.cpp:3508` with no gather and no eligibility guard. Buildings reach that same legacy `Render` only as an `if (!submittedToGpu)` fallback (`bdactor.cpp:2313`) they normally never take — so vehicles were the only class actually exercising an ungathered row. **Consequence chain, every link verified against committed blobs:** (1) `TG_HWLightsData()` zero-inits `numLights_` (`tgl.h:339`); (2) `addLightDataStructure` is a pure dedup/append with **no back-fill** (`txmmgr.cpp:1929-1988`), so the all-zero row is stored verbatim; (3) `calc_light` takes its `numLights.x==0` early-return, and because `MC2_STATIC_PROP_LIGHTING` is **not** defined for this shader (only `mech.vert:15` / `static_prop.vert:20` define it, and nothing injects it at compile time) it returns `vec3(1,1,1)`, discarding even the per-vertex `base_light` (`lighting.hglsl:232-236`); (4) `ENABLE_VERTEX_LIGHTING` is `1` globally (`lighting.hglsl:8`); (5) `gos_tex_vertex_lighted.frag:60` computes `c.xyz = c.xyz * lighting`. **Net effect: vehicles rendered at RAW ALBEDO x 1.0, fully unlit, day and night.** **Why this looked like an albedo problem and is not:** mechs and buildings receive `ambient + sun*ndl`, which exceeds 1.0 in daylight, so a vehicle texture at the 49th percentile of the corpus (`trucksprop.tga` masked luminance 85.9 vs median 86.2) still looks dark parked beside a mech. The albedo theory was measured and correctly retracted in `fc43338a`; this reconciles that measurement with the symptom — **do not reopen it**. **Why not route vehicles through `GpuStaticPropBatcher`:** `static_prop.vert:713` deliberately omits point/spot ("negligible for buildings"), so that would match buildings but still not mechs; and vehicles are movers, so a static-transform batcher would collide with in-flight static-prop work. Instead this routes them into the same full 6-type `calc_light` that `mech.vert:219` uses — a strict superset of the building path. Ships with `MC2_LEGACY_LIT_MC2_FRAME` and `MC2_LIGHT_POS_COLUMN_FIX` promoted to default-ON (both become load-bearing only once this is on), plus the night light-pool term added to `gos_tex_vertex_lighted.frag` — the only object shader that lacked it — uploaded via the new `gos_UploadObjectLightPools` seam. Visual-only; no geometry/objectId/UI/gameplay change.

- **options.cfg `SunElevationFix`** (this was the env gate `MC2_SUN_ELEVATION_FIX`, deleted 2026-10-12: the value is now the options.cfg key `SunElevationFix`, read once at startup; `=0`/`=1` in the text below means `FALSE`/`TRUE` (or the number); `MC2_OPTIONS_OVERRIDE="SunElevationFix=<value>"` sets it for one run without editing the file) — **SUN-ELEVATION-FIX-1, default OFF** (`=1` opts in; unset/`0` is the legacy three lines bit-for-bit). `Camera::lightDirection` (`camera.cpp:2244-2248`) builds a vector whose **horizontal part is already unit length** and whose `z` is `sin(pitch)`, and only *then* normalizes the whole thing — so its elevation is **`atan(sin(pitch))`, not `pitch`**. Every mission with a non-zero authored pitch gets a sun *lower* than its `.fit` asked for: **mc2_24 authors 75° and receives 44.0°**, mc2_01 50° → 37.5°, mc2_03 46° → 35.7°. Verified across all 24 shipping missions offline (`terrain_sun_elevation_is_atan_sin_pitch_not_pitch`; per-mission table via `--test print_stage_d_delta`). **Separate defect and separate gate from `MC2_SUN_AXIS_FIX`:** that one is about the *frame* of the object-light row and touches only mech/vehicle diffuse; this is about the *elevation* of the terrain sun and touches nearly everything else. They compose; neither implies the other. **Why default OFF — the blast radius is the world, not the terrain:** `lightDirection` is the single source for `gos_GetTerrainLightDir`, and through it for the terrain NdotL, the static-prop sun (`u_terrainSunMC2`), the **shadow projection matrix** (`gos_postprocess.cpp:455` `buildStaticLightMatrix`, `:3214`, `:5208`, `:5502`, `:5688`), SSAO/screen-FX, **and** — via `intensity = terrainNormal · lightDirection` handed to `Camera::getLightRed` (`mapdata.cpp:1898`) — the **sun colour byte of every actor class**. It moves sun direction and shadow direction together, on every mission at once. Too large to enable on arithmetic alone with launches blocked. **Correction (this row's first draft claimed otherwise):** it does **not** move the pre-burned terrain colormap. `burnInShadows` (`terrtxm2.cpp:609`) reads `eye->lightDirection` only under an `if (eye)` guard (`:816`), and its call chain runs inside `land->init()` at `mission.cpp:3710` — *before* `eye = new GameCamera` at `:5108`, with `eye` nulled on teardown at `:5541`. At burn time `eye` is NULL, so the bake takes the `(0,0,1)` straight-up fallback and the mission sun never reaches it; it is also one-shot and disk-cached (`if (!burnedIn)` then `saveTGAFile`). The colormap is unaffected by this gate in either position. **Degenerate-pitch guard:** for `cos(pitch) < 0` the spherical form flips the *azimuth* 180° against every shipped build, so those missions return the legacy vector **verbatim** — among the 24 that is **mc2_10 (pitch 180) alone**, a regular check mission, which is therefore bit-identical with this gate on. `cos(pitch) == 0` (mc2_05/mc2_21, pitch 270) is *not* degenerate — the form collapses to straight down `(0,0,−1)`, no azimuth to flip — though their delivered elevation moves −45° → −90° (below-horizon night either way). **The epsilon is load-bearing:** `cos(270°)` evaluates to `−1.8e-16`, not `0`, so a bare `< 0.0` guard silently drops mc2_05/mc2_21 onto the legacy branch; the harness caught that on the first run and now pins it. **What ON unifies:** the corrected terrain sun becomes *exactly* `−swap(ObjectLights.light_dir)` — the vector mech specular already uses and the one `MC2_SUN_AXIS_FIX` gives mech/vehicle diffuse — so terrain, props, mech diffuse, mech specular and vehicles land on **one** sun vector by construction on all 23 non-degenerate missions. Neither gate alone achieves that. **Flip criterion:** a graded day-mission capture pair (mc2_24 biggest move) *plus* a look at shadow direction and the burned colormap, since those change too. Visual-only; no geometry/objectId/UI/gameplay change.

- **options.cfg `SunAxisFix`** (this was the env gate `MC2_SUN_AXIS_FIX`, deleted 2026-10-12: the value is now the options.cfg key `SunAxisFix`, read once at startup; `=0`/`=1` in the text below means `FALSE`/`TRUE` (or the number); `MC2_OPTIONS_OVERRIDE="SunAxisFix=<value>"` sets it for one run without editing the file) — **SUN-AXIS-FIX-1, default OFF** (`=1` opts in; unset/`0` is the shipped expression bit-for-bit). Applies the Stuff→MC2 axis swap to `ObjectLights.light_dir` inside `calc_light`'s two **directional** branches, so mech and ground-vehicle **diffuse** stop dotting an MC2-frame normal against a Stuff-frame sun. **The derivation, from the code that runs:** the row's `light_dir` is `GetLocalForwardInWorld()` on the sun's light-to-world (`object_light_row.h:123`,`:265-267` ← `txmmgr.cpp:2621`), built as `BuildRotation(EulerAngles(lightPitch, lightYaw+135, 0))` (`camera.cpp:509/:1860/:2110/:4252`). `LinearMatrix4D::BuildRotation` forwards to `AffineMatrix4D::BuildRotation` (`linearmatrix.hpp:85-86` → `affinematrix.cpp:162-194`) — *not* `Matrix4D::BuildRotation` in `stuff/matrix.cpp`, which an inherited note mis-cited; the bodies are arithmetically identical for `EulerAngles`, so the result stands but the citation did not. With `roll == 0`, row 2 is `(cosP·sinY, −sinP, cosP·cosY)`, and `GetLocalForwardInWorld` returns exactly that row (`FORWARD_AXIS == Z_Axis == 2`, `APPLY_FORWARD_SIGN` identity — `vector3d.hpp:55`,`:73`). **The cancellation that hid it:** `−swap(row) == (cosP·cos a, cosP·sin a, sinP)` with `a = lightYaw+45` — the true spherical toward-sun vector. The +90° between the object light's `yaw+135` and the terrain sun's `yaw+45` (`camera.cpp:2244`) is *exactly* cancelled by the axis swap, verified identically on all 24 shipping missions offline. **So the consumer that swaps is right and the ones that do not are wrong.** `mech.vert:279` swaps before using `light_dir` for **specular** and is correct — this gate does not touch it. The diffuse branches did not swap: with the mech clamp removed and a face pointed straight at the sun, `ndl == 0.0` on **14 of 24 missions** — anti-correlated on the majority, not "90° off", and the `mech.vert:223` clamp is what hid it. **Scope:** `TG_LIGHT_INFINITE` and `TG_LIGHT_INFINITEWITHFALLOFF` only (stock missions author the sun as the latter). POINT/SPOT derive direction from `to_light`, a position difference, and never read `light_dir.xyz` — the SPOT branch's own comment claims otherwise and the code beneath it disagrees, so no cone axis can move. **Implementation:** `calc_light` gained a 5th parameter; the 4-arg arity survives as a forwarder hard-coding `0`, so shaders that did not opt in are byte-identical *by construction* (`building_pbr.vert` untouched). Opted in: `mech.vert` (diffuse only) and `gos_tex_vertex_lighted.vert` **only on its `u_legacyLitMc2Frame=1` branch** — so `MC2_LEGACY_LIT_MC2_FRAME=0` reverts that shader completely. **Where it is visible:** on missions whose authored ambient alone clears the clamp (`0.35 + A ≥ 1`) the multiplier is pinned at 1.0 and this gate changes *nothing* — that is **mc2_10** (AmbientRed 192, a regular check mission: **zero delta measured**) and mc2_22. Elsewhere 32–97% of the normal sphere moves, up to 0.53 of full scale. **Why default OFF:** launches are blocked in this lane so no human has seen it; the change is large; and it is **not monotone** — measured over 4096 normals/mission it darkens about as many as it brightens (mc2_13: 47.7% brighter / 48.0% darker), so it cannot be sold as "brighter mechs". **Flip criterion:** one side-by-side on mc2_03 or mc2_13 with `=1` versus unset. Evidence: `tools/class_light_band_harness` Stage B/D, 42 tests, no launch. Visual-only; no geometry/objectId/UI/gameplay change.




  **Why it only detects — the correction of `db221dcc2`, which *declined* the GPU submit here.** That decline was justified on the ground that `gpuMechSubmitted` stays false and the CPU MLR path draws the mech via `mechShape->Render(true)`. **That is false in the only configuration where the decline can fire**, and the enclosing gate of the submit block is the proof: it requires `g_useGpuMechs && !previewContext`, which are exactly the conditions under which `updateGeometry` (`mech3d.cpp:4567-4576`) transforms `mechShape` with a **fast-transform** variant — preview forces the full `TransformMultiShape`, and `!g_useGpuMechs` falls to the full transform in the `else` arm. In the default configuration (`g_useGpuMechs` and `g_useGpuMechLeafSkip` are both `envFlagDefaultOn`, `gos_mech_batcher.cpp:134`/`:214`, modern shadow path active) that variant is `_HierarchyOnly`, which delegates to `TransformMultiShape_BuildRecipe` (`msl.cpp:2003`) and hits `if (s_buildRecipeOnly) continue;` at `msl.cpp:1910` **before** the per-leaf dispatch. `TG_Shape::MultiTransformShape` therefore never runs, `lastTurnTransformed` is never advanced (its only writers are `tgl.cpp:1911`/`:1972`/`:2984`, all inside the skipped per-leaf dispatchers, plus `Touch()` at `:4352`, called on building and tree shapes only — never on `mechShape`), and `TG_Shape::Render` returns at the staleness guard `tgl.cpp:3190` **without drawing**. The engine documents this twice in-tree: `mech3d.cpp:4560-4563` ("the GPU fast-transform variants leave `listOfVertices` stale, so `TG_Shape::Render` early-returns and the preview goes blank") and `mech3d.cpp:3117-3124` — the `MECH-CULL-CPU-FIX` comment, which records it as an **observed runtime bug**: "we skipped the GPU submit and fell back to the CPU `mechShape->Render()` path, **which does not actually draw** while GPU mech batching owns rendering → the mech vanished for that frame → center-screen flicker." Declining reintroduced a bug this file had already fixed once.

  **And the decline was worst in its own target case.** It cannot fire in steady state: `Mission::update()` calls `clearArrays()`→`resetLightData()` (`code/mission.cpp:1146`), then `CacheGpuLightData()` stamps `cachedFrame_ = g_mc2FrameCounter` (`mech3d.cpp:5793`, ungated by cull), then `draw_screen()` runs the check — and `g_mc2FrameCounter` is incremented **only after** `draw_screen` (`GameOS/gameos/gameosmain.cpp:2207`). Reset, stamp and check share **one counter epoch**, so the stamp always matches. The stamp can only go stale when `Mech3DAppearance::update()` does not run at render cadence — the Alt+D debug-draw latch (`gameosmain.cpp:1816`) or the Ctrl+R `doTransformMath` toggle (`code/mechcmd2.cpp:2295`) — but those skip `Mission::update()` itself, so `resetLightData()` does not run either, the table is **not** rebased, and the "stale" index still names its own correct row. Pre-fix those frames rendered **correctly**; the decline made the mech **vanish** on them. The decline was therefore **inert in steady state and strictly harmful whenever it fired** — no reachable case improved.

  **Why the range check clamps rather than declines:** an out-of-range `light[]` read is undefined, so the check must stay — but slot 0 is the pre-slice substitute and a defined in-range row (the static/baked prefix under LIGHTBAKE). An invisible mech is a worse outcome than a mistinted one for the actors the player aims at and is shot by. The check now also applies on the stale path, which is where an out-of-range index is most likely. **Fail-loud:** `[LIGHTROW_FRESHNESS v1] event=mech_stale_row_detected` emits once per distinct `mechType` with the uncapped running total inline, plus an `event=mech_row_out_of_range` one-shot; the totals ride the **always-on** per-mission `[MECHBATCHER v1] event=stale_light_row_summary` line (`GpuMechBatcher::onMapUnload`), so they are visible on a supervised run **without** the env-gated mech-batcher stats trace. Previously they were readable only from their own once-per-mech-type line, which made a count that started or grew later unobservable. `GpuMechFallbackReason::StaleLightRow` is retained for numbering stability but is **no longer recorded** — nothing falls back, so recording a fallback would be false. **Why default-ON:** what ships default-ON is the detector, the bounds clamp and the per-mission report — none of which change what is drawn relative to the pre-slice read, except by replacing an undefined out-of-range read with a defined one. **Honest limit on the evidence:** engine launches are hard-blocked in this lane; the draw-path chain above is a source trace, not an observed frame, and the one **inferred** link is that `gos_IsModernShadowPathActive()` (`gameos_graphics.cpp:10133`) is true in a normal session — it is a runtime `shadow_terrain`-material-loaded predicate, not an env default. `stale=0` on the per-mission line means the hazard is **inert**, the predicted steady-state result; non-zero means some actor's `update()` is not running at render cadence (candidate: the `withdrawing` early return at `code/mech.cpp:6117`) and the repair is to **re-stamp the row at `update()` time**, not to decline at render time. `oob` **must read zero**. **Not graded visually** — engine launches are blocked in this lane.
- `MC2_CONFIG_DUMP` — **Typed gate registry (`Gates/`), default `default`.** Scope of the `[CONFIG v1]` dump the game and the editor print at startup: `default` lists the gates the environment sets plus a `summary` line, `all` lists every row (about 1100 lines), `none` prints the summary only. Read in `Gates/gate.cpp`.
- `MC2_CONFIG_STRICT` — **Typed gate registry (`Gates/`), default OFF; `scripts/run_smoke.py` sets it to `1`.** A bad value (a Bool that is neither a known spelling nor empty, an unparsable number, an unknown enum token) or an unregistered `MC2_*` variable in the environment ends the process at startup with exit code 78 after printing `[CONFIG v1] warn=...` lines, so a typo in a smoke harness fails loudly instead of silently doing nothing. Read in `Gates/gate.cpp`.
- `MC2_PLAY_MISSION=1` — **Typed gate registry (`Gates/`), default OFF, dev-only.** Scripted mission commander plus `[MISSION_OBJECTIVES]` / `[MISSION_ENEMIES]` / `[MISSION_VERDICT]` reporting (`code/mission_update_test.cpp`); driver `tools/play_mission.py`, design `docs/autoplay-mission-bot.md`. Companions, all default OFF: `MC2_PLAY_MISSION_INVULNERABLE` (home team takes no damage), `MC2_PLAY_MISSION_SKIP_CINEMATICS` (forces opening movies to end), `MC2_PLAY_MISSION_SECONDS` (simulation timeout, default 300), `MC2_PLAY_MISSION_GOTO=x,y` (order the home lance to a world position).

## Container pak (MC2_PAK)

`MC2_PAK=0` forces the FST archives: `paks/stock.mc2pak` is not mounted. Default ON (the deploy packs one and the VFS mounts it at the FST rung when its source FST TOC hashes match). Temporary kill-switch, removal condition: milestone M5 of the container plan.
