# Licensing review: alariq (GPL) file inventory (INFRA-06.1)

Owner rule: GPL removal = REWRITE ONLY; no contact with alariq about relicensing. This note changes nothing but itself: every rewrite, notice edit and relicensing decision is INFRA-06.2 work.

## Pins and commands

- Base (inspected HEAD of this note): `d047e242883d4ba329c24baa497c08df196149a3`.
- Checker pins (tools/provenance/gpl_lines.py:17): FORK `96968d583b50c260f953226e94310ada78d4c550` (last alariq commit); MICROSOFT boundary `305ad8746bf8edeecda7d2a47c24fb0cba19a2d2` ("initial commit", sebi/alariq, 2016-09-19, root commit).
- Branches (read with git show/diff only; pending, NOT accepted): `claude/gpl-rewrite-2a` = `b9c8ceb85f29fac01cd8e06a8fc3e02a5c45e6e9` (49 paths vs merge-base), `claude/gpl-rewrite-2b` = `3ad721e9e0749b75538fc08b3daf14db4fa1749a` (24 paths).
- Inputs (all in `G:/mc2-proofs/infra-06.1/`): `gpl.csv` (checker stdout, exit 0 in `gpl.exit`, stderr empty in `gpl.err`), `grep.txt` (`git grep -n -I -i -E "alariq|GPL|GNU (Lesser|Affero )?General Public" HEAD --`), `tree.txt` (`git ls-tree -r --name-only HEAD`), `br-2a.txt`/`br-2b.txt` (`git diff --name-status HEAD...<branch>`), fork-range paths via `git log 305ad8746..96968d583b50 --name-only`, boundary probe via `git grep -l -E "LINUX_BUILD|<libgen.h>|<unistd.h>|<SDL|<GL/|<sys/|PLATFORM_|<pthread" 305ad8746`.
- Checker: `py -3 -B tools/provenance/gpl_lines.py` (copy/move-aware blame `-M -C`; text files at HEAD only; binaries omitted).

## Totals [HEAD, G:/mc2-proofs/infra-06.1/, MEASURED]

- Checker: 259 files, TOTAL 26147 attributed lines (CSV TOTAL row 26147; rows sum 26147; reconciled: YES). `--check` would exit 1.
- Candidate union (one row per path below): 633 paths. Duplicate rows: 0 (keyed by path).
  - class CHECKER: 259 (a path can carry several classes)
  - class FORK-TOUCHED: 105 (a path can carry several classes)
  - class FORK-TOUCHED-GONE: 165 (a path can carry several classes)
  - class INIT-BOUNDARY: 24 (a path can carry several classes)
  - class ALARIQ-MENTION: 9 (a path can carry several classes)
  - class LGPL-FFMPEG: 14 (a path can carry several classes)
  - class THIRD-PARTY-LICENSE: 15 (a path can carry several classes)
  - class MENTION: 4 (a path can carry several classes)
  - class FALSE-POSITIVE: 61 (a path can carry several classes)
  - class BRANCH-ONLY: 1 (a path can carry several classes)
- Fates: CLEAN 97, INFRA-06.2 notice review 9, KEEP 95, LICENSE-TEXT 1, REMOVED 165, REWRITE 258, UNRESOLVED 8.
- Surviving confirmed alariq-derived rows (CHECKER class, excluding license.txt): 258, all fate REWRITE (100%). license.txt (674 lines) is the GPL-3 text, not authored code.
- Rewrite branches touch 72 distinct paths; of the 259 checker rows, 66 appear on a branch (PENDING; the branch attribution counts were not measured).
- Unresolved provenance rows: **24** (initial-import boundary, below). Item is therefore NOT complete.

## Exclusions

- Binaries and non-text files: the checker omits them (`git grep -I`); path-level inventory covers every tracked path via the touched/branch/grep sets, but binary provenance is not blame-measured. No binary in the fork range was separately verified: action INFRA-06.2 (list `git log 305ad8746..96968d583b50 --name-only` entries with binary extensions; 0 reviewed here).
- Third-party trees (`3rdparty/**`) appear only where they match the license grep; their own licenses are not alariq code.
- Paths never touched by the fork range, never named by the grep and absent from both branch lists are not candidates.
- Documentation/data hits whose only match is a substring (FALSE-POSITIVE class) are listed so no hit is silently dropped.

## Initial-import boundary (verified, not assumed)

`305ad8746` is the root commit by sebi (alariq), 2016-09-19, 858 files. The checker treats everything attributed to it as Microsoft. That is NOT clean: the same commit already contains port code, e.g. GameOS/src/stdlib_win.cpp (at 305ad8746; the file is gone from the tree) (libgen.h/dirname POSIX path handling, lines 3-18), and 102 `LINUX_BUILD` occurrences across 36 files; 43 files carry port markers at the commit, 24 of them still exist at HEAD. Lines from those files attributed to 305ad8746 are NOT counted in the 26147 total, so the total is a lower bound. The Microsoft shared-source release is not in this repo; resolving each marker line needs that reference or a rewrite-all treatment. Rows below with class INIT-BOUNDARY are the unresolved rows.

## Unresolved provenance rows and actions

| path | in checker | action (INFRA-06.2) |
|---|---|---|
| GameOS/gameos/CMakeLists.txt | yes, 17 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| GameOS/include/gameos.hpp | yes, 122 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| GameOS/src/CMakeLists.txt | yes, 10 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| code/logisticsdata.cpp | no | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| gui/CMakeLists.txt | yes, 16 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| gui/aedit.cpp | yes, 14 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/CMakeLists.txt | no | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/ffile.h | yes, 32 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/gosfx/CMakeLists.txt | yes, 1 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/heap.h | no | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/lzcomp.cpp | yes, 55 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/lzdecomp.cpp | yes, 50 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/mathfunc.h | yes, 1 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/mclib.h | yes, 5 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/mlr/CMakeLists.txt | yes, 1 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/mlr/mlr.hpp | no | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/mouse.cpp | no | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/msl.cpp | no | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/msl.h | yes, 32 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/paths.cpp | no | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/routines.cpp | yes, 5 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/stuff/CMakeLists.txt | yes, 1 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/stuff/mstring.hpp | yes, 40 lines | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |
| mclib/terrtxm2.cpp | no | diff against the Microsoft shared-source original (not in repo); if unavailable treat all 305ad8746-attributed port lines as REWRITE |

## Pending rewrite branches

Status codes are `PENDING <git status letter> <last branch commit touching the path>`. Branch work is not accepted, not merged and not measured here; the fate stays REWRITE until a merged commit removes the attributed lines and the checker confirms.

## Inventory

Columns: path | classes | stated license (header scan of first 3000 bytes at HEAD, or class-derived) | checker alariq lines | main status | branch 2a | branch 2b | fate | evidence.

