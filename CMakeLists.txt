# The supported CMake is 3.25 or later (CMakePresets.json is version 6 and the docs say so). The policy set stays at the
# 3.10 level on purpose: raising it to 3.25 changes the MSVC flags (CMP0091 runtime library, CMP0092 /W3, CMP0117 /GR,
# CMP0141 debug info format) that the compile cache and the sim FP contract were tuned against.
cmake_minimum_required (VERSION 3.10)
if(CMAKE_VERSION VERSION_LESS 3.25)
    message(FATAL_ERROR "CMake 3.25 or later is required (found ${CMAKE_VERSION}).")
endif()
cmake_policy(SET CMP0079 NEW)
include(cmake/Mc2Vcpkg.cmake)
project(mc2 VERSION 0.2.5)
include(cmake/Mc2WinResources.cmake)  # enable_language(RC) on Windows + mc2_add_win32_resources()
include(cmake/Mc2PdbSlim.cmake)       # mc2_slim_pdb(): fresh PDB per link + stripped PDB for installs and releases
include(cmake/Mc2LinkPriority.cmake)  # mc2_link_priority(): the link a whole build waits for is not idle
find_package(Python3 REQUIRED COMPONENTS Interpreter)  # build steps below run it; Mc2Vcpkg.cmake finds it on Windows only
# Shared compile cache: scripts/configure_ninja.py turns it ON by default (opt out: --no-compile-cache); the option itself defaults OFF.
# sccache cannot cache a compile that writes the shared compiler PDB (/Zi + /Fd), so the cached tree swaps /Zi for /Z7 (debug info
# lives in each .obj; the linker still writes mc2.pdb, symbolization verified 2026-11-05). Every other flag, the sim FP contract
# included, is untouched.
option(MC2_COMPILE_CACHE "Compile through a shared cache launcher: /Zi becomes /Z7 so the compiles are cacheable" OFF)
if(MC2_COMPILE_CACHE AND MSVC)
    foreach(_mc2_cc_var CMAKE_C_FLAGS_RELWITHDEBINFO CMAKE_CXX_FLAGS_RELWITHDEBINFO CMAKE_C_FLAGS_DEBUG CMAKE_CXX_FLAGS_DEBUG)
        string(REGEX REPLACE "[-/]Z[iI]( |$)" "/Z7\\1" ${_mc2_cc_var} "${${_mc2_cc_var}}")
    endforeach()
    message(STATUS "MC2_COMPILE_CACHE=ON: /Zi -> /Z7 (${CMAKE_CXX_FLAGS_RELWITHDEBINFO})")
endif()

# Full nonincremental PDBs retain crash function/line data without accumulating
# incremental type maps. /DEBUG otherwise disables REF/ICF in RelWithDebInfo;
# restore dead-code removal and folding while keeping cacheable /Z7 compiles.
if(MSVC)
    add_link_options(
        "$<$<CONFIG:RelWithDebInfo>:/DEBUG:FULL>"
        "$<$<CONFIG:RelWithDebInfo>:/INCREMENTAL:NO>"
        "$<$<AND:$<CONFIG:RelWithDebInfo>,$<NOT:$<BOOL:$<TARGET_PROPERTY:MC2_LIVE_PATCH_IMAGE>>>>:/OPT:REF,ICF>")
    # The exe names its pdb without a folder. With the full path a game that runs from an install opened the pdb of the build folder and held it, and
    # the next link there ended with LNK1201 (merge-1223-164852). The programs look for the pdb beside their exe (Platform/win32/Crash.cpp).
    add_link_options("/PDBALTPATH:%_PDB%")
endif()
# Developer build whose image a runtime patcher can rewrite: padding before each function, no folding of equal functions, no removal of
# unreferenced ones. Only the link of the game and the toy scene differs, so every compile command and compile-cache entry stays shared.
option(MC2_LIVE_PATCH "Developer build: link the game and the toy scene so functions can be patched while they run" OFF)
function(mc2_live_patch_image target)
    set_property(TARGET ${target} PROPERTY MC2_LIVE_PATCH_IMAGE ON)
    target_link_options(${target} PRIVATE
        /FUNCTIONPADMIN /OPT:NOREF /OPT:NOICF /DEBUG:FULL /MAP)
    # Build-side marker beside the image: a lane and the patch tool tell the two images apart without a compile definition.
    file(GENERATE OUTPUT "$<TARGET_FILE_DIR:${target}>/$<TARGET_FILE_BASE_NAME:${target}>.livepatch"
         CONTENT "[LIVE_PATCH v1] image=patchable\n")
endfunction()
if(MC2_LIVE_PATCH)
    if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "MC2_LIVE_PATCH=ON supports only the MSVC x64 developer tree")
    elseif(GENERATOR_IS_MULTI_CONFIG OR NOT CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
        message(FATAL_ERROR "MC2_LIVE_PATCH=ON needs a single-config RelWithDebInfo tree (CMAKE_BUILD_TYPE='${CMAKE_BUILD_TYPE}'); a release configuration is refused")
    elseif(NOT MC2_COMPILE_CACHE OR CMAKE_CXX_FLAGS_RELWITHDEBINFO MATCHES "[-/]Z[iI]( |$)")
        message(FATAL_ERROR "MC2_LIVE_PATCH=ON needs the /Z7 compile-cache tree (scripts/configure_ninja.py, not --no-compile-cache)")
    elseif(CMAKE_INTERPROCEDURAL_OPTIMIZATION OR CMAKE_CXX_FLAGS_RELWITHDEBINFO MATCHES "[-/]GL( |$)"
           OR CMAKE_C_FLAGS_RELWITHDEBINFO MATCHES "[-/]GL( |$)" OR CMAKE_CXX_FLAGS MATCHES "[-/]GL( |$)"
           OR CMAKE_EXE_LINKER_FLAGS MATCHES "LTCG")
        message(FATAL_ERROR "MC2_LIVE_PATCH=ON is incompatible with whole-program optimisation (IPO, /GL, /LTCG)")
    endif()
    message(STATUS "MC2_LIVE_PATCH=ON: game and toy scene link patchable (/FUNCTIONPADMIN /OPT:NOREF /OPT:NOICF /MAP)")
endif()
# Package globals as COMDATs so REF/ICF can discard and fold unused data too.
# Keep /O2 and full debug information; /Gy makes the function packaging explicit.
if(MSVC)
    add_compile_options("$<$<AND:$<CONFIG:RelWithDebInfo>,$<COMPILE_LANGUAGE:C,CXX>>:/Gy>"
                        "$<$<AND:$<CONFIG:RelWithDebInfo>,$<COMPILE_LANGUAGE:C,CXX>>:/Gw>")
endif()

# C++ standard: one cache variable, MC2_CXX_STANDARD (20 or 23; default 23 = MSVC /std:c++23preview).
# The gate registry (Gates/gate.h) needs C++20 class-type template parameters and consteval, so 17 is
# not an option; standalone projects take the same variable through cmake/Mc2Standalone.cmake.
set(MC2_CXX_STANDARD 23 CACHE STRING "C++ standard for all project targets (20|23); default 23 = MSVC /std:c++23preview")
set_property(CACHE MC2_CXX_STANDARD PROPERTY STRINGS 20 23)
if(MC2_CXX_STANDARD LESS 20)
    message(FATAL_ERROR "MC2_CXX_STANDARD=${MC2_CXX_STANDARD}: the gate registry needs C++20 or newer (use 20 or 23)")
endif()
set(CMAKE_CXX_STANDARD ${MC2_CXX_STANDARD})
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# CMake maps C++23 to /std:c++latest on MSVC (C++26 draft + unstable STL); pin the stable preview switch instead.
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND MC2_CXX_STANDARD EQUAL 23)
    set(CMAKE_CXX23_STANDARD_COMPILE_OPTION "-std:c++23preview")
    set(CMAKE_CXX23_EXTENSION_COMPILE_OPTION "-std:c++23preview")
endif()

message(STATUS "CMake library architecture: ${CMAKE_LIBRARY_ARCHITECTURE}")
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(STATUS "64-bit target")
    set_property(GLOBAL PROPERTY FIND_LIBRARY_USE_LIB64_PATHS ON)
else()
    message(STATUS "32-bit target")
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Normalize CMake module paths before they are inherited by try_compile()
# projects. Raw Windows backslashes in generated scratch CMakeLists files can
# be parsed as escapes, e.g. D:\Repos -> invalid "\R".
file(TO_CMAKE_PATH "${CMAKE_CURRENT_SOURCE_DIR}" MC2_SOURCE_DIR_CMAKE)

foreach(MC2_PREFIX_PATH_ENTRY IN LISTS CMAKE_PREFIX_PATH)
    if(NOT "${MC2_PREFIX_PATH_ENTRY}" STREQUAL "")
        file(TO_CMAKE_PATH "${MC2_PREFIX_PATH_ENTRY}" MC2_PREFIX_PATH_ENTRY_CMAKE)
        list(APPEND CMAKE_MODULE_PATH "${MC2_PREFIX_PATH_ENTRY_CMAKE}/cmake")
    endif()
endforeach()

# may have to help find_package bydetting path to FindSDL3.cmake
#set(SDL3_DIR "${CMAKE_PREFIX_PATH}/cmake")
if(NOT MSVC)
    # CXX17-1 2026-05-24: removed dead -std=c++0x (project standard now set via
    # CMAKE_CXX_STANDARD 17 above; this branch is never reached on Windows builds).
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -ggdb")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wno-unused-local-typedefs -Werror=array-bounds -Wno-switch -Wwrite-strings -Wno-unknown-warning-option -Wunused-variable")
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-fpermissive>")
    endif()
endif ()
if(MSVC)
    add_definitions(-DPLATFORM_WINDOWS -D_CRT_SECURE_NO_WARNINGS)
    message(STATUS "MSVC build")
endif ()
# Debug-only defines; also reach the Visual Studio generator.
string(APPEND CMAKE_CXX_FLAGS_DEBUG " -D_DEBUG -D_ARMOR -DLAB_ONLY -DBUGLOG")
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} /MTd /MP")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /MP")
    #set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /MP -DWINDOWS_IGNORE_PACKING_MISMATCH")
endif ()
# MSBuild always passes /Zc:inline (drops unreferenced inline/COMDAT functions at
# compile time); CMake's Ninja+MSVC command line does not. Without it the Ninja
# dev tree (build64-ninja) emits ~2x larger objects and linked code that differs
# from the VS tree, so both trees must carry the same flag. VS already has it.
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND NOT CMAKE_GENERATOR MATCHES "Visual Studio")
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/Zc:inline>")
endif()

