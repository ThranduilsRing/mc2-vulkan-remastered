# The standalone tool depends on GameOS but cannot satisfy all its game symbols.
add_executable(text_tool EXCLUDE_FROM_ALL main.cpp)
target_compile_definitions(text_tool PRIVATE USE_ASSEMBLER_CODE=0 LINUX_BUILD)
target_include_directories(text_tool PRIVATE ${CMAKE_PREFIX_PATH}/include)
target_link_libraries(text_tool gameos windows ${SDL3_LIBRARIES} SDL3_ttf::SDL3_ttf ${ADDITIONAL_LIBS})
