# Dear ImGui by Omar Cornut et al. -- https://github.com/ocornut/imgui
# Integrated for MC2 OpenGL port in collaboration with @methuselas.
add_library(imgui STATIC
    imgui.cpp
    imgui_demo.cpp
    imgui_draw.cpp
    imgui_tables.cpp
    imgui_widgets.cpp
    backends/imgui_impl_sdl3.cpp
)

target_include_directories(imgui PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/backends
)

if(MC2_VULKAN)
    # Native renderer shared by the game, editor and viewport tools.
    target_sources(imgui PRIVATE backends/imgui_impl_vulkan.cpp)
    target_compile_definitions(imgui PUBLIC IMGUI_IMPL_VULKAN_USE_VOLK)
    target_include_directories(imgui PUBLIC "${CMAKE_SOURCE_DIR}/3rdparty/volk")
    target_link_libraries(imgui PUBLIC Vulkan::Headers)
endif()

target_link_libraries(imgui PUBLIC SDL3::SDL3)

# Suppress warnings in vendored code
if(MSVC)
    target_compile_options(imgui PRIVATE /W0)
else()
    target_compile_options(imgui PRIVATE -w)
endif()
