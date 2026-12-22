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
py -3 scripts/ninja_build.py
```

- `configure_ninja.py` configures `build64-ninja/` and, with `--build`, builds the default targets (`mc2` and `mc2_asset_viewer`). Without `--no-compile-cache` it uses sccache when `sccache.exe` is found (`MC2_SCCACHE` names its location) and warns when it is not.
- `ninja_build.py` builds `mc2` by default; pass target names or Ninja flags (`-n` for a dry run, `-jN`).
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
| `MC2_MULTIPLAYER` (default OFF) | Multiplayer session layer (compiled out by default) |

The renderer is Vulkan only; there is no backend option to select.

## Deploy

Never copy the exe or shaders by hand: they must stay in lockstep, and a manual copy that misses one drifts silently. Commit first, because the exe embeds the git SHA it was built from. Use `scripts/deploy_payload.py`:

```bat
py -3 scripts/deploy_payload.py <install-dir> --target game --ninja --allow-new-target
```

This deploys the exe together with the compiled shaders and the rest of the payload, then verifies the result against a manifest. Leave out `--ninja` if you built with the Visual Studio generator. `--allow-new-target` confirms a folder the script does not already know. `--classic-assets` deploys without the Remastered building kit.

The install needs the game data: extract the release zips into `<install-dir>` first (see `release/RELEASE_README.md`), or deploy over an existing install.

## Run and test

```bat
<install-dir>\mc2.exe -mission mc2_01
py -3 scripts/run_smoke.py --tier tier1 --exe <install-dir>/mc2.exe --duration 30 --keep-logs
```

`run_smoke.py` leases the folder that contains the exe so that two runs never share an install. `--no-lease` is owner-only (it needs `MC2_OWNER_NO_LEASE=1`); clear a stale lease with `py -3 -m scripts.smoke_lib.deploy_lease --clear-dead`.

Checks that do not launch the game are listed in README.md ("Offline checks").

## Troubleshooting

| Symptom | Cause and fix |
|---|---|
| Configure fails inside `provision_deps.py` | No network, or `git` is not on `PATH`. The script needs both to fetch vcpkg |
| `.exr` or `.zip` assets are tiny pointer files | Git LFS was not installed when cloning; run `git lfs install` then `git lfs pull` |
| `vcvars64.bat` or Ninja not found | Build Tools are not in the default location |
| A stale binary after a header change | You are using the VS tree; build with Ninja |
