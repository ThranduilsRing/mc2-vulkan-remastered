# The grass API (GosVegetation) has exactly these users outside the mc2_vegetation library. A further one would widen the edge list in
# docs/render/vegetation-link-edges.md without anyone deciding to: extend the list below together with that document.
# Every mention of the name counts (a call, a namespace alias, a space before the scope operator, an inline call in a header), in
# every source and header of the production folders. Comments, the library's own files and tests are not users.
# -DVEG_ROOT=<dir> checks another tree (the unit test runs it on fixtures).
cmake_minimum_required(VERSION 3.19)
set(allowed
    GameAdapters/GroundScatter.cpp
    GameAdapters/VegetationAdapter.cpp
    GameAdapters/vegetation_population_cache.h
    GameOS/gameos/vulkan_terrain_island_run.cpp
    GameOS/gameos/vulkan_vfx_island.cpp)
set(library
    GameOS/gameos/gos_vegetation.cpp
    GameOS/gameos/gos_vegetation.h
    GameOS/gameos/vegetation_cutout.h
    GameOS/gameos/vk_vegetation_ground.h
    GameOS/gameos/vk_vegetation_state.cpp
    GameOS/gameos/vk_vegetation_state.h
    GameOS/gameos/vulkan_vfx_island_vegetation.cpp)

if(DEFINED VEG_ROOT)
    set(root "${VEG_ROOT}")
else()
    set(root "${CMAKE_CURRENT_LIST_DIR}/..")
endif()
set(files "")
# Every top-level source folder: a new one is scanned without anyone listing it. Third-party code, generated and data folders are not.
file(GLOB top RELATIVE "${root}" LIST_DIRECTORIES true "${root}/*")
foreach(dir IN LISTS top)
    if(NOT IS_DIRECTORY "${root}/${dir}" OR dir MATCHES "^(3rdparty|tests|docs|build.*|out|cache|data|gameassets|scripts|shaders|plans|\\..*)$")
        continue()
    endif()
    file(GLOB_RECURSE found RELATIVE "${root}" "${root}/${dir}/*.cpp" "${root}/${dir}/*.h" "${root}/${dir}/*.hpp" "${root}/${dir}/*.inl")
    list(APPEND files ${found})
endforeach()

set(callers "")
foreach(file IN LISTS files)
    if(file IN_LIST library OR file MATCHES "(^|/)tests?/")
        continue()
    endif()
    file(READ "${root}/${file}" text)
    string(FIND "${text}" "GosVegetation" at)
    if(at EQUAL -1)
        continue()
    endif()
    # String literals go first, or a "//" inside one (a URL) would cut the rest of the line, code included.
    string(REPLACE "\\\\" "" text "${text}")
    string(REPLACE "\\\"" "" text "${text}")
    string(REPLACE "'\"'" "''" text "${text}")
    string(REGEX REPLACE "\"[^\"\n]*\"" "\"\"" text "${text}")
    string(REGEX REPLACE "/\\*([^*]|\\*+[^*/])*\\*+/" "" text "${text}")
    string(REGEX REPLACE "//[^\n]*" "" text "${text}")
    if(text MATCHES "GosVegetation")
        list(APPEND callers "${file}")
    endif()
endforeach()

set(unexpected ${callers})
list(REMOVE_ITEM unexpected ${allowed})
set(missing ${allowed})
list(REMOVE_ITEM missing ${callers})
if(unexpected OR missing)
    string(REPLACE ";" "\n  " unexpected "${unexpected}")
    string(REPLACE ";" "\n  " missing "${missing}")
    message(FATAL_ERROR "GosVegetation users outside mc2_vegetation differ from cmake/CheckVegetationCallers.cmake.\n"
        "New users:\n  ${unexpected}\nAllowed but no longer using it:\n  ${missing}")
endif()
