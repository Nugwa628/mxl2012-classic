# SPDX-License-Identifier: AGPL-3.0-or-later
# The game for 64-bit Windows on SDL3 (D2_WINDOWS_SDL): the program cmake/linux-modern.cmake builds, with the same window, input,
# controller, sound and screens, on the real kernel32 and ws2_32. Toolchain: cmake/desktop-zig.cmake.
#
# How it hangs together
#   - _WIN32 and D2_BACKEND_POSIX=1 together: d2_platform.h reads windows.h, and the layer (Source/StormMac/Win32Posix) keeps only
#     what is not Windows' own: User*, DirectSound, the pad, the overlay, the setup and the saves.
#   - D2_PLAIN_WIN32 is 0 (D2Arch.h): the game takes the code Linux takes, not the original's Windows code, which would use
#     the registry, the save folder and the settings of an installed Diablo II.
#   - _USER32_ and _GDI32_ take the dllimport off user32's and gdi32's declarations: the layer defines those calls itself.
#   - No Wi-Fi play: D2_MBEDTLS_DIR is not read.
#
#   d2_modern   the program (its name is in android/app-identity.properties); SDL3.dll lies beside it
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "desktop-windows: 64-bit Windows only (toolchain cmake/desktop-zig.cmake)")
endif()

option(REDIVIVUS_OPENGL "Link the D2OpenGL renderer (the default; -nogl for the software renderer)" ON)
find_package(SDL3 CONFIG REQUIRED)
find_package(Threads REQUIRED)

add_compile_definitions(D2_BACKEND_POSIX=1 D2_MAC_CARBON=0 _USER32_ _GDI32_ _WIN32_WINNT=0x0A00)
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${CMAKE_SOURCE_DIR}/Source/D2Headers/D2Arch.h>")
include("${CMAKE_SOURCE_DIR}/cmake/desktop-sources.cmake")
include("${CMAKE_SOURCE_DIR}/android/app-identity.cmake")

set(D2_DESKTOP_FLAGS -g -fwrapv -fno-strict-aliasing -fno-delete-null-pointer-checks -fno-sanitize=undefined -ferror-limit=0 -Wno-writable-strings -Wno-ignored-attributes
    -Wno-deprecated-declarations "-ffile-prefix-map=${CMAKE_SOURCE_DIR}=." -Werror=implicit-function-declaration)
function(d2_modern_game_setup _target)
    set_target_properties(${_target} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON)
    target_include_directories(${_target} PRIVATE ${D2_MODERN_INCLUDE_DIRS})
    target_compile_definitions(${_target} PRIVATE D2_TARGET_CLIENT=1 $<$<BOOL:${REDIVIVUS_OPENGL}>:D2_RENDERER_OPENGL=1>)
    target_compile_options(${_target} PRIVATE ${D2_DESKTOP_FLAGS} "SHELL:-include ${CMAKE_SOURCE_DIR}/Source/D2Headers/d2_platform.h")
    target_link_libraries(${_target} PRIVATE SDL3::SDL3)
endfunction()
function(d2_win32posix_setup _target)
    set_target_properties(${_target} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON)
    target_include_directories(${_target} PRIVATE "${CMAKE_SOURCE_DIR}")
    target_compile_definitions(${_target} PRIVATE D2_TARGET_CLIENT=1)
    target_compile_options(${_target} PRIVATE ${D2_DESKTOP_FLAGS})
    target_link_libraries(${_target} PRIVATE SDL3::SDL3)
endfunction()

add_library(d2_modern_objs OBJECT EXCLUDE_FROM_ALL ${D2_MODERN_SOURCES})
d2_modern_game_setup(d2_modern_objs)
add_library(d2_modern_main_obj OBJECT EXCLUDE_FROM_ALL "${CMAKE_SOURCE_DIR}/Source/Game/Main.cpp")
d2_modern_game_setup(d2_modern_main_obj)
add_library(d2_modern_opengl_objs OBJECT EXCLUDE_FROM_ALL ${_ogl_sources})
d2_modern_game_setup(d2_modern_opengl_objs)
file(GLOB _uni_sources CONFIGURE_DEPENDS LIST_DIRECTORIES false "${CMAKE_SOURCE_DIR}/Source/D2Uni/Src/*.cpp")
list(FILTER _uni_sources EXCLUDE REGEX "/Source/D2Uni/Src/(dspCore|qdCore)\\.cpp$")
add_library(d2_uni_objs OBJECT EXCLUDE_FROM_ALL ${_uni_sources})
d2_modern_game_setup(d2_uni_objs)

