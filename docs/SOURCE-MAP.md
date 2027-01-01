# Source map

One page: which folder, what it is for, the two files to open first, and the trap that has caught people there.
Read [AGENTS.md](../AGENTS.md) first for the build commands and the ten traps this page refers to by number.
File names are checked against the tree; line numbers are left out on purpose because they move.

## Folders

| Folder | What it is for | Start with | Trap |
|---|---|---|---|
| `code/` | The game itself: missions, units, orders, screens, campaign, saves | `mechcmd2.cpp` (start and frame loop), `mission_update.cpp` (one simulation step) | Drawing and simulation are separate: a `render()` only queues, and the step must not read anything of the frame (trap 6) |
| `code/net/` | Two-player mode: both computers run the same step and compare a checksum | `lockstep.h`, `runtime.cpp` | A change that alters any simulation result on one PC ends the match (trap 6). `docs/multiplayer.md` has the protocol |
| `mclib/` | The engine library from Microsoft: files and archives, terrain, shapes, the ABL script interpreter, effects | `file.h`, `vfs.cpp` | Old behaviour is the game's rules (trap 2); `STOP` and `Fatal` return (trap 1) |
| `GameOS/gameos/` | Window, input, sound and the whole Vulkan renderer | `gameosmain.cpp` (main loop), `vulkan_context.cpp` (device and features) | Names such as `gos_*` and `*_island*` come from the OpenGL time; there is no OpenGL left. Trace which pipeline draws a thing before you edit its shader |
| `GameOS/include/` | Headers the whole engine includes | `gameos.hpp`, `mc2_verify.h` | `gameos.hpp` is in almost every file: an edit rebuilds everything. Its `STOP`/`gosASSERT` macros do not stop (trap 1) |
| `RenderCore/` | Small rules shared by game and renderer, written so tests can run them without a graphics card | `DrawPacket.h`, `HudCanvasRemap.h` | `gpu_abi/` is written by `tools/gpu_abi_gen.py`: change the generator, not the headers, and the shader that reads the struct in the same commit |
| `RenderWorld/`, `GameAdapters/` | Picking and visibility requests; adapters that hand game objects to the renderer | `RenderWorld/RenderWorld.h`, `GameAdapters/VegetationAdapter.cpp` | Small and quiet: rarely where a bug is |
| `shaders/vulkan/` | All shaders, in Slang | `terrain_tier1_baked.frag.slang`, `vfx_particle.frag.slang` | A constant or struct can have a twin in C++ that must match. Shaders are compiled by the build and installed with the exe: an old shader beside a new exe draws wrong without an error |
| `Gates/` | The table of every `MC2_*` switch and of the player's options | `README.md`, `render_options.h` | `gate_index.gen.h`, `gate_rows_*.inc` and `own/` are generated (trap 10) |
| `gui/`, `GuiRuntime/` | `gui/`: the stock screens' widgets, placed by layout files. `GuiRuntime/`: the new windows (options, front end) in ImGui | `gui/UiDefs.cpp`, `GuiRuntime/GraphicsPanelModel.h` | A stock screen moves by editing its layout file, a new window by editing C++. One option has several copies (file, loaded value, published value, panel): change it through the preferences, never one copy |
| `Platform/` | Everything that differs per operating system: files, paths, windows, crash folder, video | `Platform/FileSystem.cpp`, `Platform/DataPath.cpp` | Windows ignores upper and lower case in file names, Linux and macOS do not: open game files through `DataPath`, and keep `<windows.h>` inside this folder and `GameOS/` |
| `editor/` | The mission editor. `shell/` and `document/` are the editor inside the game; the other files are its older core | `code/game_editor.cpp`, `editor/EditorData_save.cpp` | The old stand-alone editor program is not shipped. The editor must read and write mission files with the game's own reader (trap 5), and a save must keep the files that belong to a mission together |
| `tests/unit/` | Unit tests (doctest); fast, no game data | `CMakeLists.txt`, `test_game_rules.cpp` | A test file runs only when it is listed in `CMakeLists.txt`. Some files here belong to a second program that the root `CMakeLists.txt` builds |
| `tests/` (other) | Fixtures, recorded saves and scripted play-throughs (`player_path/*.pp`) that the maintainers' tools run | `saveload/baselines/`, `player_path/` | Recorded files are proof: never record one again just to make a check pass |
| `tools/` | What players and modders run (importers, updater, mod packer, mod checker) and the asset cookers | `TOOLKIT`, `mc2_updater/apply.h` | The Python here ships to players: it must work from the packed kit on a PC with nothing of ours installed. Some tools named in pages are the maintainers' and not in this repository |
| `scripts/` | Configure, build and package | `configure_ninja.py`, `build_release.sh` | Same as `tools/`: a script a page names may not be here |
| `cmake/` | Build helpers | `Mc2Vcpkg.cmake`, `gen_build_fingerprint.py` | The build stamp holds the simulation settings: two builds with different stamps cannot play together |
| `data/`, `mods/` | Loose game data and example mods. The big archives of the game are not in git; they come with a release | `docs/howto/package-a-mod.md`, `mclib/vfs_index.cpp` | The first file found wins: active mod, then the mods it depends on, then the game. Never repack the game's own archives |
| `release/` | What goes into the zips beside the game: install texts, licences, credits | `RELEASE_README.md`, `notices/microsoft-files.txt` | A bundled library or asset needs its line in `notices/` |
| `docs/` | Pages. `howto/` and `modding/` are the guides; `release-notes/` is what shipped | `README.md`, `howto/README.md` | `plans/`, `archive/`, `superpowers/`, `render-backend-seams/` are dated work notes: many describe code that is gone |
| `3rdparty/` | Bundled libraries | `vcpkg.json` | Do not edit; update a library as a whole |
| `ui_editor/`, `data_tools/`, `text_tool/`, `res/` | Small old tools and resources | - | Rarely the right place |

