if(NOT TARGET mc2_tool_vk)
    add_subdirectory("${CMAKE_SOURCE_DIR}/tools/common" "${CMAKE_BINARY_DIR}/tools_common")
endif()
# Developer executable: deliberately absent from install/package manifests.
add_executable(mc2_toy_scene main.cpp toy_fx.cpp)
if(TARGET mc2_vulkan_shaders)
    add_dependencies(mc2_toy_scene mc2_vulkan_shaders)
endif()
target_compile_features(mc2_toy_scene PRIVATE cxx_std_17)
target_link_libraries(mc2_toy_scene PRIVATE mc2_tool_vk)
# Reuse the cached engine objects, as mc2_mod_load does, without its host loop.
target_sources(mc2_toy_scene PRIVATE $<TARGET_OBJECTS:mc2>)
target_compile_definitions(mc2_toy_scene PRIVATE $<TARGET_PROPERTY:mc2,COMPILE_DEFINITIONS>)
target_compile_definitions(mc2_toy_scene PRIVATE MC2_VULKAN DISABLE_GAMEOS_MAIN SDL_MAIN_HANDLED)
target_include_directories(mc2_toy_scene PRIVATE $<TARGET_PROPERTY:mc2,INCLUDE_DIRECTORIES>)
target_include_directories(mc2_toy_scene BEFORE PRIVATE "${CMAKE_SOURCE_DIR}/3rdparty/glm")
target_sources(mc2_toy_scene PRIVATE
    "${CMAKE_SOURCE_DIR}/GameOS/gameos/gameosmain.cpp"
    "${CMAKE_SOURCE_DIR}/GameOS/gameos/gameosmain_init.cpp"
    "${CMAKE_SOURCE_DIR}/GameOS/gameos/gameosmain_frame.cpp"
    "${CMAKE_SOURCE_DIR}/Platform/$<IF:$<PLATFORM_ID:Windows>,win32,posix>/GameStartup.cpp")
# mc2 links libcurl outside Windows. Imported targets are visible only in the folder that finds them.
if(NOT WIN32 AND NOT TARGET CURL::libcurl)
    find_package(CURL REQUIRED)
endif()
target_link_libraries(mc2_toy_scene PRIVATE $<FILTER:$<TARGET_PROPERTY:mc2,LINK_LIBRARIES>,EXCLUDE,^gameos_main$>)
target_link_options(mc2_toy_scene PRIVATE $<TARGET_PROPERTY:mc2,LINK_OPTIONS>)
