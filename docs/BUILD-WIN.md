<!-- doc-status: current | reviewed:2026-12-03 -->
Building from source on Windows
===============================

**Just want to play?** You don't need this file. See `release/RELEASE_README.md` ("Install" section) for the current zip list and install steps. This document is for developers building the engine from source.

Dependency versions are listed once, in the table in [README.md](README.md) ("Dependencies"); this file does not repeat them.

## Prerequisites

- Visual Studio 2022 Build Tools with the **MSVC v143** workload, installed in its default location (the Ninja scripts look there for `vcvars64.bat`, CMake and Ninja).
- LunarG Vulkan SDK (version in the README table). `find_package(Vulkan)` is required, and the SDK provides `glslangValidator`, `spirv-cross` and `slangc` for the offline shader build.
- Git with Git LFS (`.zip` and `.exr` files are LFS objects). Run `git lfs install` once before cloning.
- Python 3.14 or later (`py -3`) and CMake 3.25 or later.
- Network access on the first configure.

Third-party sources are tracked in `3rdparty/`; there is nothing to download or extract by hand. SDL3, SDL3_mixer and SDL3_ttf are the exception: the first configure runs `scripts/provision_deps.py`, which fetches the vcpkg checkout pinned by `3rdparty/vcpkg.json` and builds them into a shared directory. Set the `MC2_DEPS` environment variable (absolute path) to choose where; later configures and other worktrees reuse it.

## Build

Ninja is the recommended generator: it tracks every header, so it never leaves a stale binary.

```bat
py -3 scripts/configure_ninja.py --no-compile-cache --build
```

- `configure_ninja.py` configures `build64-ninja/` and, with `--build`, builds the default targets (`mc2` and `mc2_asset_viewer`). Without `--no-compile-cache` it uses sccache when `sccache.exe` is found (`MC2_SCCACHE` names its location) and warns when it is not.
- Run the same command again after a change; Ninja rebuilds only what changed.
- Output: `build64-ninja/mc2.exe`.
- Build `RelWithDebInfo`, the configuration the scripts select. Debug is too slow to run missions.

### Visual Studio generator

A plain CMake invocation also works; the Vulkan and SDL3 dependencies are provisioned by the same first-configure step.

```bat
cmake -G "Visual Studio 17 2022" -A x64 -DMC2_IMGUI=ON -B build64
cmake --build build64 --config RelWithDebInfo --target mc2
```

Output: `build64/RelWithDebInfo/mc2.exe`. `MC2_IMGUI=ON` enables the in-engine debug UI and is the standard development configuration. Prefer Ninja for day-to-day work: the VS tree relies on MSBuild timestamp heuristics, which miss same-second edits and class-layout changes.

### Other targets and options

| Option | Effect |
|---|---|
| `MC2_EDITOR` (default ON) | Builds the Mission Editor; requires `MC2_IMGUI=ON` |
| `MC2_EDITOR_IN_ALL` (default OFF) | Includes the editor in the default `all` build |
| `ENABLE_MC2FX`, `ENABLE_MC2FX_PREVIEW`, `ENABLE_MC2WEAPON_GUI` | Effect and weapon tools; see `tools/*/README.md` |
| `MC2_BUILD_TESTS` (default ON) | Unit and integration test targets |
| `MC2_MULTIPLAYER` (default OFF) | The old multiplayer stack only (`code/multplyr*.cpp`, compiled out by default); co-op is built either way |

The renderer is Vulkan only; there is no backend option to select.

## Deploy

Never copy the exe or shaders by hand: they must stay in lockstep, and a manual copy that misses one drifts silently. Unpack a release into `<install-dir>` first, then:

```bat
cmake --install build64-ninja --component Game --prefix <install-dir>
```

This installs the exe with its DLLs, the compiled shaders and the interface data.

How to unpack a release: `release/RELEASE_README.md`.

## Run and test

```bat
<install-dir>\mc2.exe -mission mc2_01
```

Checks that do not launch the game are listed in README.md ("Offline checks").

### Command line

Options of `mc2.exe`, found with `rg -n "\"--[a-z-]+\"" code GameOS`. Each parser ignores what it does not know.

