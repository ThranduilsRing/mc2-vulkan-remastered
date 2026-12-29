add_library(canopy_cook_core STATIC
    fit.cpp light.cpp provider.cpp reduce.cpp source.cpp
    "${CMAKE_SOURCE_DIR}/Platform/DataPath.cpp"
    "${CMAKE_SOURCE_DIR}/GameOS/gameos/utils/mc2log.cpp"
    "${CMAKE_SOURCE_DIR}/3rdparty/meshoptimizer/src/simplifier.cpp")
target_include_directories(canopy_cook_core PUBLIC
    "${CMAKE_SOURCE_DIR}" "${CMAKE_SOURCE_DIR}/3rdparty/glm"
    "${CMAKE_SOURCE_DIR}/3rdparty/include")
target_link_libraries(canopy_cook_core PRIVATE assimp::assimp rendercore mc2_meshopt mc2_platform_system)
target_compile_features(canopy_cook_core PUBLIC cxx_std_23)
add_executable(canopy_cook main.cpp)
target_link_libraries(canopy_cook PRIVATE canopy_cook_core)
if(MC2_BUILD_TESTS)
    add_executable(canopy_cook_tests tests.cpp
        "${CMAKE_SOURCE_DIR}/mclib/model_override_registry.cpp")
    target_link_libraries(canopy_cook_tests PRIVATE canopy_cook_core mc2_gate mc2_platform_system assimp::assimp)
    add_test(NAME canopy_cook_tests COMMAND canopy_cook_tests)
endif()
