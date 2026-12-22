# tools/tg_import_dump/CMakeLists.txt
# MECH-IMPORT-TGDUMP-1 — game-free inspector over the REAL engine import path.
#
# Calls ImportGeometryFromFile (the actual mclib importer) on a GLB/FBX and dumps
# the resulting TG_TypeMultiShape as JSON. Catches the engine import->TG bugs the
# Assimp-only mech_import_harness can't see (empty shapes, slot-0 = blip texture,
# merge result, bbox/scale, orientation). NO GL, NO game, NO deploy.
#
# Links the real importer (assimp_importer.cpp) + shared FK (mech_skel_import.cpp)
# + tgl/msl/stuff TUs + the SAME stubs the tgl_loader_standalone_spike proved
# (CRT-backed heaps/files; gos_*/eye/land/mc2::textures::ready() are render-only and
# never hit on the import path). The linker is the proof it stays game-free.
#
# STANDALONE BUILD (own tree; never touches build64/):
#   cmake -S tools/tg_import_dump -B build64-tgdump -G "Visual Studio 17 2022" -A x64
#   cmake --build build64-tgdump --config RelWithDebInfo --target tg_import_dump
#   build64-tgdump/RelWithDebInfo/tg_import_dump.exe <model.glb> [--ground]

cmake_minimum_required(VERSION 3.16)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/Mc2Vcpkg.cmake")   # SDL3 comes from the pinned vcpkg SDK
project(tg_import_dump C CXX)  # C: 3rdparty/basisu compiles zstd/zstddeclib.c

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/Mc2Standalone.cmake")

