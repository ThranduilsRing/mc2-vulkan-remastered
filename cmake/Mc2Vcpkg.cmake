# All projects, including standalone tools/tests, consume the same pinned SDK.
# A Linux-to-Windows build supplies its own vcpkg toolchain and target triplet.
# Native provisioning would install Linux libraries into that configuration.
if(NOT CMAKE_HOST_WIN32 AND CMAKE_SYSTEM_NAME STREQUAL "Windows" AND CMAKE_TOOLCHAIN_FILE)
    return()
endif()
# macOS uses the Homebrew SDL packages.
if(CMAKE_HOST_APPLE)
    return()
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/../scripts/provision_deps.py"
    RESULT_VARIABLE _mc2_provision_result OUTPUT_VARIABLE _mc2_installed
    OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT _mc2_provision_result EQUAL 0)
    message(FATAL_ERROR "Pinned SDL3 provisioning failed; see provision_deps.py output above")
endif()
set(VCPKG_MANIFEST_DIR "${CMAKE_CURRENT_LIST_DIR}/../3rdparty" CACHE PATH "")
if(CMAKE_HOST_WIN32)
    set(VCPKG_TARGET_TRIPLET x64-windows CACHE STRING "")
else()
    set(VCPKG_TARGET_TRIPLET x64-linux CACHE STRING "")
endif()
# Ignore vcvars64's VCPKG_ROOT and an old lane's cached proof directory.
set(VCPKG_INSTALLED_DIR "${_mc2_installed}" CACHE PATH "" FORCE)
get_filename_component(_mc2_vcpkg "${_mc2_installed}/../vcpkg" ABSOLUTE)
set(CMAKE_TOOLCHAIN_FILE "${_mc2_vcpkg}/scripts/buildsystems/vcpkg.cmake" CACHE FILEPATH "" FORCE)
set(VCPKG_INSTALL_OPTIONS --no-downloads CACHE STRING "")
# provision_deps.py above has just verified (or installed) every pinned package under VCPKG_INSTALLED_DIR. Leaving the toolchain's
# manifest install ON ran `vcpkg install` at every configure, which takes vcpkg's filesystem lock on that ONE shared directory: one lane's
# configure then blocked every other lane's configure and build ("waiting to take filesystem lock ... vcpkg-running.lock").
set(VCPKG_MANIFEST_INSTALL OFF CACHE BOOL "" FORCE)
list(PREPEND CMAKE_PREFIX_PATH "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
