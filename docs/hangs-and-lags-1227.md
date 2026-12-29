# Freezes and lags while loading and playing (search, 12-27, item 1468)

Search only. No patch is handed in: no cause below is proved to function level (the logs carry no `LOAD_SCOPES`
rows), and a patch for an unproved cause is a guess. Each row names what to measure first.

Data used: A:/mc2-live-proofs/hangs-1227/kate/runs (24 missions, first load, kate, `LOAD_PHASES`, `PAK_IO`,
`MAIN_STALL`, `SLOW_LOAD`), A:/mc2-live-proofs/first-load-1227/{pc-cold,pc-warm,kate/out,laptop/out}/first_load/game.log
(menu path, `SLOW_FRAME`, `TXM_CACHE`, `LOAD_SPLIT`). Three computers (pc, kate, laptop), cold and warm.
`laptop24` and `kate24` (first and second load of all 24, 30 s of play) were not in A:/mc2-live-proofs/hangs-1227 when
this was written, so point 3 is only answered for the menu path and the first mission frames.

## Ranking (seconds a player waits x how often)

| # | what | seconds | how often | seen on |
|---|------|---------|-----------|---------|
| 1 | mission load, one frame of `game_logic` that holds the whole load (render_prewarm, terrain_data) | pc 8.9 warm / 20.6 cold, kate 6.9 / 19.5, laptop 10.2 / 33.0 | every mission start | 3 of 3, cold and warm |
| 2 | `TerrainTextures::init` runs in full on every load, also when all 100 composites are reused | 1.46-1.49 s (pc, kate), 2.65-2.70 s (laptop) | every mission start | 3 of 3, cold and warm |
| 3 | campaign start: one frame of 1.9-2.9 s `game_logic` before the intro cinema | 2.4 (pc), 1.9 (kate), 2.9 (laptop) | every campaign start | 3 of 3, cold and warm |
| 4 | first 7 frames of the first menu: 150-570 ms of `game_logic` each, about 2 s together | 1.5-2.0 | every program start | 3 of 3 |
| 5 | mission load pays `logistics: parsed 32 mech files` (0.63-1.1 s) on a path that skips the campaign screens | 0.6-1.1 | in the smoke path every load; a player pays it once, at campaign start (row 3) | 50 of 50 kate logs |

Smaller: first frame after the load, `draw` 672-721 ms (pc warm and cold, one frame, laptop and kate not
checked at that threshold); menu click `game_logic` 232-302 ms around frame 1884-1913 (3 of 3); `PAK_IO` digest
misses 1208-2516 per load costing 0.07-0.42 s (below).

## 1. What is inside terrain_data and the extra render_prewarm

Measured (kate `LOAD_PHASES`, 24 missions): terrain_data median 5.9 s (2.6-11.1), render_prewarm median 13.3 s.
Menu-path runs, `phase3=terrain_data_ready`: pc warm 3.05 s, pc cold 5.03, kate warm 2.76, kate cold 4.31, laptop
warm 4.63, laptop cold 7.05.

* `TXM_CACHE inputs_ms` is 1487 (pc warm), 1483 (kate warm), 2647 (laptop warm) with `rebuilt=0 reused=100`; cold
  1762 / 1461 / 2695 plus `rebuild_ms` 1.6-2.3 s. That is 49-58 % of the warm terrain_data phase on every computer.
  Code: `inputs_ms` is not the hashing only. `txmInputsMs` (mclib/terrtxm.cpp:624) is taken from `inputsStart`
  (mclib/terrtxm.cpp:147) to the end of `TerrainTextures::init`, so it holds the metadata read, every
  `hashTxmInput` (terrtxm.cpp:77, a `contentDigest` per input), the source pixel and mask decode
  ("Source pixels/masks must exist even on a warm load", terrtxm.cpp:157) and the enlarge loop (terrtxm.cpp:566-
  585). Which of these is the 1.5 s is NOT proved: the scopes `txm.hashInput`, `txm.init`, `txm.initTexture`,
  `txm.initMask` exist (terrtxm.cpp:79,144,764,861) and print with `MC2_DIAG_TAGS=LOAD_SCOPES`, which no run had.
  Plan: one run with `LOAD_SCOPES,LOAD_LAPS,LOAD_TOP` on pc and laptop; if the decode dominates, a warm load
  (composite key already stored) needs the pixels only for the 100 composites it would rebuild, so decode them lazily
  at the first miss, where `txmInputsVerified` already does the same for the digests (terrtxm.cpp:1604). Files:
  mclib/terrtxm.cpp. Same picture, same simulation if the key stays the same.
