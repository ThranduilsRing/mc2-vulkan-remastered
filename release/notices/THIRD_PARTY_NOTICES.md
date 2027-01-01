# Third-Party Notices

## Runtime libraries shipped as DLLs

The game folder ships these libraries as separate DLLs. Each library's full licence text is in the `licenses/` folder next to this file.

| DLL(s) | Library | Version | Licence | Licence file |
|---|---|---|---|---|
| SDL3.dll | SDL | 3.4.20 | zlib (bundled components listed in the file) | licenses/SDL3.txt |
| SDL3_mixer.dll | SDL_mixer | 3.2.4 | zlib | licenses/SDL3_mixer.txt |
| SDL3_ttf.dll | SDL_ttf | 3.2.2 | zlib | licenses/SDL3_ttf.txt |
| freetype.dll | FreeType | 2.15.0 | FreeType License (FTL), used under the FTL | licenses/FreeType.txt |
| libpng16.dll | libpng | 1.6.59 | libpng License v2 | licenses/libpng.txt |
| libz.dll | zlib | 1.4 | zlib | licenses/zlib.txt |
| bz2.dll | bzip2 | 1.0.8 | bzip2 License (BSD-style) | licenses/bzip2.txt |
| brotlicommon.dll, brotlidec.dll | Brotli | 1.2.1 | MIT | licenses/brotli.txt |
| avcodec-61.dll, avformat-61.dll, avutil-59.dll, swresample-5.dll, swscale-8.dll | FFmpeg | n7.1.3-45-g2d6ee37238 (BtbN lgpl-shared build of 2026-04-23) | LGPL v3 (dynamically linked; you may replace these DLLs with your own build) | licenses/FFmpeg-LGPL-3.0.txt, licenses/GPL-3.0.txt |
| amd_fidelityfx_vk.dll | AMD FidelityFX SDK (FSR) | as shipped in 3rdparty/fidelityfx | MIT-style (AMD) | licenses/AMD-FidelityFX.txt |
| msvcp140*.dll, vcruntime140*.dll | Microsoft Visual C++ Runtime | 14.x | Microsoft Visual Studio redistributable terms | - |
| mfc140.dll | Microsoft Foundation Classes runtime (Mission Editor) | 14.x | Microsoft Visual Studio redistributable terms | - |

