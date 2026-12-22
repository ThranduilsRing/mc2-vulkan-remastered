project(mc2res)

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(resource_target mc2res_64)
    set_property(GLOBAL PROPERTY FIND_LIBRARY_USE_LIB64_PATHS TRUE)
else()
    set(resource_target mc2res_32)
endif()

add_library(${resource_target} SHARED libmain.cpp libmainc.cpp)
target_include_directories(${resource_target} PRIVATE "." "res_conv")
if(WIN32)
    target_compile_definitions(${resource_target} PRIVATE PLATFORM_WINDOWS _CRT_SECURE_NO_WARNINGS)
endif()
