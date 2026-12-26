cmake_minimum_required(VERSION 3.10)
add_library(gui
    ${SOURCES}
    # aanimobject.cpp is missing on purpose: only mc2 needs it and compiles it itself.
    aanim.cpp abutton.cpp aedit.cpp afont.cpp
    alistbox.cpp alistbox_dropdown.cpp ascroll.cpp
    asystem.cpp logisticsscreen.cpp
    UiDefs.cpp
    UiDefs_draw.cpp
    UiDefs_element.cpp
    UiDefs_parse.cpp
)
target_include_directories(gui PRIVATE
    ${COMMON_INCLUDE_DIRS}
    "../mclib"
    "../Code"
    ${THIRDPARTY_INCLUDE_DIRS}
)
target_link_libraries(gui PUBLIC mc2_gate)
target_link_libraries(gui PRIVATE SDL3::SDL3)   # UiDefs.cpp reads the wheel through gos_input.h
