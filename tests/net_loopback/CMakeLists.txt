cmake_minimum_required(VERSION 3.21)
project(mc2_net_loopback LANGUAGES C CXX)
enable_testing()
find_package(Threads REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
add_subdirectory("${root}/3rdparty/enet" enet EXCLUDE_FROM_ALL)
set(PLUM_NO_EXAMPLE ON CACHE BOOL "" FORCE)
set(PLUM_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
add_subdirectory("${root}/3rdparty/libplum" libplum EXCLUDE_FROM_ALL)
if(WIN32)
    set(platform_network "${root}/Platform/win32/Network.cpp")
else()
    set(platform_network "${root}/Platform/posix/Network.cpp")
endif()
add_custom_target(sim_identity
    COMMAND "${Python3_EXECUTABLE}" "${root}/cmake/gen_build_fingerprint.py"
        --out "${CMAKE_CURRENT_BINARY_DIR}/generated/build_fingerprint.h" --src "${root}"
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/generated/sim_code_identity.h"
    VERBATIM)
add_executable(net_loopback loopback.cpp "${root}/code/net/session.cpp" "${root}/code/net/nat.cpp"
    "${root}/code/save_archive.cpp" "${platform_network}")
add_dependencies(net_loopback sim_identity)
target_compile_features(net_loopback PRIVATE cxx_std_23)
target_compile_definitions(net_loopback PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(net_loopback PRIVATE "${root}" "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(net_loopback PRIVATE enet plum-static Threads::Threads)
add_test(NAME net_loopback COMMAND net_loopback)
set_tests_properties(net_loopback PROPERTIES TIMEOUT 30)
