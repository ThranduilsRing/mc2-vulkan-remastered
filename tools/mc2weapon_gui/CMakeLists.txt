# tools/mc2weapon_gui — Dear ImGui (SDL3 + Vulkan) weapon editor.
#
# Foolproof front-end over the compbas.csv / effects.csv weapon model (same model
# as tools/mc2weapon/mc2weapon.py). Edits write a loose mods/<id> overlay. NO
# engine closure — CSV is plain text, so this is just an ImGui shell + weapon_csv.
#
# The top-level build supplies SDL3 and ImGui with the SDL3 backend.

add_executable(mc2weapon_gui
    main.cpp
    weapon_csv.cpp
)
target_compile_features(mc2weapon_gui PRIVATE cxx_std_17)
target_compile_definitions(mc2weapon_gui PRIVATE
    _CRT_SECURE_NO_WARNINGS
)

target_include_directories(mc2weapon_gui PRIVATE
    "${CMAKE_SOURCE_DIR}/3rdparty/imgui"
    "${CMAKE_SOURCE_DIR}/3rdparty/imgui/backends"
    "${CMAKE_SOURCE_DIR}/3rdparty/include"
)

target_link_libraries(mc2weapon_gui PRIVATE imgui)

target_link_libraries(mc2weapon_gui PRIVATE SDL3::SDL3)

# Vulkan shell shared by the viewport tools (tools/common). It carries imgui + SDL3 + volk.
if(NOT TARGET mc2_tool_vk)
    add_subdirectory("${CMAKE_SOURCE_DIR}/tools/common" "${CMAKE_BINARY_DIR}/tools_common")
endif()
target_link_libraries(mc2weapon_gui PRIVATE mc2_tool_vk)
if(WIN32)
    target_link_libraries(mc2weapon_gui PRIVATE Psapi)
endif()