Portions of this software are copyright © 2025 The FreeType Project (https://freetype.org). All rights reserved.

FFmpeg source offer (Windows DLLs): the source of the bundled FFmpeg is commit 2d6ee37238998d7731f76199891222c6e1e8f89f (n7.1.3-45), https://github.com/FFmpeg/FFmpeg/archive/2d6ee37238998d7731f76199891222c6e1e8f89f.tar.gz. The DLLs were built on 2026-04-23 by the FFmpeg-Builds project (win64, lgpl-shared); its scripts, which also name the source of every library built in, are at https://github.com/FFmpeg-Builds/FFmpeg-Builds, last changed before that build by commit d739ec80b0467b1c58195cf9c8e3251523c1d02f. `avutil_configuration()` in avutil-59.dll returns the exact configure line: `--enable-version3`, no GPL or nonfree option, no x264, x265, xvid or fdk-aac. If an address is unavailable, ask for a copy through the project's issue tracker and it will be provided for at least three years from the release date.

## macOS (Apple Silicon) tarball: bundled shared libraries

The experimental macOS tarball ships these libraries as separate `.dylib` files in `lib/` instead of the DLLs above. The FFmpeg and SDL3_mixer builds are made by `scripts/macos/build_release_deps.sh` from the pristine upstream sources below.

| Library file(s) | Library | Version | Licence | Licence file |
|---|---|---|---|---|
| libavcodec, libavformat, libavutil, libswresample, libswscale (`.dylib`) | FFmpeg | 9.1 (libavutil 61.19.100, libavcodec 63.24.100) | LGPL v2.1 or later (dynamically linked; you may replace these libraries with your own API-compatible build) | licenses/LGPL-2.1.txt |
| libSDL3_mixer (`.dylib`) | SDL_mixer | 3.2.6, minimal build (its own bundled WAV, AIFF, VOC, AU, FLAC (dr_flac), MP3 (dr_mp3) and Ogg Vorbis (stb_vorbis) decoders only) | zlib | licenses/SDL3_mixer.txt |
| libSDL3 (`.dylib`) | SDL | 3.4.22 | zlib | licenses/SDL3.txt |
| libvulkan (`.dylib`) | Khronos Vulkan Loader | from the LunarG Vulkan SDK 1.4.363.1 | Apache-2.0 | licenses/Apache-2.0.txt |
| libvulkan_kosmickrisp (`.dylib`) | Mesa KosmicKrisp (Vulkan on Metal) | from the LunarG Vulkan SDK 1.4.363.1 | MIT | licenses/Mesa-KosmicKrisp-MIT.txt |

The macOS FFmpeg is configured `--enable-shared --disable-static --disable-programs --disable-doc --disable-autodetect --disable-gpl --disable-nonfree --disable-network --disable-avdevice --disable-avfilter --disable-debug --enable-pthreads --enable-videotoolbox --enable-audiotoolbox --enable-neon`: no GPL, version3 or nonfree option and no external codec library (no x264, x265, lame, libvpx or readline). `avutil_license()` reports "LGPL version 2.1 or later". It uses Apple's VideoToolbox and AudioToolbox frameworks, which are part of macOS.

FFmpeg source offer: the complete corresponding source of the bundled FFmpeg is the unmodified FFmpeg 9.1 release, https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz (SHA-256 1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433), and the exact build recipe is `scripts/macos/build_release_deps.sh` in this project's source. If that address is unavailable, ask for a copy through the project's issue tracker and it will be provided for at least three years from the release date. SDL_mixer source: https://github.com/libsdl-org/SDL_mixer/releases/download/release-3.2.6/SDL3_mixer-3.2.6.tar.gz (SHA-256 21ae2d101350e0aae075383c01a51aa5a66f18bf87181fd83df1707926b50569).

## Linux x86-64 package: bundled shared libraries

The Linux package ships libavcodec, libavformat, libavutil, libswresample and libswscale (`.so`) in `lib/`: the same unmodified FFmpeg 9.1 source as above, LGPL v2.1 or later (licenses/LGPL-2.1.txt), dynamically linked, so you may replace them with your own API-compatible build. The exact build recipe is `scripts/linux/build_release_ffmpeg.sh` (`--disable-gpl --disable-nonfree --disable-autodetect`, no version3 option, no external codec library); the source offer above applies.

## Vendored code compiled into the executables

Full licence texts, copied from the vendored sources under `3rdparty/`, are in `licenses/`.

| Library | Licence file |
|---|---|
| Vulkan Memory Allocator | licenses/VulkanMemoryAllocator.txt |
| volk | licenses/volk.txt |
| GLM | licenses/glm.txt |
| stb (stb_image) | licenses/stb.txt |
| tinyexr (with its OpenEXR notice) | licenses/tinyexr.txt |
| Basis Universal | licenses/basisu.txt |
| Zstandard (asset viewer and unit tests only) | licenses/zstd.txt |
| unordered_dense | licenses/unordered_dense.txt |
| FastNoiseLite | licenses/FastNoiseLite.txt |
| Tracy Profiler client v0.13.1 (compiled in) | licenses/Tracy.txt |
| Tracy client's bundled libbacktrace | licenses/libbacktrace.txt |
| bcdec | licenses/bcdec.txt |
| dr_wav | licenses/dr_wav.txt |
| Assimp (editor and asset viewer) | licenses/assimp.txt |
| SMAA | licenses/SMAA.txt |
| CMAA2 | licenses/CMAA2.txt |
| ImGuizmo | licenses/ImGuizmo.txt |
| Dear ImGui 1.91.8 | licenses/imgui.txt |
| sentry-native 0.17.5 (crash reports, no upload) | licenses/sentry-native.txt |
| jsmn and MPack (parts of sentry-native) | licenses/jsmn.txt, licenses/mpack.txt |
| Crashpad (in the game and in crashpad_handler.exe) | licenses/crashpad.txt |
| mini_chromium and its ICU part (used by Crashpad) | licenses/mini_chromium.txt, licenses/mini_chromium-ICU.txt |
| RenderDoc in-application API header | licenses/renderdoc_app.txt |
| libcurl 8.24.0 (the list service client in the Windows build, Schannel; Linux and Mac use the system libcurl) | licenses/curl.txt |

## ENet v1.3.18
MIT License, copyright (c) 2002-2024 Lee Salzman.
Source: https://github.com/lsalzman/enet/tree/v1.3.18
Unmodified C sources, headers and LICENSE vendored at 3rdparty/enet/.
CMake selects only the platform's socket implementation.
Windows links ws2_32 and winmm; Unix uses ENet's POSIX implementation.

## OpenLibm v0.8.7
Derived from https://github.com/JuliaMath/openlibm/tree/v0.8.7/src.
Vendored binary64 fdlibm kernels at 3rdparty/detmath/openlibm.cpp, with declarations in openlibm.h.
Copyright Sun Microsystems, Inc. (1993, 2004) and other upstream contributors;
per-file permissive notices are retained with the kernels. Permission to use, copy,
modify, and distribute is granted provided the original notices are preserved.
Adapted for C++ namespaces, bit_cast word access and deterministic simulation math.

The original notices carried by the compiled kernels (3rdparty/detmath/openlibm.cpp), each distinct text once:

```text
====================================================
Copyright (C) 1993 by Sun Microsystems, Inc. All rights reserved.

Developed at SunSoft, a Sun Microsystems, Inc. business.
Permission to use, copy, modify, and distribute this
software is freely granted, provided that this notice
is preserved.
====================================================

====================================================
Copyright (C) 1993 by Sun Microsystems, Inc. All rights reserved.

Developed at SunPro, a Sun Microsystems, Inc. business.
Permission to use, copy, modify, and distribute this
software is freely granted, provided that this notice
is preserved.
====================================================

====================================================
Copyright (C) 2004 by Sun Microsystems, Inc. All rights reserved.

Permission to use, copy, modify, and distribute this
software is freely granted, provided that this notice
is preserved.
====================================================
```

## RapidJSON (inside Assimp, 3rdparty/assimp/contrib/rapidjson)
Tencent is pleased to support the open source community by making RapidJSON available.
Copyright (C) 2015 THL A29 Limited, a Tencent company, and Milo Yip. All rights reserved.
RapidJSON source code is licensed under the MIT License (the bin/jsonchecker/ directory with its separate terms is not built or shipped).

```text
Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## miniz (inside TinyEXR, 3rdparty/tinyexr/miniz.c)
The complete licence header of miniz.c:

```text
Copyright 2013-2014 RAD Game Tools and Valve Software
Copyright 2010-2014 Rich Geldreich and Tenacious Software LLC
All Rights Reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## nlohmann/json v3.11.3
MIT License. Source: https://github.com/nlohmann/json
Single-header, vendored at 3rdparty/include/nlohmann/json.hpp.

## UI fonts

| Font | Copyright | License |
| --- | --- | --- |
| Roboto Medium | Google Inc., 2011 | [Apache 2.0](licenses/Apache-2.0.txt) |
| Cousine | Google Corporation, 2010 | [SIL Open Font License 1.1](licenses/Cousine.txt) |
| Liberation Sans | Google Corporation, 2010 and Red Hat, Inc., 2012 | [SIL Open Font License 1.1](licenses/Liberation-Sans.txt) |
| Liberation Sans Narrow | Oracle and/or its affiliates, 2010 | [Liberation Font License](licenses/Liberation-Sans-Narrow.txt) and [GPL 2.0](licenses/GPL-2.0.txt) |

Liberation Sans Narrow source is available from the
[Liberation font project](https://github.com/liberationfonts/liberation-sans-narrow/releases).

## mimalloc v3.6.1
MIT License, copyright Microsoft Corporation, Daan Leijen. Source: https://github.com/microsoft/mimalloc/tree/v3.6.1
Vendored unmodified at 3rdparty/mimalloc/ (LICENSE, VERSION.txt alongside); built static, backs global operator new/delete and gos_Malloc/gos_Free.

## unordered_dense v5.3.3
MIT License, copyright Martin Leitner-Ankerl. Source: https://github.com/martinus/unordered_dense/tree/v5.3.3
Single header vendored at 3rdparty/unordered_dense/include/ankerl/unordered_dense.h; LICENSE alongside.

## FastNoiseLite v1.1.1
MIT License, copyright Jordan Peck and contributors. Source: https://github.com/Auburn/FastNoiseLite/tree/v1.1.1
C++ header (trailing whitespace removed) vendored at 3rdparty/fastnoiselite/; full LICENSE and SHA-256 provenance alongside them.

## KTX-Software v4.4.2 (modkit/bin/ktx.exe, ktx.dll)
Apache-2.0, copyright The Khronos Group Inc. Source: https://github.com/KhronosGroup/KTX-Software/tree/v4.4.2
Shipped as two files in the modkit folder; the importer packs the textures of a player's own games with it. Licence text: modkit/bin/LICENSE-KTX-Software.txt.

## meshoptimizer v1.3
MIT License, copyright (c) 2016-2026 Arseny Kapoulkine. Source: https://github.com/zeux/meshoptimizer/tree/v1.3 (commit 9e1f07b159d3cb777f1c67ed31fc11fd117986f4)
Vendored at 3rdparty/meshoptimizer/ (LICENSE.md alongside). Engine links a five-file subset (allocator, indexanalyzer, vcacheoptimizer, overdrawoptimizer, vfetchoptimizer) as static mc2_meshopt for static-prop/mech index+vertex ordering; the rest of the tree is not built.

## CUE4Parse v1.2.2 / CUE4Parse-Conversion v1.2.1
Apache-2.0, copyright FabianFG and contributors. Source: https://github.com/FabianFG/CUE4Parse/tree/v1.2.2 (commit 920dc1682278d70ee738383b6fbd3a1e9b7523ea)
Not vendored: NuGet-restored with exact pins and packages.lock.json by the optional MW5 extractor in tools/mw5_kit/ (code only; the player supplies their own MW5 install and Oodle). A distributed built extractor must also carry the Apache-2.0 text and its transitive package licences.

## shader-skills (coastal-water, ocean gallery shaders)
MIT License, copyright (c) 2026 gokayfem. Source: https://github.com/gokayfem/shader-skills
Not vendored: the FoamFirst shoreline look in shaders/vulkan/water_geom.frag.slang and terrain_tier1.frag.slang adapts techniques from its
coastal-water.glsl and ocean.glsl (golden-angle ripple trains with footprint filtering, exact dielectric Fresnel, RGB Beer-Lambert
seabed attenuation with in-scatter, artistic caustic web, crest translucency). The MIT notice applies to those adapted portions.

## glsl-studies (shoreline swash, shore break, Kelvin wake)
MIT License, copyright (c) 2026 Gokay Aydogan. Source: https://github.com/gokayfem/glsl-studies (liquids/lib 01, 02, 04, 07, 08, 12, 13, 15 and volumes/lib 09). Not vendored: the water shaders
shaders/vulkan/water_geom.frag.slang, shaders/vulkan/terrain_tier1.frag.slang and shaders/include/water_reactive.hglsl port their swash, shore-break foam and Kelvin wake maths.
GameOS/gameos/terrain_deform_stamp.h ports the crater height profile of terrain/lib/11_impact_crater (MODDING-11.3 toy prototype; its hash is David Hoskins' "Hash without Sine", MIT).

```text
MIT License

Copyright (c) 2026 Gokay Aydogan

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

### David Hoskins, Hash without Sine (used by those studies and by our gs_hash port)
Original shader https://www.shadertoy.com/view/4djSRW

```text
Copyright (c)2014 David Hoskins.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Main-menu artwork (NASA imagery)

The main-menu planet animation (`data/art/mcl_menu_planet_anim_*.ktx2`) is made from NASA video of Earth recorded from the International Space Station: "Earth Day 2017 - 4K Earth Views From Space" (NASA Johnson Space Center; Wikimedia Commons, marked PD-NASA). Earth imagery courtesy NASA. Edits: cropped, colour-matched, looped and downscaled. NASA does not endorse this project. No NASA logos or identifiable crew appear in the artwork.

The main-menu star field (`data/art/mcl_menu_backdrop_d.ktx2`) is a crop of "Carina Nebula Complex" (NASA Nancy Grace Roman Space Telescope; Image: NASA, STScI, Caltech/IPAC; Image Processing: Joseph DePasquale (STScI), Alyssa Pagan (STScI), Robert Hurt (Caltech/IPAC), Dario Fadda (STScI), Maxime Rizzo (NASA-GSFC)). Details: `data/art/CREDITS-menu-backdrop.txt`.

## Morten S. Mikkelsen hex tiling

Used in `shaders/vulkan/include/terrain_hex_tiling.glsl` and `shaders/vulkan/terrain/terrain_hex_tiling.slang` (terrain detail, cliff and tier-1 terrain shaders). Original licence: https://raw.githubusercontent.com/mmikk/hextile-demo/master/LICENSE

```text
MIT License

Copyright (c) 2022 mmikk

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Ashima Arts simplex noise

Used in `shaders/include/noise.hglsl`, `shaders/vulkan/include/noise2d_vk.glsl`, `shaders/vulkan/include/noise2d_vk.slang`, `shaders/vulkan/terrain/noise.slang`, `shaders/vulkan/shoreline.frag.slang` and its C++ copy in `GameOS/gameos/terrain_surface_cook.cpp` (clouds, fog, sky, shoreline and terrain noise). Original licence: https://raw.githubusercontent.com/ashima/webgl-noise/master/LICENSE

```text
Copyright (C) 2011 by Ashima Arts (Simplex noise)
Copyright (C) 2011-2016 by Stefan Gustavson (Classic noise and others)

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```