# __cplusplus otherwise reads 199711L on MSVC, which misleads feature-testing headers.
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>")
endif()

# ---------------------------------------------------------------------------
# MC2_ASAN: parallel dev build with MSVC AddressSanitizer.
#
# Usage:
#   cmake -S . -B build64-asan -A x64 -DMC2_ASAN=ON
#   cmake --build build64-asan --config RelWithDebInfo
#
# What this does:
#   * Adds /fsanitize=address and disables flags that are incompatible with
#     ASan: /RTC1 (runtime checks), /INCREMENTAL (incremental link), and
#     /MP (parallel compile, known to tickle ASan linker state on 17.x).
#   * Disables Tracy. Tracy's allocator hooks race with ASan's interceptors
#     and you cannot profile with ASan anyway.
#   * Copies clang_rt.asan_dynamic-x86_64.dll next to mc2.exe at POST_BUILD.
#     The exe will not launch without it.
#
# Run with:
#   set ASAN_OPTIONS=detect_leaks=0:abort_on_error=1:halt_on_error=0:print_stacktrace=1:symbolize=1
#   mc2.exe -mission mc2_01
#
# Notes:
#   * gos_Malloc/gos_Free and the global operator new/delete go to mimalloc in normal builds. Under
#     MC2_ASAN, GameOS/gameos/mc2_alloc_backend.h routes them to the CRT malloc/free instead, so ASan
#     sees every engine allocation (mimalloc would hide the whole heap from it).
#   * No custom slab remains in mclib/tgl.cpp; GOSVertexPool is plain storage.
#     If a custom slab returns, annotate it with __asan_poison_memory_region.
# ---------------------------------------------------------------------------
option(MC2_ASAN "Build with Windows AddressSanitizer (parallel dev build)" OFF)
# MC2_TSAN: Linux clang ThreadSanitizer build (ENGINE-ARCH-01.2: the exact sim-worker / render-thread read set).
# Run with: TSAN_OPTIONS="suppressions=<src>/tools/box/tsan.supp:history_size=4" MC2_SIM_OVERLAP=1 ./mc2 ...
# Engine allocations go to the CRT malloc (GameOS/gameos/mc2_alloc_backend.h) so TSan sees every malloc/free edge.
option(MC2_TSAN "Build with clang -fsanitize=thread (Linux only; third-party suppressions in tools/box/tsan.supp)" OFF)
if(MC2_TSAN)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "MC2_TSAN needs clang on Linux (MSVC has no ThreadSanitizer)")
    endif()
    message(STATUS "MC2_TSAN=ON -- building with -fsanitize=thread; engine allocator = CRT malloc")
    add_compile_definitions(MC2_TSAN)
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
endif()
# Precompiled standard-library header (cmake/pch/mc2_std_pch.h) for the three big targets: gameos, mclib, mc2.
option(MC2_PCH "Precompile the standard-library headers for the gameos, mclib and mc2 targets" OFF)
function(mc2_enable_pch target)
    if(MC2_PCH)
        target_precompile_headers(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_SOURCE_DIR}/cmake/pch/mc2_std_pch.h>")
    endif()
endfunction()
option(MC2_IMGUI "Enable in-game ImGui UI" OFF)
# MC2_EDITOR: build the MFC/Windows-only Mission Editor (EditRel). The editor is
# ImGui-gated (editor/CMakeLists.txt FATAL_ERRORs if NOT MC2_IMGUI). Default ON so
# every existing build (build64 shipping, build64_vulkan, EditRel) is UNCHANGED.
# Turn OFF for a pure-mc2 build with MC2_IMGUI=OFF (e.g. the Vulkan parity island),
# which otherwise cannot exist because the editor forces MC2_IMGUI=ON.
option(MC2_EDITOR "Build the MC2 Mission Editor (Windows-only, requires MC2_IMGUI=ON)" ON)
option(MC2_EDITOR_IN_ALL "Include EditRel in the default all build (it recompiles gameos a second time)" OFF)
# DETERMINISTIC-RNG-1: compile-in the per-gos_rand() "RNG" JSONL trace. Default OFF
# so stock builds pay nothing; runtime still requires MC2_DETERMINISTIC_RNG=1 +
# MC2_DIAG_TAGS=RNG. Turn ON only for determinism-proof builds.
option(MC2_RNG_TRACE "Compile the gos_rand RNG diagnostic trace (DETERMINISTIC-RNG-1)" OFF)
# The [DT] determinism trace (mclib/sim_trace.h, docs/sim-trace.md): per-frame RNG draw counts, per-draw call stacks, hit/path/target/
# contact/camera events. Compile-time only, no runtime gate; a hunt build turns it ON, a default build has none of it.
# Proof build for the mission-reload leak delta: counts gos_Malloc/gos_Free live blocks and bytes, and reloads the quicksave 8 times
# (mechcmd2_frame.cpp, [ALLOC_RELOAD] lines). Only gameos.cpp, mechcmd2_frame.cpp and artlry.cpp see the define. Never ON in a shipped build.
option(MC2_ALLOC_STATS "Proof build: gos_Malloc live counters and the reload fixture" OFF)
option(MC2_SIM_TRACE "Compile the [DT] determinism trace into mclib and mc2" OFF)
# The ABL tag (one line per standard-routine call, thousands per frame) is its own switch: a hunt that is not about scripts leaves it
# off so the log stays diffable and the game stays fast enough to reach the frame in question.
option(MC2_SIM_TRACE_ABL "With MC2_SIM_TRACE: also trace every ABL standard-routine call" OFF)
# Multiplayer: the network session layer (code/multplyr*.cpp over netlib) is frozen out of the modernization by owner ruling
# (2026-10-11) and compiled out by default. OFF: code/multplyr_null.cpp defines MPlayer as a pointer that stays null and no-op
# bodies for the members the rest of the game names, so the lobby screens still compile and every `if (MPlayer)` path is the
# single-player one; the main menu's multiplayer button is already disabled. ON: the full layer, as before.
option(MC2_MULTIPLAYER "Compile the multiplayer session layer (code/multplyr*.cpp)" OFF)
# Vulkan and its native render regions are required. Keep the compile definitions
# shared by the root and standalone targets; these are no longer cache options.
set(MC2_VULKAN ON)
find_package(Vulkan REQUIRED)

