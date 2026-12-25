cmake_minimum_required(VERSION 3.10)
project(windows)

add_library(windows
    ${SOURCES}
    # The Win32 and MSVC runtime calls of the game, for Linux and macOS; nearly empty on Windows.
    platform_winbase.cpp platform_winuser.cpp platform_stdlib.cpp
    platform_io.cpp platform_str.cpp)  # the S_* string functions, used on every platform
target_include_directories(windows PRIVATE "../include")
target_link_libraries(windows PUBLIC mc2_platform_system mc2_gate)