## Inside `code/`: where a task usually lands

| Task | Start with | Trap |
|---|---|---|
| Saved games | `saveload.cpp`, `save_layout_guard.h` | The struct layout is the file format (trap 3) |
| Campaign, mech bay, purchases | `logisticsdata.h`, `logisticsdata_save.cpp` | New state must be saved, loaded and cleared for a new campaign (trap 4) |
| Menus and options | `mainmenu.cpp`, `optionsarea.cpp` | Some labels are text in C++, others come from layout and string files: search the text before you decide |
| Orders, cursor, HUD | `missiongui_orders.cpp`, `../RenderCore/HudCanvasRemap.h` | The HUD is drawn on a 16:9 canvas inside the window: a click must go through the same remap as the drawing (trap 5) |
| Weapons and game rules | `weapon_range_rules.h`, `gamerulesdialog.cpp` | A limit in the rules header has a second limit in the dialog's slider |
| Mission scripts (ABL) | `ablmc2.cpp` (the table of script commands), `../mclib/ablexec.cpp` | The parameter letters in the table must match what the command's body reads from the stack |
| Movement and path finding | `../mclib/move.h`, `mover.cpp` | Metres, world units and two kinds of cells (trap 7); tables have fixed sizes that mod data can exceed |
| Mods window, importers | `mods_window.cpp`, `../tools/import_campaign.py` | What is proven on a developer's PC fails on a player's: missing Python, long paths, no internet, a different edition of the old game |

## Who calls whom in one frame

`GameOS/gameos/gameosmain.cpp` runs the loop. It steps the simulation at a fixed 30 steps per second
(`code/sim_tick_clock.h`, `code/mission_update.cpp`) and then draws as often as the screen allows, blending unit
poses between two steps. Game objects queue what they want drawn; the renderer in `GameOS/gameos/vulkan_*` and
`vk_*` draws the queues (sky, shadows, ground, objects, water, effects, post-processing, HUD, ImGui).