* Mission 9: `COLORMAP-BASE ... origin=cooked+stored resolve_ms=13262.5` (kate, 1460's ground colours). Known, not
  searched again.
* The 4-5 s of render_prewarm that are not ground colours: NOT named. `LOAD_SPLIT` of pc warm says total 8682 ms,
  `other=7090` ms, i.e. 82 % is in no scope; so the log shows no function. What the log does show inside render_prewarm,
  in order: island init of terrain, colour props, mech, sky (HDRI 8192x4096 import), water, shadow, `GROUND-AO` 31-37 ms,
  `SHADOW_BAKE` GPU 200-212 ms twice, `VK_PIPELINE_CREATE` (1459). None of these has a time in the log except the
  ones named.
* Digest memo: `PAK_IO scope=mission digest_misses=2319-2516 digest_miss_ms=66-417` on the first AND the second
  process (kate `-played` is a second load, 2319 misses again) in all 24 missions. Code
  (mclib/content_ir.cpp:334-338): with equal size and equal mtime nothing is read; after an unzip the mtimes differ, so
  the digest is read once and persisted (`flushContentDigests`, mission_init_load.cpp:762, vfs_index.cpp:699, stored
  to `cache/vfs`, limit 16 MiB, vfs_index.cpp:97 and :717). A player's second launch should show 0 misses. It shows
  2319 in the second run here: either the runs used a fresh user folder or the memo is not kept. NOT settled (needs
  the user folder of the `-played` run). Cost is 0.07-0.42 s, so it ranks low either way. The ember finding "EVERY
  model file is read and hashed at EVERY load" is refuted by that code for a kept memo: the memo hit is stat only.

## 2. Longest time without a new picture

* Kate drawn runs: `LOAD_PRESENT max_gap_ms` 1484-3847 ms per mission (phases.py `gap`); mission 9 is the 3847 one:
  `SLOW_LOAD` 2373 ms at frame 242 while the 4096 colour map resolves (`resolve_ms=13262`, 1460).
* Mission 5 only: `MAIN_STALL gap_ms=4266 phase=swap` at frame 11521, in the log after `VK_ENGINE_CONTEXT ... teardown`,
  i.e. at exit, not in play. Once in 24, not seen elsewhere: single sample, cause NOT explained (the shutdown worker
  "ICD retained until process exit" is the next line).
* The 6.2 s in mission 1 on a warm start (1459 proof, `LOAD_PRESENT max_gap_ms=6308 phase=mission_load_start`): in
  pc-warm game.log the window is 44.0 to 50.35 s. In it the intro cinema `CINEMA1.BIK` plays from 44.02 to 49.23
  (`[VIDEO] stop`), with one `hudTextureMirror` upload every 66 ms, so pictures are shown; the counter measures presents
  of the load screen, not of the video. After the key (49.34) to `LAUNCH_UI` (50.225) 0.9 s pass with no log row:
  NOT explained. Just before the cinema, frame 1989 is one 2425 ms `game_logic` frame (row 3 above): the player sees
  a held menu picture for 2.4 s before the cinema. So the 6.2 s = 2.4 s stall + cinema 5.2 s - overlap; only the
  2.4 s and the 0.9 s are waits, the cinema is content.

## 3. Playing: pictures over 50 ms after the first 60

Only the menu path has `SLOW_FRAME` rows. Over 150 ms, per computer (frame, ms, `game_logic` ms):

* pc-warm: f22-28 226/183/163/546/352/204/357 (startup menu), f1884 248, f1989 2425, f2420 8904 (the load itself),
  f2432 675 (draw 672.6). pc-cold same frames, f2504 20563, f2522 731 (draw 720.9).
* kate-warm: f20-23 329/199/209, f1908 206, f1985 1952, f2429 6851 (draw 102). kate-cold: f20-25 168-456, f1910 222,
  f1987 1860, f2521 19488.
* laptop-warm: f22-27 163-442, f1912 294, f1989 2951, f2447 10231. laptop-cold: f23-29 155-505, f1913 313, f1990 2949,
  f2381 172, f2616 32977.

Same cause on all three: f20-29 (first menu), f19xx (menu click, 200-313 ms), f198x-199x (campaign start, 1.9-2.95 s), the
load frame. After the load, in the 30 s of kate's `-played` missions the logs were taken without the `SLOW_FRAME` and
`HITCH` tags (`Frames over 10 ms: 0 / 0` is the log of the harness, not a measure): NO cause for hitches in play can
be given from this data. The first frame after the load costs 672-721 ms of `draw` on pc (first use of the
terrain and prop pipelines; kate and laptop rows at that frame are below the 150 ms filter or absent: not proved).
`HITCH` rows: none in any file. The laptop24 and kate24 runs, which were run with `SLOW_FRAME,HITCH,MAIN_STALL`, are the
data for this point: re-run the table over them when copied.

## 4. Top five: cause and plan

1. Whole load in one frame (row 1). Not a freeze for the eye: `LOAD_PUMP` keeps presenting (max gaps 1.4-3.8 s,
   point 2), the player waits the full 6.9-33 s. Proved: `SLOW_FRAME f2420 frame_ms=8904 game_logic=8747`
   and `LOAD_PHASES total=8652` are the same load. Parts: terrain_data, render_prewarm. Plan: see row 2 and the
   `other=7090 ms` of `LOAD_SPLIT`: put scopes into the unscoped part first (render_prewarm island inits,
   code/mission_init_load.cpp after `texture_prewarm_ready`), measure, then move the ones that need no GPU to the
   prewarm workers. No file named yet.
2. Warm TerrainTextures::init 1.5-2.7 s: plan as in point 1 (mclib/terrtxm.cpp). Needs the `LOAD_SCOPES` run first.
3. Campaign start 1.9-2.95 s: `logistics: roster reset` 41.76 s, `catalog reloaded` 41.80 s, next log row 43.176 s
   (pc-warm): 1.38 s without a row, then `logistics: parsed 32 mech files in 701 ms` (43.96) and `LOGISTICS_START` (44.00).
   Code: the campaign start in code/logisticsdata.cpp calls `ensureMechBayDataLoaded("campaign-start")` (code/logisticsdata.cpp:159),
   which runs `loadPhaseB` to its end through `prewarm::finish` (code/logisticsdata_init.cpp:154-164), all in the
   game_logic of one frame. Proved from code and log that the stall is Phase B on the main thread; the 1.38 s before
   the parse is NOT named. Plan: `startPhaseB()` at the first menu frame (it is already `submitMain` with
   `co_yield` steps, logisticsdata_init.cpp:174-182), so the campaign click only waits for the rest. Files:
   code/logisticsdata.cpp, code/logisticsdata_init.cpp, the menu call site (code/campaign_shell.cpp:925,1950).
   Same simulation (the data is the same), same picture. Sizeable: needs an owner look at the order of loads.
4. First menu frames 150-570 ms, 7 frames, 3 of 3: `game_logic` while `VIA_MENU main_menu` and the intro video start;
   what runs is NOT named (first row of the log in the window is `hud_color` pipeline creation 15-16 ms, which is not
   the 100s of ms). Needs `LOAD_SCOPES` or a Tracy zone list for frames 20-29.
5. Mech parse in the mission load path (0.63-1.1 s, 50 of 50 kate logs): the smoke harness starts a mission without the
   campaign screens; a player who came through campaign start already paid it (row 3), `m_phaseBComplete` makes the
   second call a no-op (code/logisticsdata_init.cpp:154). So this is a harness cost, not a player cost, except for a
   player who loads a save straight from the main menu (not checked). Also the `invalid CSV rows 17/18` message
   for `heavycopter`, `mediumcopter`, `scoutcopter` appears on every load: log noise, not time.

## Ember findings checked

* content_ir.cpp:334: refuted for a kept memo (point 1, digest). Not settled when the memo is not kept.
* startup_preload.cpp:32: the worker reads the mod files (budget 1.5 GiB, 96 MiB per file) and 18 ground files,
  and stops only at exit (code/mechcmd2_frame.cpp:356) or when its plan ends. NOT proved to fight the load: no log row
  `STARTUP_PRELOAD` in any run (tag off). Needs a run with a mod and a slow disk.
* saveload.cpp:433 and saveload_load.cpp:953 (`while (mc2IsInMouseTimer);`): refuted as an endless wait. The flag is set
  at Platform/win32/LegacyMouse.cpp:202 and every exit between there and line 864 goes through `goto mouseTimerDone`
  (lines 395, 405, 657, 856), which clears it. It is a busy spin for the length of one timer pass; no row in any log.
* mission_init_load.cpp:772: the registration walk (`registerStaticPropsForMissionLoad`), `STATIC_REG_PREWARM ... elapsed_us=4101-5056`
  in kate logs: 5 ms. Refuted as a cost.

## 5. Not explained

* What the 82 % of the mission load that is in no scope is (`other=7090 ms`), and the 4-5 s of render_prewarm besides ground colours.
* Which part of the 1.5-2.7 s of `TerrainTextures::init` is hashing, decode or enlarge.
* The 1.38 s before the mech parse at campaign start, the 150-570 ms frames at menu start, the 0.9 s after the intro cinema key.
* Why a second launch shows 2319 digest misses again (user folder or memo).
* The 4.27 s `MAIN_STALL` at exit of mission 5, one sample.
* Everything about hitches in play: the data with the tags is not here yet. No claim is made.
* Measurements: one run per computer and state; the same cause on three computers is evidence, the numbers are a hint.
