# SPDX-License-Identifier: AGPL-3.0-or-later
# The compiler of the Windows build with SDL (cmake/desktop-windows.cmake): zig's clang with its own mingw-w64 headers and import libraries.
#
#   cmake -S . -B build-windows -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/desktop-zig.cmake -DSDL3_DIR=<SDL3 for Windows>/cmake
#
# D2_ZIG  the zig program; the one on PATH if not given.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)
set(D2_WINDOWS_SDL ON CACHE BOOL "The game for Windows on SDL" FORCE)

find_program(D2_ZIG zig REQUIRED)
set(CMAKE_TRY_COMPILE_PLATFORM_VARIABLES D2_ZIG)
set(CMAKE_C_COMPILER "${D2_ZIG}" cc)
set(CMAKE_CXX_COMPILER "${D2_ZIG}" c++)
set(CMAKE_ASM_COMPILER "${D2_ZIG}" cc)
set(CMAKE_C_COMPILER_TARGET x86_64-windows-gnu)
set(CMAKE_CXX_COMPILER_TARGET x86_64-windows-gnu)
set(CMAKE_ASM_COMPILER_TARGET x86_64-windows-gnu)

# CMake calls ar, ranlib and the resource compiler as one word each: small scripts beside the build that hand over to zig.
foreach(_tool ar ranlib rc)
    set(_script "${CMAKE_BINARY_DIR}/zig-tools/${_tool}")
    if(NOT EXISTS "${_script}")
        file(WRITE "${_script}" "#!/bin/sh\nexec \"${D2_ZIG}\" ${_tool} \"$@\"\n")
        file(CHMOD "${_script}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    endif()
endforeach()
set(CMAKE_AR "${CMAKE_BINARY_DIR}/zig-tools/ar" CACHE FILEPATH "" FORCE)
set(CMAKE_RANLIB "${CMAKE_BINARY_DIR}/zig-tools/ranlib" CACHE FILEPATH "" FORCE)
set(CMAKE_RC_COMPILER "${CMAKE_BINARY_DIR}/zig-tools/rc" CACHE FILEPATH "" FORCE)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
