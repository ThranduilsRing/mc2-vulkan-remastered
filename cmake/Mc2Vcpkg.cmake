# One-time Windows provisioning (PowerShell, from the source root):
# $env:VCPKG_DOWNLOADS="G:/mc2-proofs/sdl3-1/warm/downloads"
# $env:VCPKG_DEFAULT_BINARY_CACHE="G:/mc2-proofs/sdl3-1/warm/binaries"
# $env:VCPKG_MAX_CONCURRENCY="3"
# $env:VCPKG_ROOT="G:/mc2-proofs/sdl3-1/warm/vcpkg"
# $env:VCPKG_INSTALLED_DIR="G:/mc2-proofs/sdl3-1/warm/installed"
# git init G:/mc2-proofs/sdl3-1/warm/vcpkg
# git -C G:/mc2-proofs/sdl3-1/warm/vcpkg fetch --depth 1 https://github.com/microsoft/vcpkg.git ba33ef1a2fb3c6519e819cd767bb8fd1677f1323
# git -C G:/mc2-proofs/sdl3-1/warm/vcpkg checkout --detach FETCH_HEAD
# G:/mc2-proofs/sdl3-1/warm/vcpkg/bootstrap-vcpkg.bat -disableMetrics
# G:/mc2-proofs/sdl3-1/warm/vcpkg/vcpkg.exe install --x-manifest-root=3rdparty --x-install-root=G:/mc2-proofs/sdl3-1/warm/installed --triplet=x64-windows
# Subsequent configures consume this warm installation without fetching.
set(VCPKG_MANIFEST_DIR "${CMAKE_CURRENT_LIST_DIR}/../3rdparty" CACHE PATH "")
if(CMAKE_HOST_WIN32)
    set(VCPKG_TARGET_TRIPLET x64-windows CACHE STRING "")
else()
    set(VCPKG_TARGET_TRIPLET x64-linux CACHE STRING "")
endif()
if(NOT CMAKE_TOOLCHAIN_FILE)
    # vcvars64 replaces VCPKG_ROOT with Visual Studio's checkout.
    if(NOT VCPKG_INSTALLED_DIR AND DEFINED ENV{VCPKG_INSTALLED_DIR})
        set(VCPKG_INSTALLED_DIR "$ENV{VCPKG_INSTALLED_DIR}" CACHE PATH "" FORCE)
    endif()
    get_filename_component(_mc2_vcpkg "${VCPKG_INSTALLED_DIR}/../vcpkg" ABSOLUTE)
    if(NOT EXISTS "${_mc2_vcpkg}/scripts/buildsystems/vcpkg.cmake")
        message(FATAL_ERROR "Provision pinned SDL3 dependencies first: see cmake/Mc2Vcpkg.cmake")
    endif()
    find_package(Git REQUIRED)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_mc2_vcpkg}" rev-parse HEAD
        OUTPUT_VARIABLE _mc2_vcpkg_revision OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _mc2_vcpkg_revision STREQUAL "ba33ef1a2fb3c6519e819cd767bb8fd1677f1323")
        message(FATAL_ERROR "VCPKG_ROOT must use the manifest's pinned baseline")
    endif()
    set(VCPKG_INSTALL_OPTIONS --no-downloads CACHE STRING "")
    set(CMAKE_TOOLCHAIN_FILE "${_mc2_vcpkg}/scripts/buildsystems/vcpkg.cmake" CACHE FILEPATH "")
endif()
list(PREPEND CMAKE_PREFIX_PATH "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
