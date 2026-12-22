# Tuning FX looks in the toy scene (toy-fx loop)

One look try used to be a full game lane: build, install, launch, load a mission, capture (about 2 minutes per try on a warm PC, 30+ minutes the first time, see "Measured" below).
In the toy it is: save the shader (or the tuning file), read the next picture (about 1 to 3 seconds). Then confirm once in the game.

## What the toy draws

`mc2_toy_scene --fx LIST` fires the stock beam weapons on a loop (`mlaser, laser, mpulse, pulse, blue`, or `all`; several are drawn as parallel
lanes). The bolt definitions are the game's own: each shot reads its `BeamProjectileData` from `data/objects/object2.pak` (packets 456, 457,
463, 465, 888 = effects.csv rows 12, 15, 13, 16), builds the same `FxPacket` the game's extract builds and calls `WeaponBolt::drawPacket`.
The beam then goes through the game's real path: `gos_tube_ribbon_enqueue` -> `gos_tube_ribbon_flush_deferred` inside a
`gos_vfx_native_batch_begin/end` pair (gamecam order) -> the VFX island and `shaders/vulkan/vfx_particle.*` (built as `vfx_indexed` too).
Nothing about the look is reimplemented in `tools/toy_scene/toy_fx.cpp`; it only supplies the geometry the game's weapon update supplies
(axis +- bulge width, the weapon's wiggle, the UV scroll) and a loop clock.

Scene, light and camera are the toy's: `--scene patch --preset day|dusk|night|mc2_01 --camera low|close|yaw,elev,dist --res WxH`.
The lighting preset drives the terrain and the post chain (fog, tone map, bloom) the beam is composited into.

## Hot reload

```
mc2_toy_scene --scene patch --fx laser,pulse --preset night --camera low --ui --watch-src A:/path/to/worktree/shaders/vulkan --fx-tune tune.txt
```

* Shaders: with `--watch-src` (or `--tune`) a save of `vfx_particle.vert/.frag` or an include recompiles the **Vfx** group (`vfx_particle` and
  `vfx_indexed`, both stages) with glslangValidator + spirv-opt, checks the descriptor/push-constant interface is unchanged, and swaps the modules at a
  frame boundary. The window keeps running; the console prints `toy_scene watch compile_done_ms=...`.
* Tuning file: `--fx-tune FILE` re-reads `key=value` lines when the file changes: `vfx.brightness`, `vfx.additive`, `vfx.alpha`, `vfx.agefade`,
  `vfx.soft`, `vfx.softdist`, `vfx.lit`, `vfx.litstrength` (the game's `gos_vfx_set*` scalars).
* Beam body constants (`beam_vfx.h` radius, span) are `constexpr` in the game; the look inside the tube (lumps, seams, tint) is in the fragment
  shader, so it is covered by shader reload.

## Look sheets

```
py -3 tools/toy_scene/fx_sheet.py --exe <mc2_toy_scene> --cwd <install-like dir> --out <dir> --fx all --presets day,night --res 1920x1080,4096x2160 --strip 8
py -3 tools/toy_scene/fx_sheet.py ... --ab "base=" "wide=--env NAME=VALUE" --ab-spv "base=" "new=<spv dir>"
```

Writes one PNG per preset x camera (`low`, `close`) x resolution, `contact.png` (all of them tiled), `strip.png` (N consecutive frames of the first
shot, `--seq-dt` apart) and, with `--ab`, `ab.png` (each variant side by side: extra toy args and/or a shader directory through `MC2_VULKAN_SPV_DIR`).

On the box (or on the PC 2070 with `--local`, or by itself when the box does not answer): `py -3 tools/box_run.py --gpu auto -- "toyfx:laser,pulse:day,night:1920x1080,4096x2160:8"`; the sheets land under the run's report dir (`toyfx/`).
On the PC use the 2070 only (`--gpu 2070`, `MC2_VK_DEVICE=2070`), headless and offscreen.

Beam readability numbers (LOOK-TGT-A, look-neutral): `py -3 tools/pc_run.py -- "toybeam:laser,mlaser,pulse,mpulse:day:1920x1080,4096x2160:game;low;close"`
renders every shot with its beams and without (`--ab "fire=" "bg=--fx none"`), then `tools/toy_scene/beam_readability.py batch` writes
`toybeam/beam_table.md` (one fx per scene, one subdir per fx): beam FWHM, endpoint flash diameter and flash/beam hierarchy per shot, as px and % of image height, beside the
reference measurements of reviews/look-target-images-astra-1212.md section 4.1 (ref 13: beam 3 px, impact 32 px at 864 high = 10.7x).

## The loop for a look lane

1. Start the toy once with `--watch-src` on your worktree's `shaders/vulkan`, at the look you are tuning (night + low is the hard one).
2. Edit, save, read the new frame. Use `fx_sheet.py` for the whole shot set and `--ab` against the previous revision.
3. When a change is accepted: **one** PC build and **one** in-game capture to confirm (the toy is not the game, see "Differences").
4. Hand back with the toy sheet and the game capture side by side.

## Differences from the game (parity)

Same effect, same camera, same light (mission mc2_01, medium laser, bookmark 45/24/220), game left, toy right:
`parity_game_vs_toy.png` (proofs: `G:/mc2-proofs/toy-fx-1/`). What matches: the beam itself (the same code and shader: colour, core, lumps,
width law), and, since this lane, the ground glow the beam throws (the toy feeds `beam_lights.h`'s own sampler through the terrain light pool).

| Difference | Effect on a look call | Status |
|---|---|---|
| Muzzle flare, impact/hit sparks and the water-miss puffs are gosFX effects (MLR clipper + effect library) | The bright beam ends and the red sparks over water are missing | Not in the toy yet (needs the MLR/gosFX init in the toy: `Stuff`, `MidLevelRenderer`, `gosFX` classes, `effect.fst`) |
| PPC bolt, missiles and trails, explosions, CardCloud smoke | Not drawn | Same cause: the game's missile/PPC paths read the global `eye` and the gosFX library |
| Terrain: toy patch has a blurry colormap and no detail textures; the mission has sand/water/palms | Contrast of beam against ground differs | Toy limitation (it stands in for cost and the FX look, not the mission art) |
| Mission framing: letterbox (cinematic bars), player HUD, real sky | Cosmetic | Not reproduced |
| Beam length/width: the toy beam is a fixed 180-unit lane; a real shot spans the real range | Thickness in pixels differs with distance | Use `--camera` close/low to match the distance you are judging |

Fog, tone map, bloom and the other post passes are the game's (the toy runs the same post chain), so they are not differences.

## Measured

Same shader edit, same PC (RTX 2070), 2026-12-08:

| Try | Stages | Wall time |
|---|---|---|
| Full game, warm | edit to build 20 s, deploy 31 s, launch + load mc2_01 + capture 59 s | about 111 s |
| Full game, first time in a fresh install | build 230 s, deploy with the bootstrap seed 1430-1750 s | 30 min or more |
| Toy | save to new pixels, scene kept running (compile of the 4 `vfx_particle` variants runs in parallel: 0.7 to 2.8 s) | 1.0 to 3.1 s (earlier serial compile: 5.8 s) |

The game number is the best case (warm caches, nothing else running, no review time). A game try also costs a build slot and the
game's load. The toy try is 35 to 100 times faster and you see every effect on one sheet instead of one bookmark.

## toy-fx-2 (parity + effect layer)

- Default scene is now `--bare --patch 49 --crop 2560` at the game camera `45,24,220` (mc2_01 preset); the burnin falls back to the .tga when the install has no .jpg. Parity image: G:/mc2-proofs/toy-fx-2/parity2_game_vs_toy.png (detail layers, water and the tight glow with dashed ground marks now match the game).
- Detail normals need the cooked sidecars (box install has them; a lean PC install without them renders blurry terrain).
- gosFX layer (muzzle flash, ground/water miss effects via WeaponEffects) is compiled and runs in the toy, but is NOT yet proven visible: the orbit focus check line is off and no game-vs-toy pair exists for it. PPC, missiles, explosions/smoke: not started.
- The 4096x2160 box sheet was not produced: the vast box refused SSH (connection refused) during the run.
- box_run toyfx pre-build now prints compiler errors instead of a 200-line warning tail.

## Toy-vs-game parity capture (toy-fx-8)

WHAT: a reproducible live-sim game fire capture and a toy frame with the same camera and time since fire, compared on effect pixels only.
WHY: the bookmark sweep freezes the sim, so it never shows fire; parity needs the live sim.

- Game: `scripts/run_frame_sequence.py` with `MC2_CAMERA_PARK="x,y,rot,proj,alt@F>x,y,rot,proj,alt+N"`, `--start-frame 1900` (mission starts near render frame 1472; fire starts at scenarioTime 5 s), `MC2_LOG=1`, and `MC2_FX_FORCE_SPAWN=loop` (whole bank) or `3`..`8` (only the first firing mech, only weapon slot 0..5). `[FX_FORCE_SPAWN bank|packet]` log lines give the muzzle and hit points.
- Age since fire per frame: `tools/toy_scene/fx_ages.py DIR`.
- Toy: `--camera yaw,elev,dist` (the toy yaw is the game rot; fx_parity_jobs.camera_from_pose derives it from the pose record), `--cam-target x,y,h`, `--fx-line mx,my,mz,tx,ty,tz` (mech-relative, heights above ground), `--time AGE`. A no-fx toy frame at the same `--time` is the toy background (water animates with time). Jobs live in `tools/toy_scene/parity_jobs/`, run by `fx_toy_batch.py` from one box `gpu:` row.
- Metrics and pick sheet: `tools/toy_scene/fx_parity.py compare`.
- Not comparable: terrain (the toy patch is not the mission terrain), so ground-glow footprint and beam height above ground differ by design; the game's mission HUD is masked as noise.

## MECHS-FX-04.1 (toy-fx-12): what was carried from the old stack, and what was not

The old toy-fx-3..10 branches sat on a stale base (3672be511). toy-fx-12 is a fresh branch off origin/main; every commit below was cherry-picked by hand (the old stack is not continued).

| Class | Commits (old sha) | Carried |
|---|---|---|
| toy-only (tools/toy_scene, box_run, docs, allowlists) | 6983bce7a, 90467835b, ccdcc5214, 582364ca9, 9b6a7a5e6, e5bb29bf7, 289cf85cf, 6b084e1b2, 4f2c06a34, 193e5aa56, 91f551b4f, 882525ee9, 1e3173d9f, ff403d659, 1a8bb6054, 629c7b411, 5845941387, 0b6290f3d, 38d5efbd4, 8476daf79, 7c6ba7e46 | yes (docs/allowlist hunks merged by hand) |
| engine-parity seams (behaviour-neutral, default-off or refactor-only) | c5376ca51 + 562554f70 (FX_FORCE_SPAWN=3..8 fixture and its log, default off), 712a10994 + 764ca6a44 + 26c1c29a4 (FX_PACKET trace tag, mission-coordinate seed), 95ab8229d (shared flight / beam-vertex builders, mech smoke through one draw call, camera park tick moved after scripted writers), 27cb9e16b, 118aee453, 558bc69eb, 9f80738d0 (toy camera hold, shot RNG replay, Streak rack), 1fc653cd1 (draw helper moved to mech3d_render.cpp for the editor link) | yes; the beam, projectile and payload derivations now live in `code/fx_packet_derive.h` (new in toy-fx-12) |
| look (appearance changes, owner OK needed) | 274c347c7 (Mech_Explosion: drop the Light_Spike cloud and Glow card; owner-approved, S4), 3459dbcbf (VFX tuning scalars act on the Vulkan path) | NOT carried here: left for S4 / their own look item |
| tooling not carried (pick sheet, VkImageLiveToken live-count fix and its doctest) | 8bb517b82 (vk_image_resource part), 7c7849b17, 9dc9534b5, a8cf10b15, 695ce97c5 (docs for the dropped items), c494ea25d, 66e6a102e, c9ce4f0db, 99ab31a42 | no: they belong to the pick-sheet / live-count items, not parity |

Parity rule: the toy builds the same `FxPacket` the game's extract builds and calls the game's own `WeaponBolt::drawPacket` / `Carnage::drawPacket`; those call `gosFX::Effect::Draw`. `tests/unit/test_fx_packet_parity.cpp` pins the shared derivations (vertices, flight step, beam seed and UV phase, missile flight seconds) to the game's pre-share inline math.

## Per-effect parity sweep (MECHS-FX-08)

`tools/toy_scene/fx_parity_jobs.py jobs` turns one game fire capture (the toy-fx-8 recipe above, one run per effect: mlaser, pulse, PPC,
explosion, smoke) into toy jobs (a fire frame and a no-fire background per game frame, at the frame's age) plus a manifest;
`fx_toy_batch.py` runs the jobs on one GPU hold; `fx_parity_jobs.py report` writes `parity.md` / `parity.csv` (per frame, and one
median row per effect) and the pick sheets. The bars in the table (px_diff <= 25%, IoU >= 0.5, length within 20%) are provisional
reporting bars, not owner-set acceptance; the look call stays the owner's.

## Same-scenario-time fire/no-fire game pair (MECHS-FX-08 s4)

- The scenario clock is not the render frame: two runs of one mission start it 1-13 s apart at the same `--start-frame`. Capture the fire arm (`MC2_FX_FORCE_SPAWN=3..8`) and two no-fire arms (`MC2_LOG=1`, no fixture) with `--frames 200`, then pair by `sim_identity.scenario_time`: `fx_parity_jobs.py jobs --bg-dir NOFIRE1 NOFIRE2 --from-log --preset night` keeps the fire frames both arms cover and derives `--fx-line` from the log; `report --bg-dir NOFIRE1 NOFIRE2` pairs each frame (`fx_ages.match_bg`, within 0.04 s), rejects an arm that logged a volley, and masks pixels that change between the two no-fire runs.
- Fixture: `tests/visual/bookmarks/mc2_10_fx_fire_pair.json` (mc2_10 Zeus: PPC = slot 0, Large Laser = slot 5; mc2_01/03/05 carry no medium laser or pulse laser).
- Measured 12-18 (sha b060f55dfa): game pairs VALID for PPC and Large Laser; toy MISMATCH (PPC px_diff 97 %, toy mask ~100k px vs game ~2k: the toy PPC's light brightens a whole terrain block).
- Rerun 12-18 (lane 577, sha 55617d79f8): the mc2_10 Zeus bank is slots 0-1 PPC, 2-4 LRM, 5-6 Large Laser, 7-8 LRM, 9-11 Pulse Laser, 12-15 MG Array (no Medium Laser). The isolated fixture `MC2_FX_FORCE_SPAWN=3..8` reaches slots 0..5 only, so a pulse fire pair needs a fixture value for slots 6+ (`code/warrior_combat.cpp`); mlaser, explosion and smoke have no game fixture yet (NOT RUN).
- Rerun 12-20 (lane 577 r2, sha eeaf8058f7): `MC2_FX_FORCE_SPAWN=s6..s15` fires one bank slot 6..15 (default off); `s9` isolates the mc2_10 Zeus Pulse Laser. Pulse game pair VALID, toy MISMATCH (px_diff 99.98 %, IoU 0.0009). mlaser, explosion, smoke still NOT RUN (no Medium Laser loadout, no controlled death/damage fixture). Table: E:/mc2-live/proofs/577-mechs-fx-08-parity-rerun-r2-1220/FINDINGS.md.