get_filename_component(MC2_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

# Vendored Assimp shares the pinned engine zlib.
set(ASSIMP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ASSIMP_INSTALL OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ALL_EXPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_FBX_IMPORTER ON CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_GLTF_IMPORTER ON CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ZLIB ON CACHE BOOL "" FORCE)
include(${MC2_ROOT}/cmake/Mc2Zlib.cmake)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(ASSIMP_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
add_subdirectory(${MC2_ROOT}/3rdparty/assimp ${CMAKE_BINARY_DIR}/out/3rdparty/assimp EXCLUDE_FROM_ALL)

add_executable(tg_import_dump
    main.cpp
    stubs.cpp
    tgdump_seams.cpp
    ${MC2_ROOT}/mclib/mc2_audit.cpp                             # leaf audit emitter msl.cpp calls
    # --- real importer + shared FK ---
    ${MC2_ROOT}/mclib/assimp_importer.cpp
    ${MC2_ROOT}/mclib/mech_skel_import.cpp
    ${MC2_ROOT}/mclib/skin_rig.cpp                              # mc2::skin::validateRig (assimp_importer.cpp, PRECOOK-03 S4b)
    ${MC2_ROOT}/mclib/skin_rig_extract.cpp                      # mc2::skin::extractRig
    ${MC2_ROOT}/mclib/rig_plan.cpp                              # mc2::skin::BuildRigPlan + clip eval (assimp_importer.cpp, PRECOOK-03 RigPlan c3c6ca4a66)
    ${MC2_ROOT}/mclib/rig_blob_cache.cpp                        # mc2::skin rig blob cache (assimp_importer.cpp, PRECOOK-03 S5a)
    # --- TG types + geometry loader closure (same as tgl spike) ---
    ${MC2_ROOT}/mclib/msl.cpp
    ${MC2_ROOT}/mclib/msl_load.cpp
    ${MC2_ROOT}/mclib/content_ir.cpp
    ${MC2_ROOT}/GameOS/gameos/cook_cache.cpp
    ${MC2_ROOT}/mclib/msl_shape.cpp
    ${MC2_ROOT}/mclib/msl_transform.cpp
    ${MC2_ROOT}/mclib/msl_anim.cpp
    ${MC2_ROOT}/mclib/tgl.cpp
    ${MC2_ROOT}/mclib/tgl_parse.cpp
    ${MC2_ROOT}/mclib/tgl_types.cpp
    ${MC2_ROOT}/mclib/cident.cpp
    ${MC2_ROOT}/mclib/mathfunc.cpp
    ${MC2_ROOT}/3rdparty/detmath/openlibm.cpp
    ${MC2_ROOT}/GameOS/src/platform_str.cpp
    ${MC2_ROOT}/mclib/file.cpp
    ${MC2_ROOT}/mclib/inifile.cpp
    ${MC2_ROOT}/mclib/inifile_read.cpp
    ${MC2_ROOT}/mclib/vfs.cpp
    ${MC2_ROOT}/mclib/vfs_index.cpp
    ${MC2_ROOT}/mclib/pak_zip.cpp
    ${MC2_ROOT}/mclib/fastfile.cpp
    ${MC2_ROOT}/mclib/ffile.cpp
    ${MC2_ROOT}/mclib/packet.cpp
    ${MC2_ROOT}/GameOS/gameos/utils/mc2log.cpp   # file.cpp / packet.cpp log malformed content through the facade
    ${MC2_ROOT}/mclib/lzdecomp.cpp
    ${MC2_ROOT}/mclib/fst_hash.cpp
    ${MC2_ROOT}/mclib/paths.cpp
    ${MC2_ROOT}/GameOS/gameos/sim_overlap.cpp
    ${MC2_ROOT}/mclib/timing.cpp
    ${MC2_ROOT}/mclib/projectz_trace.cpp
    ${MC2_ROOT}/mclib/object_admission_predicate.cpp
    # --- Stuff library (game-free math + containers) ---
    ${MC2_ROOT}/mclib/stuff/color.cpp
    ${MC2_ROOT}/mclib/stuff/random.cpp
    ${MC2_ROOT}/mclib/stuff/scalar.cpp
    ${MC2_ROOT}/mclib/stuff/vector4d.cpp
    ${MC2_ROOT}/mclib/stuff/mstring.cpp
    ${MC2_ROOT}/mclib/stuff/registeredclass.cpp
    ${MC2_ROOT}/mclib/stuff/filestream.cpp
    ${MC2_ROOT}/mclib/stuff/filestreammanager.cpp
    ${MC2_ROOT}/mclib/stuff/memorystream.cpp
    ${MC2_ROOT}/mclib/stuff/style.cpp
    ${MC2_ROOT}/mclib/stuff/stuff.cpp
)
mc2_link_gate(tg_import_dump)

target_compile_definitions(tg_import_dump PRIVATE LINUX_BUILD ENABLE_ASSIMP_IMPORTER)
if(WIN32)
    target_compile_definitions(tg_import_dump PRIVATE PLATFORM_WINDOWS _CRT_SECURE_NO_WARNINGS)
endif()

target_include_directories(tg_import_dump PRIVATE
    ${MC2_ROOT}/mclib
    ${MC2_ROOT}/mclib/stuff
    ${MC2_ROOT}/GameOS/include
    ${MC2_ROOT}/GameOS/gameos
    ${MC2_ROOT}/3rdparty/include
    ${MC2_ROOT}/3rdparty/tracy
    ${MC2_ROOT}/3rdparty/assimp/include
    ${MC2_ROOT}
)

# assimp::assimp = importer; zlibstatic = the one zlib (FastFile + assimp share it).
if(NOT TARGET basisu_transcoder)
    add_subdirectory("${MC2_ROOT}/3rdparty/basisu" "${CMAKE_BINARY_DIR}/basisu")
endif()
if(NOT TARGET mc2_platform_system)
    add_subdirectory("${MC2_ROOT}/Platform/System" "${CMAKE_CURRENT_BINARY_DIR}/platform-system")
endif()
target_link_libraries(tg_import_dump PRIVATE assimp::assimp zlibstatic basisu_transcoder mc2_platform_system)
target_compile_features(tg_import_dump PRIVATE cxx_std_20)
