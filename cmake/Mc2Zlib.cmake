# zlib 1.3.1, pinned source shared by the engine, tools, and Assimp.
if(NOT TARGET ZLIB::ZLIB)
    set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../3rdparty/zlib
        ${CMAKE_BINARY_DIR}/out/3rdparty/zlib EXCLUDE_FROM_ALL)
    add_library(ZLIB::ZLIB ALIAS zlibstatic)
endif()
set(ZLIB_FOUND TRUE)
set(ZLIB_VERSION_STRING "1.3.1")
set(ZLIB_INCLUDE_DIR "${CMAKE_CURRENT_LIST_DIR}/../3rdparty/zlib;${CMAKE_BINARY_DIR}/out/3rdparty/zlib")
set(ZLIB_LIBRARIES ZLIB::ZLIB)
