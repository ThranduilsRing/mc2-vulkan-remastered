cmake_minimum_required (VERSION 3.10)
project(stuff)

set(SOURCES ${SOURCES}
    style.cpp
    color.cpp
    random.cpp
    scalar.cpp
    vector4d.cpp
    mstring.cpp
    registeredclass.cpp
    filestream.cpp
    memorystream.cpp
    stuff.cpp
    )

add_library(stuff ${SOURCES})
target_include_directories(stuff PRIVATE ${COMMON_INCLUDE_DIRS})

# cat MCLib.vcproj | grep ".cpp" | perl -pe 's/.+\"(\w+\.cpp)\".+/\1/g' >> CMakeLists.txt


# Typed gate registry (Gates/): any source in this library may call gate::get<>(); a library that does
# not link it breaks every standalone tool that links this one (makefst, pak, aseconv, ...).
if(TARGET stuff)
    target_link_libraries(stuff PUBLIC mc2_gate)
endif()