| Option | Effect | Where |
|---|---|---|
| `-mission <name>` | Start that mission at once (quote a name with spaces) | `code/mechcmd2_cmdline.cpp:96` |
| `-viewer <n>` | Object viewer for object `n` | `code/mechcmd2_cmdline.cpp:133` |
| `-nodialog` | No message dialogs | `code/mechcmd2_cmdline.cpp:144` |
| `-sniffer` | Retired, ignored | `code/mechcmd2_cmdline.cpp:148` |
| `-braindead <team>` | Switch the AI of a team off | `code/mechcmd2_cmdline.cpp:153` |
| `-turrets_off <team>` | Switch the turrets of a team off | `code/mechcmd2_cmdline.cpp:161` |
| `-debugwins`, `-objectwins`, `-debugcells` | Debug windows | `code/mechcmd2_cmdline.cpp:169`, `:188`, `:196` |
| `-nopain` | Debug: no damage | `code/mechcmd2_cmdline.cpp:204` |
| `-disable <part>` | Disable a part at start | `code/mechcmd2_cmdline.cpp:212` |
| `-log [net\|weaponfire\|bugs\|lrmove]` | Game logs | `code/mechcmd2_cmdline.cpp:219` |
| `-show movers` | Show movers | `code/mechcmd2_cmdline.cpp:233` |
| `-goalplan enemies` | Enemy goal plans | `code/mechcmd2_cmdline.cpp:240` |
| `-killambient` | Ambient light off | `code/mechcmd2_cmdline.cpp:247` |
| `-movegoals <n>` | Limit move-goal checks | `code/mechcmd2_cmdline.cpp:250` |
| `-rps <n>` | Resource points | `code/mechcmd2_cmdline.cpp:255` |
| `-registerzone`, `-dropzones <digits>` | Multiplayer test hooks | `code/mechcmd2_cmdline.cpp:260`, `:263` |
| `--editor` | Start the Mission Editor | `code/mechcmd2_cmdline.cpp:94`, `GameOS/gameos/gameosmain.cpp:895` |
| `--classic-assets`, `--remastered-assets` | Building art choice for this launch | `Gates/render_options.h:571` (parsed at `code/mechcmd2_cmdline.cpp:95`) |
| `--headless` | No window; also skips update recovery | `GameOS/gameos/gos_smoke.cpp:138`, `GameOS/gameos/gameosmain.cpp:894` |
| `--mission <name>`, `--profile <p>`, `--duration <s>`, `--ticks <n>`, `--smoke-active` | Smoke run (with `MC2_SMOKE_MODE`) | `GameOS/gameos/gos_smoke.cpp:123-149` |
| `--validate`, `--frames <n>`, `--screenshot <file>`, `--log <file>`, `--enable\|--disable bloom\|shadows\|fxaa\|grass` | Validation run | `GameOS/gameos/gos_validate.cpp:29-43` |
| `--host [endpoint]`, `--join [endpoint]`, `--mp-roster <n>`, `--mp-user-dir <dir>` | Network play | `code/net/runtime.cpp:586-595` |
| `--objective-logistics`, `--identity-commanders` | Test fixtures of a mission start | `code/mechcmd2.cpp:1116`, `:1125` |

### Address checker run (no window)
Build: `cmake -S . -B build64-asan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DMC2_ASAN=ON`, then `ninja -C build64-asan mc2`, under the MSVC environment; the tree copies `clang_rt.asan_dynamic-x86_64.dll` next to `mc2.exe`, and the deploy step ships it. On this PC with a warm compile cache: 14.7 min for configure and build [MEASURED].
Options: `ASAN_OPTIONS=detect_leaks=0:abort_on_error=1:halt_on_error=0:print_stacktrace=1:symbolize=1:log_path='<dir>/asan'` (quote the path: its drive colon ends an option), plus `MC2_DEV=1 MC2_LOG=1 MC2_SMOKE_MODE=1 MC2_SMOKE_FIXED_TIMESTEP=1`.
Start: `mc2.exe --headless --mission mc2_01 --ticks 3600`. The run took 123 s against 17 s for a normal build, mean 13.5 ms per frame against 1.3 ms, about 10 times slower [MEASURED, one run each].

## Troubleshooting

| Symptom | Cause and fix |
|---|---|
| Configure fails inside `provision_deps.py` | No network, or `git` is not on `PATH`. The script needs both to fetch vcpkg |
| `.exr` or `.zip` assets are tiny pointer files | Git LFS was not installed when cloning; run `git lfs install` then `git lfs pull` |
| `vcvars64.bat` or Ninja not found | Build Tools are not in the default location |
| A stale binary after a header change | You are using the VS tree; build with Ninja |
