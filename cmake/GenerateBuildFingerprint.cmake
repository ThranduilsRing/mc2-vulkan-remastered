# cmake/GenerateBuildFingerprint.cmake
#
# Script mode (cmake -P). Generates build_fingerprint.h with the git identity
# of the source worktree so the exe carries its own deploy fingerprint
# (printed at startup as "[BUILD_FINGERPRINT v1] ..." and asserted by
# scripts/run_smoke.py). Stronger sibling of scripts/check-deploy-coherence.py:
# survives exe copies between deploy dirs.
#
# Inputs (via -D):
#   OUT     — absolute path of the metadata header for deploy tooling
#   CPP_OUT — optional generated implementation; the only TU containing identity values
#   SRC_DIR — source worktree root (git repo / worktree)
#
# Runs on EVERY build (add_custom_target in CMakeLists.txt), but only rewrites
# the header when sha/dirty/branch/src changed — the build-time line is
# excluded from the comparison, so a no-op rebuild does not touch the header
# and does not force recompiles. "built=" therefore reflects the time of the
# last fingerprint-content change, not the last incremental link.

cmake_policy(SET CMP0057 NEW)

if(NOT OUT OR NOT SRC_DIR)
    message(FATAL_ERROR "GenerateBuildFingerprint.cmake requires -DOUT=... -DSRC_DIR=...")
endif()

# Legacy simulation link inputs still span mc2_sim, mc2 and mclib. Select
# their source lists, then follow local headers; renderer implementation is
# deliberately outside this identity.
file(READ "${SRC_DIR}/CMakeLists.txt" _main_cmake)
string(FIND "${_main_cmake}" "\"code/artlry.cpp\"" _start)
string(FIND "${_main_cmake}" "\"code/weather.cpp\"" _end)
math(EXPR _length "${_end} - ${_start} + 18")
string(SUBSTRING "${_main_cmake}" ${_start} ${_length} _legacy_sim)
string(REGEX MATCHALL "code/[A-Za-z0-9_./]+[.]cpp" _sim_inputs "${_legacy_sim}")
list(FILTER _sim_inputs EXCLUDE REGEX "(_draw|_render|_presentation|gamecam|weapon_presentation_proof|impact_presentation|startup_preload)")
file(READ "${SRC_DIR}/scripts/sim_include_scope.json" _scope)
string(REGEX MATCHALL "(code|mclib)/[A-Za-z0-9_./]+[.]cpp" _core_sim "${_scope}")
list(APPEND _sim_inputs ${_core_sim} code/net/runtime.cpp code/net/session.cpp code/tick_commit.cpp)
file(STRINGS "${SRC_DIR}/mclib/CMakeLists.txt" _mclib_sources)
foreach(_line IN LISTS _mclib_sources)
    string(STRIP "${_line}" _source)
    if(_source MATCHES "^(abl[a-z0-9_]*|cmponent|floathelp|mathfunc|msl[a-z0-9_]*|sim_pose|unit_animation_tick|content_ir|appearance_rng|tgl[a-z0-9_]*|csvfile|fastfile|fst_hash|ffile|file|vfs[a-z0-9_]*|inifile[a-z0-9_]*|packet|lzcomp|lzdecomp|xform_conventions|mapdata|terrain[a-z0-9_]*|appear|apprtype|bdactor[a-z0-9_]*|genactor[a-z0-9_]*|gvactor[a-z0-9_]*|mech3d[a-z0-9_]*|move[a-z0-9_]*|model_override_registry|anim_override_registry)[.]cpp$")
        if(NOT _source MATCHES "(_render|_draw|_lightbake|_spotlight|_diag)[.]cpp$")
            list(APPEND _sim_inputs "mclib/${_source}")
        endif()
    endif()
endforeach()
list(APPEND _sim_inputs mclib/assimp_importer.cpp mclib/mech_skel_import.cpp
    RenderCore/axis_convert.h Gates/gate.cpp Gates/gate_parse.cpp
    3rdparty/assimp/CMakeLists.txt 3rdparty/assimp/include/assimp/version.h.in)
