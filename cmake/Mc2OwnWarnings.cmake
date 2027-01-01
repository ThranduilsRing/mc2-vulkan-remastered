# A warning stops the build, but only in our own new folders.
#
# WHY: the old code builds at warning level 3 with hundreds of warnings nobody reads, so a new one is never seen.
# Our own folders (no Microsoft file in them) get level 4, and a warning there is an error. The old code keeps its level:
# its headers are read by our folders too, so they are named as "external" and stay at level 3 when read from here.
#
# To bring a folder in: build its target with MC2_OWN_WARNINGS=ON, get it to zero, add its target name to the call at the end.
# Switch off for one build (a new compiler that warns about something new): cmake -DMC2_OWN_WARNINGS=OFF.
# MSVC only for now; the other compilers follow when the build check on GitHub (I11) can prove them.

option(MC2_OWN_WARNINGS "A warning is an error in our own new folders (targets listed in cmake/Mc2OwnWarnings.cmake)" ON)

# Folders whose headers are not ours to clean (old code and bundled libraries), relative to the source root.
set(MC2_OLD_HEADER_ROOTS mclib code gui GameOS/include GameOS/gameos 3rdparty)

function(mc2_own_warnings)
    if(NOT MC2_OWN_WARNINGS OR NOT MSVC OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        return()
    endif()
    foreach(_target IN LISTS ARGN)
        if(NOT TARGET ${_target})
            message(FATAL_ERROR "mc2_own_warnings: no such target '${_target}'")
        endif()
        target_compile_options(${_target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX-;/external:W3>")
        foreach(_root IN LISTS MC2_OLD_HEADER_ROOTS)
            target_compile_options(${_target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/external:I${CMAKE_SOURCE_DIR}/${_root}>")
        endforeach()
    endforeach()
endfunction()

# Clean today (each name added by the order that got it to zero):
mc2_own_warnings(
    renderworld
    gameadapters
    rendercore
    mc2_gate
    gui_runtime
)
