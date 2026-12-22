cmake_minimum_required(VERSION 3.10)
project(windows)

add_library(windows
    ${SOURCES}
    platform_winbase.cpp
    platform_winnls.cpp
    platform_winuser.cpp
    platform_stdlib.cpp
    platform_tchar.cpp
    platform_mbstring.cpp
    platform_eh.cpp
    platform_io.cpp
    platform_mmsystem.cpp
    platform_str.cpp
)
target_include_directories(windows PRIVATE "../include")
target_link_libraries(windows PUBLIC mc2_platform_system mc2_gate)