file(GLOB_RECURSE _detmath RELATIVE "${SRC_DIR}" "${SRC_DIR}/3rdparty/detmath/*")
list(APPEND _sim_inputs ${_detmath})
set(_pending ${_sim_inputs})
set(_seen "")
set(_gate_names "")
while(_pending)
    list(POP_FRONT _pending _input)
    if(_input IN_LIST _seen OR NOT EXISTS "${SRC_DIR}/${_input}")
        continue()
    endif()
    list(APPEND _seen "${_input}")
    file(READ "${SRC_DIR}/${_input}" _text)
    if(_input MATCHES "^(code|mclib)/")
        string(REGEX MATCHALL "MC2_[A-Z0-9_]+" _names "${_text}")
        list(APPEND _gate_names ${_names})
    endif()
    string(REGEX MATCHALL "#[ \t]*include[ \t]*[\"<][A-Za-z0-9_./-]+[\">]" _includes "${_text}")
    get_filename_component(_dir "${_input}" DIRECTORY)
    foreach(_include IN LISTS _includes)
        string(REGEX REPLACE ".*[\"<]([^\">]+)[\">]" "\\1" _name "${_include}")
        foreach(_base IN ITEMS "${_dir}" . code mclib GameOS/include GameOS/gameos gui netlib 3rdparty/include)
            if(EXISTS "${SRC_DIR}/${_base}/${_name}")
                get_filename_component(_absolute "${SRC_DIR}/${_base}/${_name}" ABSOLUTE)
                file(RELATIVE_PATH _relative "${SRC_DIR}" "${_absolute}")
                if(NOT _relative MATCHES "(^[.][.]|gate_rows_|gate_index[.]gen)")
                    list(APPEND _pending "${_relative}")
                endif()
                break()
            endif()
        endforeach()
    endforeach()
endwhile()
# Only simulation policy belongs in the handshake: mod selection is replaced
# by the match manifest; renderer, diagnostics and per-peer input paths differ.
set(_sim_gates
    MC2_ABL_ARG_GUARD MC2_ABL_RUNTIME_SOFTFAIL MC2_ABL_SKIP_ERRORED_MODULES
    MC2_AIMED_FIRE_FIXTURE MC2_ASSIMP_MECH_IMPORT MC2_BLDG_TYPE_ANIM_STATIC_ELIGIBLE
    MC2_BRAIN_MISSION_SEED MC2_BRAIN_POLICY MC2_BRAIN_RUNTIME_FORCE_MODE MC2_BRAIN_SPECIAL_FIT
    MC2_BRIDGE_MOVER_STATE MC2_CALLED_SHOT_FIX MC2_DETERMINISTIC_RNG MC2_DIRECT_FIRE_STRAIGHT
    MC2_EQUIPMENT_ADD MC2_EQUIPMENT_DEFINITION_SOURCE MC2_FIXTURE_ORDER_LIVENESS
    MC2_FORCE_ALL_VISIBLE MC2_FRAME_JOBS MC2_FRAME_JOBS_BATCH MC2_FRAME_JOBS_WORKERS
    MC2_GLTF_AXIS MC2_GLTF_YAW_DEG MC2_JUMPJETS_ALL
    MC2_MECH_IMPORT_ANIMATE MC2_MECH_IMPORT_FORCE_BONE MC2_MECH_IMPORT_FORCE_CLIP
    MC2_MECH_IMPORT_FORCE_FRAME MC2_MECH_IMPORT_FORCE_POSE MC2_MECH_SKEL_HEIGHT
    MC2_MISSION_SPLIT MC2_MOVER_FIXTURE MC2_PLAY_MISSION_GOTO MC2_PLAY_MISSION_INVULNERABLE
    MC2_PLAY_MISSION_SKIP_CINEMATICS MC2_PROJECTILE_SPEED_MULT MC2_RNG_SEED
    MC2_SIM_OVERLAP MC2_SIM_SPEED MC2_SMOKE_FREEZE_ANIM MC2_SMOKE_MODE
    MC2_SOAK_AUTOWIN MC2_SOAK_AUTOWIN_COUNTDOWN MC2_SOAK_KILL_ENEMY MC2_SOAK_PILOT_PROMOTE
    MC2_SOAK_SALVAGE_TRADEMOVER MC2_SOAK_WIN_AFTER_SEC MC2_TACTIC_WEIGHTS
    MC2_UNIT_DEFINITION_SOURCE MC2_UNIT_PROFILE_DATA)
