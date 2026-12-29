cmake_minimum_required (VERSION 3.10)
project(mclib)

set(SOURCES
    ../3rdparty/detmath/openlibm.cpp
    ../Platform/LegacyTiming.cpp
    ../Platform/win32/LegacyMouse.cpp
    ../code/job_system.cpp
    ../code/jobs_fatal.cpp
    ../code/render_view_store.cpp
    ../code/tick_commit.cpp
    abl_script_events.cpp abldbug.cpp abldbug_print.cpp
    abldecl.cpp ablenv.cpp ablerr.cpp
    ablexec.cpp ablexpr.cpp ablfile.cpp
    ablrtn.cpp ablscan.cpp ablstd.cpp
    ablstmt.cpp ablsymt.cpp ablxexpr.cpp
    ablxstd.cpp ablxstd_stack.cpp ablxstd_std.cpp
    ablxstmt.cpp alloc_probe.cpp anim_override_registry.cpp
    appear.cpp appearance_rng.cpp apprtype.cpp
    bdactor.cpp bdactor_diag.cpp bdactor_lightbake.cpp
    bdactor_render.cpp bdactor_sidecar.cpp bdactor_spotlight.cpp
    bdactor_static.cpp bdactor_terrain.cpp bdactor_tree.cpp
    bdactor_tree_static.cpp bdactor_type.cpp bdactor_update.cpp
    burnin_jpeg_decode.cpp cache_replace.cpp camera.cpp
    camera_daylight.cpp camera_input.cpp camera_matrix.cpp
    camera_project.cpp camera_update.cpp celement.cpp
    celine.cpp cellip.cpp cevfx_polys.cpp
    cident.cpp cliff_decal_tuning.cpp cmponent.cpp
    color.cpp cone_glow.cpp content_error.cpp
    content_ir.cpp control_map_png_decode.cpp csvfile.cpp
    debugging.cpp effect_resources.cpp err.cpp
    fastfile.cpp ffile.cpp file.cpp
    floathelp.cpp footprints.cpp fst_hash.cpp
    fx_def_registry.cpp gamelog.cpp genactor.cpp
    genactor_frame.cpp gvactor.cpp gvactor_geometry.cpp
    gvactor_render.cpp gvactor_update.cpp inifile.cpp
    inifile_arrays.cpp inifile_read.cpp ktx2_legacy.cpp
    lzcomp.cpp lzdecomp.cpp mapdata.cpp
    mathfunc.cpp mc2_audit.cpp mech3d.cpp
    mech3d_diag.cpp mech3d_geometry.cpp mech3d_init.cpp
    mech3d_render.cpp mech3d_type.cpp mech3d_update.cpp
    model_override_registry.cpp mouse.cpp move.cpp
    move_globalmap_build.cpp move_globalmap_doors.cpp move_globalmap_path.cpp
    move_movemap_escape.cpp move_movemap_goals.cpp move_movemap_path.cpp
    move_recon.cpp msl.cpp msl_anim.cpp
    msl_load.cpp msl_shape.cpp msl_transform.cpp
    object_admission_predicate.cpp packet.cpp paths.cpp
    preview_draw.cpp projectz_overlay.cpp projectz_trace.cpp
    quad.cpp quad_draw.cpp quad_lines.cpp
    quad_setup.cpp quad_water.cpp render_contract.cpp
    render_submission_diag.cpp render_submissions.cpp resource_strings.cpp
    routines.cpp sim_pose.cpp sim_trace.cpp
    soundsys.cpp spotlight_diag.cpp tacmap.cpp
    terrain.cpp terrain_geometry.cpp terrain_init.cpp
    terrain_raycast.cpp terrain_render.cpp terrain_runtime.cpp
    terrain_update.cpp terrtxm.cpp terrtxm2.cpp
    terrtxm2_bake.cpp terrtxm2_load.cpp tex_resolve_table.cpp
    texture_assets.cpp texture_sources.cpp tga_scratch.cpp
    tgainfo.cpp tgl.cpp tgl_load_guard.cpp
    tgl_parse.cpp tgl_types.cpp timing.cpp
    ui_chrome_sheets.cpp unit_animation_tick.cpp userinput.cpp
    utilities.cpp vfs.cpp vfs_index.cpp
    vis_semantics.cpp vk_object_light_gather.cpp vk_object_lights.cpp
    vk_scene_renderer.cpp vk_scene_renderer_overlays.cpp vk_scene_renderer_passes.cpp
    vk_scene_renderer_phases.cpp vk_umbrella_gate.cpp vport.cpp
    weaponfx.cpp xform_conventions.cpp
)
    # LINK-CONFIG-FIX: msl.cpp (this lib) references isFrameJobsWorkerThread()
    # -> g_isFrameJobsWorker, whose only definition lived in code/frame_jobs.cpp
    # (compiled only into mc2.exe). Carrying it in mclib resolves every target
    # that links mclib but builds its own main (EditRel, data_tools). The TU is
    # self-contained (stdlib only). Removed from mc2's own SOURCES to avoid a
    # duplicate definition.
    #
    # MC2-JOBS-CORE-1: code/frame_jobs.cpp was evolved into code/job_system.cpp
    # (keeps the legacy free-function API AND adds the dormant mc2::jobs API) +
    # the always-compiled fatal-check TU code/jobs_fatal.cpp. Both are
    # self-contained (stdlib only). frame_jobs.h remains as a back-compat shim
    # header; the .cpp is gone.

