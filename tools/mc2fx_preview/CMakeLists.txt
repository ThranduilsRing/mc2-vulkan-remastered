# tools/mc2fx_preview — GUI curve previewer for gosFX .fx blobs.
#
# Loads an .fx blob headless (reuses tools/mc2fx/mc2fx_core.cpp), lists effects,
# and PLOTS each selected effect's animation curves vs particle age (0..1) with
# Dear ImGui (SDL3 + Vulkan). This is a curve grapher, NOT a particle renderer.
#
# Build with -DENABLE_MC2FX_PREVIEW=ON (guarded in the top CMakeLists).
#
# ISOLATION: the gosFX/MLR/particles/Stuff closure + mc2fx_stubs.cpp need
# PLATFORM_WINDOWS + LINUX_BUILD and define gos_* symbols. They go in their own
# STATIC lib (mc2fx_corelib) with those defines, exactly like asset_viewer
# isolates mc2_tglloader — so the defines never leak onto the imgui/SDL TUs.

# ---------------------------------------------------------------------------
# mc2fx_corelib — gosFX closure + core load/sample API + stubs (isolated).
# ---------------------------------------------------------------------------
file(GLOB MC2FXP_GOSFX_SRC     "${CMAKE_SOURCE_DIR}/mclib/gosfx/*.cpp")
file(GLOB MC2FXP_MLR_SRC       "${CMAKE_SOURCE_DIR}/mclib/mlr/*.cpp")
file(GLOB MC2FXP_PARTICLES_SRC "${CMAKE_SOURCE_DIR}/mclib/particles/*.cpp")
file(GLOB MC2FXP_STUFF_SRC     "${CMAKE_SOURCE_DIR}/mclib/stuff/*.cpp")


add_library(mc2fx_corelib STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../mc2fx/mc2fx_core.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../mc2fx/mc2fx_stubs.cpp"
    ${MC2FXP_GOSFX_SRC}
    ${MC2FXP_MLR_SRC}
    ${MC2FXP_PARTICLES_SRC}
    "${CMAKE_SOURCE_DIR}/GameOS/gameos/sim_overlap.cpp"
    "${CMAKE_SOURCE_DIR}/code/render_view_store.cpp"
    ${MC2FXP_STUFF_SRC}
    "${CMAKE_SOURCE_DIR}/3rdparty/tracy/TracyClient.cpp"
)

target_compile_features(mc2fx_corelib PRIVATE cxx_std_17)
target_compile_definitions(mc2fx_corelib PRIVATE
    PLATFORM_WINDOWS
    LINUX_BUILD
    _CRT_SECURE_NO_WARNINGS
)
target_include_directories(mc2fx_corelib PRIVATE
    "${CMAKE_SOURCE_DIR}/mclib"
    "${CMAKE_SOURCE_DIR}/mclib/stuff"
    "${CMAKE_SOURCE_DIR}/mclib/gosfx"
    "${CMAKE_SOURCE_DIR}/mclib/mlr"
    "${CMAKE_SOURCE_DIR}/mclib/particles"
    "${CMAKE_SOURCE_DIR}/GameOS/include"
    "${CMAKE_SOURCE_DIR}/GameOS/gameos"
    "${CMAKE_SOURCE_DIR}/3rdparty/include"
    "${CMAKE_SOURCE_DIR}/3rdparty/tracy"
    "${CMAKE_SOURCE_DIR}"
)
# mc2fx_core.h is the only public surface the previewer needs.
target_include_directories(mc2fx_corelib PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../mc2fx"
)

target_link_libraries(mc2fx_corelib PRIVATE ZLIB::ZLIB mc2_platform_system)

if(WIN32)
    target_link_libraries(mc2fx_corelib PRIVATE Psapi)  # Tracy
endif()

# The gosFX / mlr / particles TUs read their gates through the typed registry.
target_link_libraries(mc2fx_corelib PRIVATE mc2_gate fx_native)

# ---------------------------------------------------------------------------
# mc2fx_preview — SDL3 + Vulkan + Dear ImGui shell (curve grapher).
# ---------------------------------------------------------------------------
add_executable(mc2fx_preview
    main.cpp
)
target_compile_features(mc2fx_preview PRIVATE cxx_std_17)
target_compile_definitions(mc2fx_preview PRIVATE)

target_include_directories(mc2fx_preview PRIVATE
    "${CMAKE_SOURCE_DIR}/3rdparty/imgui"
    "${CMAKE_SOURCE_DIR}/3rdparty/imgui/backends"
    "${CMAKE_SOURCE_DIR}/3rdparty/include"
)

target_link_libraries(mc2fx_preview PRIVATE mc2fx_corelib imgui)

target_link_libraries(mc2fx_preview PRIVATE SDL3::SDL3)

# Vulkan shell shared by the viewport tools (tools/common). It carries imgui + SDL3 + volk.
if(NOT TARGET mc2_tool_vk)
    add_subdirectory("${CMAKE_SOURCE_DIR}/tools/common" "${CMAKE_BINARY_DIR}/tools_common")
endif()
target_link_libraries(mc2fx_preview PRIVATE mc2_tool_vk)
if(WIN32)
    target_link_libraries(mc2fx_preview PRIVATE Psapi)
endif()