list(REMOVE_DUPLICATES _gate_names)
list(SORT _gate_names)
file(GLOB _gate_tables "${SRC_DIR}/Gates/gate_rows_*.inc")
set(_gate_rows "")
foreach(_table IN LISTS _gate_tables)
    file(READ "${_table}" _rows)
    string(APPEND _gate_rows "${_rows}\n")
endforeach()
set(_resolved_gate_names "")
set(_sim_manifest "${CMAKE_HOST_SYSTEM_NAME}\n")
foreach(_name IN LISTS _gate_names)
    if(NOT _name IN_LIST _sim_gates)
        continue()
    endif()
    string(REGEX MATCH "[^\n]*\"${_name}\"[^\n]*(\n[ \t]+[.][^\n]*)*" _row "${_gate_rows}")
    if(_row)
        string(APPEND _sim_manifest "${_row}\n")
        string(APPEND _resolved_gate_names "\"${_name}\",")
    endif()
endforeach()
list(SORT _seen)
foreach(_input IN LISTS _seen)
    file(SHA256 "${SRC_DIR}/${_input}" _digest)
    string(APPEND _sim_manifest "${_input}:${_digest}\n")
endforeach()
set(_sim_gates
    MC2_ABL_ARG_GUARD MC2_ABL_RUNTIME_SOFTFAIL MC2_ABL_SKIP_ERRORED_MODULES
    MC2_AIMED_FIRE_FIXTURE MC2_ASSIMP_MECH_IMPORT MC2_BLDG_TYPE_ANIM_STATIC_ELIGIBLE
    MC2_BRAIN_MISSION_SEED MC2_BRAIN_POLICY MC2_BRAIN_RUNTIME_FORCE_MODE MC2_BRAIN_SPECIAL_FIT
    MC2_BRIDGE_MOVER_STATE MC2_CALLED_SHOT_FIX MC2_DETERMINISTIC_RNG MC2_DIRECT_FIRE_STRAIGHT
    MC2_EQUIPMENT_ADD MC2_EQUIPMENT_DEFINITION_SOURCE MC2_FIXTURE_ORDER_LIVENESS
    MC2_FORCE_ALL_VISIBLE MC2_FRAME_JOBS MC2_FRAME_JOBS_BATCH MC2_FRAME_JOBS_WORKERS
    MC2_GLTF_AXIS MC2_GLTF_YAW_DEG MC2_JUMPJETS_ALL
    MC2_MECH_IMPORT_ANIMATE MC2_MECH_IMPORT_FORCE_BONE MC2_MECH_IMPORT_FORCE_CLIP
    MC2_MECH_IMPORT_FORCE_FRAME MC2_MECH_IMPORT_FORCE_POSE MC2_MECH_SKEL_HEIGHT
    MC2_MISSION_SPLIT MC2_MOVER_FIXTURE MC2_PLAY_MISSION_GOTO MC2_PLAY_MISSION_INVULNERABLE
    MC2_PLAY_MISSION_SKIP_CINEMATICS MC2_PROJECTILE_SPEED_MULT MC2_RNG_SEED
    MC2_SIM_OVERLAP MC2_SIM_SPEED MC2_SMOKE_FREEZE_ANIM MC2_SMOKE_MODE
    MC2_SOAK_AUTOWIN MC2_SOAK_AUTOWIN_COUNTDOWN MC2_SOAK_KILL_ENEMY MC2_SOAK_PILOT_PROMOTE
    MC2_SOAK_SALVAGE_TRADEMOVER MC2_SOAK_WIN_AFTER_SEC MC2_TACTIC_WEIGHTS
    MC2_UNIT_DEFINITION_SOURCE MC2_UNIT_PROFILE_DATA)
