# The grass API (GosVegetation) is named in exactly these files outside the mc2_vegetation library. A further one would widen the edge
# list in docs/render/vegetation-link-edges.md without anyone deciding to: extend the list below together with that document.
# The check is a plain text search of every source and header of the production folders, with no reading of C++: a comment, a
# string, a raw string, a namespace alias or a space before the scope operator all count, so no spelling can slip past it.
# The library's own files and tests are not users. -DVEG_ROOT=<dir> checks another tree (the unit test runs it on fixtures).
cmake_minimum_required(VERSION 3.19)
set(allowed
    GameAdapters/GroundScatter.cpp
    GameAdapters/GroundScatter.h
    GameAdapters/VegetationAdapter.cpp
    GameAdapters/VegetationAdapter.h
    GameAdapters/vegetation_population_cache.h
    Gates/gate_rows_4.inc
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
    set(patterns "")
    foreach(ext cpp cc cxx c mm h hpp hh inl inc ipp)
        list(APPEND patterns "${root}/${dir}/*.${ext}")
    endforeach()
    file(GLOB_RECURSE found RELATIVE "${root}" ${patterns})
    list(APPEND files ${found})
endforeach()

set(users "")
foreach(file IN LISTS files)
    if(file IN_LIST library OR file MATCHES "(^|/)tests?/")
        continue()
    endif()
    file(READ "${root}/${file}" text)
    string(FIND "${text}" "GosVegetation" at)
    if(NOT at EQUAL -1)
        list(APPEND users "${file}")
    endif()
endforeach()

set(unexpected ${users})
list(REMOVE_ITEM unexpected ${allowed})
if(unexpected)
    string(REPLACE ";" "\n  " unexpected "${unexpected}")
    message(FATAL_ERROR "GosVegetation is named outside mc2_vegetation in files that cmake/CheckVegetationCallers.cmake does not allow:\n"
        "  ${unexpected}")
endif()
