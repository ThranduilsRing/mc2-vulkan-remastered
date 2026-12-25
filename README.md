<!-- doc-status: current | reviewed:2026-10-25 -->
# MechCommander 2 Remastered

A fully rebuilt game engine for MechCommander 2 playable on Windows 10, Windows 11, Linux, and macOS on Apple Silicon (experimental, no Intel Macs). Windows has a ready download. For Linux and macOS, look on the release page for a package; if there is none, build it yourself. The missions, campaigns and game rules are the same. I built off of Alariq's openGL port originally, but now have deleted most if not all openGL code, implemented a full Vulkan renderer, a GPU-driven frame, a modern C++23 code base, and a mod pipeline that runs the big community campaigns.
This is a hobby/passion project, free of charge, and I am using it to learn about render engines. I am continually optimizing and building - I have implemented some of the latest Vulkan features.
right now I am averaging about 1.5 ms CPU frame times, and am targeting under 1ms. GPU is right now around 3-6 ms at 4k on most missions. 
multiplayer co-op is in the main menu as an experimental feature; matches between two PCs are still being tested (updated on Dec 22, 2026)

Some features I have added:
fast weapons esp. PPCs (no bending PPCs), splash damage on soft targets from missiles (mostly infantry)
ability to change sim speed, 0.25x - 4x
I have also spent significant time getting the existing community campaigns (~35 campaigns, plus variations) playable

I have attempted to keep the spirit of MC2, while also having the viewpoint of "if this game were built today, what would it look like?" I will not always hit that mark, but all of this is open source and you are welcome to modify it and to make a pull request or provide feedback. Generally my philosophy with this remaster is to keep the base assets (plus community assets) and use modern techniques to bring them to 'life.' 

I have moved almost everything to modern/latest Khronos Group techniques. KTX2 / BCX textures, glTF, gpu-driven most things, compute, mesh, fragment shaders, slang. I am by no means done, I want to continue to implement the latest graphics features. Ray-traced sun shadows are on by default for mechs, vehicles and props, with a shadow-map fallback on hardware without ray tracing; more ray-traced features are next. 

I have also removed nearly every legacy dependency onto the latest versions. Essentially, I spent most of 2026 paying down the "tech debt" of 25 years. Examples include bringing the code up to C++23, replacing SDL2 with SDL3 - including for audio, (supporting future devices is easier), moving the renderer to Vulkan, porting the original hand-rolled "Stuff" math library to GLM, rebuilding multiplayer on ENet, and having the engine able to ingest both the original .fbx models (it is actually quite difficult to find a modern 3d software that natively supports this) and modern .gltf/glb formats. Generally I have tried to bring up to modern / edge so that future efforts with this engine and game are easier and more maintainable 

I started this as a remaster but really would like it to be the start of an "openBattletech" engine. 


![MechCommander 2 Remastered](docs/images/hero.png)

**Download (Windows):** new players download the [0.2.0 page](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/tag/vulkan-0.2.0) files: `mc2-base-pt1.zip`, `mc2-base-pt2.zip`, the optional community campaign zips `mc2-campaigns-pt1.zip` and `mc2-campaigns-pt2.zip`, and the update `mc2-update-0.2.0.zip` last, all extracted in that order into the same folder. Run `mc2.exe`.