file(GLOB _gate_tables "${SRC_DIR}/Gates/gate_rows_*.inc")
set(_gate_rows "")
foreach(_table IN LISTS _gate_tables)
    file(READ "${_table}" _rows)
    string(APPEND _gate_rows "${_rows}\n")
endforeach()
set(_resolved_gate_names "")
foreach(_name IN LISTS _sim_gates)
    string(REGEX MATCH "[^\n]*\"${_name}\"[^\n]*(\n[ \t]+[.][^\n]*)*" _row "${_gate_rows}")
    if(_row)
        string(APPEND _sim_manifest "${_row}\n")
        string(APPEND _resolved_gate_names "\"${_name}\",")
    endif()
endforeach()
string(SHA256 _sim_hash "${_sim_manifest}")
get_filename_component(_generated_dir "${OUT}" DIRECTORY)
file(MAKE_DIRECTORY "${_generated_dir}")
set(_sim_header "#pragma once\n#define MC2_SIM_CODE_HASH \"${_sim_hash}\"\n#define MC2_SIM_GATE_NAMES ${_resolved_gate_names}\n")
set(_sim_out "${_generated_dir}/sim_code_identity.h")
if(EXISTS "${_sim_out}")
    file(READ "${_sim_out}" _old_sim_header)
endif()
if(NOT _old_sim_header STREQUAL _sim_header)
    file(WRITE "${_sim_out}" "${_sim_header}")
endif()

# MC2_FINGERPRINT_FREEZE=1 (set by tools/tidy/run_tidy_safe.py while it proves object identity): keep the existing header. A mechanical
# rewrite dirties the tree, which would change the dirty flag and build time compiled into every TU that embeds them and read as a false
# object difference.
if(DEFINED ENV{MC2_FINGERPRINT_FREEZE} AND EXISTS "${OUT}")
    return()
endif()

find_program(MC2_GIT_EXE git)

set(_sha "unknown")
set(_dirty 0)
set(_branch "unknown")

if(MC2_GIT_EXE)
    execute_process(COMMAND "${MC2_GIT_EXE}" -C "${SRC_DIR}" rev-parse HEAD
                    OUTPUT_VARIABLE _sha_full OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET RESULT_VARIABLE _rc_sha)
    if(_rc_sha EQUAL 0 AND _sha_full)
        string(SUBSTRING "${_sha_full}" 0 12 _sha)
    endif()
    # Dirty = uncommitted changes to TRACKED build inputs (untracked ignored).
    # The path list is shared with scripts/smoke_lib/fingerprint.py.
    file(STRINGS "${SRC_DIR}/scripts/build_inputs.txt" _input_lines)
    set(_inputs "")
    foreach(_l IN LISTS _input_lines)
        string(STRIP "${_l}" _l)
        if(NOT _l STREQUAL "" AND NOT _l MATCHES "^#")
            list(APPEND _inputs "${_l}")
        endif()
    endforeach()
    string(REPLACE ";" " " _inputs_str "${_inputs}")
    execute_process(COMMAND "${MC2_GIT_EXE}" -C "${SRC_DIR}" status --porcelain -uno -- ${_inputs}
                    OUTPUT_VARIABLE _status OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET RESULT_VARIABLE _rc_st)
    if(_rc_st EQUAL 0 AND NOT _status STREQUAL "")
        set(_dirty 1)
    endif()
    execute_process(COMMAND "${MC2_GIT_EXE}" -C "${SRC_DIR}" rev-parse --abbrev-ref HEAD
                    OUTPUT_VARIABLE _branch_out OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET RESULT_VARIABLE _rc_br)
    if(_rc_br EQUAL 0 AND _branch_out)
        set(_branch "${_branch_out}")
    endif()
endif()

