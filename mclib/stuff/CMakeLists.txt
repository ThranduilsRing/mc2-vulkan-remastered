cmake_minimum_required (VERSION 3.10)
project(stuff)

set(SOURCES
    color.cpp filestream.cpp memorystream.cpp
    mstring.cpp random.cpp registeredclass.cpp
    scalar.cpp stuff.cpp style.cpp
    vector4d.cpp
)

add_library(stuff ${SOURCES})
target_include_directories(stuff PRIVATE ${COMMON_INCLUDE_DIRS})



# Typed gate registry (Gates/): any source in this library may call gate::get<>(); a library that does
# not link it breaks every standalone tool that links this one (makefst, pak, aseconv, ...).
if(TARGET stuff)
    target_link_libraries(stuff PUBLIC mc2_gate)
endif()