| path | classes | stated license | lines | main | 2a | 2b | fate | evidence |
|---|---|---|---|---|---|---|---|---|
| .claude/agents/mc2-build-system-expert.md | MENTION | none stated | - | present | - | - | KEEP | L11: The build is CMake-driven (no vcproj for the modern path), targets MSVC 2022 Bui |
| .claude/cleanup/platform-module-design.md | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| .gdb_history | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| .gitignore | CHECKER | none stated | 71 | present | PENDING M 19eaa8b690 | - | REWRITE | checker CSV 71 lines |
| .planning/codebase/INTEGRATIONS.md | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L194: - **FFmpeg LGPL shared 7.1.x** vendored at |
| .planning/codebase/STACK.md | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L143: \| **FFmpeg LGPL shared** \| **n7.1.3-45-g2d6ee37238** \| **video playback (BIK→MP4 |
| 3rdparty/assimp/Readme.md | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| 3rdparty/assimp/code/AssetLib/M3D/m3d.h | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L454: char *license; /* usage condition or license, like "MIT", "LGPL" or "BSD-3clause |
| 3rdparty/assimp/contrib/rapidjson/include/rapidjson/internal/diyfp.h | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| 3rdparty/assimp/contrib/rapidjson/include/rapidjson/internal/dtoa.h | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| 3rdparty/assimp/contrib/zlib/contrib/ada/zlib.ads | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L7: --  it under the terms of the GNU General Public License as published by    -- |
| 3rdparty/basisu/zstd/zstd.h | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L6: * LICENSE file in the root directory of this source tree) and the GPLv2 (found |
| 3rdparty/basisu/zstd/zstddeclib.c | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L15: * LICENSE file in the root directory of this source tree) and the GPLv2 (found |
| 3rdparty/ffmpeg-lgpl-win64/LICENSE.LGPL | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L10: the terms and conditions of version 3 of the GNU General Public |
| 3rdparty/ffmpeg-lgpl-win64/VERSION.txt | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L1: FFmpeg LGPL shared build — pinned |
| 3rdparty/imgui/imgui_demo.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| 3rdparty/include/nlohmann/json.hpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| 3rdparty/meshoptimizer/js/meshopt_decoder.js | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| 3rdparty/meshoptimizer/js/meshopt_decoder.module.js | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| 3rdparty/sentry-native/external/crashpad/libunwind/LICENSE.TXT | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L216: software that is licensed under the GPLv2 ("Combined Software") and if a |
| 3rdparty/sentry-native/external/crashpad/third_party/zlib/zlib/contrib/tests/utils_unittest.cc | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| 3rdparty/sentry-native/vendor/libunwind/configure | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L23230: # it under the terms of the GNU General Public License as published by |
| 3rdparty/sentry-native/vendor/stb_sprintf.h | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| 3rdparty/zstd/VERSION.txt | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L1: Zstandard (facebook/zstd) tag v1.5.7 (tag object ac66b19e6bd6b83238bf008eecc1298 |
| 3rdparty/zstd/strip.py | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L9: 3. The upstream BSD/GPLv2 licence header (lib/zstd.h) is prepended verbatim. |
| 3rdparty/zstd/zstd.c | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L6: * LICENSE file in the root directory of this source tree) and the GPLv2 (found |
| 3rdparty/zstd/zstd.h | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L6: * LICENSE file in the root directory of this source tree) and the GPLv2 (found |
| 3rdparty/zstd/zstd_errors.h | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L6: * LICENSE file in the root directory of this source tree) and the GPLv2 (found |
| ARM/Microsoft.Xna.Arm.h | CHECKER | Microsoft header | 113 | present | PENDING M 3cf9233a53 | - | REWRITE | checker CSV 113 lines |
| CHANGELOG.md | MENTION | none stated | - | present | - | - | KEEP | L3: All rendering features added to the MechCommander 2 OpenGL port, grouped by cate |
| CMakeLists.txt | CHECKER | none stated | 149 | present | - | - | REWRITE | checker CSV 149 lines |
| CONTRIBUTING.md | ALARIQ-MENTION | text names alariq/GPL | - | present | - | - | INFRA-06.2 notice review | L127: GPLv3 port scaffolding from alariq/mc2, and MIT remaster code. |
| CREDITS.txt | ALARIQ-MENTION | text names alariq/GPL | - | present | - | - | INFRA-06.2 notice review | L232: alariq - The open-source MC2 engine and OpenGL/Linux port this project builds on |
| EULA.txt | FORK-TOUCHED | none stated | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| GameOS/Lib/Debug/DLLPlatform.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Debug/GameOS.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Debug/GamePlatform.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Debug/MFCPlatform.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Debug/zLib.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Profile/DLLPlatform.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Profile/GameOS.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Profile/GamePlatform.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Profile/MFCPlatform.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Profile/zLib.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Release/DLLPlatform.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Release/GameOS.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Release/GamePlatform.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Release/MFCPlatform.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/Lib/Release/zLib.lib | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/CMakeLists.txt | CHECKER,INIT-BOUNDARY | none stated | 17 | present | PENDING M 484d4491c1 | - | REWRITE | checker CSV 17 lines |
| GameOS/gameos/engine_present_vk.cpp | MENTION | none stated | - | present | - | - | KEEP | L754: // avoid AMD's GPL/device-loss path; targets and descriptors are immutable until |
| GameOS/gameos/gameos.cpp | CHECKER | none stated | 213 | present | - | PENDING M e068c85a60 | REWRITE | checker CSV 213 lines |
| GameOS/gameos/gameos_debugging.cpp | CHECKER | none stated | 82 | present | PENDING M 484d4491c1 | - | REWRITE | checker CSV 82 lines |
| GameOS/gameos/gameos_fileio.cpp | CHECKER | none stated | 190 | present | PENDING M 9ffb653765 | - | REWRITE | checker CSV 190 lines |
| GameOS/gameos/gameos_graphics.cpp | CHECKER | none stated | 57 | present | - | - | REWRITE | checker CSV 57 lines |
| GameOS/gameos/gameos_graphics.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/gameos_graphics_capi.cpp | CHECKER | none stated | 43 | present | - | - | REWRITE | checker CSV 43 lines |
| GameOS/gameos/gameos_graphics_debug.cpp | CHECKER | none stated | 39 | present | - | - | REWRITE | checker CSV 39 lines |
| GameOS/gameos/gameos_graphics_font.cpp | CHECKER | none stated | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| GameOS/gameos/gameos_graphics_hud.cpp | CHECKER | none stated | 41 | present | - | - | REWRITE | checker CSV 41 lines |
| GameOS/gameos/gameos_graphics_internal.h | CHECKER | none stated | 119 | present | - | - | REWRITE | checker CSV 119 lines |
| GameOS/gameos/gameos_graphics_material_internal.h | CHECKER | none stated | 84 | present | PENDING M 484d4491c1 | - | REWRITE | checker CSV 84 lines |
| GameOS/gameos/gameos_graphics_renderer_internal.h | CHECKER | none stated | 238 | present | - | PENDING M 3ad721e9e0 | REWRITE | checker CSV 238 lines |
| GameOS/gameos/gameos_input.cpp | CHECKER | none stated | 64 | present | PENDING M 1dcdd01f9a | - | REWRITE | checker CSV 64 lines |
| GameOS/gameos/gameos_res.cpp | CHECKER | none stated | 55 | present | - | PENDING M f07adfc7f3 | REWRITE | checker CSV 55 lines |
| GameOS/gameos/gameos_sound.cpp | CHECKER | none stated | 286 | present | - | - | REWRITE | checker CSV 286 lines |
| GameOS/gameos/gameosmain.cpp | CHECKER | none stated | 88 | present | - | - | REWRITE | checker CSV 88 lines |
| GameOS/gameos/gameosmain_frame.cpp | CHECKER | none stated | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| GameOS/gameos/gameosmain_internal.h | CHECKER | none stated | 12 | present | - | - | REWRITE | checker CSV 12 lines |
| GameOS/gameos/gos_font.cpp | CHECKER | none stated | 29 | present | - | PENDING M fa2e7d8c91 | REWRITE | checker CSV 29 lines |
| GameOS/gameos/gos_font.h | CHECKER | none stated | 22 | present | - | PENDING M fa2e7d8c91 | REWRITE | checker CSV 22 lines |
| GameOS/gameos/gos_input.cpp | CHECKER | none stated | 88 | present | PENDING M 8e7fe1678e | - | REWRITE | checker CSV 88 lines |
| GameOS/gameos/gos_input.h | CHECKER | none stated | 36 | present | PENDING M 8e7fe1678e | - | REWRITE | checker CSV 36 lines |
| GameOS/gameos/gos_render.cpp | CHECKER | none stated | 182 | present | - | - | REWRITE | checker CSV 182 lines |
| GameOS/gameos/gos_render.h | CHECKER | none stated | 23 | present | - | - | REWRITE | checker CSV 23 lines |
| GameOS/gameos/gos_static_prop_batcher_seam.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| GameOS/gameos/gos_static_prop_depth_layers.h | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| GameOS/gameos/utils/Image.cpp | FORK-TOUCHED | none stated | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| GameOS/gameos/utils/Image.h | FORK-TOUCHED | none stated | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| GameOS/gameos/utils/camera.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/camera.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/file_utils.cpp | CHECKER | none stated | 33 | present | PENDING D 484d4491c1 | - | REWRITE | checker CSV 33 lines |
| GameOS/gameos/utils/file_utils.h | CHECKER | none stated | 18 | present | PENDING D 484d4491c1 | - | REWRITE | checker CSV 18 lines |
| GameOS/gameos/utils/gl_render_constants.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/gl_render_constants.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/gl_utils.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/gl_utils.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/graphics.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/logging.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/logging.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/matrix.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/matrix.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/render_constants.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/shader_builder.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/shader_builder.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/gameos/utils/stream.cpp | CHECKER | none stated | 198 | present | PENDING D 484d4491c1 | - | REWRITE | checker CSV 198 lines |
| GameOS/gameos/utils/stream.h | CHECKER | none stated | 48 | present | PENDING D 484d4491c1 | - | REWRITE | checker CSV 48 lines |
| GameOS/gameos/utils/string_utils.cpp | CHECKER | none stated | 152 | present | PENDING D 484d4491c1 | - | REWRITE | checker CSV 152 lines |
| GameOS/gameos/utils/string_utils.h | CHECKER | none stated | 21 | present | PENDING D 484d4491c1 | - | REWRITE | checker CSV 21 lines |
| GameOS/gameos/utils/timing.cpp | CHECKER | none stated | 4 | present | - | PENDING M 9cb42232a4 | REWRITE | checker CSV 4 lines |
| GameOS/gameos/utils/timing.h | CHECKER | none stated | 14 | present | - | PENDING M 9cb42232a4 | REWRITE | checker CSV 14 lines |
| GameOS/gameos/utils/vec.cpp | CHECKER | none stated | 1051 | present | - | - | REWRITE | checker CSV 1051 lines |
| GameOS/gameos/utils/vec.h | CHECKER | none stated | 550 | present | - | - | REWRITE | checker CSV 550 lines |
| GameOS/gameos/vegetation_cutout.h | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| GameOS/gameos/vk_device_profile.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| GameOS/gameos/vk_device_profile.h | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| GameOS/gameos/vulkan_color_prop_island.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| GameOS/gameos/vulkan_context.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| GameOS/include/gameos.hpp | CHECKER,INIT-BOUNDARY | Microsoft header | 122 | present | - | - | REWRITE | checker CSV 122 lines |
| GameOS/include/io.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/mbstring.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/mmsystem.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/platform_basetsd.h | FORK-TOUCHED | none stated | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| GameOS/include/platform_eh.h | CHECKER | none stated | 8 | present | - | - | REWRITE | checker CSV 8 lines |
| GameOS/include/platform_io.h | FORK-TOUCHED | none stated | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| GameOS/include/platform_mbstring.h | CHECKER | none stated | 11 | present | - | - | REWRITE | checker CSV 11 lines |
| GameOS/include/platform_mmsystem.h | CHECKER | none stated | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| GameOS/include/platform_stdlib.h | CHECKER | none stated | 6 | present | - | PENDING M 22ca997cd6 | REWRITE | checker CSV 6 lines |
| GameOS/include/platform_str.h | CHECKER | none stated | 23 | present | - | - | REWRITE | checker CSV 23 lines |
| GameOS/include/platform_tchar.h | CHECKER | none stated | 33 | present | - | - | REWRITE | checker CSV 33 lines |
| GameOS/include/platform_winbase.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | PENDING M 7aa1514280 | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/platform_windef.h | CHECKER | none stated | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| GameOS/include/platform_windows.h | CHECKER | none stated | 14 | present | - | - | REWRITE | checker CSV 14 lines |
| GameOS/include/platform_winerror.h | CHECKER | none stated | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| GameOS/include/platform_winnls.h | CHECKER | none stated | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| GameOS/include/platform_winnt.h | CHECKER | none stated | 4 | present | - | - | REWRITE | checker CSV 4 lines |
| GameOS/include/platform_winuser.h | FORK-TOUCHED | none stated | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| GameOS/include/stdlib_win.c | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/string_win.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/strres.h | CHECKER | none stated | 3 | present | - | PENDING D e068c85a60 | REWRITE | checker CSV 3 lines |
| GameOS/include/tchar.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/toolos.hpp | CHECKER | Microsoft header | 3 | present | PENDING M 7e4ba10962 | - | REWRITE | checker CSV 3 lines |
| GameOS/include/winbase.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/windows.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/winerror.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/winnls.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/winnt.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/zconf.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/zlib.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/include/zutil.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/src/CMakeLists.txt | CHECKER,INIT-BOUNDARY | none stated | 10 | present | PENDING M 0a17a8c2dc | - | REWRITE | checker CSV 10 lines |
| GameOS/src/libwindows.a | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/src/mbstring.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/src/mmsystem.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/src/platform_eh.cpp | CHECKER | none stated | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| GameOS/src/platform_io.cpp | CHECKER | none stated | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| GameOS/src/platform_mbstring.cpp | CHECKER | none stated | 13 | present | - | - | REWRITE | checker CSV 13 lines |
| GameOS/src/platform_mmsystem.cpp | CHECKER | none stated | 10 | present | - | - | REWRITE | checker CSV 10 lines |
| GameOS/src/platform_stdlib.cpp | CHECKER | none stated | 32 | present | - | PENDING M 22ca997cd6 | REWRITE | checker CSV 32 lines |
| GameOS/src/platform_str.cpp | CHECKER | none stated | 117 | present | - | PENDING M 8b2a1343cf | REWRITE | checker CSV 117 lines |
| GameOS/src/platform_tchar.cpp | CHECKER | none stated | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| GameOS/src/platform_winbase.cpp | CHECKER | none stated | 260 | present | - | PENDING M 7aa1514280 | REWRITE | checker CSV 260 lines |
| GameOS/src/platform_winbase.h | CHECKER | none stated | 46 | present | - | - | REWRITE | checker CSV 46 lines |
| GameOS/src/platform_winnls.cpp | CHECKER | none stated | 10 | present | - | - | REWRITE | checker CSV 10 lines |
| GameOS/src/platform_winuser.cpp | CHECKER | none stated | 14 | present | - | PENDING M 75c6a31aef | REWRITE | checker CSV 14 lines |
| GameOS/src/stdlib_win.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/src/string_win.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/src/winbase.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/src/winnls.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| GameOS/src/winuser.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| Gates/gate_rows_4.inc | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| Gates/gate_table.json | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| GuiRuntime/PlayerFrontEnd.cpp | ALARIQ-MENTION | text names alariq/GPL | - | present | - | - | INFRA-06.2 notice review | L382: ImGui::TextUnformatted("A special thank-you to alariq for the OpenGL/Linux port  |
| INSTALL-MACOS.txt | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L70: is an LGPL build (no GPL components); it, SDL3 and the Vulkan loader are shared  |
| LICENSES.md | ALARIQ-MENTION | text names alariq/GPL | - | present | - | - | INFRA-06.2 notice review | L10: \| alariq/mc2 port scaffolding (2016–2021 fork base) \| GL/SDL platform layer: `Ga |
| MechCmd2.vcproj | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| Platform/FileSystem.cpp | CHECKER | none stated | 77 | present | - | - | REWRITE | checker CSV 77 lines |
| Platform/LegacyIo.hpp | CHECKER | none stated | 54 | present | - | - | REWRITE | checker CSV 54 lines |
| Platform/WindowInput.cpp | CHECKER | none stated | 8 | present | - | - | REWRITE | checker CSV 8 lines |
| Platform/win32/VideoDelayLoad.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| README.md | CHECKER | alariq named | 8 | present | - | - | REWRITE | checker CSV 8 lines |
| RELEASE_README.md | CHECKER | Microsoft header | 1 | present | PENDING M 9d36f97f11 | - | REWRITE | checker CSV 1 lines |
| RenderCore/RendererFeatureRegistry.h | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| THIRD_PARTY_NOTICES.md | MENTION | none stated | - | present | - | - | KEEP | L17: \| avcodec-61.dll, avformat-61.dll, avutil-59.dll, swresample-5.dll, swscale-8.dl |
| THIRD_PARTY_NOTICES.txt | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L339: S064 \| 3rdparty/ffmpeg-lgpl-win64/LICENSE.LGPL -> 0 |
| TODO | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| Viewer/CMakeLists.txt | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| Viewer/View.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| blog/hw_t_and_l_first_try.png | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| cmake/FindFFmpegLGPL.cmake | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L1: # Locates the vendored FFmpeg LGPL shared build under |
| cmake/mc2video_dlls.h.in | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| cmake/pch/pch_skip.cmake | CHECKER | none stated | 4 | present | - | - | REWRITE | checker CSV 4 lines |
| code/ablmc2.cpp | FORK-TOUCHED | none stated | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/actor.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| code/actor.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| code/artlry.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/artlry.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/attributemeter.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/bldng.cpp | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| code/bldng.h | CHECKER | Microsoft header | 4 | present | - | - | REWRITE | checker CSV 4 lines |
| code/carnage.cpp | CHECKER | Microsoft header | 21 | present | - | - | REWRITE | checker CSV 21 lines |
| code/carnage.h | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/chatwindow.cpp | CHECKER | Microsoft header | 4 | present | - | - | REWRITE | checker CSV 4 lines |
| code/chatwindow.h | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/collsn.cpp | CHECKER | Microsoft header | 7 | present | - | - | REWRITE | checker CSV 7 lines |
| code/comndr.cpp | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| code/comndr.h | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| code/componentlistbox.cpp | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| code/contact.cpp | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| code/contact.h | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/controlgui.cpp | CHECKER | Microsoft header | 6 | present | - | - | REWRITE | checker CSV 6 lines |
| code/controlgui.h | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/controlgui_render.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| code/debugging.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| code/debugging.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| code/dgameobj.h | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/dw.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/forcegroupbar.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/game_editor.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| code/gamecam.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/gameobj.cpp | CHECKER | Microsoft header | 16 | present | - | - | REWRITE | checker CSV 16 lines |
| code/gameobj.h | CHECKER | Microsoft header | 20 | present | - | - | REWRITE | checker CSV 20 lines |
| code/gamesound.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/gametacmap.cpp | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| code/gate.cpp | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| code/gate.h | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| code/goal.cpp | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| code/goal.h | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| code/group.cpp | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| code/group.h | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| code/gvehicl.cpp | CHECKER | Microsoft header | 17 | present | - | - | REWRITE | checker CSV 17 lines |
| code/gvehicl.h | CHECKER | Microsoft header | 16 | present | - | - | REWRITE | checker CSV 16 lines |
| code/infowindow.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/infowindow.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/keyboardref.cpp | CHECKER | Microsoft header | 30 | present | - | - | REWRITE | checker CSV 30 lines |
| code/loadscreen.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/loadscreen.h | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/logistics.cpp | CHECKER | Microsoft header | 4 | present | - | - | REWRITE | checker CSV 4 lines |
| code/logisticscomponent.cpp | CHECKER | Microsoft header | 7 | present | - | - | REWRITE | checker CSV 7 lines |
| code/logisticsdata.cpp | FORK-TOUCHED,INIT-BOUNDARY | Microsoft header | - | present | - | - | UNRESOLVED | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/logisticsdialog.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/logisticsdialog.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/logisticsmechdisplay.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/logisticsmechicon.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/logisticsmissioninfo.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/logisticspilot.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/logisticspilotlistbox.cpp | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| code/logisticspilotlistbox.h | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/logisticsvariant.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/logisticsvariant.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/logmain.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| code/mainmenu.cpp | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| code/mc2movie.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mc2movie.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mech.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mech.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mechbayscreen.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mechcmd2.cpp | FORK-TOUCHED | Microsoft header | - | present | - | PENDING M 7aa1514280 | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mechicon.cpp | FALSE-POSITIVE,FORK-TOUCHED | Microsoft header | - | present | - | - | KEEP | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mechicon.h | CHECKER | Microsoft header | 4 | present | - | - | REWRITE | checker CSV 4 lines |
| code/mechlabscreen.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mechlistbox.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mechlopedia.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mechlopedia.h | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| code/mechpurchasescreen.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mission.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mission.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mission2.cpp | CHECKER | Microsoft header | 7 | present | - | - | REWRITE | checker CSV 7 lines |
| code/missionbegin.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/missionbegin.h | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/missionbriefingscreen.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/missiongui.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/missionresults.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/missionselectionscreen.cpp | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| code/movemgr.cpp | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| code/mover.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mover.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mpaddaiplayer.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| code/mpconnectiontype.cpp | CHECKER | Microsoft header | 7 | present | - | - | REWRITE | checker CSV 7 lines |
| code/mpdirecttcpip.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| code/mpgamebrowser.cpp | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| code/mphostgame.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/mploadmap.cpp | CHECKER | Microsoft header | 4 | present | - | - | REWRITE | checker CSV 4 lines |
| code/mpparameterscreen.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mpprefs.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mpsetuparea.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/mpstats.cpp | CHECKER | Microsoft header | 7 | present | - | - | REWRITE | checker CSV 7 lines |
| code/multplyr.cpp | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| code/multplyr.h | CHECKER | Microsoft header | 11 | present | - | - | REWRITE | checker CSV 11 lines |
| code/objblck.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| code/objective.cpp | CHECKER | Microsoft header | 14 | present | - | - | REWRITE | checker CSV 14 lines |
| code/objective.h | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| code/objmgr.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/objmgr.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/objtype.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/objtype.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/optionsarea.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/optionsarea.h | CHECKER | Microsoft header | 12 | present | - | - | REWRITE | checker CSV 12 lines |
| code/pausewindow.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/pilotreadyscreen.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/pilotreviewarea.cpp | CHECKER | Microsoft header | 13 | present | - | - | REWRITE | checker CSV 13 lines |
| code/prefs.cpp | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| code/prefs.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/radio.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/radio.h | CHECKER | Microsoft header | 4 | present | - | - | REWRITE | checker CSV 4 lines |
| code/salvagemecharea.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/salvagemecharea.h | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| code/saveload.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/simplecamera.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/simplecamera.h | CHECKER | Microsoft header | 16 | present | - | - | REWRITE | checker CSV 16 lines |
| code/simplecomponentlistbox.cpp | CHECKER | Microsoft header | 4 | present | - | - | REWRITE | checker CSV 4 lines |
| code/tacordr.cpp | CHECKER | Microsoft header | 16 | present | - | - | REWRITE | checker CSV 16 lines |
| code/tacordr.h | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| code/team.cpp | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| code/team.h | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| code/terrobj.cpp | CHECKER | Microsoft header | 13 | present | - | - | REWRITE | checker CSV 13 lines |
| code/terrobj.h | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| code/trigger.cpp | CHECKER | Microsoft header | 8 | present | - | - | REWRITE | checker CSV 8 lines |
| code/turret.cpp | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| code/turret.h | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| code/warrior.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/warrior.h | CHECKER | Microsoft header | 81 | present | - | - | REWRITE | checker CSV 81 lines |
| code/weaponbolt.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| code/weaponbolt.h | CHECKER | Microsoft header | 6 | present | - | - | REWRITE | checker CSV 6 lines |
| data/defs/debug/source_diagnostics.fit | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| data/shaders/gos_tex_vertex.frag | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| data/shaders/gos_tex_vertex.vert | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| data/shaders/gos_vertex.frag | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| data/shaders/gos_vertex.vert | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| data/shaders/object_tex.frag | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| data/shaders/object_tex.vert | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| data/texture_pins/stock-textures.json | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| data_tools/CMakeLists.txt | CHECKER | none stated | 9 | present | PENDING M a2e30eaddb | - | REWRITE | checker CSV 9 lines |
| data_tools/aseconv.cpp | CHECKER | Microsoft header | 565 | present | - | - | REWRITE | checker CSV 565 lines |
| data_tools/build_win.bat | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| data_tools/common.hpp | CHECKER | none stated | 55 | present | PENDING M a8f998ce81 | - | REWRITE | checker CSV 55 lines |
| data_tools/makefst.cpp | CHECKER | none stated | 370 | present | PENDING M 1a53bc8afa | - | REWRITE | checker CSV 370 lines |
| data_tools/makersp.cpp | CHECKER | none stated | 125 | present | PENDING M 1a53bc8afa | - | REWRITE | checker CSV 125 lines |
| data_tools/pak.cpp | CHECKER | none stated | 283 | present | - | - | REWRITE | checker CSV 283 lines |
| devdoc.txt | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| docs | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| docs/assets/catalog.md | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| docs/credits-provenance.txt | ALARIQ-MENTION | text names alariq/GPL | - | present | - | - | INFRA-06.2 notice review | L263: S033 - alariq mc2 OpenGL/Linux port (README.md) |
| docs/critical_inline_rules.md | ALARIQ-MENTION | text names alariq/GPL | - | present | - | - | INFRA-06.2 notice review | L29: - **Git:** NEVER push to `alariq/mc2` origin. All work is local. |
| docs/data-provenance.md | ALARIQ-MENTION | text names alariq/GPL | - | present | - | - | INFRA-06.2 notice review | L13: - The shipped game data is built from **`alariq/mc2srcdata`** (the Linux |
| docs/flags.auto.yaml | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| docs/tier1_env_vars.md | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| editor/CMakeLists.txt | FALSE-POSITIVE | none (false hit) | - | present | - | PENDING M 8585bf1bf5 | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| editor/document/CommandHistory.h | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| editor/document/EntityCommands.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| editor/document/MissionDocument.h | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| editor/document/PlacementPolicy.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| editor/document/PlacementPolicy.h | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| editor/shell/EntityPanels.h | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| editor/shell/PanelProof.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| editor/tests/test_objectives.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| editor/tests/test_placement.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| editor/tests/test_structure.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| export_clang_paths.sh | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| gui/CMakeLists.txt | CHECKER,INIT-BOUNDARY | none stated | 16 | present | PENDING M 0a17a8c2dc | - | REWRITE | checker CSV 16 lines |
| gui/abutton.cpp | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| gui/aedit.cpp | CHECKER,INIT-BOUNDARY | Microsoft header | 14 | present | - | - | REWRITE | checker CSV 14 lines |
| gui/afont.cpp | CHECKER | Microsoft header | 25 | present | - | - | REWRITE | checker CSV 25 lines |
| gui/afont.h | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| gui/alistbox.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| gui/alistbox.h | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| gui/ascroll.cpp | CHECKER | Microsoft header | 1 | present | PENDING M bbccd5b829 | - | REWRITE | checker CSV 1 lines |
| gui/ascroll.h | CHECKER | Microsoft header | 4 | present | PENDING M f5808e651f | - | REWRITE | checker CSV 4 lines |
| gui/asystem.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| gui/asystem.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| gui/logisticsscreen.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| license.txt | CHECKER | GPL header | 674 | present | - | - | LICENSE-TEXT | blame -M -C: GPL-3 text added by fork; license text, not alariq authorship |
| licenses/FFmpeg-LGPL-3.0.txt | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L10: the terms and conditions of version 3 of the GNU General Public |
| licenses/FreeType.txt | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L26: `docs/GPLv2.TXT`  (any  later  version  can  be  used  also),  for |
| licenses/GPL-2.0.txt | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L12: freedom to share and change it.  By contrast, the GNU General Public |
| licenses/GPL-3.0.txt | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L10: The GNU General Public License is a free, copyleft license for |
| licenses/LGPL-2.1.txt | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L9: [This is the first released version of the Lesser GPL.  It also counts |
| licenses/Liberation-Sans-Narrow.txt | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L4: This agreement governs the use of the Software and any updates to the Software,  |
| longpath.dbg | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mc2res.vcproj | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/CMakeLists.txt | FORK-TOUCHED,INIT-BOUNDARY | none stated | - | present | - | - | UNRESOLVED | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/abl.h | CHECKER | Microsoft header | 15 | present | - | - | REWRITE | checker CSV 15 lines |
| mclib/abldbug.cpp | CHECKER | Microsoft header | 7 | present | - | - | REWRITE | checker CSV 7 lines |
| mclib/abldbug.h | CHECKER | Microsoft header | 1 | present | PENDING M f9c3760a40 | - | REWRITE | checker CSV 1 lines |
| mclib/abldecl.cpp | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| mclib/ablenv.cpp | CHECKER | Microsoft header | 67 | present | - | - | REWRITE | checker CSV 67 lines |
| mclib/ablenv.h | CHECKER | Microsoft header | 22 | present | - | - | REWRITE | checker CSV 22 lines |
| mclib/ablerr.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| mclib/ablerr.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/ablexec.cpp | CHECKER | Microsoft header | 11 | present | - | - | REWRITE | checker CSV 11 lines |
| mclib/ablexec.h | CHECKER | Microsoft header | 8 | present | - | - | REWRITE | checker CSV 8 lines |
| mclib/ablexpr.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/ablfile.cpp | CHECKER | none stated | 9 | present | - | - | REWRITE | checker CSV 9 lines |
| mclib/ablparse.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/ablrtn.cpp | CHECKER | Microsoft header | 38 | present | - | - | REWRITE | checker CSV 38 lines |
| mclib/ablscan.cpp | CHECKER | Microsoft header | 8 | present | - | - | REWRITE | checker CSV 8 lines |
| mclib/ablscan.h | CHECKER | Microsoft header | 11 | present | - | - | REWRITE | checker CSV 11 lines |
| mclib/ablstmt.cpp | CHECKER | Microsoft header | 1 | present | PENDING M 667fb98d2f | - | REWRITE | checker CSV 1 lines |
| mclib/ablsymt.cpp | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| mclib/ablsymt.h | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/ablxexpr.cpp | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/ablxstd.cpp | CHECKER | Microsoft header | 7 | present | - | - | REWRITE | checker CSV 7 lines |
| mclib/ablxstmt.cpp | CHECKER | Microsoft header | 12 | present | - | - | REWRITE | checker CSV 12 lines |
| mclib/appear.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/apprtype.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/apprtype.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/bdactor.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/bdactor.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/bitflag.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/camera.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/camera.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/cellip.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/cident.cpp | CHECKER | Microsoft header | 12 | present | - | - | REWRITE | checker CSV 12 lines |
| mclib/cident.h | CHECKER | Microsoft header | 6 | present | - | - | REWRITE | checker CSV 6 lines |
| mclib/cmponent.cpp | CHECKER | Microsoft header | 7 | present | - | - | REWRITE | checker CSV 7 lines |
| mclib/cmponent.h | CHECKER | Microsoft header | 12 | present | - | - | REWRITE | checker CSV 12 lines |
| mclib/crater.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/crater.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/csvfile.cpp | CHECKER | Microsoft header | 17 | present | PENDING M 7228c73c9d | - | REWRITE | checker CSV 17 lines |
| mclib/csvfile.h | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/debugging.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/debugging.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/dstd.h | CHECKER | Microsoft header | 6 | present | - | - | REWRITE | checker CSV 6 lines |
| mclib/echarstring.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/elist.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/estring.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/ewcharstring.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/fastfile.cpp | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| mclib/ffent.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/ffile.cpp | CHECKER | Microsoft header | 171 | present | PENDING M 0d49080c15 | - | REWRITE | checker CSV 171 lines |
| mclib/ffile.h | CHECKER,INIT-BOUNDARY | Microsoft header | 32 | present | PENDING M 0d49080c15 | - | REWRITE | checker CSV 32 lines |
| mclib/file.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/file.h | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| mclib/floathelp.cpp | CHECKER | Microsoft header | 1 | present | PENDING M bdf96f8a06 | - | REWRITE | checker CSV 1 lines |
| mclib/gamelog.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/genactor.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/genactor.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/gosfx/CMakeLists.txt | CHECKER,INIT-BOUNDARY | none stated | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/gosfx/card.cpp | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/gosfx/cardcloud.cpp | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/gosfx/effect.cpp | CHECKER | none stated | 16 | present | - | - | REWRITE | checker CSV 16 lines |
| mclib/gosfx/effectlibrary.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/gosfx/gosfx.cpp | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| mclib/gosfx/particlecloud.cpp | CHECKER | Microsoft header | 4 | present | - | - | REWRITE | checker CSV 4 lines |
| mclib/gosfx/singleton.cpp | CHECKER | Microsoft header | 16 | present | - | - | REWRITE | checker CSV 16 lines |
| mclib/gosfx/spinningcloud.cpp | CHECKER | Microsoft header | 16 | present | - | - | REWRITE | checker CSV 16 lines |
| mclib/gosfx/tube.cpp | CHECKER | Microsoft header | 83 | present | - | - | REWRITE | checker CSV 83 lines |
| mclib/gvactor.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/gvactor.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/heap.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/heap.h | FORK-TOUCHED,INIT-BOUNDARY | Microsoft header | - | present | - | - | UNRESOLVED | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/inifile.cpp | CHECKER | Microsoft header | 38 | present | PENDING M 0d49080c15 | - | REWRITE | checker CSV 38 lines |
| mclib/inifile.h | CHECKER | Microsoft header | 1 | present | PENDING M d081886740 | - | REWRITE | checker CSV 1 lines |
| mclib/lz.h | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/lzcomp.cpp | CHECKER,INIT-BOUNDARY | Microsoft header | 55 | present | PENDING M 7228c73c9d | - | REWRITE | checker CSV 55 lines |
| mclib/lzdecomp.cpp | CHECKER,INIT-BOUNDARY | Microsoft header | 50 | present | PENDING M 7228c73c9d | - | REWRITE | checker CSV 50 lines |
| mclib/mapdata.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| mclib/mapdata.h | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| mclib/mathfunc.h | CHECKER,INIT-BOUNDARY | Microsoft header | 1 | present | PENDING M 1274f53e2c | - | REWRITE | checker CSV 1 lines |
| mclib/mclib.h | CHECKER,INIT-BOUNDARY | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| mclib/mech3d.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/mech3d.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/memfunc.h | CHECKER | none stated | 111 | present | - | - | REWRITE | checker CSV 111 lines |
| mclib/mlr/CMakeLists.txt | CHECKER,INIT-BOUNDARY | none stated | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/mlr/gosimagepool.cpp | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| mclib/mlr/mlr.hpp | INIT-BOUNDARY | none stated | - | present | - | - | UNRESOLVED | 305ad8746 already holds port code (LINUX_BUILD/libgen/SDL/GL/sys markers) |
| mclib/mlr/mlr_i_det_pmesh.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| mclib/mlr/mlr_i_dt_pmesh.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| mclib/mlr/mlr_i_pmesh.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/mlr/mlrcardcloud.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/mlr/mlrlight.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/mlr/mlrlightmap.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/mlr/mlrlinecloud.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/mlr/mlrlookuplight.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/mlr/mlrpointcloud.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/mlr/mlrprimitivebase.cpp | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/mlr/mlrprimitivebase.hpp | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/mlr/mlrprimitiveclipping.hpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/mlr/mlrshape.hpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/mlr/mlrsorter.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/mlr/mlrstate.hpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| mclib/mouse.cpp | FORK-TOUCHED,INIT-BOUNDARY | none stated | - | present | - | - | UNRESOLVED | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/move.cpp | CHECKER | Microsoft header | 14 | present | - | - | REWRITE | checker CSV 14 lines |
| mclib/move.h | CHECKER | Microsoft header | 112 | present | - | - | REWRITE | checker CSV 112 lines |
| mclib/msl.cpp | FORK-TOUCHED,INIT-BOUNDARY | Microsoft header | - | present | - | - | UNRESOLVED | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/msl.h | CHECKER,INIT-BOUNDARY | Microsoft header | 32 | present | - | - | REWRITE | checker CSV 32 lines |
| mclib/msodw.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/packet.cpp | CHECKER | Microsoft header | 78 | present | - | - | REWRITE | checker CSV 78 lines |
| mclib/packet.h | CHECKER | Microsoft header | 24 | present | - | - | REWRITE | checker CSV 24 lines |
| mclib/paths.cpp | FORK-TOUCHED,INIT-BOUNDARY | Microsoft header | - | present | PENDING M b9c8ceb85f | - | UNRESOLVED | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/paths.h | CHECKER | Microsoft header | 7 | present | PENDING M b9c8ceb85f | - | REWRITE | checker CSV 7 lines |
| mclib/pqueue.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/pqueue.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/quad.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| mclib/quad.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/routines.cpp | CHECKER,INIT-BOUNDARY | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| mclib/scale.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/sounds.h | CHECKER | Microsoft header | 1 | present | PENDING M 99b09ef6e0 | - | REWRITE | checker CSV 1 lines |
| mclib/soundsys.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/soundsys.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/stock_lamp_definition.h | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| mclib/stuff/CMakeLists.txt | CHECKER,INIT-BOUNDARY | none stated | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/stuff/affinematrix.hpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/angle.hpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/stuff/armoron.hpp | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| mclib/stuff/color.hpp | CHECKER | Microsoft header | 22 | present | - | - | REWRITE | checker CSV 22 lines |
| mclib/stuff/database.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/database.hpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/filestream.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| mclib/stuff/filestreammanager.cpp | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| mclib/stuff/matrix.hpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/memoryblock.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/memorystream.hpp | CHECKER | Microsoft header | 23 | present | PENDING M be2cb42eb1 | - | REWRITE | checker CSV 23 lines |
| mclib/stuff/motion.hpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/mstring.cpp | CHECKER | Microsoft header | 3 | present | PENDING M f4040b3479 | - | REWRITE | checker CSV 3 lines |
| mclib/stuff/mstring.hpp | CHECKER,INIT-BOUNDARY | Microsoft header | 40 | present | PENDING M 9ffb653765 | - | REWRITE | checker CSV 40 lines |
| mclib/stuff/namelist.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/notationfile.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/note.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/origin.hpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/page.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/point3d.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/point3d.hpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/polar.hpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/random.cpp | CHECKER | Microsoft header | 4 | present | - | - | REWRITE | checker CSV 4 lines |
| mclib/stuff/random.hpp | CHECKER | Microsoft header | 5 | present | - | - | REWRITE | checker CSV 5 lines |
| mclib/stuff/registeredclass.cpp | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/stuff/registeredclass.hpp | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/stuff/rotation.hpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/stuff.cpp | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| mclib/stuff/stuff.hpp | CHECKER | Microsoft header | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| mclib/stuff/style.cpp | CHECKER | Microsoft header | 7 | present | - | - | REWRITE | checker CSV 7 lines |
| mclib/stuff/style.hpp | CHECKER | Microsoft header | 7 | present | - | - | REWRITE | checker CSV 7 lines |
| mclib/stuff/trace.hpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/tree.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/unitvector.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/unitvector.hpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/vector2d.hpp | CHECKER | Microsoft header | 1 | present | PENDING M afdb2ff5f0 | - | REWRITE | checker CSV 1 lines |
| mclib/stuff/vector3d.hpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/stuff/vector4d.hpp | CHECKER | Microsoft header | 6 | present | PENDING M bdf96f8a06 | - | REWRITE | checker CSV 6 lines |
| mclib/tacmap.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| mclib/terrain.cpp | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| mclib/terrain.h | CHECKER | Microsoft header | 11 | present | - | - | REWRITE | checker CSV 11 lines |
| mclib/terrtxm.cpp | CHECKER | Microsoft header | 13 | present | - | - | REWRITE | checker CSV 13 lines |
| mclib/terrtxm.h | CHECKER | Microsoft header | 2 | present | - | - | REWRITE | checker CSV 2 lines |
| mclib/terrtxm2.cpp | FORK-TOUCHED,INIT-BOUNDARY | Microsoft header | - | present | - | - | UNRESOLVED | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/tgl.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/tgl.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/timing.cpp | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/txmmgr.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/txmmgr.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/userinput.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/userinput.h | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/utilities.cpp | FORK-TOUCHED | Microsoft header | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/utilities.h | CHECKER | Microsoft header | 1 | present | - | - | REWRITE | checker CSV 1 lines |
| mclib/vfx.h | FORK-TOUCHED | none stated | - | present | - | - | CLEAN | touched in 305ad8746..96968d583b50; 0 attributed lines at HEAD |
| mclib/vfx_ellipse.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mclib/vfxtile.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| misc/valgrind-fglrx.supp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| misc/valgrind.supp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| mods/remastered-buildings/buildings.txt | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| mods/remastered-buildings/source/data/kit/industrial-kit.json | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| mods/remastered-buildings/source/data/kit/stock-textures.json | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| mods/remastered-buildings/source/tools/scifi_kit/art/intent_set3.py | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| mods/remastered-buildings/source/tools/scifi_kit/art/inventory.py | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| mods/remastered-buildings/source/tools/scifi_kit/industrial_package.py | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| options.cfg.old | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| pak/CMakeLists.txt | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| pak/aseconv.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| pak/build_win.bat | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| pak/common.hpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| pak/main.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| pak/makefst.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| pak/makersp.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| pak/pak.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| release_assets/LICENSE.FFmpeg.txt | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L1: This distribution uses FFmpeg LGPL-licensed shared libraries |
| res/CMakeLists.txt | CHECKER | none stated | 10 | present | PENDING M cf6e8c9076 | - | REWRITE | checker CSV 10 lines |
| res/READ.ME | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| res/libmain.cpp | CHECKER | none stated | 31 | present | - | PENDING M 733eeade2f | REWRITE | checker CSV 31 lines |
| res/libmain.h | CHECKER | none stated | 28 | present | - | PENDING M 733eeade2f | REWRITE | checker CSV 28 lines |
| res/libmainc.cpp | CHECKER | none stated | 15 | present | - | PENDING M 733eeade2f | REWRITE | checker CSV 15 lines |
| resource.h | CHECKER | Microsoft header | 4423 | present | - | PENDING M dc2969f098 | REWRITE | checker CSV 4423 lines |
| scripts/deploy_payload.py | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| scripts/linux/LLVM-libcxx.txt | THIRD-PARTY-LICENSE | third-party | - | present | - | - | KEEP | L16: software that is licensed under the GPLv2 ("Combined Software") and if a |
| scripts/macos/build_release_deps.sh | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L7: #   libswscale 10.5.100): the LGPL v2.1-or-later build. No --enable-gpl, no --en |
| scripts/test_release_zip_install.py | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L186: "licenses/SDL3.txt", "licenses/FFmpeg-LGPL-3.0.txt", "licenses/GPL-3.0.txt", |
| scripts/tests/data/buildings.csv | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| scripts/tests/test_gpl_lines.py | ALARIQ-MENTION | text names alariq/GPL | - | present | - | - | INFRA-06.2 notice review | L43: ['file', 'alariq_lines'], ['copied.txt', '1'], |
| scripts/tests/test_release_packer.py | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| shaders/gos_tex_vertex.frag | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| shaders/gos_tex_vertex.vert | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| shaders/gos_tex_vertex_lighted.frag | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| shaders/gos_tex_vertex_lighted.vert | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| shaders/gos_text.frag | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| shaders/gos_text.vert | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| shaders/gos_vertex.frag | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| shaders/gos_vertex.vert | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| shaders/gos_vertex_lighted.frag | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| shaders/gos_vertex_lighted.vert | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| shaders/include/lighting.hglsl | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| shaders/include/scene.hglsl | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| shaders/object_tex.frag | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| shaders/object_tex.vert | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| strings.res.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| strings.res.h | CHECKER | none stated | 4201 | present | - | PENDING M dc2969f098 | REWRITE | checker CSV 4201 lines |
| system.cfg | CHECKER | none stated | 67 | present | PENDING M e1d27aa420 | - | REWRITE | checker CSV 67 lines |
| targets.txt | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| test_scripts/AAA.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_scripts/BBB.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_scripts/convert_jpg2tga.sh | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_scripts/data_names_tolower.pl | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_scripts/extract_string_ids.sh | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_scripts/fix_includes.pl | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_scripts/main.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_scripts/res_conv/READ.ME | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_scripts/res_conv/Script1.rc | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_scripts/res_conv/res_conv.pl | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_scripts/res_conv/resource.h | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_scripts/res_conv/strings.res.cpp | CHECKER | none stated | 3860 | present | - | PENDING M dc2969f098 | REWRITE | checker CSV 3860 lines |
| test_scripts/res_conv/strings.res.h | CHECKER | none stated | 3941 | present | - | PENDING M dc2969f098 | REWRITE | checker CSV 3941 lines |
| test_scripts/src_names_tolower.pl | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_scripts/strip_proj_files.sh | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_sound/READ.ME | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_sound/check_bad_files.cpp | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_sound/playmus.c | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_sound/playwave.c | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| test_sound/problematic_files.txt | FORK-TOUCHED-GONE | n/a (absent) | - | absent | - | - | REMOVED | touched in fork range; absent at HEAD (deleted or renamed) |
| tests/callers_allowlist.json | LGPL-FFMPEG | LGPL (FFmpeg) | - | present | - | - | KEEP | L371: "scripts/macos/build_release_deps.sh": "Operator-run on the Mac: builds the LGPL |
| tests/unit/fixtures/stock_names.txt | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| tests/unit/log_tag_baseline.json | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| tests/unit/test_gameos_safety.cpp | CHECKER | none stated | 3 | present | - | - | REWRITE | checker CSV 3 lines |
| tests/unit/test_gos_file_stream.cpp | CHECKER | none stated | 4 | present | - | - | REWRITE | checker CSV 4 lines |
| tests/unit/test_static_prop_depth_layers.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| tests/unit/test_vk_ext_tier.cpp | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| tests/visual/bookmarks/mc2_03_building_faces.json | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| text_tool/CMakeLists.txt | CHECKER | none stated | 5 | present | PENDING M cf6e8c9076 | - | REWRITE | checker CSV 5 lines |
| text_tool/main.cpp | CHECKER | none stated | 203 | present | - | - | REWRITE | checker CSV 203 lines |
| tools/box_run.py | BRANCH-ONLY | none stated | - | present | PENDING M f371b95b61 | PENDING M cf0eeb174e | KEEP | changed on branch 2a; no attribution at HEAD |
| tools/mapgen/footprints.json | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| tools/mc2data/stock_data.md5 | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| tools/mc2x_import/mc2x_recipe.json | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| tools/mw5_kit/extract/packages.lock.json | FALSE-POSITIVE | none (false hit) | - | present | - | - | KEEP | substring only (e.g. "processingplant", Vulkan gpl part, data); no license meaning |
| tools/provenance/gpl_lines.py | ALARIQ-MENTION | text names alariq/GPL | - | present | PENDING M 8d03bb7d9e | - | INFRA-06.2 notice review | L2: """Count tracked text lines attributed to the pinned alariq fork by Git blame."" |

## Reconciliation receipt

- Rows: 633; unique paths: 633; checker paths missing from rows: 0; branch paths missing: 0; license-grep paths missing: 0.
- Findings that would need code or notice edits are listed as INFRA-06.2 work, not done here.
