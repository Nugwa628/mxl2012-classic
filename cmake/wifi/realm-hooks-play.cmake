# SPDX-License-Identifier: AGPL-3.0-or-later
if(COMMAND d2_win32posix_setup)
    add_executable(d2_realm_hooks_play_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmHooksPlayTest.cpp"
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmHooksPlayControl.cpp")
    d2_win32posix_setup(d2_realm_hooks_play_test)
    target_link_libraries(d2_realm_hooks_play_test PRIVATE d2_xplay)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(d2_realm_hooks_play_test PRIVATE "LINKER:--wrap=xp_send")
        target_compile_definitions(d2_realm_hooks_play_test PRIVATE D2_REALM_HOOKS_COUNT_SENT=1)
    endif()
    if(NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub")
        target_compile_definitions(d2_realm_hooks_play_test PRIVATE D2_XPLAY_STUB_TEST=1)
    endif()
    d2_add_test(d2_realm_hooks_play_test d2_realm_hooks_play_test)
endif()

if(D2_LINUX_MODERN AND TARGET d2_modern AND NOT CMAKE_HOST_WIN32)
    add_library(d2_realm_hooks_play_ctl_obj OBJECT EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmHooksPlayControl.cpp")
    d2_win32posix_setup(d2_realm_hooks_play_ctl_obj)
    target_compile_definitions(d2_realm_hooks_play_ctl_obj PRIVATE D2_REALM_HOOKS_CTL_DAEMON=1 D2_REALM_HOOKS_COUNT_SENT=1)
    if(NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub")
        target_compile_definitions(d2_realm_hooks_play_ctl_obj PRIVATE D2_XPLAY_STUB_TEST=1)
    endif()
    add_executable(d2_realm_hooks_play_bin EXCLUDE_FROM_ALL
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_modern_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs}
        $<TARGET_OBJECTS:d2_realm_hooks_play_ctl_obj>)
    set_target_properties(d2_realm_hooks_play_bin PROPERTIES
        OUTPUT_NAME "diablo2_hooks_play"
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN"
        ENABLE_EXPORTS ON)
    target_link_options(d2_realm_hooks_play_bin PRIVATE "LINKER:--wrap=xp_send")
    target_link_libraries(d2_realm_hooks_play_bin PRIVATE SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m d2_mbedtls)
endif()
