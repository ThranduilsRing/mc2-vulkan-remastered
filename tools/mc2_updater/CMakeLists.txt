# mc2_updater.exe (1560): the Windows helper that puts a downloaded update in place. Started by the game from its copy in
# <game>/.mc2-update/<version>/; scripts/build_release.sh builds it from the release commit and ships it beside mc2.exe.
# One exe, no DLL of ours: static runtime and the inflate part of 3rdparty/zlib compiled in.
set(MC2_UPDATER_ZLIB "${CMAKE_SOURCE_DIR}/3rdparty/zlib")
configure_file("${MC2_UPDATER_ZLIB}/zconf.h.in" "${CMAKE_CURRENT_BINARY_DIR}/zlib/zconf.h" COPYONLY)
add_executable(mc2_updater WIN32 main.cpp
    "${MC2_UPDATER_ZLIB}/adler32.c"
    "${MC2_UPDATER_ZLIB}/crc32.c"
    "${MC2_UPDATER_ZLIB}/inffast.c"
    "${MC2_UPDATER_ZLIB}/inflate.c"
    "${MC2_UPDATER_ZLIB}/inftrees.c"
    "${MC2_UPDATER_ZLIB}/zutil.c")
target_compile_features(mc2_updater PRIVATE cxx_std_20)
target_compile_definitions(mc2_updater PRIVATE UNICODE _UNICODE)
# our zconf.h first: the SDL SDK carries other zlib headers
target_include_directories(mc2_updater BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/zlib" "${MC2_UPDATER_ZLIB}")
target_link_libraries(mc2_updater PRIVATE shell32)
if(MSVC)
    target_compile_options(mc2_updater PRIVATE /MT)   # static CRT: nothing to install beside it
endif()
mc2_add_win32_resources(mc2_updater "MechCommander 2 update" "mc2_updater.exe")
