# The grass API (GosVegetation) has exactly these callers outside the mc2_vegetation library. A fifth would widen the edge list in
# docs/render/vegetation-link-edges.md without anyone deciding to: extend the list below together with that document.
# Comments, the library's own files and tests are not callers.
cmake_minimum_required(VERSION 3.19)
set(allowed
    GameAdapters/GroundScatter.cpp
    GameAdapters/VegetationAdapter.cpp
    GameOS/gameos/vulkan_terrain_island_run.cpp
    GameOS/gameos/vulkan_vfx_island.cpp)
set(library
    GameOS/gameos/gos_vegetation.cpp
    GameOS/gameos/vk_vegetation_state.cpp
    GameOS/gameos/vulkan_vfx_island_vegetation.cpp)

set(root "${CMAKE_CURRENT_LIST_DIR}/..")
set(files "")
foreach(dir code GameAdapters GameOS mclib gui GuiRuntime Platform EditorBridge RenderCore RenderWorld editor)
    file(GLOB_RECURSE found RELATIVE "${root}" "${root}/${dir}/*.cpp")
    list(APPEND files ${found})
endforeach()

set(callers "")
foreach(file IN LISTS files)
    if(file IN_LIST library)
        continue()
    endif()
    file(READ "${root}/${file}" text)
    string(FIND "${text}" "GosVegetation::" at)
    if(at EQUAL -1)
        continue()
    endif()
    string(REGEX REPLACE "/\\*([^*]|\\*+[^*/])*\\*+/" "" text "${text}")
    string(REGEX REPLACE "//[^\n]*" "" text "${text}")
    if(text MATCHES "GosVegetation::")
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
    message(FATAL_ERROR "GosVegetation callers outside mc2_vegetation differ from cmake/CheckVegetationCallers.cmake.\n"
        "New callers:\n  ${unexpected}\nAllowed but no longer calling:\n  ${missing}")
endif()