# Track D — Assimp-backed FBX/GLB mech importer.
# Source file always exists; its body is gated on ENABLE_ASSIMP_IMPORTER so
# it compiles to nothing when off.
if(ENABLE_ASSIMP_IMPORTER)
    list(APPEND SOURCES assimp_importer.cpp)
    # Shared skeleton/FK math (BT2018-SKEL-ENGINE-1). Same TU the standalone
    # mech_import_harness links — one math path for tool and game.
    list(APPEND SOURCES mech_skel_import.cpp)
    # PRECOOK-03 slice 2: plain-data skinned rig schema + extractor (nothing in the game includes it yet).
    list(APPEND SOURCES skin_rig.cpp skin_rig_extract.cpp)
    # PRECOOK-03 slice 3a: SkelPlan tables built from a Rig (nothing in the game builds one yet).
    list(APPEND SOURCES rig_plan.cpp rig_blob_cache.cpp)
endif()

include_directories(${COMMON_INCLUDE_DIRS} "./mclib" "../Editor" "../DirectX8/include" "./" "../code")
include_directories(${THIRDPARTY_INCLUDE_DIRS})
include_directories(${CMAKE_SOURCE_DIR}/3rdparty/include)
# RenderCore/ headers (e.g. RenderPassContract.h) use repo-root-relative includes.
include_directories(${CMAKE_SOURCE_DIR})

# BGR was a DX-era holdover: setPaintScheme ran bgrTorgb on every color
# DWORD, assuming callers passed BGR-encoded values. In this port all
# callers pass RGB-encoded colors (mission file, prefs, MPlayer->colors,
# moverSpec), so the swap actively miscolored mechs (yellow prefs turned
# into cyan paint) and flipped psRed byte-order on every cache-hit
# resetPaintScheme call, causing the Razorback/Bushwacker LOD color bug.
# Removing the define is the correct minimal fix; it affects only
# mech3d.cpp and mclib/gvactor.cpp, both of which have #if defined(BGR)
# blocks around the same bgrTorgb swaps.
#add_definitions(-DBGR)
# OBJECT, not STATIC: every program that links mclib takes its objects directly, so a build writes no 370 MB archive that only copies them.
# A static library must not link mclib (its archive would take all of these objects); it reads mclib's usage requirements instead.
add_library(mclib OBJECT ${SOURCES})
target_sources(mclib PRIVATE pak_zip.cpp pak_zip.h)
target_include_directories(mclib PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(mclib PUBLIC basisu_transcoder ZLIB::ZLIB mc2_platform_system)
target_sources(mclib PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../code/save_archive.cpp)
mc2_enable_pch(mclib)

# Track D — link Assimp + define ENABLE_ASSIMP_IMPORTER for mclib's TUs.
# Without this block, the #ifdef gates in msl.cpp / assimp_importer.cpp /
# mech3d.cpp collapse to empty and the whole import path is silently dead.
if(ENABLE_ASSIMP_IMPORTER)
    target_link_libraries(mclib PRIVATE assimp::assimp)
    target_compile_definitions(mclib PRIVATE ENABLE_ASSIMP_IMPORTER)
    # Assimp's defs.h uses C++17 inline variables. mclib's legacy code is C++14,
    # but compilers accept newer standards as a superset, so this just unlocks
    # the language features Assimp needs without breaking the rest of mclib.
    target_compile_features(mclib PRIVATE cxx_std_17)
endif()



# Typed gate registry (Gates/): any source in this library may call gate::get<>(); a library that does
# not link it breaks every standalone tool that links this one (makefst, pak, aseconv, ...).
if(TARGET mclib)
    target_link_libraries(mclib PUBLIC mc2_gate)
endif()
