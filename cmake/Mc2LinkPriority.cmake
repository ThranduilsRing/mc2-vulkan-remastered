# mc2_link_priority(<target>...): the link or archive step of these targets runs through scripts/link_launcher.py, which lifts it from the idle
# class of a lane build to below normal. Only for the step a whole build waits for: mc2.exe (mclib and gameos are object libraries, no archive step).
# Same command line, same output. Ninja and Makefile generators only (CMake ignores RULE_LAUNCH_LINK elsewhere).
function(mc2_link_priority)
    if(NOT WIN32 OR NOT Python3_EXECUTABLE)
        return()
    endif()
    # A tree configured by a scheduled task names pythonw.exe, which has no output: a link error would be lost.
    string(REGEX REPLACE "pythonw([.]exe)?$" "python\\1" _python "${Python3_EXECUTABLE}")
    if(NOT EXISTS "${_python}")
        return()
    endif()
    set_property(TARGET ${ARGN} PROPERTY RULE_LAUNCH_LINK
        "\"${_python}\" -S -E \"${CMAKE_SOURCE_DIR}/scripts/link_launcher.py\"")
endfunction()