**macOS (Apple Silicon) and Linux:** if the [latest release](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest) lists a package for your system, use that. The install guide inside it says which other files you need. If the page lists none, [build the game yourself](#building).


As of now (11/14/26) I am updating in real time. I will cut a release when I feel like the majority of the issues with the vulkan transition are worked out. If you build from source, you are getting latest cuts that may not be wholly stable. I am not a professional dev and have a day job. However, I care deeply about the game and will address any and all issues as they arise, though I request patience. 


# Below here is mostly written by Claude, but feel free to browse through. 

## At a glance

| | |
|---|---|
| Renderer | Vulkan only. The OpenGL backend and GLEW were removed; there is no GL fallback. |
| Language | C++23 (MSVC on Windows, Clang 20 with libc++ on Linux, Apple Clang with libc++ on macOS) |
| Windowing, input, audio | SDL3, SDL3_mixer, SDL3_ttf (replacing SDL2) |
| Platforms | Windows 10/11 x64 (full game, ready download); Linux x86-64 and macOS on Apple Silicon (experimental, no Intel Macs): a package if the release page lists one, otherwise build it yourself |
| Content | Stock campaign plus 33 bundled community campaigns (34 campaigns, about 740 missions), plus 22 solo-only missions (in Solo Missions, not part of any campaign) |
| Art | Classic building art by default; an Options setting or `--remastered-assets` switches to the Remastered building kit |
| Tests | About 5,850 doctest cases, static contract checks, pytest suites, smoke runs and simulation-determinism checks |

## Features

What is in the code today:

- **Vulkan renderer** built on volk and VMA, with shaders compiled offline to SPIR-V (glslang, plus Slang for newer compute shaders) and checked against their reflection.
- **GPU-driven frame**: compute culling and indirect draws for terrain, GPU-instanced batching for buildings, props and trees, GPU-skinned mechs, and hierarchical-Z occlusion culling.
- **Terrain and water**: chunked terrain LOD with PBR material splatting, and high-resolution water with reflections.
- **Lighting and post**: cascaded shadow maps, baked terrain shadows, cloud shadows, HDRI sky, image-based ambient on props, SMAA/FXAA, impact decals, and PBR materials. Ray-traced sun shadows are on by default: mechs, vehicles and non-swaying props cast traced shadows near the camera (alpha-cutout parts use their real cutouts), terrain self-shadowing is baked with ray tracing at map load, trees and distant shadows stay on shadow maps, and hardware without ray tracing falls back to raster shadows.
- **Textures and models**: KTX2 with BC-compressed textures and glTF models, produced by an offline cooker (`tools/content_pipeline`) from glTF, ASE or FBX sources.
- **Simulation**: a fixed 30 Hz tick independent of frame rate and camera, with determinism checks on Windows and Linux. On a Mac, two runs of one mission gave the same result; Mac results were not compared with Windows. Save formats are unchanged.
- **Engine modernization**: the hand-rolled math library was replaced by glm, custom containers and heaps by the standard library and the CRT allocator, ad-hoc logging by a single `std::format`-based facade, and `MC2_*` environment switches by a typed, compile-time-checked gate table. A ratchet (`tools/cxx17_ratchet`) counts legacy idioms per directory and only allows the counts to go down.
- **Mod filesystem**: a layered resolver (active mod, its dependencies, base data, FST archives) shared by the engine, editor and installer.
- **Tooling**: Dear ImGui overlays (graphics options, render-pass inspector), an in-game campaign/mod picker and an import tool (`tools/mc2_import`), a Mission Editor and UI Editor, Bink cinematics through FFmpeg, and a crash reporter that writes a report bundle.

Multiplayer: experimental co-op over ENet (`code/net`), started from the main menu. The legacy session layer (`code/multplyr*.cpp`) stays compiled out (`MC2_MULTIPLAYER` is OFF).

## Requirements

Playing:

- Windows 10 or 11, 64-bit. Also Linux x86-64, or a Mac with Apple Silicon (M1 or newer; tested only on an M1 MacBook Air; Intel Macs are not supported).
- A GPU and current driver supporting Vulkan 1.2 with descriptor indexing, timeline semaphores, buffer device address, dynamic rendering and synchronization2. Unsupported devices fail at startup. On a Mac, the KosmicKrisp driver from the Vulkan SDK provides this on top of Metal.
- About 7 GB of downloads with the campaigns and about 9.3 GB once extracted, so about 17 GB free while unpacking. The zip list and install steps are on the [release page](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest).

Building:

- Windows: Visual Studio 2022 Build Tools (MSVC v143), LunarG Vulkan SDK 1.4.350 or later (provides `glslangValidator`, `spirv-cross`, `slangc`), Git with Git LFS, Python 3.10 or later, CMake 3.25 or later with Ninja, and network access on first configure (SDL3 is built through vcpkg).
- Linux: Clang/libc++ 20, lld, CMake, Ninja, Vulkan headers 1.4.350, DXC 1.9 and Slang 2026.20, glslang-tools, spirv-cross, FFmpeg development packages (avformat, avcodec, avutil, swscale, swresample), zlib, and the system packages vcpkg needs to build SDL3.
- macOS (Apple Silicon): Xcode Command Line Tools (Apple Clang), Homebrew with `cmake ninja pkgconf sdl3 sdl3_mixer sdl3_ttf ffmpeg python@3.13`, and the LunarG Vulkan SDK 1.4.363.1 (Vulkan loader, KosmicKrisp driver and shader tools).

## Dependencies

Versions are those pinned in the tree. SDL3 comes from `3rdparty/vcpkg.json` (on macOS, SDL3 and FFmpeg come from Homebrew in its current version); everything else is vendored under `3rdparty/` or ships with the Vulkan SDK.

| Dependency | Version | Used for | How obtained |
|---|---|---|---|
| SDL3 (with Vulkan support) | 3.4.20 (port-version 1) | Windowing, input, Vulkan surface | vcpkg manifest (`3rdparty/vcpkg.json`) |
| SDL3_mixer | 3.2.4 | Audio | vcpkg manifest |
| SDL3_ttf | 3.2.2 (port-version 1) | Text rendering (text tool) | vcpkg manifest |
| Vulkan SDK (LunarG) | 1.4.350 or later | Headers, `glslangValidator`, `spirv-cross`, `slangc`, `find_package(Vulkan)` | System install |
| volk | header version 343 | Vulkan function loader | Bundled (`3rdparty/volk`) |
| Vulkan Memory Allocator | 3.3.0 | GPU memory allocation | Bundled (`3rdparty/vma`) |
| glm | 1.0.1 | Math (replaced the Stuff:: library) | Bundled (`3rdparty/glm`) |
| zlib | 1.3.1 | Compression | Bundled source (`3rdparty/zlib`) |
| FFmpeg (LGPL shared build) | 7.1.3 | Bink cinematics | Bundled DLLs on Windows; system packages on Linux; Homebrew on macOS |
| Dear ImGui | 1.91.8 | Debug and options UI | Bundled (`3rdparty/imgui`) |
| ImGuizmo | pinned commit | Editor gizmos | Bundled (`3rdparty/ImGuizmo`) |
| Tracy | 0.13.1 | Profiler client (on-demand) | Bundled (`3rdparty/tracy`) |
| mimalloc | 3.6.1 | Global allocator | Bundled (`3rdparty/mimalloc`) |
| sentry-native (crashpad backend, no upload) | 0.17.5 | Crash minidumps | Bundled (`3rdparty/sentry-native`) |
| Assimp | 6.0.5 | FBX and glTF import for mechs and the cooker | Bundled (`3rdparty/assimp`) |
| Basis Universal transcoder | v1_60 | KTX2 / Basis texture decoding | Bundled (`3rdparty/basisu`) |
| zstd (compressor only) | 1.5.7 | Texture and asset compression in tools and tests | Bundled (`3rdparty/zstd`) |
| meshoptimizer | 1.3 | Index and vertex ordering | Bundled (`3rdparty/meshoptimizer`) |
| ENet | 1.3.18 | Networking layer (experimental co-op multiplayer) | Bundled (`3rdparty/enet`) |
| nlohmann/json | 3.11.3 | JSON | Bundled (`3rdparty/include/nlohmann`) |
| unordered_dense | 5.3.3 | Hash containers | Bundled (`3rdparty/unordered_dense`) |
| FastNoiseLite | 1.1.1 | Noise | Bundled (`3rdparty/fastnoiselite`) |
| OpenLibm (fdlibm kernels) | 0.8.7 | Deterministic simulation math | Bundled (`3rdparty/detmath`) |
| doctest | 2.5.0 | Unit tests | Bundled (`tests/unit/doctest.h`) |
| stb_image, bcdec, tinyexr, dr_wav | pinned | Image, BC and EXR decoding, WAV reading | Bundled (`3rdparty/`) |
| SMAA, CMAA2, AMD FidelityFX API | FidelityFX SDK v1.1.4 | Anti-aliasing and upscaling (FSR 3.1 upscaler DLL loaded at runtime) | Bundled (`3rdparty/`) |
| RenderDoc in-app API header | pinned | Frame captures | Bundled (`3rdparty/renderdoc`) |

Licenses and provenance: [THIRD_PARTY_NOTICES.md](release/notices/THIRD_PARTY_NOTICES.md) and [LICENSES.md](release/notices/LICENSES.md).

## Building

To run what you build you need the game data: the release zips, or an existing install.

### Windows

1. Clone the repo with Git LFS installed (`git lfs install` once, before cloning). The third-party sources are in the tree under `3rdparty/`; there is nothing to extract.
2. Configure and build with Ninja (recommended; it tracks every header, so it never leaves a stale binary):

   ```bat
   py -3 scripts/configure_ninja.py --no-compile-cache --build
   ```

   Output: `build64-ninja/mc2.exe`. The first configure runs `scripts/provision_deps.py`, which fetches a pinned vcpkg checkout and builds SDL3, SDL3_mixer and SDL3_ttf into a shared directory (override with the `MC2_DEPS` environment variable). RelWithDebInfo is the supported configuration.

   A Visual Studio 2022 tree (`build64/`) can be configured with plain CMake instead; see [BUILD-WIN.md](docs/BUILD-WIN.md).
3. Install into an unpacked release. The exe, shaders and data must stay in lockstep, so do not copy them by hand.

   ```bat
   cmake --install build64-ninja --component Game --prefix C:/Games/MC2R
   ```

### Linux (native)

Build on a Linux filesystem (under WSL, use ext4, not `/mnt/c`). `bash scripts/ci_linux.sh` installs the apt packages and builds `mc2` and the unit tests; [docs/linux-build.md](docs/linux-build.md) lists the shader toolchain versions and the exact `cmake` command, and covers the software-Vulkan (lavapipe) determinism run. The crash dialog and dev shell are Windows-only.

### macOS (Apple Silicon)

[docs/macos-build.md](docs/macos-build.md) has every step: the packages, the Vulkan SDK and the environment variables. After that setup, build in the source folder:

```sh
cmake --preset macos-arm64
cmake --build --preset macos-arm64 -j 7
```

Output: `../build-macos-arm64/mc2`, beside the source folder. The same page shows how to copy it into a folder with the game data and start it. Intel Macs are not supported. The crash dialog and dev shell are Windows-only.

### Linux and macOS status

- Linux x86-64: native Vulkan build. If the [latest release](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest) lists no Linux package, build it yourself. The code was last built on Linux on December 25, 2026; it has not been tried on a real Linux PC. The beta tarball recipe is in [docs/RELEASE-PROCESS.md](docs/RELEASE-PROCESS.md) section 3b. Settings, saves, caches and logs follow the XDG directories (`~/.config`, `~/.local/share`, `~/.cache`, `~/.local/state` under `mechcommander2`).
- macOS Apple Silicon (arm64): experimental native Vulkan build through Mesa KosmicKrisp (Vulkan on Metal). If the [latest release](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest) lists no Mac package, build it yourself. The 0.1.4 package is not notarized by Apple. The code was last built on an M1 MacBook Air on December 24, 2026, where it also ran a short test of one mission. Other Macs were not tested, and some unit tests still fail on the Mac. On a Mac the game draws the 3D scene at 70% size by default; you can change that in the graphics options. There are no ray-traced shadows on the M1; it uses shadow maps. Intel Macs are not supported.
- Keep saves, replays and multiplayer on one platform: mixing Windows, Linux and macOS is not tested. Multiplayer needs the same build on both computers.

### Offline checks

None of these launch the game:

```bash
cmake -S tests/unit -B build64-tests -G "Visual Studio 17 2022" -A x64
cmake --build build64-tests --config RelWithDebInfo --target check   # builds and runs the C++ unit tests
```

For Linux see [docs/linux-build.md](docs/linux-build.md). For macOS there is no written recipe for the unit tests yet.

The maintainers' test and deploy tools are not in this repository ([tools/TOOLKIT](tools/TOOLKIT)).

## Running

```bash
mc2.exe                     # main menu: New Campaign (campaign/mod picker), Options (Graphics, Engine Options)
mc2.exe -mission mc2_01     # skip the menus and load a mission directly
mc2.exe --classic-assets    # Classic building art for this run only (--remastered-assets is the reverse)
```

On Linux and macOS the program is `./mc2`, with the same options.

To capture a bug report log on Windows, open Command Prompt in the game folder, run
`set MC2_LOG=1`, then run `mc2.exe >stderr.log 2>&1`. On Linux and macOS run
`MC2_LOG=1 ./mc2 >stderr.log 2>&1`.

## Project layout

| Directory | Contents |
|---|---|
| `code/` | Game logic: missions, units, AI, UI screens |
| `mclib/` | Core libraries: terrain, camera, math helpers, file system, effects (`gosfx`, `mlr`, `stuff`, `particles`) |
| `GameOS/` | Platform layer: window, input, audio, Vulkan backend |
| `Platform/` | Platform abstraction (clock, file system, windows, crash, process) |
| `RenderCore/`, `RenderWorld/`, `GameAdapters/` | Renderer core, world-side render submission, adapters between game and renderer |
| `shaders/` | GLSL and Slang sources (`shaders/vulkan/`) |
| `gui/`, `GuiRuntime/` | In-game GUI and ImGui runtime |
| `Gates/` | Typed gate table replacing `MC2_*` environment reads |
| `editor/`, `EditorBridge/`, `ui_editor/` | Mission Editor, UI Editor and their engine bridge |
| `tools/` | Content pipeline and cooker, launcher, asset viewer, weapon and effect tools, analysis scripts |
| `scripts/` | Build, deploy, smoke, benchmark and CI scripts |
| `tests/` | doctest unit tests, contract and fixture data |
| `mods/` | Example mods |
| `3rdparty/` | Vendored third-party sources |
| `cmake/` | CMake modules (vcpkg provisioning, FFmpeg, zlib, build fingerprint) |
| `docs/` | Documentation; see [docs/README.md](docs/README.md) |

## Test configurations

Configurations that have been measured, from integrated graphics to a high-end desktop GPU. This table is updated periodically, not on every build, so rows come from different builds and drivers (see the date). Day is mission 1, night is mission 10, with no battle and VSync off, so busy battles will be slower. Ranges run from median (p50) to 95th percentile (p95). The newer desktop rows give whole-frame and GPU time from a fixed view; the laptop rows give average fps and 1% lows over a 60-second camera pan.

| Hardware | OS / backend | Resolution | Settings | Day | Night | Measured |
|---|---|---|---|---|---|---|
| Ryzen 7 5800X3D, Radeon RX 7900 XTX (driver 26.11.2), 64 GB | Windows 10, Vulkan | 4K | High: RT sun shadows, SMAA | frame 12.2 to 15.6 ms (79 fps average); GPU 12.1 ms mean | frame 7.4 to 10.3 ms (129 fps average); GPU 7.3 ms mean | 2026-12-01 |
| same, driver 26.9.2 | same | 1080p | Classic art, default settings | CPU 3.1 ms, GPU 1.1 ms (medians) | CPU 7.4 ms, GPU 2.5 ms (medians) | 2026-10-24 |
| same, driver 26.9.2 | same | 4K | Classic art, default settings | CPU 3.6 ms, GPU 1.5 ms (medians) | CPU 8.3 ms, GPU 3.1 ms (medians) | 2026-10-24 |
| Ryzen 7 5800X3D, GeForce RTX 2070 SUPER (driver 621.14), 64 GB | Windows 10, Vulkan | 1440p | High: default settings | GPU 9.8 to 12.2 ms (94 fps average) | not measured | 2026-12-03 |
| same, driver 560.94 | same | 1080p | High: Remastered kit, SMAA, dynamic shadows, vegetation, night local lights | CPU 3.5 to 4.7 ms; GPU 2.0 to 2.3 ms | CPU 5.8 to 15.7 ms; GPU 3.3 to 6.6 ms | 2026-10-24 |
| same, driver 560.94 | same | 4K | High | CPU 5.5 to 6.6 ms; GPU 4.8 to 5.3 ms | CPU 8.3 to 20.2 ms; GPU 7.1 to 12.2 ms | 2026-10-24 |
| Laptop: i7-7700HQ, GeForce GTX 1050 Ti 4 GB (driver 582.78) | Windows, Vulkan | 1080p, render scale 0.75 | Low: shadows off, base quality 1 | 115 fps average, 1% low 43 fps | 112 fps average, 1% low 45 fps | 2026-11-30 |
| same | same | 720p | Low / Potato | 181 fps average, 1% low 122 fps | 101 fps average, 1% low 41 fps | 2026-10-27 |
| Same laptop, Intel HD 630 integrated (driver 31.0.101.2145) | Windows, Vulkan | 1080p, render scale 0.75 | Low: shadows off, base quality 1 | 32 fps average, 1% low 25 fps | 32 fps average, 1% low 25 fps | 2026-11-30 |
| same | same | 720p | Low / Potato | 88 fps average, 1% low 69 fps | 54 to 57 fps average, 1% low 35 to 38 fps | 2026-10-27 |
| WSL Ubuntu 24.04, Mesa lavapipe (software Vulkan) under Xvfb | Linux, Vulkan | 320x180 | Potato | not a performance configuration | simulation determinism check only (passes) | 2026-10-25 |

The Remastered kit has a heavier night tail than Classic art (CPU p95 about 20 ms at 4K), so 60 fps is not guaranteed in large night battles.

## Modding

`tools/mc2_import` imports community campaigns from an existing MC2, MC2X or MCO install (see [docs/modding/IMPORT-CAMPAIGNS.md](docs/modding/IMPORT-CAMPAIGNS.md)). These fan mods are support targets, and an automated mod battery loads them:

- MC2X-CVE-G
- MC2X-REAP3
- Exodus
- MagicExpansion
- MechCommander Omnitech
- MCO-Carver5

Bring your own copies: this project supports these mods but does not ship them. Your own mods, with their model, INI and shape overrides, take priority over the Remastered kit in both art modes.

- [docs/modding-guide.md](docs/modding-guide.md): start here
- `mods/`: example mods ([magic-ballistic-weapons](mods/magic-ballistic-weapons), [magic-gamesys-tweaks](mods/magic-gamesys-tweaks), [modern-tree-pack-v1](mods/modern-tree-pack-v1), [my-explosions](mods/my-explosions), [magic-brain-1.45](mods/magic-brain-1.45))
- [docs/content-pipeline.md](docs/content-pipeline.md): importing or replacing models (IR, cooker, material schema, packages)
- [docs/modding-effects.md](docs/modding-effects.md) and [docs/modding-animations.md](docs/modding-animations.md): VFX and animation authoring
- [docs/modding-weapons.md](docs/modding-weapons.md) and [tools/mc2weapon/README.md](tools/mc2weapon/README.md): weapon data
- [docs/asset-pipeline.md](docs/asset-pipeline.md): asset inventory and import paths

## License

The tree combines code from several origins. [LICENSES.md](release/notices/LICENSES.md) has the full provenance.

- Original game code and assets: Microsoft Shared Source Limited Permissive License ([EULA.txt](release/notices/EULA.txt)). The art may only be distributed non-commercially, so this project and its releases are free.
- Platform-layer code inherited from alariq's port: GPLv3 ([license.txt](license.txt))
- New remaster code: MIT where marked
- Third-party libraries: their own licenses, under `3rdparty/` and in [THIRD_PARTY_NOTICES.md](release/notices/THIRD_PARTY_NOTICES.md)

## Credits

- **Original game:** Microsoft and FASA Interactive (2001), and Microsoft for the shared-source release that makes all of this possible.
- **alariq** ([alariq/mc2](https://github.com/alariq/mc2)): thank you. This project would not have started without that port.
- **Community creators:** [MechCommander Omnitech by magic](https://www.moddb.com/mods/mechcommander-omnitech) and [MC2X by Wolfman](https://mc2x.net/), who have kept this game alive for more than 20 years. Their credit files list the many people who have contributed over the years.
- **[Alexbeav](https://github.com/Alexbeav)** ([MechCommander2-Restoration-Project](https://github.com/Alexbeav/MechCommander2-Restoration-Project)): D3F font loader, multi-monitor mouse grab, SDL window-event dispatch fix, FMV reference.
- **[Methuselas](https://github.com/Methuselas):** TechBrain AI, the UI, Mission Editor and UI Editor.
- **/u/Night_Thastus:** excellent play-test feedback and bug reports.
- **Remaster and engine work:** ThranduilsRing.
- **Development:** built with [Claude Code](https://claude.ai/code) (Anthropic).