# The layer without what kernel32 and ws2_32 are: of Kernel*, only what looks after the player's folders and settings.
file(GLOB _layer CONFIGURE_DEPENDS LIST_DIRECTORIES false "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/*.cpp")
list(FILTER _layer EXCLUDE REGEX "/Kernel[^/]*\\.cpp$")
list(FILTER _layer EXCLUDE REGEX "/(Sockets|SocketsBsd|PhoneSetupJni|PhoneSetupServer|PhoneSetupServerMods|Wifi[^/]*)\\.cpp$")
foreach(_unit Paths Registry Profile Crt Windows)
    if(EXISTS "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Kernel${_unit}.cpp")
        list(APPEND _layer "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Kernel${_unit}.cpp")
    endif()
endforeach()
foreach(_src IN LISTS _layer)
    file(STRINGS "${_src}" _reads_host REGEX "#include \"Source/StormMac/Win32Posix/Win32Posix(Host|KernelPriv)\\.h\"" LIMIT_COUNT 1)
    if(NOT _reads_host)
        set_source_files_properties("${_src}" PROPERTIES COMPILE_OPTIONS "-include;${CMAKE_SOURCE_DIR}/Source/D2Headers/d2_platform.h")
    endif()
endforeach()
add_library(d2_win32posix OBJECT EXCLUDE_FROM_ALL ${_layer})
d2_win32posix_setup(d2_win32posix)

add_library(d2_modern_link_deps OBJECT EXCLUDE_FROM_ALL
    "${CMAKE_SOURCE_DIR}/3rdparty/modernstubs/bink_stub.cpp"
    "${CMAKE_SOURCE_DIR}/3rdparty/modernstubs/smack_stub.cpp"
    "${CMAKE_SOURCE_DIR}/3rdparty/modernstubs/crashy_posix.cpp"
    "${CMAKE_SOURCE_DIR}/Redivivus/x64/d2_ijl.cpp")
d2_win32posix_setup(d2_modern_link_deps)
target_include_directories(d2_modern_link_deps PRIVATE ${D2_MODERN_INCLUDE_DIRS})
target_include_directories(d2_modern_link_deps SYSTEM PRIVATE "${CMAKE_SOURCE_DIR}/3rdparty/stb")

configure_file("${CMAKE_SOURCE_DIR}/desktop/windows.manifest.in" "${CMAKE_BINARY_DIR}/windows.manifest" @ONLY)
configure_file("${CMAKE_SOURCE_DIR}/desktop/windows.rc.in" "${CMAKE_BINARY_DIR}/windows.rc" @ONLY)
enable_language(RC)
set_source_files_properties("${CMAKE_BINARY_DIR}/windows.rc" PROPERTIES
    OBJECT_DEPENDS "${CMAKE_BINARY_DIR}/windows.manifest;${CMAKE_SOURCE_DIR}/desktop/icon.ico")

add_executable(d2_modern WIN32 EXCLUDE_FROM_ALL "${CMAKE_BINARY_DIR}/windows.rc"
    $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_modern_main_obj> $<TARGET_OBJECTS:d2_uni_objs>
    $<TARGET_OBJECTS:d2_win32posix> $<TARGET_OBJECTS:d2_modern_link_deps>
    $<$<BOOL:${REDIVIVUS_OPENGL}>:$<TARGET_OBJECTS:d2_modern_opengl_objs>>)
set_target_properties(d2_modern PROPERTIES OUTPUT_NAME "${D2_APP_NAME}")
target_link_options(d2_modern PRIVATE "LINKER:--subsystem,windows")  # zig does not read CMake's -mwindows: a console window would open
target_link_libraries(d2_modern PRIVATE SDL3::SDL3 opengl32 glu32 ws2_32 user32 gdi32 imm32 shell32 ole32 advapi32 version winmm psapi
    bcrypt crypt32 wintrust Threads::Threads)
add_custom_command(TARGET d2_modern POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:SDL3::SDL3>" "$<TARGET_FILE_DIR:d2_modern>" VERBATIM)
