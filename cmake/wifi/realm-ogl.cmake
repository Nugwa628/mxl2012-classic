# SPDX-License-Identifier: AGPL-3.0-or-later
# d2_realm_ogl_alpha_test  the OpenGL renderer's frame stays opaque under its blend modes (skips without a GL).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND COMMAND d2_modern_game_setup AND TARGET d2_modern_opengl_objs
        AND TARGET SDL3::SDL3 AND TARGET OpenGL::GL AND TARGET OpenGL::GLU)
    set(_ogl_dir "${CMAKE_SOURCE_DIR}/Source/D2OpenGL/Src")
    add_executable(d2_realm_ogl_alpha_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmOglAlpha.cpp"
        "${_ogl_dir}/oglCore.cpp"
        "${_ogl_dir}/oglSdl.cpp")
    d2_modern_game_setup(d2_realm_ogl_alpha_test)
    # Only the window, scene, blend and swap paths are linked: the rest of the renderer is dropped unresolved.
    target_compile_options(d2_realm_ogl_alpha_test PRIVATE -ffunction-sections -fdata-sections)
    target_link_libraries(d2_realm_ogl_alpha_test PRIVATE -Wl,--gc-sections SDL3::SDL3 OpenGL::GL OpenGL::GLU)
    d2_add_test(d2_realm_ogl_alpha_test d2_realm_ogl_alpha_test SKIP_REGULAR_EXPRESSION "SKIP: no OpenGL"
        ENV "SDL_VIDEO_DRIVER=offscreen" "SDL_VIDEODRIVER=offscreen")
endif()
