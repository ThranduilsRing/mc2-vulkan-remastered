if(NOT TARGET mc2_tool_vk)
    add_subdirectory("${CMAKE_SOURCE_DIR}/tools/common" "${CMAKE_BINARY_DIR}/tools_common")
endif()
# Developer executable: deliberately absent from install/package manifests.
add_executable(mc2_toy_scene main.cpp)
target_compile_features(mc2_toy_scene PRIVATE cxx_std_17)
target_link_libraries(mc2_toy_scene PRIVATE mc2_tool_vk)
