<!-- doc-status: current | reviewed:2026-12-25 -->
<div align="center">

<img src="docs/images/banner.jpg" alt="MechCommander 2 Remastered: A new Vulkan engine for a 2001 classic" width="100%">

<br>

[![Latest release](https://img.shields.io/github/v/release/ThranduilsRing/mc2-vulkan-remastered?filter=vulkan-*&style=for-the-badge&label=latest)](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest) [![Downloads](https://img.shields.io/endpoint?style=for-the-badge&url=https%3A%2F%2Fraw.githubusercontent.com%2FThranduilsRing%2Fmc2-vulkan-remastered%2Fgh-pages%2Fdownloads.json)](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases) [![Platforms](https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20macOS-555?style=for-the-badge)](#install) [![License: see below](https://img.shields.io/badge/license-see%20below-lightgrey?style=for-the-badge)](#license)

[![Vulkan 1.2+](https://img.shields.io/badge/Vulkan-1.2%2B-AC162C?style=for-the-badge&logo=vulkan&logoColor=white)](#install) [![Shaders: Slang](https://img.shields.io/badge/shaders-Slang-5C4EE5?style=for-the-badge)](https://shader-slang.org) [![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)](#build-it-yourself) [![Issues open](https://img.shields.io/github/issues-raw/ThranduilsRing/mc2-vulkan-remastered?style=for-the-badge&label=issues%20open)](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues) [![Issues closed](https://img.shields.io/github/issues-closed-raw/ThranduilsRing/mc2-vulkan-remastered?style=for-the-badge&label=closed&color=2ea043)](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues?q=is%3Aissue+is%3Aclosed) [![Discussions](https://img.shields.io/github/discussions/ThranduilsRing/mc2-vulkan-remastered?style=for-the-badge)](https://github.com/ThranduilsRing/mc2-vulkan-remastered/discussions) [![Stars](https://img.shields.io/github/stars/ThranduilsRing/mc2-vulkan-remastered?style=for-the-badge)](https://github.com/ThranduilsRing/mc2-vulkan-remastered/stargazers)

**MechCommander 2, rebuilt on a new Vulkan engine. Same missions, same rules, free to play.**

[Download](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest) · [Install guide](docs/STARTER-GUIDE.md) · [What's new](docs/release-notes/0.2.4.md) · [Known issues](docs/release-notes/0.2.4.md#known-issues) · [Modding](#modding) · [Build it yourself](#build-it-yourself) · [Discussions](https://github.com/ThranduilsRing/mc2-vulkan-remastered/discussions) · [Discord](https://discord.gg/wgVhNPrkc)

</div>

---

MechCommander 2 Remastered is a free, rebuilt game engine for the 2001 tactical mech game, with the original missions, campaigns and rules. You need Windows 10 or 11 (64-bit) and a graphics card with a Vulkan 1.2 driver; the Linux and Apple Silicon Mac packages are experimental.

<div align="center">
<table>
<tr>
<td width="50%"><img src="docs/images/battle-duel.jpg" alt="PPCs and lasers firing at one target in a day battle" width="100%"><br><sub>Battle by day: PPCs and lasers on one target (the mechs are imported from BattleTech (2018) and MechWarrior 4, not included in the download)</sub></td>
<td width="50%"><img src="docs/images/battle-salvo.jpg" alt="A salvo of missiles in flight over a desert base" width="100%"><br><sub>Every missile of a salvo is drawn (Mad Cat imported from MechWarrior 4, not included in the download)</sub></td>
</tr>
<tr>
<td width="50%"><img src="docs/images/night.jpg" alt="A night battle: Mad Cats firing missiles, lasers and PPCs at a town" width="100%"><br><sub>Night battle: missiles, lasers and PPCs light up the ground</sub></td>
<td width="50%"><img src="docs/images/pilot-madcat.webp" alt="Pilot mode: a yellow and blue Mad Cat walks along a river, seen from behind" width="100%"><br><sub>Pilot mode (F8): drive a Mad Cat yourself</sub></td>
</tr>
<tr>
<td colspan="2"><img src="docs/images/three-games.jpg" alt="Mechs from three games on one map" width="100%"><br><sub>Mechs from three games on one map, imported from your own copies. From left: MechWarrior 5 Mad Cat, BattleTech (2018) Marauder, MechWarrior 4 Mad Cat. Not included in the download.</sub></td>
</tr>
<tr>
<td width="50%"><img src="docs/images/mechlab.jpg" alt="The mech lab" width="100%"><br><sub>The mech lab</sub></td>
<td width="50%"><img src="docs/images/shore.jpg" alt="A beach with foam on the shore in mission 1" width="100%"><br><sub>Beach and shore water, mission 1</sub></td>
</tr>
</table>
</div>

## What do you want to do?

| Start with | Do this | Read more |
|---|---|---|
| Play the original campaign | Install the base files and the update, run `mc2.exe`, choose New Campaign | [Install guide](docs/STARTER-GUIDE.md) |
| Play community campaigns | Also download the two campaign zips; they hold the community campaigns, picked in New Campaign | [Release page](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest), [Modding](#modding) |
| Play with a gamepad | Plug it in and rebind buttons on the Controls page in Options; it works in pilot mode and the tactical view | [0.2.0 notes](docs/release-notes/0.2.0.md#interface) |
| Play two together over the internet or a home network (experimental) | Both PCs need the same version, the same mods and the same operating system; open Multiplayer, choose a name, and open or join a match | [0.2.3 notes](docs/release-notes/0.2.3.md) |
| Use mechs from your own BattleTech (2018) or MechWarrior 5, or campaigns from your own MechCommander 1 or MechWarrior 4: Mercenaries | Open the Mods window and use the import tool (Windows, experimental; the games are not included) | [0.2.0 notes](docs/release-notes/0.2.0.md#modding-and-editor) |
| Make a mod | Start with the modding guide | [Modding guide](docs/modding-guide.md), [Modding](#modding) |
| Build it yourself | Clone the repo and build with Ninja | [Build it yourself](#build-it-yourself) |

## New in 0.2.4

A quick fix after 0.2.3: the orange move markers are drawn cleanly on large screens and can be turned off, and **UPDATE** replaces the old tree files. The rest came with 0.2.3:

- **Sharper plants:** fir needles stay sharp up close, and ferns and bushes no longer look blocky.
- **Worn airfields and calmer water:** the old airfield of mission 1 looks used, lakes lie calm and rivers flow gently.
- **Community campaigns:** script repairs for 42 missions, and guns, turrets and bunkers have their textures.
- **Safer saves:** two companies with the same name no longer overwrite each other's saves.
- **Mods and Update** are buttons of the main menu.
- **Steadier internet matches:** short connection breaks no longer end a match. Both players need 0.2.4.

[0.2.2](docs/release-notes/0.2.2.md) brought the high-resolution trees, the new ground, internet co-op, the update button and the MIT license for our own code.

Weak graphics cards start with the old trees and ground; you can turn the new ones on in the graphics options. All changes, fixes and known issues are in the [0.2.4](docs/release-notes/0.2.4.md) and [0.2.3 notes](docs/release-notes/0.2.3.md).

## What is new against the original

- A new Vulkan renderer. The 2001 game used Direct3D; alariq's later port, which this project started from, used OpenGL.
- Ray-traced sun shadows on mechs, vehicles and props, with shadow maps on cards without ray tracing.
- Reworked water, sky and lighting; by day, foam runs up the shore and draws back.
- Resolutions up to 4K and wide screens; on a wide screen the 3D scene is no longer stretched from 4:3.
- A smooth frame rate: the game rules run on their own fixed 30 Hz tick, separate from the frame rate.
- Every missile of a salvo is drawn, and each one hits or misses on its own.
- Pilot mode: drive a mech yourself (F8), on by default in single-player missions.
- Gamepad support, a new Options page for controls, and a game speed that is remembered.
- [Accessibility options](https://thranduilsring.github.io/mc2-vulkan-remastered/accessibility/): colour-blind map colours, map shapes, fewer flashes, larger text and health bars, radio subtitles, mono audio, quarter speed, automatic pauses, and menus by keyboard. All off by default.
- High-resolution trees on every map, with grass, brush, pebbles and rocks on the ground. How the trees are drawn: [a live paper on full-detail trees](https://thranduilsring.github.io/mc2-vulkan-remastered/twig-trees/).
- A Mods button on the main menu, community campaigns in an optional download, and an experimental import tool for your own MechCommander 1 or MechWarrior 4: Mercenaries campaigns and for BattleTech (2018) or MechWarrior 5 mechs (Windows).
- Linux and Apple Silicon Mac packages (experimental).

More in the [0.2.4](docs/release-notes/0.2.4.md), [0.2.3](docs/release-notes/0.2.3.md), [0.2.2](docs/release-notes/0.2.2.md) and [0.2.0 release notes](docs/release-notes/0.2.0.md) and the [engine details](#details) below.

## Install

**Windows**

1. Download `mc2-base-pt1.zip` and `mc2-base-pt2.zip` from the [latest release](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest). For the community campaigns, also download `mc2-campaigns-pt1.zip` and `mc2-campaigns-pt2.zip`.
2. Download `mc2-update-0.2.4.zip` from the same page.
3. Extract the zips into one new, empty folder, in that order, with the update last. Do not use Program Files.
4. Run `mc2.exe`. The first start compiles shaders, so it takes longer than later starts.

Already on 0.2.2 or 0.2.3? Choose **UPDATE** in the main menu. On 0.2.0 or 0.2.1, extract only `mc2-update-0.2.4.zip` into your install folder. Check every download against `SHA256SUMS.txt`.

**Linux and macOS (experimental):** also download `mc2-linux-x86_64.tar.gz` or `mc2-macos-arm64.zip` from the [latest release](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest), not from an older page; its install guide says which other zips you need. macOS needs Apple Silicon and macOS 26 or newer. Linux needs Ubuntu 24.04 or newer; it has been tried on a Steam Deck and in a virtual machine.

## Build it yourself

You need the game data (the release zips, or an existing install) to run what you build. On Windows:

```bat
py -3 scripts/configure_ninja.py --no-compile-cache --build
```

Requirements, Linux and macOS steps, and the dependency list are in [Details](#details) below.

## Why I built this

A fully rebuilt game engine for MechCommander 2, playable on Windows 10, Windows 11, Linux, and macOS on Apple Silicon (experimental, no Intel Macs). The missions, campaigns and game rules are the same. I built off of alariq's OpenGL port originally, but now have deleted most if not all OpenGL code, implemented a full Vulkan renderer, a GPU-driven frame, a modern C++23 code base, and a mod pipeline that runs the big community campaigns.

This is a hobby/passion project, free of charge, and I am using it to learn about render engines. I am continually optimizing and building - I have implemented some of the latest Vulkan features.

Multiplayer co-op is in the main menu as an experimental feature. Two PCs can play one stock mission together, over a home network or the internet.

Some features I have added: fast weapons, especially PPCs (no bending PPCs); splash damage on soft targets from missiles (mostly infantry); the ability to change sim speed, 0.25x - 4x. I have also spent significant time getting the existing community campaigns (~35 campaigns, plus variations) playable.

I have attempted to keep the spirit of MC2, while also having the viewpoint of "if this game were built today, what would it look like?" I will not always hit that mark, but all of this is open source and you are welcome to modify it and to make a pull request or provide feedback. Generally my philosophy with this remaster is to keep the base assets (plus community assets) and use modern techniques to bring them to 'life.'

I have moved almost everything to modern/latest Khronos Group techniques: KTX2 / BCX textures, glTF, GPU-driven most things, compute, mesh and fragment shaders, Slang. I am by no means done, I want to continue to implement the latest graphics features. Ray-traced sun shadows are on by default for mechs, vehicles and props, with a shadow-map fallback on hardware without ray tracing; more ray-traced features are next.

I have also removed nearly every legacy dependency onto the latest versions. Essentially, I spent most of 2026 paying down the "tech debt" of 25 years. Examples include bringing the code up to C++23, replacing SDL2 with SDL3 - including for audio (supporting future devices is easier), moving the renderer to Vulkan, porting the original hand-rolled "Stuff" math library to GLM, rebuilding multiplayer on ENet, and having the engine able to ingest both the original .fbx models (it is actually quite difficult to find a modern 3D software that natively supports this) and modern .gltf/glb formats. Generally I have tried to bring it up to modern / edge so that future efforts with this engine and game are easier and more maintainable.

I started this as a remaster but really would like it to be the start of an "openBattletech" engine.

I am updating in real time, and I cut a release when I feel the issues are worked out. If you build from source, you are getting the latest cuts, which may not be wholly stable. I am not a professional dev and have a day job. However, I care deeply about the game and will address any and all issues as they arise, though I request patience.

## Details

The sections below were mostly written by Claude, but feel free to browse through. Open one to read it.

<details>
<summary><b>At a glance</b></summary>

| | |
|---|---|
| Renderer | Vulkan only. The OpenGL backend and GLEW were removed; there is no GL fallback. |
| Language | C++23 (MSVC on Windows, Clang 20 with libc++ on Linux, Apple Clang with libc++ on macOS) |
| Windowing, input, audio | SDL3, SDL3_mixer, SDL3_ttf (replacing SDL2) |
| Platforms | Windows 10/11 x64 (full game, ready download); Linux x86-64 (Ubuntu 24.04 or newer) and macOS on Apple Silicon (macOS 26 or newer), both experimental packages on the [latest release page](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest), no Intel Macs; otherwise build it yourself |
| Content | Stock campaign plus 33 bundled community campaigns (34 campaigns, about 740 missions), plus 22 solo-only missions (in Solo Missions, not part of any campaign) |
| Art | Classic building art by default; an Options setting or `--remastered-assets` switches to the Remastered building kit |
| Tests | About 5,850 doctest cases, static contract checks, pytest suites, smoke runs and simulation-determinism checks |

</details>

<details>
<summary><b>Engine features</b></summary>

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

</details>

<details>
<summary><b>Requirements</b></summary>

Playing:

- Windows 10 or 11, 64-bit. Also Linux x86-64, or a Mac with Apple Silicon (M1 or newer; tested only on an M1 MacBook Air; Intel Macs are not supported).
- Windows 10 version 1903 or newer. Do not install under Program Files. The first start compiles shaders. 6 GB of video memory is advised: 4 GB runs High up to 1440p, 2 to 3 GB runs Low at 1080p, and integrated graphics need 16 GB of RAM and the Low setting (0.2.0 release notes).
- A GPU and current driver supporting Vulkan 1.2 with descriptor indexing, timeline semaphores, buffer device address, dynamic rendering and synchronization2. Unsupported devices fail at startup. On a Mac, the KosmicKrisp driver from the Vulkan SDK provides this on top of Metal.
- About 7.8 GB of downloads with the campaigns and about 10 GB once extracted, so about 18 GB free while unpacking. The zip list and install steps are on the [release page](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest).

Building:

- Windows: Visual Studio 2022 Build Tools (MSVC v143), LunarG Vulkan SDK 1.4.350 or later (provides `glslangValidator`, `spirv-cross`, `slangc`), Git with Git LFS, Python 3.10 or later, CMake 3.25 or later with Ninja, and network access on first configure (SDL3 is built through vcpkg).
- Linux: Clang/libc++ 20, lld, CMake, Ninja, Vulkan headers 1.4.350, DXC 1.9 and Slang 2026.20, glslang-tools, spirv-cross, FFmpeg development packages (avformat, avcodec, avutil, swscale, swresample), zlib, and the system packages vcpkg needs to build SDL3.
- macOS (Apple Silicon): Xcode Command Line Tools (Apple Clang), Homebrew with `cmake ninja pkgconf sdl3 sdl3_mixer sdl3_ttf ffmpeg python@3.13`, and the LunarG Vulkan SDK 1.4.363.1 (Vulkan loader, KosmicKrisp driver and shader tools).

</details>

<details>
<summary><b>Dependencies</b></summary>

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

</details>

<details>
<summary><b>Building, per system (Windows, Linux, macOS)</b></summary>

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

- Linux x86-64: native Vulkan build. The [latest release](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest) has a Linux package (Ubuntu 24.04 or newer). The code was last built on Linux on December 30, 2026. It has been run on a Steam Deck and in an Ubuntu virtual machine, not on other Linux PCs. The beta tarball recipe is in [docs/RELEASE-PROCESS.md](docs/RELEASE-PROCESS.md) section 3b. Settings, saves, caches and logs follow the XDG directories (`~/.config`, `~/.local/share`, `~/.cache`, `~/.local/state` under `mechcommander2`).
- macOS Apple Silicon (arm64): experimental native Vulkan build through Mesa KosmicKrisp (Vulkan on Metal). The [latest release](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest) has a Mac package (macOS 26 or newer). The 0.1.4 package was not notarized by Apple. The code was last built on an M1 MacBook Air on December 30, 2026, where it also ran short tests of several missions. Other Macs were not tested, and some unit tests still fail on the Mac. On a Mac the game draws the 3D scene at 70% size by default; you can change that in the graphics options. There are no ray-traced shadows on the M1; it uses shadow maps. Intel Macs are not supported.
- Keep saves, replays and multiplayer on one platform: mixing Windows, Linux and macOS is not tested. Multiplayer needs the same build on both computers.

</details>

<details>
<summary><b>Offline checks</b></summary>

None of these launch the game:

```bash
cmake -S tests/unit -B build64-tests -G "Visual Studio 17 2022" -A x64
cmake --build build64-tests --config RelWithDebInfo --target check   # builds and runs the C++ unit tests
```

For Linux see [docs/linux-build.md](docs/linux-build.md). For macOS there is no written recipe for the unit tests yet.

The maintainers' test and deploy tools are not in this repository ([tools/TOOLKIT](tools/TOOLKIT)).

</details>

<details>
<summary><b>Running and logs</b></summary>

```bash
mc2.exe                     # main menu: New Campaign (campaign/mod picker), Options (Graphics, Engine Options)
mc2.exe -mission mc2_01     # skip the menus and load a mission directly
mc2.exe --classic-assets    # Classic building art for this run only (--remastered-assets is the reverse)
```

On Linux and macOS the program is `./mc2`, with the same options.

To capture a bug report log on Windows, open Command Prompt in the game folder, run
`set MC2_LOG=1`, then run `mc2.exe >stderr.log 2>&1`. On Linux and macOS run
`MC2_LOG=1 ./mc2 >stderr.log 2>&1`.

</details>

<details>
<summary><b>Project layout</b></summary>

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

</details>

<details>
<summary><b>Test configurations (measured speed)</b></summary>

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

These are measurements of older builds, not a promise for every PC. The Remastered kit has a heavier night tail than Classic art (CPU p95 about 20 ms at 4K), so 60 fps is not guaranteed in large night battles.

</details>

## Modding

The download includes 33 community campaigns, each credited to its makers (see [Credits](#credits), [CREDITS.txt](release/notices/CREDITS.txt) and [LICENSES.md](release/notices/LICENSES.md)). Magic's Omnitech content is included with Magic's permission.

<details>
<summary><b>Campaigns in the download (name: maker)</b></summary>

- Carver V (MC2X Edition): Microsoft / FASA; Wolfman (MC2X edition)
- Carver V - Marik Intervention: maker unknown
- Carver V Original: Microsoft / FASA; Omnitech team
- Clan Wars: nicosuave
- Dark Gray - Border Worlds: Till 'rollin' Maginot and Hiaz
- Dark Rain: Wolfman
- Day of Heroes: published by the MCO team, maker not confirmed
- Dead End: Wolfman
- Desert Fox: Mechlab
- Driftwood: Wolfman
- Eagle 2.01: TopAce
- Exodus: Vlada "Magic" Stevanovic
- Lasko's Legion: Mechlab
- Magic Expansion: Vlada "Magic" Stevanovic
- MechWarrior 2 Mercenaries: Vlada "Magic" Stevanovic
- Mercenary's Star: Mechlab
- Mother's Clan: Wolfman
- Pictures of a Rebellion: Wolfman (2 editions)
- REAP PMC Projects: Wolfman
- REAP2: Wolfman
- REAP3: Wolfman
- Rebirth of the White Company: StarFox and Wolfman
- TangoMaster: Wolfman (2 editions)
- The Houdini Project: Wolfman
- The Liberation of Volstand: Head Hunter 001
- Uprise: Wolfman
- Warlords of the Rim Colonies: Wolfman
- Wolf's Dragoons: Mechlab
- Young Clan Rebellion: SirRunOn
</details>

The import tool (`tools/mc2_import`, also in the Mods window) is for campaigns that are not in the download (see [docs/modding/IMPORT-CAMPAIGNS.md](docs/modding/IMPORT-CAMPAIGNS.md)) and, on Windows (experimental), for mechs from your own BattleTech (2018) or MechWarrior 5 copy and campaigns from your own MechCommander 1 or MechWarrior 4: Mercenaries.

Your own mods, with their model, INI and shape overrides, take priority over the Remastered kit in both art modes.

- [docs/modding-guide.md](docs/modding-guide.md): start here
- `mods/`: example mods ([magic-ballistic-weapons](mods/magic-ballistic-weapons), [magic-gamesys-tweaks](mods/magic-gamesys-tweaks), [modern-tree-pack-v1](mods/modern-tree-pack-v1), [my-explosions](mods/my-explosions), [magic-brain-1.45](mods/magic-brain-1.45))
- [docs/content-pipeline.md](docs/content-pipeline.md): importing or replacing models (IR, cooker, material schema, packages)
- [docs/modding-effects.md](docs/modding-effects.md) and [docs/modding-animations.md](docs/modding-animations.md): VFX and animation authoring
- [docs/modding-weapons.md](docs/modding-weapons.md) and [tools/mc2weapon/README.md](tools/mc2weapon/README.md): weapon data
- [docs/asset-pipeline.md](docs/asset-pipeline.md): asset inventory and import paths

## License

- **Our own code:** MIT ([LICENSE](LICENSE)).
- **Original game code, everything made from it, and the game's artwork:** Microsoft's Shared Source Limited Permissive License for MechCommander 2 ([EULA.txt](release/notices/EULA.txt)). The artwork may only be shared non-commercially, so the game and its releases are free.
- **Community campaigns and models:** they belong to their makers and are credited in [CREDITS.txt](release/notices/CREDITS.txt).
- **Libraries:** their own licenses ([THIRD_PARTY_NOTICES.md](release/notices/THIRD_PARTY_NOTICES.md)).

[LICENSES.md](release/notices/LICENSES.md) says which file belongs to which group. Versions up to 0.2.1 also contained code under the GPLv3 and stay under those terms.

## Credits

- **Original game:** Microsoft and FASA Interactive (2001), and Microsoft for the shared-source release that makes all of this possible.
- **alariq** ([alariq/mc2](https://github.com/alariq/mc2)): thank you. This project would not have started without that port.
- **Community creators:** [MechCommander Omnitech by magic](https://www.moddb.com/mods/mechcommander-omnitech) and [MC2X by Wolfman](https://mc2x.net/), who have kept this game alive for more than 20 years. Their credit files list the many people who have contributed over the years.
- **/u/Night_Thastus:** excellent play-test feedback and bug reports.
- **Remaster and engine work:** [ThranduilsRing](https://github.com/ThranduilsRing).
- **Development:** built with the help of many [AI models](#ai-models-used).

### Contributors

- **[Methuselas](https://github.com/Methuselas):** TechBrain AI, the UI, Mission Editor and UI Editor.
- **[Alexbeav](https://github.com/Alexbeav)** ([MechCommander2-Restoration-Project](https://github.com/Alexbeav/MechCommander2-Restoration-Project)): D3F font loader, multi-monitor mouse grab, SDL window-event dispatch fix, FMV reference.

### AI models used

ThranduilsRing directs the project and decides what goes in. Many AI models have written, reviewed or tested code for it:

- **Anthropic:** Claude Opus, Sonnet, Haiku and Fable (4.5 to 5.5), through [Claude Code](https://claude.ai/code)
- **OpenAI:** GPT-6 to GPT-6.3 (Sol, Astra and Luna), through Codex
- **DeepSeek:** V4.1 Flash
- **Z.ai:** GLM-5.3, GLM-5.3 Flash and GLM-5.4
- **Google:** Gemini 4 Carbon and Gemini 4 Neon
- **Alibaba:** Qwen4-Max, and Qwen3.8-27B on a local PC
- **Others:** Hy4 Flash, Intellect-4, and Inkling-2-Mini on a local PC

### Thank you

Thank you to everyone who has opened an issue. These reports found real bugs and made the game better:

[av8tr1](https://github.com/av8tr1), [barry-denby](https://github.com/barry-denby), [Boomstick183](https://github.com/Boomstick183), [carson-nr](https://github.com/carson-nr), [HighDiceRoller](https://github.com/HighDiceRoller), [hobbityhob](https://github.com/hobbityhob), [ILyaCyclone](https://github.com/ILyaCyclone), [me93-ghb](https://github.com/me93-ghb), [Methuselas](https://github.com/Methuselas), [Oblibibrator](https://github.com/Oblibibrator), [RRR784](https://github.com/RRR784), [trayuslord](https://github.com/trayuslord) and [Tyler799](https://github.com/Tyler799).
