# 1458: "freezes on loading a map" (0.2.1): first map load like a new player

Status of this document: CODE READING ONLY. No game was started. Lane-card rules 8 and 10 allow game runs only through
`pc_run.py` rows on the repo build and only in the lane install; a fresh public 0.2.1 install (base zips + update) in a scratch
folder is a second install and is refused. So every seconds / longest-gap / SLOW_LOAD / MAIN_STALL / HUNG / crashes/ / picture
figure the order asks for is NOT RUN. Everything below is read from the source at this branch (main, 0.2.1 + later commits);
where the released 0.2.1 may differ, that is said. Each claim is ESTIMATE unless it names a line.

## What a player sees, in order

1. mc2.exe starts. `MissingStockFiles(".")` runs before any game file is read (GameOS/gameos/gameosmain.cpp:~946,
   Platform/DataPath.cpp:119 `MissingStockFiles`, :133 `StockMissingMessage`). Missing core files give a message box and exit 2.
2. Window opens, archives mount (code/mechcmd2.cpp:505-535), `startStartupPreload` reads the archives in the background
   (code/startup_preload.cpp:121).
3. Opening film `msft.bik` (code/mainmenu.cpp:1117), then the main menu.
4. Click on a mission: load screen (code/loadscreen.cpp), progress `loadProgress` 0..100 (code/mission_init.cpp:143-880),
   doors open at >99 (loadscreen.cpp:395). There is NO "press a key" step at the end of a load in the code: the doors
   open by themselves. (Searched `press`, `any key`, `ClickToContinue`; the only hit is the UI-command test hook.) Case 6 part
   2 therefore has no freeze path of its own.
5. Watchdog (GameOS/gameos/gos_render.cpp:313-375): a window thread that pumps nothing for >= 4 s writes `[SLOW_LOAD]` when a
   load scope is open, else `[MAIN_STALL]`; Windows' own "not responding" verdict writes `[HUNG v1]`.

## Per case: freeze, or only looks like it

| # | case | verdict | evidence |
|---|---|---|---|
| 1 | complete install, cold caches | LOOKS frozen (window idle, then loads) | INSTALL.txt step 3 of the release itself says "The first launch compiles shaders and builds caches ... the window may look idle". The load is judged by SLOW_LOAD (limit 2000 ms between pumps, scripts/smoke_lib/playpath_checks.py:19). Seconds NOT RUN. |
| 1b | warm caches | not expected to freeze | same gates are strict in the merge gate (playpath_checks.py `SLOW_LOAD_WARN_ONLY = False`). NOT RUN on 0.2.1. |
| 2 | laptop, weak graphics | UNKNOWN | not run; the cold shader/pipeline-cache build (vk_render_infra.cpp:~360 `[VK_PIPELINE_CACHE]`, cold when no file) is the cost that scales with the card. |
| 3a | update extracted WITHOUT the base | FAILS with a Windows loader error, not our message | update zip has mc2.exe but NO SDL3.dll / avcodec / msvcp140 (only mc2res_64.dll and modkit dlls; all in base-pt2). The loader refuses before main(), so `StockMissingMessage` (which does say "mc2-update-*.zip alone is not the game") never shows. Not a hang. ESTIMATE from the zip listing. |
| 3b | update over base, one base archive missing | stock.mc2pak (pt2): clear message. loose.mc2pak (pt1): message names `data/tgl/128/`, not the zip. sound.mc2pak (pt1): SILENT | pt1 = loose + sound paks, pt2 = stock pak + exe/dlls. If pt2 is missing the exe is the update's and 3a applies. `mclib/vfs_index.cpp:287` mounts sound only `if is_regular_file`; no message, no log row: a game without sound. Not a freeze. |
| 3c | update over old 0.1.4 with its old options.cfg | UNKNOWN | INSTALL.txt forbids extracting over an older install; options.cfg is kept (not touched). Not run. |
| 3d | a FastFile (.fst) entry listed in system.cfg but absent | silent half-init | `FastFileInit` (mclib/fastfile.cpp:36-45) treats `open` return 2 (file absent, mclib/ffile.cpp:118) as success: the FastFile is pushed with a null handle. Only affects classic FST installs, not the 0.2.1 pak release. |
| 4 | community campaign without its archive | message in log only for the pack; the campaign list uses `missingDeclaredPacks` (code/career_catalog.cpp:70) | mclib/vfs_index.cpp:384 prints `[PAK] declared pack missing` to stdout (not a dialog). A campaign mission whose terrain pak is missing is refused by name (code/logisticsmissioninfo.cpp:248-254, logged, returns -1). Player sees: mission not startable, no message on screen found. INSTALL.txt says "extract both campaign zips or none". |
| 5 | little graphics memory | switch exists | `MC2_GPU_BUDGET_MB` (GameOS/gameos/vk_render_infra.cpp:345) clamps the residency budget downward only; it is a diagnostic clamp. Not run. |
| 6a | opening film, nothing pressed | looks like a wait, not a freeze | `msft.bik` is plain playback (mainmenu.cpp:1117-1121); `pumpMain(4.0, FrontEndMovie)` keeps pumping. skipIntro exists (mainmenu.cpp:853). Whether Esc/Space skips it was not verified. |
| 6b | alt-tab during a load | not expected to hang | the load pump services events without consuming focus (gos_render.cpp:275 "Pump only"); a stall is measured by HUNG/MAIN_STALL rows. NOT RUN. |

## Smallest repairs (not written)

* 1: show a text line on the first-run screen ("Building shader cache, first start only, this can take a few minutes") from the
  existing `[VK_PIPELINE_CACHE] status=cold` branch, and keep pumping the window during it. One string + one draw call in the
  loading draw hook (`set_loading_draw`, loadscreen.cpp:~420).
* 3a: nothing in-game can help (loader error before main). Repair is the update zip's file name/readme: ship the
  `mc2-update-*.zip` with a visible `READ ME FIRST - needs base zips.txt` at the top of the archive. Alternatively delay-load SDL3.
* 3b: in `MissingStockFiles` add `paks/sound.mc2pak` and name the zip per entry ("mc2-base-pt1.zip" for loose/sound, "mc2-base-pt2.zip"
  for stock). Three lines in Platform/DataPath.cpp:128-139.
* 3d: `FastFileInit` should fail when `open` returns 2 (`result != 0`). One line, fastfile.cpp:41.
* 4: when `missingDeclaredPacks` is non-empty, grey the campaign entry with the pack name (career_catalog.cpp:70 already computes it).
* 5: none needed; mention the switch in docs if the owner wants players to use it.
* 6: if the film does not skip on a key, wire the existing `skipIntro()`; confirm first.

## Not done (needs a run the lane cannot make)

Every number the order asks for: seconds to playable, longest gap, SLOW_LOAD / MAIN_STALL / HUNG lines, crashes/ reports,
pictures; the laptop run (case 2); cases 3b/3c/4/5 as real starts of the released 0.2.1. To measure, the owner (or a lane with an
explicit grant for a scratch install of the public zips and the --via-menu path) must allow a second install.
