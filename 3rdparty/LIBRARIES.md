# Bundled libraries: the one table

Every folder and file under `3rdparty/`, and every library the packages carry as a separate file, has one row here.
This table is the source; `release/notices/THIRD_PARTY_NOTICES.md` must name the same version for each row it has.
At each release cut: look at the maker's newest version for the rows marked **net** (they read data from the internet
or from files a player downloads) and write the date in the last column. Nothing here is fetched at build time
except the vcpkg rows.

"Version from" is where the number was read, so the next reader can check it with one search.
The last column reads "newest X, date" (read from the maker's release page); where X is higher than the Version column, an update is open, not done.

| Folder or file | Library | Version | Version from | Licence | Ships in the game | Faces | Checked against the maker |
|---|---|---|---|---|---|---|---|
| 3rdparty/curl | curl | 8.24.0 | `LIBCURL_VERSION` in include/curl/curlver.h | curl (MIT-like), COPYING | yes | **net** (update check, lobby list) | newest 8.24.0, 2026-12-31 |
| 3rdparty/enet | ENet | 1.3.18 | `ENET_VERSION_*` in include/enet/enet.h; notices heading | MIT | yes | **net** (multiplayer) | newest 1.3.18, 2026-12-31 |
| 3rdparty/libplum | libplum | 0.6.0 | CMakeLists.txt `project(... VERSION` | MPL-2.0 | yes | **net** (port mapping) | newest 0.6.0, 2026-12-31 |
| 3rdparty/zlib | zlib | 1.3.1 | `ZLIB_VERSION` in zlib.h | zlib | yes | **net** (downloaded archives, mod files) | newest 1.4, 2026-12-31 (update open) |
| 3rdparty/zstd | Zstandard (compressor only, symbols renamed) | 1.5.7 | `ZSTD_VERSION_*` in zstd.h; VERSION.txt | BSD-3 (it is dual BSD/GPLv2; the BSD side is used) | tools and tests only | files | - |
| 3rdparty/assimp | Assimp | 6.0.5 | CMakeLists.txt `PROJECT(Assimp VERSION` | BSD-3 | editor and asset viewer | **net** (models a player downloads) | newest 6.0.6, 2026-12-31 (update open) |
| 3rdparty/assimp/contrib/rapidjson | RapidJSON (inside Assimp) | 1.1.0 | `RAPIDJSON_*_VERSION` in include/rapidjson/rapidjson.h | MIT | editor and asset viewer | files | - |
| 3rdparty/tinyexr | TinyEXR, with miniz | TinyEXR: no version string, upstream release-branch commit 4946b5d; miniz `MZ_VERSION` 11.0.2 | README.md; `MZ_VERSION` in miniz.h | BSD-3 (TinyEXR); MIT (miniz.c header) | yes (HDRI loading) | files | - |
| 3rdparty/stb | stb_image only (no other stb file is vendored) | 2.30 | first line of stb_image.h; README.md | public domain / MIT | yes | files (textures of mods) | - |
| 3rdparty/dr_wav.h | dr_wav | 0.14.6 | first lines of the header | public domain (Unlicense) or MIT-0 | yes | files (sounds of mods) | - |
| 3rdparty/basisu | Basis Universal (transcoder and its zstd decoder only) | release v1_60 (lib version 160) | `BASISD_LIB_VERSION` in transcoder/basisu_transcoder_internal.h; VERSION.txt | Apache-2.0 (its zstd: BSD) | yes | files (KTX2 textures) | - |
| 3rdparty/bcdec | bcdec | 0.97 | first line of bcdec.h | MIT or Unlicense (your choice) | yes (KTX loader) | files | - |
| 3rdparty/include/nlohmann | nlohmann/json | 3.11.3 | `NLOHMANN_JSON_VERSION_*` in json.hpp; notices heading | MIT | yes | files (mod.json, settings) | - |
| 3rdparty/ffmpeg-lgpl-win64 | FFmpeg (LGPL build, DLLs) | n7.1.3-45-g2d6ee37238 (BtbN build autobuild-2026-04-23) | VERSION.txt; notices, first section | LGPL-3.0 (LICENSE.LGPL); the macOS and Linux builds are LGPL-2.1+ | yes, as DLLs | **net** (movies) | newest release n9.1, 2026-12-31 (update open; the macOS and Linux packages already carry 9.1) |
| vcpkg: sdl3 | SDL | 3.4.20 (port 1) | 3rdparty/vcpkg.json `overrides`; notices | zlib | yes, as DLL | input, window | - |
| vcpkg: sdl3-mixer | SDL_mixer | 3.2.4 | 3rdparty/vcpkg.json; notices | zlib | yes, as DLL | files (sounds) | - |
| vcpkg: sdl3-ttf | SDL_ttf | 3.2.2 (port 1) | 3rdparty/vcpkg.json; notices | zlib | yes, as DLL | files (fonts) | - |
| 3rdparty/linux | vcpkg list for the Linux package | the same three versions as the rows above | 3rdparty/linux/vcpkg.json | - | Linux package | - | - |
| vcpkg: FreeType, libpng, bzip2, Brotli, zlib (libz.dll 1.4) | DLLs that come with SDL_ttf and SDL_mixer | FreeType 2.15.0, libpng 1.6.59, bzip2 1.0.8, Brotli 1.2.1, zlib 1.4 | notices, "Runtime libraries shipped as DLLs" | FTL, libpng v2, bzip2 (BSD-style), MIT, zlib | yes, as DLLs | files (fonts, images) | - |
| release packages for macOS and Linux | FFmpeg 9.1, SDL 3.4.22, SDL_mixer 3.2.6 (macOS), Vulkan loader and KosmicKrisp from Vulkan SDK 1.4.363.1 | see notices | notices, macOS and Linux sections | LGPL-2.1+, zlib, Apache-2.0, MIT | macOS and Linux packages | - | - |
| 3rdparty/imgui | Dear ImGui | 1.91.8 | `IMGUI_VERSION` in imgui.h; notices | MIT | yes | - | - |
| 3rdparty/ImGuizmo | ImGuizmo | v1.92.5 WIP (upstream commit 5b473bc) | first lines of ImGuizmo.h; UPSTREAM | MIT | yes (GuiRuntime) | - | - |
| 3rdparty/mimalloc | mimalloc | 3.6.1 | `MI_MALLOC_VERSION 30601`; VERSION.txt | MIT | yes | - | - |
| 3rdparty/sentry-native | sentry-native (crash folder, nothing sent); carries Crashpad, mini_chromium, jsmn and MPack | 0.17.5 | `SENTRY_SDK_VERSION` in include/sentry.h | MIT (its parts: see notices) | yes | - | - |
| 3rdparty/glm | GLM | 1.0.1 | `GLM_VERSION_*` in glm/glm/detail/setup.hpp | Happy Bunny (modified MIT) or MIT | yes (headers) | - | - |
| 3rdparty/detmath | OpenLibm (deterministic maths, fdlibm kernels) | 0.8.7 | first lines of openlibm.h and openlibm.cpp; notices heading | MIT and the per-file fdlibm notices (see notices) | yes | - | - |
| 3rdparty/vma | Vulkan Memory Allocator | 3.3.0 | `<b>Version 3.3.0</b>` in vk_mem_alloc.h; VMA_VERSION.txt | MIT | yes (header) | - | - |
| 3rdparty/volk | volk | header version 343 | `VOLK_HEADER_VERSION` in volk.h | MIT | yes | - | - |
| 3rdparty/meshoptimizer | meshoptimizer | 1.3 | `MESHOPTIMIZER_VERSION 1030` in src/meshoptimizer.h | MIT | yes (static subset mc2_meshopt) | - | - |
| 3rdparty/unordered_dense | unordered_dense | 5.3.3 | `ANKERL_UNORDERED_DENSE_VERSION_*`; notices heading | MIT | yes (header) | - | - |
| 3rdparty/fastnoiselite | FastNoiseLite | 1.1.1 | `// VERSION: 1.1.1` in FastNoiseLite.h; notices heading | MIT | yes (header) | - | - |
| 3rdparty/fidelityfx | AMD FidelityFX SDK (ffx-api headers and the signed amd_fidelityfx_vk.dll) | v1.1.4 (commit c6efa6b) | README.md | MIT (license.txt) | yes (loaded at run time, optional) | - | - |
| 3rdparty/cmaa2 | Intel CMAA2 | 2.3 (upstream master of 2026-10-22, locally changed) | CMAA2.hlsl header; UPSTREAM.txt | Apache-2.0 (the MiniEngine parts: MIT) | yes (shader) | - | - |
| 3rdparty/smaa | SMAA | no version string; upstream master of 2026-10-22 | UPSTREAM.txt | MIT | yes (shader) | - | - |
| 3rdparty/tracy | Tracy profiler client (with libbacktrace) | 0.13.1 | `Major`, `Minor`, `Patch` in common/TracyVersion.hpp; notices | BSD-3 | yes (compiled in, localhost only) | - | - |
| 3rdparty/renderdoc | RenderDoc in-application API header | v1.x branch header (API 1.7.0 declared; we request 1.5.0) | README.md; `eRENDERDOC_API_Version_*` in renderdoc_app.h | MIT | header only | - | - |
| 3rdparty/ARM | Microsoft.Xna.Arm.h | - | one file | ours: a stand-in with empty stubs for the editor (no Microsoft text) | editor only | - | - |
| 3rdparty/include/unistd.h | a stand-in header for Windows | - | ours | ours | no | - | - |
| not vendored: KTX-Software (modkit/bin/ktx.exe, ktx.dll) | KTX-Software | 4.4.2 | `ktx --version` | Apache-2.0 | yes (modkit, importer) | files (texture packing) | - |
| not vendored: CUE4Parse v1.2.2, CUE4Parse-Conversion v1.2.1 | CUE4Parse (NuGet, pinned) | 1.2.2 / 1.2.1 | notices heading | Apache-2.0 | tools only (MW5 extractor) | files (a player's MW5 install) | - |
| not vendored: UI fonts | Roboto Medium, Cousine, Liberation Sans, Liberation Sans Narrow | - | notices, "UI fonts" | Apache-2.0, OFL-1.1, Liberation Font License and GPL-2.0 | data | - | - |