# Pipeline-definition hash: the content of every file that defines Vulkan pipeline state keys the on-disk pipeline cache (with the SPIR-V set at run time).
set(_pipeline_src "")
file(STRINGS "${SRC_DIR}/cmake/pipeline_definition_sources.txt" _pipeline_lines)
foreach(_l IN LISTS _pipeline_lines)
    string(STRIP "${_l}" _l)
    if(NOT _l STREQUAL "" AND NOT _l MATCHES "^#")
        if(EXISTS "${SRC_DIR}/${_l}")
            file(SHA256 "${SRC_DIR}/${_l}" _h)
        else()
            set(_h "missing")
        endif()
        string(APPEND _pipeline_src "${_l}=${_h};")
    endif()
endforeach()
string(SHA256 _pipeline_src "${_pipeline_src}")

string(TIMESTAMP _built "%Y-%m-%dT%H:%M:%S")

set(_content "// Generated by cmake/GenerateBuildFingerprint.cmake — do not edit.
#ifndef MC2_BUILD_FINGERPRINT_H
#define MC2_BUILD_FINGERPRINT_H
#define MC2_BUILD_GIT_SHA \"${_sha}\"
#define MC2_BUILD_GIT_DIRTY ${_dirty}
#define MC2_BUILD_GIT_BRANCH \"${_branch}\"
#define MC2_BUILD_TIME_ISO \"${_built}\"
#define MC2_BUILD_SRC_WORKTREE \"${SRC_DIR}\"
// One self-describing literal: scripts/exe_fingerprint.py finds MC2FP1|...|FP1END in the exe bytes and splits it on
// '|', so no string-pool neighbour can break the read. gos_crashbundle.cpp prints it, which keeps it linked in.
#define MC2_BUILD_FP_LITERAL \"MC2FP1|${_sha}|${_dirty}|${_branch}|${_built}|${SRC_DIR}|FP1END\"
// dirty is computed over these build inputs only: ${_inputs_str}
#endif
")

# Only-if-changed, ignoring the MC2_BUILD_TIME_ISO and MC2_BUILD_FP_LITERAL lines (both carry the time) on both sides.
set(_write 1)
if(EXISTS "${OUT}")
    file(READ "${OUT}" _old)
    string(REGEX REPLACE "#define MC2_BUILD_TIME_ISO \"[^\"]*\"" "" _old_cmp "${_old}")
    string(REGEX REPLACE "#define MC2_BUILD_TIME_ISO \"[^\"]*\"" "" _new_cmp "${_content}")
    string(REGEX REPLACE "#define MC2_BUILD_FP_LITERAL \"[^\"]*\"" "" _old_cmp "${_old_cmp}")
    string(REGEX REPLACE "#define MC2_BUILD_FP_LITERAL \"[^\"]*\"" "" _new_cmp "${_new_cmp}")
    if(_old_cmp STREQUAL _new_cmp)
        set(_write 0)
    endif()
endif()

# The metadata header remains available to deploy tooling; no engine TU includes it.
# Timestamp-only differences must not invalidate either output on a no-op build.
if(CPP_OUT)
    file(READ "${CMAKE_CURRENT_LIST_DIR}/build_fingerprint.cpp.in" _cpp_template)
    string(CONFIGURE "${_cpp_template}" _cpp_content @ONLY)
    if(EXISTS "${CPP_OUT}")
        file(READ "${CPP_OUT}" _cpp_old)
        string(REGEX REPLACE "[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]T[0-9][0-9]:[0-9][0-9]:[0-9][0-9]" "" _cpp_old_cmp "${_cpp_old}")
        string(REGEX REPLACE "[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]T[0-9][0-9]:[0-9][0-9]:[0-9][0-9]" "" _cpp_new_cmp "${_cpp_content}")
        if(NOT _cpp_old_cmp STREQUAL _cpp_new_cmp)
            set(_write 1)
        endif()
    else()
        set(_write 1)
    endif()
endif()

if(_write)
    file(WRITE "${OUT}" "${_content}")
    if(CPP_OUT)
        file(WRITE "${CPP_OUT}" "${_cpp_content}")
    endif()
    message(STATUS "build_fingerprint.h: sha=${_sha} dirty=${_dirty} branch=${_branch}")
endif()
