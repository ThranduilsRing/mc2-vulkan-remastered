# "Mission Editor.exe" as shipped: a tiny launcher that starts `mc2.exe --editor` from its own folder. The release cut builds it from
# the release commit (scripts/build_release.sh) and stages it under that name; the target's own output is "Mission Editor Launcher.exe"
# so it never collides with the legacy standalone EditRel ("Mission Editor.exe" in out/editor, kept in the tree, not shipped).
add_executable(mc2_editor_launcher WIN32 main.cpp)
add_dependencies(mc2_editor_launcher build_fingerprint)
target_compile_features(mc2_editor_launcher PRIVATE cxx_std_17)
target_compile_definitions(mc2_editor_launcher PRIVATE UNICODE _UNICODE)
target_include_directories(mc2_editor_launcher PRIVATE "${CMAKE_BINARY_DIR}/generated" "${CMAKE_SOURCE_DIR}")   # Gates/gate_name.h: the offscreen gate name is checked at compile time
if(MSVC)
    target_compile_options(mc2_editor_launcher PRIVATE /MT)   # static CRT: nothing to install beside it
endif()
set_target_properties(mc2_editor_launcher PROPERTIES OUTPUT_NAME "Mission Editor Launcher")
mc2_add_win32_resources(mc2_editor_launcher "MechCommander 2 Mission Editor" "Mission Editor.exe")