if(MC2_ASAN)
    if(NOT MSVC)
        message(FATAL_ERROR "MC2_ASAN is only wired for MSVC. Use -fsanitize=address manually on other toolchains.")
    endif()
    message(STATUS "MC2_ASAN=ON -- building with /fsanitize=address; Tracy disabled")
    add_definitions(-DMC2_ASAN)

    # Strip /MP from the global CXX flags (incompatible with ASan on some 17.x).
    string(REPLACE "/MP" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    string(REPLACE "/MP" "" CMAKE_C_FLAGS   "${CMAKE_C_FLAGS}")
    string(REPLACE "/MP" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")

    # Strip /RTC1 from the default Debug flag sets (ASan refuses to link with it).
    foreach(_cfg CXX_FLAGS_DEBUG C_FLAGS_DEBUG CXX_FLAGS_RELWITHDEBINFO C_FLAGS_RELWITHDEBINFO)
        string(REGEX REPLACE "/RTC[1csu]+" "" CMAKE_${_cfg} "${CMAKE_${_cfg}}")
    endforeach()

    # Add the sanitizer flag globally.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        add_compile_options(/clang:-fsanitize=address)
    else()
        add_compile_options(/fsanitize=address)
    endif()

    # Disable incremental linking for all exe/shared targets.
    foreach(_cfg "" "_DEBUG" "_RELWITHDEBINFO" "_RELEASE" "_MINSIZEREL")
        string(REPLACE "/INCREMENTAL" "/INCREMENTAL:NO"
               CMAKE_EXE_LINKER_FLAGS${_cfg} "${CMAKE_EXE_LINKER_FLAGS${_cfg}}")
        string(REPLACE "/INCREMENTAL" "/INCREMENTAL:NO"
               CMAKE_SHARED_LINKER_FLAGS${_cfg} "${CMAKE_SHARED_LINKER_FLAGS${_cfg}}")
    endforeach()
endif()
add_definitions(-DUSE_ASSEMBLER_CODE=0)
add_definitions(-DLINUX_BUILD)

if(NOT MC2_ASAN)
    # Tracy profiler (always-on, ~1ns overhead when not connected)
    add_definitions(-DTRACY_ENABLE)
    # Loopback only, no UDP broadcast: any exe (game, mc2_tests, tools) in any lane path would otherwise
    # listen on all interfaces and trigger a Windows Firewall prompt. Local profiling still works.
    add_definitions(-DTRACY_ONLY_LOCALHOST -DTRACY_NO_BROADCAST)
    # On-demand mode: only enqueue events while a profiler is actively connected.
    # Without this, the client's in-process event queue grows unbounded until a profiler
    # attaches, which looks like a memory leak that "stops" when Tracy is launched.
    add_definitions(-DTRACY_ON_DEMAND)
    # Disable ETW kernel sampling (requires elevated privileges, not needed for zone profiling)
    add_definitions(-DTRACY_NO_SYSTEM_TRACING)
    if(NOT WIN32)
        # Linux guests may hide invariant TSC; Tracy uses CLOCK_MONOTONIC_RAW.
        add_compile_definitions(TRACY_TIMER_FALLBACK)
    endif()
endif()
set(CMAKE_MAP_IMPORTED_CONFIG_RELWITHDEBINFO Release "")
include(cmake/Mc2Zlib.cmake)
find_package(SDL3 CONFIG REQUIRED)
set(SDL3_LIBRARIES SDL3::SDL3)
find_package(SDL3_mixer REQUIRED)
#required by text_tool
find_package(SDL3_ttf REQUIRED)

list(APPEND CMAKE_MODULE_PATH "${MC2_SOURCE_DIR_CMAKE}/cmake")
find_package(FFmpegLGPL REQUIRED)
# Exposes MC2_VIDEO_DLL_LIST (C string array) in ${CMAKE_BINARY_DIR}/generated/mc2video_dlls.h
include_directories("${CMAKE_BINARY_DIR}/generated")
# mclib/ holds the sim-safe header-only helpers (mc2fmt.h, mc2_czstring.h); outside GameOS/ so the sim include firewall allows them
include_directories("${CMAKE_SOURCE_DIR}/mclib")

message("Found SDL3 package ${SDL3_LIBRARIES}" )
message("SDL3 prefix: ${SDL3_PREFIX}")
message(STATUS "Zlib ${ZLIB_VERSION_STRING}: ${ZLIB_LIBRARIES}")


get_filename_component(MC2_GAMEOS_INCLUDE_DIR "GameOS/include" ABSOLUTE)
get_filename_component(MC2_GAMEOS_SRC_DIR "GameOS/gameos" ABSOLUTE)
set(COMMON_INCLUDE_DIRS ${MC2_GAMEOS_INCLUDE_DIR} ${MC2_GAMEOS_SRC_DIR})
# SDL's SDK also contains zlib headers; keep them paired with our zlib target.
set(THIRDPARTY_INCLUDE_DIRS "$<TARGET_PROPERTY:ZLIB::ZLIB,INTERFACE_INCLUDE_DIRECTORIES>")
foreach(MC2_PREFIX_PATH_ENTRY IN LISTS CMAKE_PREFIX_PATH)
    if(NOT "${MC2_PREFIX_PATH_ENTRY}" STREQUAL "")
        file(TO_CMAKE_PATH "${MC2_PREFIX_PATH_ENTRY}" MC2_PREFIX_PATH_ENTRY_CMAKE)
        list(APPEND THIRDPARTY_INCLUDE_DIRS "${MC2_PREFIX_PATH_ENTRY_CMAKE}/include")
    endif()
endforeach()
list(APPEND THIRDPARTY_INCLUDE_DIRS "${MC2_SOURCE_DIR_CMAKE}/3rdparty/include")
# ankerl::unordered_dense (header-only, MIT) resolves as <ankerl/unordered_dense.h>
list(APPEND THIRDPARTY_INCLUDE_DIRS "${MC2_SOURCE_DIR_CMAKE}/3rdparty/unordered_dense/include")
list(APPEND THIRDPARTY_INCLUDE_DIRS "${MC2_SOURCE_DIR_CMAKE}/3rdparty/glm")
# Tracy headers resolve as <tracy/Tracy.hpp>
list(APPEND THIRDPARTY_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/tracy")
# ---------------------------------------------------------------------------
# Track D — Assimp-backed FBX/GLB mech importer (vendored).
#
# Default ON. When OFF, the importer .cpp body is gated out and mech3d.cpp
# falls through to the legacy ASE path unconditionally. Stock install must
# remain playable regardless of this flag.
#
# Vendoring rationale: deterministic builds, no network at configure time,
# matches 3rdparty/tracy precedent. Source lives at 3rdparty/assimp/
# (master branch tarball; pin to a release tag later once MVP stabilises).
#
# Spec: docs/superpowers/specs/2026-04-27-assimp-mech-importer-design.md
# Plan: docs/superpowers/plans/2026-04-27-assimp-mech-importer.md
# Findings (advisor review): docs/superpowers/explorations/2026-05-02-track-d-mvp-adversarial-findings.md
# ---------------------------------------------------------------------------
option(ENABLE_ASSIMP_IMPORTER "Enable FBX/GLB mech import via Assimp (Track D)" ON)
option(ENABLE_CDAG_COOKER "Build the cdag_cooker host tool (requires meshoptimizer; never linked into mc2)" OFF)

if(ENABLE_ASSIMP_IMPORTER)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/assimp/CMakeLists.txt")
        message(FATAL_ERROR
            "ENABLE_ASSIMP_IMPORTER=ON but 3rdparty/assimp/ is empty. "
            "Vendor Assimp source there (master branch from "
            "https://github.com/assimp/assimp), or set -DENABLE_ASSIMP_IMPORTER=OFF.")
    endif()
    # Prune Assimp's build surface to the importers we actually need.
    set(ASSIMP_BUILD_TESTS                    OFF CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_ASSIMP_TOOLS             OFF CACHE BOOL "" FORCE)
    set(ASSIMP_INSTALL                        OFF CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_ALL_EXPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_FBX_IMPORTER             ON  CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_GLTF_IMPORTER            ON  CACHE BOOL "" FORCE)
    set(ASSIMP_WARNINGS_AS_ERRORS             OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS                     OFF CACHE BOOL "" FORCE)
    # Assimp builds its bundled zlib explicitly; the engine uses pinned zlib 1.3.1.
    set(ASSIMP_BUILD_ZLIB ON CACHE BOOL "" FORCE)
    # [ASSIMP-PDB-SLIM-1] Build vendored assimp WITHOUT MSVC debug info. Statically
    # linked assimp (FBX+GLTF+OpenDDL+zlib parsers) contributed ~39 MB to mc2.pdb,
    # yet the importer is runtime-gated OFF by default and assimp is 3rdparty we do
    # not step-debug into. Strip /Zi (debug-info generation) from the RelWithDebInfo
    # compile flags for the assimp subdir ONLY, then restore so mc2/mclib/gameos/etc.
    # keep full symbols. SCOPED — no global CMAKE_MSVC_DEBUG_INFORMATION_FORMAT,
    # /DEBUG, /INCREMENTAL, or /ZI change; assimp's own CMake does not add /Zi in the
    # RelWithDebInfo config (only DEBUG/RELEASE), so /Zi here is purely inherited.
    set(_ASSIMP_SLIM_SAVED_CXX "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
    set(_ASSIMP_SLIM_SAVED_C   "${CMAKE_C_FLAGS_RELWITHDEBINFO}")
    string(REGEX REPLACE "[-/]Z[iI7]" "" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
    string(REGEX REPLACE "[-/]Z[iI7]" "" CMAKE_C_FLAGS_RELWITHDEBINFO   "${CMAKE_C_FLAGS_RELWITHDEBINFO}")
    # EXCLUDE_FROM_ALL: don't build assimp unless mclib actually links it.
    add_subdirectory(3rdparty/assimp out/3rdparty/assimp EXCLUDE_FROM_ALL)
    # Restore full debug-info flags for all subsequent (engine-owned) targets.
    set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "${_ASSIMP_SLIM_SAVED_CXX}")
    set(CMAKE_C_FLAGS_RELWITHDEBINFO   "${_ASSIMP_SLIM_SAVED_C}")
    message(STATUS "ENABLE_ASSIMP_IMPORTER=ON — vendored Assimp at 3rdparty/assimp/ (FBX + GLTF, static, debug-info stripped: ASSIMP-PDB-SLIM-1)")
endif()

# ---------------------------------------------------------------------------
# Out-of-process crash minidumps: vendored sentry-native 0.17.5 (MIT), crashpad backend, NO transport,
# no DSN, so nothing is ever uploaded. Only the crashpad_handler child process and the in-process client
# are used (GameOS/gameos/gos_crashpad.cpp). crashpad_handler(.exe) is built next to mc2 and ships in the
# deploy payload. Source: 3rdparty/sentry-native/ (see its README.mc2).
# ---------------------------------------------------------------------------
set(SENTRY_BACKEND         "crashpad" CACHE STRING "" FORCE)
set(SENTRY_TRANSPORT       "none"     CACHE STRING "" FORCE)
set(SENTRY_BUILD_TESTS     OFF CACHE BOOL "" FORCE)
set(SENTRY_BUILD_EXAMPLES  OFF CACHE BOOL "" FORCE)
set(SENTRY_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(SENTRY_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(SENTRY_ENABLE_INSTALL  OFF CACHE BOOL "" FORCE)
add_subdirectory(3rdparty/sentry-native out/3rdparty/sentry-native)
if(MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    # Windows C headers typedef wchar_t; LLVM 23 diagnoses its use under -Wall.
    target_compile_options(sentry PRIVATE "$<$<COMPILE_LANGUAGE:C>:-Wno-c++-keyword>")
endif()

# Source/execution charset UTF-8 for first-party code only: set after the vendored subdirectories
# above, since assimp passes its own /source-charset (the two switches are mutually exclusive).
if(MSVC)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
endif()

# mimalloc v3.6.1 (MIT, 3rdparty/mimalloc): the engine allocator behind gos_Malloc/gos_Free and the global operator new/delete
# (GameOS/gameos/gameos.cpp). Static, no CRT malloc override: a block from new/gos_Malloc must never reach free(), and malloc'd
# memory must never reach delete/gos_Free. Built as C++ (MI_USE_CXX equivalent) so MSVC needs no C11-atomics switch.
add_library(mimalloc_static STATIC "${CMAKE_SOURCE_DIR}/3rdparty/mimalloc/src/static.c")
set_source_files_properties("${CMAKE_SOURCE_DIR}/3rdparty/mimalloc/src/static.c" PROPERTIES LANGUAGE CXX)
target_include_directories(mimalloc_static PUBLIC "${CMAKE_SOURCE_DIR}/3rdparty/mimalloc/include")
target_include_directories(mimalloc_static PRIVATE "${CMAKE_SOURCE_DIR}/3rdparty/mimalloc/src")
target_compile_definitions(mimalloc_static PUBLIC MI_STATIC_LIB)
if(MSVC)
    target_compile_options(mimalloc_static PRIVATE /W0)
    # mimalloc's decl.h maps mi_likely(x) to "(x) [[likely]]" under MSVC C++20+, which src/prim/os.c then uses inside a ternary
    # (error C2059 'attribute specifier'); C++17 takes its plain (x) branch. Vendored C sources compiled as C++ only.
    set_target_properties(mimalloc_static PROPERTIES CXX_STANDARD 17)
else()
    target_compile_options(mimalloc_static PRIVATE -w)
    target_link_libraries(mimalloc_static PUBLIC pthread)
endif()

# STL hardening: out-of-range operator[] on vector/span/string/array and similar become a fast-fail
# trap instead of silent memory corruption. Optimized config only (the dev tree builds no Debug). Vendored
# subdirectories above are unaffected, and imgui is bracketed out where it is added.
if(MSVC)
    add_compile_definitions("$<$<CONFIG:RelWithDebInfo>:_MSVC_STL_HARDENING=1>")
    # The trap goes through abort(), so onSigAbort (sim_overlap.cpp) writes a crash report; the STL default is a bare __fastfail that no handler sees.
    add_compile_definitions("$<$<CONFIG:RelWithDebInfo>:_MSVC_STL_USE_ABORT_AS_DOOM_FUNCTION>")
endif()

# Sim-math numerical contract (/fp:precise, no FMA contraction) on every first-party TU from here on.
include(cmake/Mc2SimFpContract.cmake)

add_subdirectory("./Gates" "./out/Gates")
add_subdirectory(./mclib/ ./out/mclib)
add_subdirectory("./3rdparty/basisu" "./out/3rdparty/basisu")
add_subdirectory("./3rdparty/zstd" "./out/3rdparty/zstd")   # compressor-only, symbols renamed; linked into the asset viewer and unit tests only
add_subdirectory("./RenderCore" "./out/RenderCore")
add_subdirectory("./RenderWorld" "./out/RenderWorld")
add_subdirectory("./GameAdapters" "./out/GameAdapters")
add_subdirectory("./EditorBridge" "./out/EditorBridge")
add_subdirectory("./mclib/fx_trace" "./out/mclib/fx_trace")
add_library(fx_native STATIC mclib/fx/fx_format.cpp mclib/fx/fx_catalog.cpp
    mclib/fx/fx_curve.cpp mclib/fx/fx_mesh_data.cpp
    mclib/fx/fx_runtime.cpp mclib/fx/fx_emitters.cpp
    mclib/fx/fx_tubes.cpp mclib/fx/fx_geometry.cpp mclib/fx/fx_render.cpp)
target_include_directories(fx_native PUBLIC "${CMAKE_SOURCE_DIR}/mclib")
target_compile_features(fx_native PUBLIC cxx_std_23)
add_subdirectory("./mclib/particles" "./out/mclib/particles")
add_subdirectory(./mclib/mlr ./out/mclib/mlr)
add_subdirectory(./mclib/gosfx ./out/mclib/gosfx)
add_subdirectory(./mclib/stuff ./out/mclib/stuff)
add_subdirectory(./gui ./out/gui)
add_subdirectory("./Platform" "./out/Platform")
add_subdirectory(./GameOS/gameos ./out/GameOS/gameos)
add_subdirectory("./tools/terrain_cook" "./out/tools/terrain_cook")
if(MC2_RNG_TRACE)
    target_compile_definitions(gameos PRIVATE MC2_RNG_TRACE=1)
    target_compile_definitions(mc2_vegetation PRIVATE MC2_RNG_TRACE=1)
endif()
if(MC2_SIM_TRACE)
    target_compile_definitions(mclib PRIVATE MC2_SIM_TRACE=1)
    if(MC2_SIM_TRACE_ABL)
        target_compile_definitions(mclib PRIVATE MC2_SIM_TRACE_ABL=1)
    endif()
endif()
add_subdirectory(./GameOS/src ./out/windows)
if(MSVC)
    get_directory_property(_defs COMPILE_DEFINITIONS)
    list(REMOVE_ITEM _defs "$<$<CONFIG:RelWithDebInfo>:_MSVC_STL_HARDENING=1>")
    set_directory_properties(PROPERTIES COMPILE_DEFINITIONS "${_defs}")
endif()
add_subdirectory("3rdparty/imgui")
if(MSVC)
    add_compile_definitions("$<$<CONFIG:RelWithDebInfo>:_MSVC_STL_HARDENING=1>")
endif()
add_subdirectory("GuiRuntime")
add_subdirectory("tools/toy_scene")
include(cmake/Mc2NarrowingErrors.cmake)  # per-target /we for narrowing codes; after all lib targets exist
# Standalone ImGui UI Editor: configured always, built only on request (`ninja ui_editor`).
add_subdirectory("./ui_editor" "./out/ui_editor" EXCLUDE_FROM_ALL)
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/asset_viewer/CMakeLists.txt")
    add_subdirectory("./tools/asset_viewer" "./out/tools/asset_viewer")
endif()
if(WIN32)
    add_subdirectory("./tools/editor_launcher" "./out/tools/editor_launcher")   # the shipped "Mission Editor.exe"
    add_subdirectory("./tools/mc2_updater" "./out/tools/mc2_updater")           # 1560: the update helper the game starts
endif()
# mc2fx — standalone gosFX .fx blob inspector (opt-in; curated game-free target).
if(ENABLE_MC2FX AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/mc2fx/CMakeLists.txt")
    add_subdirectory("./tools/mc2fx" "./out/tools/mc2fx")
endif()
# mc2fx_preview — GUI curve previewer (SDL3+Vulkan+ImGui; reuses mc2fx_core).
if(ENABLE_MC2FX_PREVIEW AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/mc2fx_preview/CMakeLists.txt")
    add_subdirectory("./tools/mc2fx_preview" "./out/tools/mc2fx_preview")
endif()
# mc2weapon_gui — ImGui weapon editor (SDL3+Vulkan+ImGui; CSV-only, no engine).
option(ENABLE_MC2WEAPON_GUI "Build the Vulkan weapon editor" ON)
if(ENABLE_MC2WEAPON_GUI AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/mc2weapon_gui/CMakeLists.txt")
    add_subdirectory("./tools/mc2weapon_gui" "./out/tools/mc2weapon_gui")
endif()

set(SOURCES
    code/mechcmd2.cpp
    "code/mechcmd2_cmdline.cpp"
    "code/mechcmd2_debugwins.cpp"
    "code/sim_render_hooks_install.cpp"
    "code/mechcmd2_frame.cpp"
    "code/game_editor.cpp"
    # The quoted artillery and weather entries bracket the sources of the multiplayer handshake hash: sim_roots() in
    # cmake/gen_build_fingerprint.py takes every source name between them, comments included.
    "code/artlry.cpp" code/bldng.cpp
    code/carnage.cpp
    code/collsn.cpp
    code/comndr.cpp
    code/contact.cpp
    # code/frame_jobs.cpp moved to mclib (LINK-CONFIG-FIX): mclib/msl.cpp
    # references g_isFrameJobsWorker, so the defining TU must live in mclib to
    # resolve EditRel/data_tools. Listing it here too would double-define it.
    code/gameobj.cpp
    "code/gameobj_fire.cpp"
    "code/gameobj_hit.cpp"
    "code/gameobj_save.cpp"
    "code/gameobj_shots.cpp"
    "code/gameobj_space.cpp"
    code/gate.cpp
    "code/ground_contact_blob.cpp"
    code/group.cpp
    "code/group_goals.cpp"
    "code/group_orders.cpp"
    code/gvehicl.cpp
    "code/gvehicl_control.cpp"
    "code/gvehicl_move.cpp"
    "code/gvehicl_update.cpp"
    "code/gvehicl_weapons.cpp"
    code/light.cpp
    code/mech.cpp
    "code/mech_damage.cpp"
    "code/mech_init.cpp"
    "code/mech_loadout.cpp"
    "code/mech_move.cpp"
    "code/mech_move_net.cpp"
    "code/pilot_drive.cpp"
    "code/pilot_hud_mw4.cpp"
    "code/campaign_hud.cpp"
    "code/mech_type.cpp"
    "code/mech_update.cpp"
    "code/mech_weapons.cpp"
    code/mover.cpp
    "code/mover_attack.cpp"
    "code/mover_chunks.cpp"
    "code/mover_dynamics_init.cpp"
    "code/mover_combat.cpp"
    "code/mover_diag.cpp"
    "code/mover_init.cpp"
    "code/mover_misc.cpp"
    "code/mover_path.cpp"
    code/objmgr.cpp
    "code/objmgr_io.cpp"
    "code/objmgr_mission_objects.cpp"
    "code/objmgr_update.cpp"
    "code/render_view.cpp"
    "code/objmgr_pick.cpp"
    "code/objmgr_misc.cpp"
    code/objtype.cpp
    "code/unitprofile.cpp"
    "code/unitprofile_fit.cpp"
    "code/equipment_registry_engine.cpp"
    "code/package_chassis_registry.cpp"
    "code/mech_bodies.cpp"
    "code/canon_variants.cpp"
    "code/chassis_layout.cpp"
    "code/logisticsvariant_package.cpp"
    "code/ui_profile_registry.cpp"
    "code/action_executor_registry.cpp"
    "code/fire_executor_registry.cpp"
    "code/weapon_presentation_proof.cpp"
    "code/impact_presentation.cpp"
    code/team.cpp
    "code/team_los.cpp"
    "code/los_kernel.cpp"
    code/terrobj.cpp
    "code/terrobj_position.cpp"
    code/turret.cpp
    "code/turret_damage.cpp"
    "code/turret_save.cpp"
    "code/turret_type.cpp"
    "code/turret_update.cpp"
    "code/turret_weapons.cpp"
    "code/brain_special_dispatch.cpp"
    "code/brain_special_fsm_scan.cpp"
    "code/brain_special_vars.cpp"
    "code/brain_special_apply.cpp"
    "code/brain_symbol_resolve.cpp"
    "code/techscript_bridge.cpp"
    "code/brain_missionfit_oporbd.cpp"
    "code/brain_execution_policy.cpp"
    "code/brain_tactic_select.cpp"
    "code/fitblockwriter.cpp"
    "code/warrior_brain.cpp"
    "code/techbrain_layer.cpp"
    "code/warrior_combat.cpp"
    "code/save_brain_section.cpp"
    "code/warrior_alarms.cpp"
    "code/warrior_core_orders.cpp"
    "code/warrior_draw.cpp"
    "code/warrior_move.cpp"
    "code/warrior_queue.cpp"
    "code/warrior_state.cpp"
    "code/warrior_target.cpp"
    code/weaponbolt.cpp
    "code/weaponbolt_render.cpp"
    "code/missile_model.cpp"
    "code/weaponbolt_update.cpp"
    code/ablmc2.cpp
    "code/ablmc2_camera.cpp"
    "code/ablmc2_misc.cpp"
    "code/ablmc2_objects.cpp"
    "code/ablmc2_position.cpp"
    "code/ablmc2_queries.cpp"
    "code/ablmc2_roster.cpp"
    "code/ablmc2_repro.cpp"
    "code/ablmc2_state.cpp"
    code/gamecam.cpp
    "code/gamecam_bookmark.cpp"
    code/mission.cpp
    code/mission_end.cpp
    "code/mission_orders.cpp"
    "code/mission_objectives.cpp"
    "code/sim_tick_cost.cpp"
    "code/mission_update_audit.cpp"
    "code/match_keys.cpp"
    "code/mission_movers.cpp"
    "code/mission_init.cpp"
    "code/mission_scope_rows.cpp"
    "code/mission_init_load.cpp"
    "code/mission_facts.cpp"
    "code/mission_facts_game.cpp"
    "code/startup_preload.cpp"
    "code/mission_init_parts.cpp"
    "code/mission_parts_archive.cpp"
    code/mission2.cpp
    "code/sim_world_trace.cpp"
    code/objective.cpp
    "code/objective_flags.cpp"
    "code/objective_script_bridge.cpp"
    "code/objective_text.cpp"
    code/saveload.cpp
    "code/saveload_load.cpp"
    code/trigger.cpp "code/weather.cpp"
    gui/aanimobject.cpp
    gui/aedit.cpp
    code/attributemeter.cpp
    code/controlgui.cpp
    "code/controlgui_hudtabs.cpp"
    "code/controlgui_render.cpp"
    "code/controlgui_objectives.cpp"
    "code/controlgui_update.cpp"
    "code/controlgui_vehicle.cpp"
    "code/controlgui_init.cpp"
    "code/controlgui_chat.cpp"
    code/forcegroupbar.cpp
    code/gametacmap.cpp
    code/infowindow.cpp
    code/keyboardref.cpp
    code/mechicon.cpp
    "code/mechicon_package_hud.cpp"
    "code/icon_registry.cpp"
    code/missiongui.cpp
    "code/missiongui_diag.cpp"
    "code/missiongui_update.cpp"
    "code/missiongui_style.cpp"
    "code/missiongui_orders.cpp"
    "code/missiongui_cursor.cpp"
    "code/missiongui_support.cpp"
    "code/missiongui_debugkeys.cpp"
    "code/missiongui_input.cpp"
    "code/missiongui_uicmd.cpp"
    "code/missiongui_uicmd_fixture.cpp"
    "code/missiongui_uicmd_verbs.cpp"
    "code/missiongui_uicmd_probe.cpp"
    "code/missiongui_uicmd_ai.cpp"
    "code/agent_observation.cpp"
    "code/tacticaloverview_state.cpp"
    "code/tacticaloverview.cpp"
    "code/gameplay_pick.cpp"
    code/mpconnectiontype.cpp
    code/mpgamebrowser.cpp
    code/mphostgame.cpp
    code/mploadmap.cpp
    code/mpparameterscreen.cpp
    "code/mpparameterscreen_players.cpp"
    "code/mpparameterscreen_update.cpp"
    code/mpsetuparea.cpp
    code/optionsarea.cpp
    code/optionsscreenwrapper.cpp
    code/pausewindow.cpp
    "code/hudimguipanel.cpp"
    "code/hudtabregistry.cpp"
    "code/hud_imgui_font.cpp"
    code/prefs.cpp
    "code/prefs_io.cpp"
    code/simplecamera.cpp
    code/componentlistbox.cpp
    code/loadscreen.cpp
    code/logistics.cpp
    "code/logistics_begin.cpp"
    code/logisticscomponent.cpp
    code/logisticsdata.cpp
    "code/logisticsdata_init.cpp"
    "code/logisticsdata_inventory.cpp"
    "code/logisticsdata_save.cpp"
    "code/logisticsdata_load.cpp"
    "code/logisticsdata_mission_end.cpp"
    "code/career_content.cpp"
    "code/career_catalog.cpp"
    "code/career_trip.cpp"
    "code/logisticsdata_economy.cpp"
    "code/logisticsdata_availability.cpp"
    "code/logisticsdata_modify.cpp"
    "code/logisticsdata_career.cpp"
    code/logisticsdialog.cpp
    "code/gamerulesdialog.cpp"
    code/campaign_options.cpp
    code/career_dialog.cpp
    code/logisticsmech.cpp
    code/logisticsmechdisplay.cpp
    code/logisticsmechicon.cpp
    code/logisticsmissioninfo.cpp
    "code/logisticsmissioninfo_progress.cpp"
    "code/logisticsmissioninfo_query.cpp"
    code/logisticspilot.cpp
    code/logisticspilotlistbox.cpp
    gui/logisticsscreen.cpp
    code/logisticsvariant.cpp
    "code/logisticsvariant_stats.cpp"
    "code/logistics_battle_value.cpp"
    "code/battle_value.cpp"
    "code/battle_value_tiers.cpp"
    code/mainmenu.cpp
    code/coop_page.cpp
    "code/mods_window.cpp"
    code/update_check.cpp
    code/update_window.cpp
    code/mechbayscreen.cpp
    "code/mechbayscreen_update.cpp"
    "code/mechbayscreen_mechs.cpp"
    code/mechlabscreen.cpp
    code/mechlistbox.cpp
    code/mechlopedia.cpp
    code/mechpurchasescreen.cpp
    code/campaign_shell.cpp
    code/campaign_extra.cpp
    code/missionbegin.cpp
    code/missionbriefingscreen.cpp
    "code/autosave.cpp"
    code/missionresults.cpp
    code/missionselectionscreen.cpp
    code/mpprefs.cpp
    code/pilotreadyscreen.cpp
    code/pilotreviewarea.cpp
    code/salvagemecharea.cpp
    code/simplecomponentlistbox.cpp
    code/gamesound.cpp
    code/radio.cpp
    code/movemgr.cpp
    code/chatwindow.cpp
    code/mpstats.cpp
    code/mc2movie.cpp
    "Platform/mc2video.cpp"
)
if(MC2_MULTIPLAYER)
    list(APPEND SOURCES "code/multplyr.cpp" "code/multplyr_send.cpp" "code/multplyr_handle.cpp")
else()
    list(APPEND SOURCES "code/multplyr_null.cpp")
endif()
# Editor panels: a new panel is a new file here (game_editor_internal.h).
file(GLOB _editor_panel_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/code/editor_panels/*.cpp")
list(APPEND SOURCES ${_editor_panel_sources})
include_directories(
    ${COMMON_INCLUDE_DIRS}
    ./mclib
    ./gui
    ./code
    ./netlib
)
include_directories(${THIRDPARTY_INCLUDE_DIRS})
if(APPLE)
	set(ADDITIONAL_LIBS ${CMAKE_DL_LIBS})
elseif(NOT WIN32)
	# atomic: clang/libc++ lowers 16-byte std::atomic (vk_upscalers.cpp, camera_matrix.cpp) to __atomic_*_16 calls.
	set(ADDITIONAL_LIBS dl atomic)
	message(STATUS "non-Windows build")
else ()
	# winmm provides timeGetTime; GetTickCount would drop it.
	set(ADDITIONAL_LIBS winmm ws2_32 dbghelp psapi user32 shell32 ole32 windowscodecs uuid)
endif ()
# Deploy fingerprint: embed git identity (sha/dirty/branch/build-time/worktree)
# in the exe. Regenerated on every BUILD (not just configure) by the custom
# target below; the script writes only-if-changed so no-op rebuilds stay no-op.
# Only mc2_build_identity compiles the changing values. Engine sources include
# stable declarations; deploy tooling still reads the metadata header.
set(MC2_BUILD_FINGERPRINT_H "${CMAKE_BINARY_DIR}/generated/build_fingerprint.h")
set(MC2_BUILD_FINGERPRINT_CPP "${CMAKE_BINARY_DIR}/generated/build_fingerprint.cpp")
set(_fingerprint "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/cmake/gen_build_fingerprint.py"
    --out "${MC2_BUILD_FINGERPRINT_H}" --cpp-out "${MC2_BUILD_FINGERPRINT_CPP}" --src "${CMAKE_SOURCE_DIR}")
execute_process(COMMAND ${_fingerprint} COMMAND_ERROR_IS_FATAL ANY)
add_custom_target(build_fingerprint
    COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_SOURCE_DIR}/cmake/CheckSimulationRules.cmake"
    COMMAND ${_fingerprint}
    BYPRODUCTS "${MC2_BUILD_FINGERPRINT_H}" "${MC2_BUILD_FINGERPRINT_CPP}" "${CMAKE_BINARY_DIR}/generated/sim_code_identity.h"
    COMMENT "Refreshing build fingerprint (one translation unit)"
    VERBATIM)

add_library(mc2_build_identity STATIC "${MC2_BUILD_FINGERPRINT_CPP}")
target_include_directories(mc2_build_identity PRIVATE "${CMAKE_SOURCE_DIR}/GameOS/include")
add_dependencies(mc2_build_identity build_fingerprint)


add_executable(mc2 WIN32 ${SOURCES} ${MAIN_SRC}
    "${CMAKE_SOURCE_DIR}/Platform/$<IF:$<PLATFORM_ID:Windows>,win32,posix>/VideoDelayLoad.cpp")
mc2_add_win32_resources(mc2 "MechCommander 2 Vulkan Remaster" "mc2.exe")
mc2_slim_pdb(mc2 mc2)
mc2_link_priority(mc2)
if(MC2_LIVE_PATCH)
    mc2_live_patch_image(mc2)
endif()

# mc2_sim: the sim translation units (the scripts/sim_include_scope.json set minus mclib/cmponent.cpp, which stays in mclib) as their own
# static library, so the sim kernel has a link-level boundary. Same definitions and include directories as mc2 (they are directory-wide);
# no behaviour change. docs/sim/sim-link-edges.md lists the GameOS/render symbols these TUs still need.
add_library(mc2_sim STATIC
    code/ablmc2_orders.cpp
    code/mission_update.cpp
    code/sim_identity.cpp
    code/sim_rng.cpp
    code/tactical_order_queue.cpp
    code/tacordr.cpp
    code/warrior.cpp
    code/warrior_orders.cpp)
if(MC2_SIM_TRACE)
    target_compile_definitions(mc2_sim PRIVATE MC2_SIM_TRACE=1)
endif()
mc2_enable_pch(mc2_sim)
# Header-only usage requirements (Gates/ include dir) of the one non-mclib library the sim headers reach; mc2_sim links nothing else.
target_link_libraries(mc2_sim PUBLIC mc2_gate)
# Slice 3: the platform infrastructure the sim calls (overlap worker, logging, diagnostic trace, crash-bundle ring, Tracy) is the small
# mc2_core_diag library (GameOS/gameos/CMakeLists.txt), not libgameos.
target_link_libraries(mc2_sim PUBLIC mc2_core_diag)
target_link_libraries(mc2 mc2_sim mc2_mission_test)
if(MC2_ALLOC_STATS)
    set_source_files_properties("code/mechcmd2_frame.cpp" "code/artlry.cpp" PROPERTIES COMPILE_DEFINITIONS MC2_ALLOC_STATS=1)
    set_source_files_properties("${CMAKE_SOURCE_DIR}/GameOS/gameos/gameos.cpp" DIRECTORY "${CMAKE_SOURCE_DIR}/GameOS/gameos" PROPERTIES COMPILE_DEFINITIONS MC2_ALLOC_STATS=1)
endif()
if(MC2_SIM_TRACE)
    target_compile_definitions(mc2 PRIVATE MC2_SIM_TRACE=1)
endif()
if(MC2_MULTIPLAYER)
    # Only the one TU that creates the session layer reads the define, so toggling the option recompiles four files, not mc2.
    set_source_files_properties("code/logisticsdata.cpp" PROPERTIES COMPILE_DEFINITIONS MC2_MULTIPLAYER=1)
endif()
mc2_enable_pch(mc2)
# Sources whose code the precompiled header would change are compiled without it (generated by tools/pch_audit.py). mclib and gameos
# are defined in subdirectories, so the property is set with their directory scope; this runs after both exist.
if(MC2_PCH)
    include("${CMAKE_SOURCE_DIR}/cmake/pch/pch_skip.cmake")
    foreach(_pch_target gameos mclib mc2)
        set(_pch_skip_abs "")
        foreach(_f ${MC2_PCH_SKIP_${_pch_target}})
            list(APPEND _pch_skip_abs "${CMAKE_SOURCE_DIR}/${_f}")
        endforeach()
        if(_pch_skip_abs)
            set_property(SOURCE ${_pch_skip_abs} TARGET_DIRECTORY ${_pch_target} PROPERTY SKIP_PRECOMPILE_HEADERS ON)
        endif()
    endforeach()
endif()
add_dependencies(mc2 build_fingerprint)
# A direct mc2 build needs the shaders even though it does not pull the ALL target.
if(TARGET mc2_vulkan_shaders)
    add_dependencies(mc2 mc2_vulkan_shaders)
endif()
# These consumers include Vulkan-dependent class layouts without inheriting
# gameos's public definitions. Keep their layouts consistent across the link.

# Startup and GUI runtime access the engine device and need these headers directly.
target_compile_definitions(gameos_main PRIVATE MC2_VULKAN MC2_RELEASE_VERSION="${PROJECT_VERSION}")
target_compile_definitions(gui_runtime PRIVATE MC2_VULKAN)
target_include_directories(gameos_main PRIVATE
    "${CMAKE_SOURCE_DIR}/3rdparty/volk"
    ${Vulkan_INCLUDE_DIR})
target_include_directories(gui_runtime PRIVATE
    "${CMAKE_SOURCE_DIR}/3rdparty/volk"
    ${Vulkan_INCLUDE_DIR})
foreach(_sdl_target gameos gameos_editor mc2_vegetation mc2_vegetation_editor gameos_main mclib windows gui_runtime)
    target_link_libraries(${_sdl_target} PUBLIC SDL3::SDL3 SDL3_mixer::SDL3_mixer)
endforeach()
target_link_libraries(mc2 mclib fx_trace particles gosfx mlr stuff gui gameos mc2_vegetation gameos_main windows ZLIB::ZLIB ${SDL3_LIBRARIES} SDL3_mixer::SDL3_mixer ${ADDITIONAL_LIBS} renderworld gameadapters editorbridge imgui gui_runtime mc2_gate)

if(MC2_IMGUI)
    target_compile_definitions(mc2 PRIVATE MC2_IMGUI=1)
    target_compile_definitions(gui_runtime PRIVATE MC2_IMGUI=1)
    target_compile_definitions(gameos PRIVATE MC2_IMGUI=1)
    target_compile_definitions(mc2_vegetation PRIVATE MC2_IMGUI=1)
    target_compile_definitions(gameos_main PRIVATE MC2_IMGUI=1)
    # gameosmain.cpp includes imgui_impl_sdl3.h when MC2_IMGUI is set
    target_include_directories(gameos_main PRIVATE
        "${CMAKE_SOURCE_DIR}/3rdparty/imgui"
        "${CMAKE_SOURCE_DIR}/3rdparty/imgui/backends"
        "${CMAKE_SOURCE_DIR}/GuiRuntime"
    )
    # imgui + gui_runtime symbols resolve at mc2 link; no target_link_libraries
    # needed here for a static-lib-only target in a subdirectory.
endif()
target_link_libraries(mc2
    FFmpegLGPL::avformat
    FFmpegLGPL::avcodec
    FFmpegLGPL::avutil
    FFmpegLGPL::swscale
    FFmpegLGPL::swresample)

# Delay-load all five FFmpeg DLLs so mc2.exe launches even when the
# DLLs are missing (the game gracefully skips video playback). The
# delay-load failure hook lives in Platform/win32/VideoDelayLoad.cpp.
if(MSVC)
    target_sources(mc2 PRIVATE res/mc2-utf8.manifest)
    target_link_options(mc2 PRIVATE
        "/DELAYLOAD:${FFmpegLGPL_avcodec_DLL_NAME}"
        "/DELAYLOAD:${FFmpegLGPL_avformat_DLL_NAME}"
        "/DELAYLOAD:${FFmpegLGPL_avutil_DLL_NAME}"
        "/DELAYLOAD:${FFmpegLGPL_swscale_DLL_NAME}"
        "/DELAYLOAD:${FFmpegLGPL_swresample_DLL_NAME}")
    target_link_libraries(mc2 delayimp.lib)
endif()

# FFmpeg runtime DLLs — must sit next to mc2.exe (delay-load pattern
# does not support subdirectories without SetDllDirectory calls).
foreach(_dll ${FFmpegLGPL_RUNTIME_DLLS})
    add_custom_command(TARGET mc2 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_dll}" "$<TARGET_FILE_DIR:mc2>")
endforeach()
install(FILES ${FFmpegLGPL_RUNTIME_DLLS} DESTINATION ".")
# A file the game opens at run time must be installed here AND be on its ship list (cooked files: tools/cooked_outputs.json; DLLs: scripts/release-dlls.txt).
# If it is only in your game folder, it works for you and is missing for every player.
# `cmake --install <build> --component Game --prefix <game folder>` puts a fresh build over an unpacked release.
install(PROGRAMS "$<TARGET_FILE:mc2>" DESTINATION "." COMPONENT Game)
if(WIN32)
    file(STRINGS scripts/release-dlls.txt _game_dlls)
    list(TRANSFORM _game_dlls PREPEND "$<TARGET_FILE_DIR:mc2>/")
    install(FILES ${_game_dlls} DESTINATION "." COMPONENT Game OPTIONAL)   # the ones no target copies here come with the release
endif()
install(PROGRAMS "$<TARGET_FILE_DIR:mc2>/crashpad_handler${CMAKE_EXECUTABLE_SUFFIX}" DESTINATION "." COMPONENT Game)
install(DIRECTORY shaders/ DESTINATION shaders COMPONENT Game PATTERN fixtures EXCLUDE)
install(DIRECTORY "${CMAKE_BINARY_DIR}/shaders/vulkan/" DESTINATION shaders/vulkan COMPONENT Game FILES_MATCHING PATTERN "*.spv")
install(DIRECTORY data/defs DESTINATION data COMPONENT Game)
# tree-wide, not the raw .png and .tga (the ones the game reads loose are listed below): the release has them packed, and loose copies would win over the packed ones
install(DIRECTORY data/art DESTINATION data COMPONENT Game FILES_MATCHING PATTERN "*.ktx2" PATTERN "*.fit" PATTERN "*.json" PATTERN "mcl_menu_planet_anim_*.ktx2" EXCLUDE)
# the tracked runtime data the game reads at start (the same set scripts/deploy_payload.py puts in a development install)
install(DIRECTORY data/campaign data/biomes data/vegetation data/missions DESTINATION data COMPONENT Game)
install(FILES data/career/mech_quirks.fit DESTINATION data/career COMPONENT Game)
install(DIRECTORY data/fonts/ui DESTINATION data/fonts COMPONENT Game)
install(FILES data/terrain_materials.json data/visual_tuning.json DESTINATION data COMPONENT Game)
install(FILES data/textures/moon_detail_normal.ktx2 DESTINATION data/textures COMPONENT Game)
install(FILES data/tgl/spotlight.ini data/tgl/marblecliff.ini data/tgl/MarbleCliffGLB.glb DESTINATION data/tgl COMPONENT Game)
# loose pictures the game reads: the logistics overrides, the pilot portraits, the widget chrome (data/art/ui) and the menu art
install(DIRECTORY data/art/ui data/art/mechicons data/art/missionmaps data/art/pilots DESTINATION data/art COMPONENT Game
        FILES_MATCHING PATTERN "*.png" PATTERN "*.json")
install(DIRECTORY data/art/gui DESTINATION data/art COMPONENT Game FILES_MATCHING PATTERN "mcl_cm_*" PATTERN "mcl_mn_4.*")
file(GLOB _game_loose_art "${CMAKE_CURRENT_SOURCE_DIR}/data/art/mc2_component_*.tga" "${CMAKE_CURRENT_SOURCE_DIR}/data/art/mcl_menu_*.tga"
     "${CMAKE_CURRENT_SOURCE_DIR}/data/art/asset_sizes.csv")
install(FILES ${_game_loose_art} DESTINATION data/art COMPONENT Game)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(PROGRAMS scripts/run-mc2-linux.sh DESTINATION "." RENAME run-mc2 COMPONENT LinuxBeta)
    install(FILES release/notices/EULA.txt LICENSE release/notices/LICENSES.md release/notices/microsoft-files.txt release/notices/THIRD_PARTY_NOTICES.md release/notices/THIRD_PARTY_NOTICES.txt DESTINATION "." COMPONENT LinuxBeta)
    install(DIRECTORY release/licenses DESTINATION "." COMPONENT LinuxBeta)
endif()

# crashpad_handler(.exe) is the out-of-process minidump writer; it must sit next to mc2(.exe).
add_dependencies(mc2 crashpad_handler)
add_custom_command(TARGET mc2 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:crashpad_handler>" "$<TARGET_FILE_DIR:mc2>")

# Other runtime DLLs (SDL3/ZLIB/mc2res). Same rationale as the
# editor target — without these mc2.exe fails at launch with a
# missing-DLL error after a clean build. Root floor is CMake 3.10, so
# TARGET_RUNTIME_DLLS (3.21+) is unavailable; we use TARGET_FILE for
# imported targets whose IMPORTED_LOCATION is the .dll (SDL3/SDL3_mixer/
# mc2res) and explicit filenames for ZLIB (their IMPORTED_LOCATION
# points at the .lib import library). vcpkg colocates all DLLs next to
# SDL3.dll, so anchor on $<TARGET_FILE_DIR:SDL3::SDL3>.
set(_mc2_runtime_dll_targets "")
if(WIN32)
    set(_mc2_runtime_dll_targets
        SDL3::SDL3
        SDL3_mixer::SDL3_mixer
        mc2res_64
    )
    foreach(_t IN LISTS _mc2_runtime_dll_targets)
        add_custom_command(TARGET mc2 POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:${_t}>" "$<TARGET_FILE_DIR:mc2>"
            VERBATIM
        )
    endforeach()

endif()

# ASan runtime DLL must sit next to mc2.exe. Without it the exe fails to
# launch with status 0xC0000139 (entry point not found). The DLL ships with
# the MSVC toolset, so we resolve it relative to the selected compiler
# rather than hardcoding a path.
#
# Resolution strategy:
#   1. Arch suffix from CMAKE_SIZEOF_VOID_P (x86_64 / i386). No ARM support
#      — this project is x64-only per the top-level 64-bit check.
#   2. Primary location: same directory as cl.exe (Hostx64/x64 for a 64-bit
#      VS generator). This is where current MSVC puts the ASan runtime.
#   3. Fallback: walk up to the VCToolsInstallDir and try the Redist tree,
#      which is where older installers stage the runtime.
#   4. FATAL_ERROR with the attempted paths if neither exists.
if(MC2_ASAN)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(_asan_arch "x86_64")
    elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
        set(_asan_arch "i386")
    else()
        message(FATAL_ERROR "MC2_ASAN: unsupported pointer size ${CMAKE_SIZEOF_VOID_P}")
    endif()
    set(_asan_dll_name "clang_rt.asan_dynamic-${_asan_arch}.dll")

    get_filename_component(_msvc_bindir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    set(_asan_candidates
        "${_msvc_bindir}/${_asan_dll_name}"
    )
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" /clang:-print-resource-dir
                        OUTPUT_VARIABLE _clang_resource_dir OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
        list(PREPEND _asan_candidates "${_clang_resource_dir}/lib/windows/${_asan_dll_name}")
    endif()
    # Walk up from .../Tools/MSVC/<ver>/bin/Hostx64/x64 to the MSVC install
    # root and probe the Redist subtree used by older toolsets.
    get_filename_component(_msvc_tools_ver_dir "${_msvc_bindir}/../../.."   ABSOLUTE)
    if(EXISTS "${_msvc_tools_ver_dir}/bin/Hostx64/x64/${_asan_dll_name}")
        list(APPEND _asan_candidates
             "${_msvc_tools_ver_dir}/bin/Hostx64/x64/${_asan_dll_name}")
    endif()

    set(_asan_dll "")
    foreach(_c ${_asan_candidates})
        if(EXISTS "${_c}")
            set(_asan_dll "${_c}")
            break()
        endif()
    endforeach()
    if(NOT _asan_dll)
        string(REPLACE ";" "\n  " _asan_tried "${_asan_candidates}")
        message(FATAL_ERROR
            "MC2_ASAN=ON but ${_asan_dll_name} not found. Tried:\n  ${_asan_tried}")
    endif()
    message(STATUS "MC2_ASAN: copying ${_asan_dll} to output dir at POST_BUILD")
    add_custom_command(TARGET mc2 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_asan_dll}" "$<TARGET_FILE_DIR:mc2>")
endif()

add_subdirectory("./res" "./out/res")
# The shipped string table (res/libmain.cpp includes res/res_conv/strings.res.cpp) holds Windows-1252
# bytes inside string literals; reading it as UTF-8 would corrupt them, so mc2res_64 keeps the ANSI source charset.
if(MSVC AND TARGET mc2res_64)
    get_target_property(_res_opts mc2res_64 COMPILE_OPTIONS)
    list(REMOVE_ITEM _res_opts "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
    set_property(TARGET mc2res_64 PROPERTY COMPILE_OPTIONS "${_res_opts}")
endif()
add_subdirectory("./data_tools" "./out/data_tools")
add_subdirectory("./text_tool" "./out/text_tool")
# TEMP (merge-methuselas throwaway): @Methuselas's Viewer/CMakeLists.txt lists
# ImGui-conversion sources (ViewerHostGlobals/Imgui/GuiFit/FontCatalog/
# TextureLoader.cpp) that are NOT committed to methuselas/main -- one missing
# source fails the whole CMake generate step. Disabled so ui_editor + mc2 can
# build. Re-enable once those sources land. Not a real fix; do not upstream.
# add_subdirectory("./Viewer" "./out/Viewer")

# MC2 Mission Editor (MFC/Windows-only). editor/CMakeLists.txt guards
# itself with if(NOT MSVC) return() so this is safe on all platforms.
# Scoped import from PR #36: editor tree + gameos_editor only; PR's
# terrain-shader/.fit/resource rework deliberately NOT merged.
# MC2_EDITOR gate: editor is ImGui-coupled and forces MC2_IMGUI=ON. Skipping it
# lets mc2 build MC2_IMGUI=OFF (Vulkan parity island). Default ON = no change.
if(MC2_EDITOR OR (APPLE AND MC2_IMGUI))
    add_subdirectory("./editor" "./out/editor")
    target_link_libraries(mc2 editor_document)
endif()
if(MC2_EDITOR)
    # gameos_editor recompiles every gameos source with a different define set (MC2_IMGUI/MC2_RNG_TRACE are
    # only set on gameos), so the objects cannot be shared. Build the editor on request instead of doubling
    # the default build; `ninja EditRel` still builds it. MC2_EDITOR_IN_ALL=ON restores the old default.
    # A host without MFC (tools/gate_hosts.json: the merge laptop has no afxwin.h) never builds the editor by default,
    # whatever MC2_EDITOR_IN_ALL says (W147 laptop gate runs 1-2); the PC compile is the editor proof.
    include(cmake/GateHosts.cmake)
    mc2_read_gate_host_caps()
    if(TARGET EditRel AND (NOT MC2_EDITOR_IN_ALL OR NOT MC2_HOST_MFC))
        set_target_properties(EditRel gameos_editor mc2_vegetation_editor PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif()
endif()

# A class object (std::string, EString) passed through "..." compiles and prints garbage; C4840 is the diagnostic, kept an error so that a printf-style
# call fed a string object fails the build (step 4 batch B1, .claude/cleanup/cxx23-step4-b1-notes.md hazard H10). Applied to the first-party targets that
# hold printf-style logging callers (the foreach below); the other first-party targets are not covered yet.
if(MSVC)
    foreach(_t mc2 mclib gui EditRel gameos gameos_editor mc2_vegetation mc2_vegetation_editor gameos_main)
        if(TARGET ${_t})
            target_compile_options(${_t} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/we4840>")
        endif()
    endforeach()
endif()

# -----------------------------------------------------------------------
# Shader contract reflection CI (Tier 1.2)
# Depends on Vulkan SDK tools: glslangValidator, spirv-cross.
# Run: cmake --build build64 --target shader_reflect
# -----------------------------------------------------------------------
if(Python3_FOUND)
    add_custom_target(shader_reflect
        COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_SOURCE_DIR}/tools/shader_reflect/reflect.py
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMENT "Shader contract reflection CI (Tier 1.2)"
        VERBATIM
    )
    if(TARGET shader_validate)
        add_dependencies(shader_reflect shader_validate)
    endif()
endif()

# ---------------------------------------------------------------------------
# shader_schema: C++/GLSL ABI validation gate (SHADER-SCHEMA-1)
#
# Validates SSBO struct layout contracts against shader_reflect golden JSON.
# Checks struct sizes and field offsets for high-risk C++/GLSL interfaces.
# Requires shader_reflect goldens to exist (run shader_reflect --update first).
#
# Run manually: cmake --build build64 --target shader_schema
# ---------------------------------------------------------------------------
if(Python3_FOUND)
    add_custom_target(shader_schema
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_shader_interface.py --families schema
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMENT "Shader ABI validation — C++/GLSL layout contract gate"
        VERBATIM
    )
endif()

# ---------------------------------------------------------------------------
# MC2_BUILD_TESTS: unit/integration test targets (model_override_tests, etc.)
# ---------------------------------------------------------------------------
option(MC2_BUILD_TESTS "Build unit/integration test targets" ON)
if(MC2_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests/model_override)
  add_subdirectory(tests/static_natural_skip)
endif()

if(ENABLE_ASSIMP_IMPORTER)
  add_subdirectory(tools/canopy_cook out/tools/canopy_cook)
endif()

add_subdirectory(3rdparty/enet out/3rdparty/enet EXCLUDE_FROM_ALL)
set(PLUM_NO_EXAMPLE ON CACHE BOOL "" FORCE)
set(PLUM_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
add_subdirectory(3rdparty/libplum out/3rdparty/libplum EXCLUDE_FROM_ALL)
# Keep vendor diagnostics independent of engine warning policy, including
# upstream -Werror settings that newer LLVM versions can make fail.
function(mc2_vendor_warnings directory)
    get_property(_targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_target IN LISTS _targets)
        get_target_property(_source "${_target}" SOURCE_DIR)
        get_target_property(_type "${_target}" TYPE)
        if(_source MATCHES "^${CMAKE_SOURCE_DIR}/3rdparty/" AND _type STREQUAL "INTERFACE_LIBRARY")
            get_target_property(_options "${_target}" INTERFACE_COMPILE_OPTIONS)
            if(_options)
                list(FILTER _options EXCLUDE REGEX "(/WX|-Werror)")
                set_property(TARGET "${_target}" PROPERTY INTERFACE_COMPILE_OPTIONS "${_options}")
            endif()
            set_property(TARGET "${_target}" PROPERTY SYSTEM TRUE)
        endif()
        if((_source MATCHES "^${CMAKE_SOURCE_DIR}/3rdparty/" OR _target MATCHES "^(mimalloc_static|mc2_meshopt)$")
           AND NOT _type MATCHES "^(UTILITY|INTERFACE_LIBRARY)$")
            set_target_properties("${_target}" PROPERTIES SYSTEM TRUE COMPILE_WARNING_AS_ERROR OFF)
            get_target_property(_includes "${_target}" INCLUDE_DIRECTORIES)
            if(_includes)
                target_include_directories("${_target}" SYSTEM PRIVATE ${_includes})
            endif()
            target_compile_options("${_target}" PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error>")
        endif()
    endforeach()
    get_property(_children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
    foreach(_child IN LISTS _children)
        mc2_vendor_warnings("${_child}")
    endforeach()
endfunction()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    mc2_vendor_warnings("${CMAKE_SOURCE_DIR}")
endif()
target_link_libraries(mc2 enet plum-static)
target_sources(mc2 PRIVATE code/net/session.cpp code/net/nat.cpp code/net/lockstep.cpp code/net/offline_peer.cpp code/net/runtime.cpp code/net/lobby_client.cpp code/net/internet_match.cpp
    code/net/turn_crypto.cpp code/net/turn.cpp code/net/relay_path.cpp)
# 1776: the relay client's MD5 / HMAC-SHA1 / random numbers come from the platform (CNG, CommonCrypto in libSystem, libcrypto of OpenSSL, already a dependency of libcurl-openssl). GLOBAL: tools/toy_scene links what mc2 links.
if(WIN32)
    target_link_libraries(mc2 bcrypt)
elseif(NOT APPLE)
    find_package(OpenSSL REQUIRED COMPONENTS Crypto GLOBAL)
    target_link_libraries(mc2 OpenSSL::Crypto)
endif()
if(WIN32)
    # The list service client is libcurl everywhere (CURLOPT_IPRESOLVE_V4); on Windows a static build of 3rdparty/curl with Schannel.
    include(${CMAKE_SOURCE_DIR}/3rdparty/curl/mc2_curl.cmake)
    target_link_libraries(mc2 CURL::libcurl)
else()
    find_package(CURL REQUIRED)
    target_link_libraries(mc2 CURL::libcurl)
endif()
if(WIN32)
    target_sources(mc2 PRIVATE Platform/win32/Network.cpp)
else()
    target_sources(mc2 PRIVATE Platform/posix/Network.cpp)
endif()
set_source_files_properties(code/net/session.cpp code/net/nat.cpp code/net/lockstep.cpp code/net/offline_peer.cpp code/net/runtime.cpp code/net/lobby_client.cpp code/net/internet_match.cpp code/net/turn_crypto.cpp code/net/turn.cpp code/net/relay_path.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
# 1559: the update notice uses the same libcurl and compares the release tag with this version.
set_source_files_properties(code/update_check.cpp code/update_window.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
set_source_files_properties(code/update_window.cpp code/mission_init.cpp PROPERTIES COMPILE_DEFINITIONS "MC2_RELEASE_VERSION=\"${PROJECT_VERSION}\"")

target_sources(mc2 PRIVATE code/command_replay.cpp
    code/combat_sim_hash.cpp code/save_sections.cpp code/mission_systems.cpp code/sim_identity_detail.cpp)

# The scripted-movement fixture substitutes its own mission test object.
add_library(mc2_mission_test STATIC code/mission_update_test.cpp)
target_compile_definitions(mc2_mission_test PRIVATE $<TARGET_PROPERTY:mc2,COMPILE_DEFINITIONS>)
target_include_directories(mc2_mission_test PRIVATE $<TARGET_PROPERTY:mc2,INCLUDE_DIRECTORIES>)
if(MC2_BUILD_TESTS)
    add_executable(mc2_scripted_moves WIN32 EXCLUDE_FROM_ALL
        $<TARGET_OBJECTS:mc2> code/mission_update_test.cpp)
    target_compile_definitions(mc2_scripted_moves PRIVATE
        $<TARGET_PROPERTY:mc2,COMPILE_DEFINITIONS> MC2_SCRIPTED_MOVES_FIXTURE)
    target_include_directories(mc2_scripted_moves PRIVATE $<TARGET_PROPERTY:mc2,INCLUDE_DIRECTORIES>)
    target_link_libraries(mc2_scripted_moves PRIVATE $<TARGET_PROPERTY:mc2,LINK_LIBRARIES>)
    target_link_options(mc2_scripted_moves PRIVATE $<TARGET_PROPERTY:mc2,LINK_OPTIONS>)
endif()
# The sim API must not inherit wall-clock access from the engine PCH.
set_source_files_properties(
    "code/sim_rng.cpp"
    "code/tactical_order_queue.cpp"
    PROPERTIES SKIP_PRECOMPILE_HEADERS ON
)

# Offline mod table sweep: reuse the cached engine objects, with a console entry
# point. No GameOS startup, renderer, mission, or game executable behavior change.
add_executable(mc2_mod_load EXCLUDE_FROM_ALL
    $<TARGET_OBJECTS:mc2> tools/mod_load.cpp)
target_compile_definitions(mc2_mod_load PRIVATE $<TARGET_PROPERTY:mc2,COMPILE_DEFINITIONS>)
target_include_directories(mc2_mod_load PRIVATE $<TARGET_PROPERTY:mc2,INCLUDE_DIRECTORIES>)
target_link_libraries(mc2_mod_load PRIVATE $<TARGET_PROPERTY:mc2,LINK_LIBRARIES>)
target_link_options(mc2_mod_load PRIVATE $<TARGET_PROPERTY:mc2,LINK_OPTIONS>)
add_dependencies(mc2_mod_load build_fingerprint)

# Broken-file feeder (I10): damaged copies of good game files go through our file readers; an input that crashes or hangs one
# is kept. Same linkage as mc2_mod_load. Never in "all", never in a package.
add_executable(mc2_feed_broken EXCLUDE_FROM_ALL
    $<TARGET_OBJECTS:mc2> tools/feed_broken.cpp)
target_compile_definitions(mc2_feed_broken PRIVATE $<TARGET_PROPERTY:mc2,COMPILE_DEFINITIONS>)
target_include_directories(mc2_feed_broken PRIVATE $<TARGET_PROPERTY:mc2,INCLUDE_DIRECTORIES>)
target_link_libraries(mc2_feed_broken PRIVATE $<TARGET_PROPERTY:mc2,LINK_LIBRARIES>)
target_link_options(mc2_feed_broken PRIVATE $<TARGET_PROPERTY:mc2,LINK_OPTIONS>)
add_dependencies(mc2_feed_broken build_fingerprint)

# Separate engine linkage avoids the standalone tests' initializer/actor stubs.
if(MC2_BUILD_TESTS)
    # The seam links the object files of the mc2 target (same sources, same flags, same definitions) instead of compiling every
    # mc2 source a second time: building it after mc2 costs the test TUs plus one link. A source that mc2 stops compiling still
    # leaves the seam, because the seam IS mc2's object set.
    add_executable(mc2_authored_order_seam EXCLUDE_FROM_ALL
        $<TARGET_OBJECTS:mc2> tests/unit/test_authored_order_seam.cpp
        tests/unit/test_authored_movement_fixture.cpp tests/unit/test_globalmap_init_refusal.cpp
        tests/unit/test_combat_retirement_seam.cpp tests/unit/test_movepath_save_padding.cpp
        tests/unit/test_brain_save_policy_seam.cpp
        tests/unit/test_warrior_pilot_codec.cpp
        tests/unit/test_mission_input_guard.cpp
        tests/unit/test_match_local_switches.cpp
        tests/unit/test_object_texture_tier.cpp
        tests/unit/test_objtype_init_failure.cpp
        tests/unit/test_abl_magic_compat.cpp tests/unit/test_mech_loadout_stock.cpp
        tests/unit/test_abl_builtin_stack_balance.cpp tests/unit/test_career_scenarios.cpp
        tests/unit/test_techscript_bridge.cpp
        tests/unit/test_coop_roster_seam.cpp)
    target_compile_definitions(mc2_authored_order_seam PRIVATE $<TARGET_PROPERTY:mc2,COMPILE_DEFINITIONS>)
    target_include_directories(mc2_authored_order_seam PRIVATE
        $<TARGET_PROPERTY:mc2,INCLUDE_DIRECTORIES> "${CMAKE_SOURCE_DIR}/tests/unit")
    # MC2_REPO_ROOT comes from this header at runtime, as in the unit tier (tests/unit/CMakeLists.txt).
    if(MSVC)
        target_compile_options(mc2_authored_order_seam PRIVATE /FItest_repo_root.h)
    else()
        target_compile_options(mc2_authored_order_seam PRIVATE SHELL:-include\ test_repo_root.h)
    endif()
    target_link_libraries(mc2_authored_order_seam PRIVATE $<TARGET_PROPERTY:mc2,LINK_LIBRARIES>)
    target_link_options(mc2_authored_order_seam PRIVATE $<TARGET_PROPERTY:mc2,LINK_OPTIONS>)
    add_dependencies(mc2_authored_order_seam build_fingerprint)
    foreach(_dll ${FFmpegLGPL_RUNTIME_DLLS})
        add_custom_command(TARGET mc2_authored_order_seam POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:mc2_authored_order_seam>")
    endforeach()
    foreach(_t IN LISTS _mc2_runtime_dll_targets)
        add_custom_command(TARGET mc2_authored_order_seam POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${_t}>" "$<TARGET_FILE_DIR:mc2_authored_order_seam>")
    endforeach()
endif()

# Linux release: link LLVM's libc++, libc++abi and libunwind into mc2 so the tarball runs on stock Ubuntu 24.04
# (distro libc++ 18 lacks symbols the build uses). Last in the link line so every C++ archive above resolves
# against them; --exclude-libs keeps their symbols out of the dynamic table so Mesa/driver libstdc++ is unaffected.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_FLAGS MATCHES "stdlib=libc[+][+]")
    cmake_policy(SET CMP0079 NEW)   # crashpad_handler is created in the sentry-native subdirectory
    # MC2_TSAN: the sanitizer runtime's malloc/free must stay in the dynamic table so libc's own allocations (strdup, getcwd) go through it;
    # hiding ALL archive symbols leaves libc on glibc malloc and the first free() of such a block aborts the TSan allocator.
    if(MC2_TSAN)
        target_link_options(mc2 PRIVATE -nostdlib++ -Wl,--exclude-libs,libc++.a:libc++abi.a:libunwind.a)
    else()
        target_link_options(mc2 PRIVATE -nostdlib++ -Wl,--exclude-libs,ALL)
    endif()
    target_link_libraries(mc2 -Wl,-Bstatic c++ c++abi unwind -Wl,-Bdynamic)
    if(MC2_TSAN)   # crashpad_handler is instrumented too (root -fsanitize=thread): the same allocator rule applies to it
        target_link_options(crashpad_handler PRIVATE -nostdlib++ -Wl,--exclude-libs,libc++.a:libc++abi.a:libunwind.a)
    else()
        target_link_options(crashpad_handler PRIVATE -nostdlib++ -Wl,--exclude-libs,ALL)
    endif()
    target_link_libraries(crashpad_handler PRIVATE -Wl,-Bstatic c++ c++abi unwind -Wl,-Bdynamic)
endif()
