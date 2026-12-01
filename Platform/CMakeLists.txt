# Platform R0: the window / input / file seam. INTERFACE target whose sources compile INTO the consumer
# (gameos, gameos_editor), so they keep the consumer's include dirs, flags and the input:: state they read;
# link it PRIVATE (a PUBLIC link would compile the sources a second time into mc2).
add_library(mc2_platform INTERFACE)
target_sources(mc2_platform INTERFACE "${CMAKE_SOURCE_DIR}/Platform/WindowInput.cpp" "${CMAKE_SOURCE_DIR}/Platform/FileSystem.cpp")
target_include_directories(mc2_platform INTERFACE "${CMAKE_SOURCE_DIR}/Platform")

if(WIN32)
    set(MC2_SYSTEM_BACKEND win32)
else()
    set(MC2_SYSTEM_BACKEND posix)
endif()
add_library(mc2_platform_system STATIC ${MC2_SYSTEM_BACKEND}/System.cpp ${MC2_SYSTEM_BACKEND}/CrashRing.cpp)
target_include_directories(mc2_platform_system PRIVATE "${CMAKE_SOURCE_DIR}/GameOS/include" "${CMAKE_SOURCE_DIR}/GameOS/gameos")
target_include_directories(mc2_platform_system PUBLIC "${CMAKE_SOURCE_DIR}")
if(WIN32)
    target_link_libraries(mc2_platform_system PUBLIC winmm psapi shell32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(mc2_platform_system PUBLIC Threads::Threads)
endif()
target_sources(mc2_platform INTERFACE "${CMAKE_SOURCE_DIR}/Platform/${MC2_SYSTEM_BACKEND}/Crash.cpp")
