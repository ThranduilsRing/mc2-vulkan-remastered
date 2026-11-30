# Match 3rdparty/vcpkg.json; provision before project() loads the toolchain.
set(VCPKG_MANIFEST_DIR "${CMAKE_CURRENT_LIST_DIR}/../3rdparty" CACHE PATH "")
set(VCPKG_TARGET_TRIPLET x64-windows CACHE STRING "")
if(NOT CMAKE_TOOLCHAIN_FILE)
    set(_mc2_vcpkg "${CMAKE_BINARY_DIR}/_deps/vcpkg")
    if(NOT EXISTS "${_mc2_vcpkg}/scripts/buildsystems/vcpkg.cmake")
        find_package(Git REQUIRED)
        execute_process(COMMAND "${GIT_EXECUTABLE}" init "${_mc2_vcpkg}"
            RESULT_VARIABLE _rc)
        if(NOT _rc EQUAL 0)
            message(FATAL_ERROR "Cannot initialize vcpkg checkout (${_rc})")
        endif()
        execute_process(COMMAND "${GIT_EXECUTABLE}" fetch --depth 1
            https://github.com/microsoft/vcpkg.git ba33ef1a2fb3c6519e819cd767bb8fd1677f1323
            WORKING_DIRECTORY "${_mc2_vcpkg}" RESULT_VARIABLE _rc)
        if(NOT _rc EQUAL 0)
            message(FATAL_ERROR "Cannot fetch pinned vcpkg (${_rc})")
        endif()
        execute_process(COMMAND "${GIT_EXECUTABLE}" checkout --detach FETCH_HEAD
            WORKING_DIRECTORY "${_mc2_vcpkg}" RESULT_VARIABLE _rc)
        if(NOT _rc EQUAL 0)
            message(FATAL_ERROR "Cannot check out pinned vcpkg (${_rc})")
        endif()
    endif()
    set(CMAKE_TOOLCHAIN_FILE "${_mc2_vcpkg}/scripts/buildsystems/vcpkg.cmake"
        CACHE FILEPATH "")
endif()
