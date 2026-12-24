# Takes one struct from gos_font.h; it must not link GameOS, whose symbols need the whole game.
add_executable(text_tool EXCLUDE_FROM_ALL main.cpp)
target_compile_definitions(text_tool PRIVATE USE_ASSEMBLER_CODE=0 LINUX_BUILD)
target_include_directories(text_tool PRIVATE ${CMAKE_PREFIX_PATH}/include "${CMAKE_SOURCE_DIR}/GameOS/include" "${CMAKE_SOURCE_DIR}/GameOS/gameos")
target_link_libraries(text_tool ${SDL3_LIBRARIES} SDL3_ttf::SDL3_ttf)
