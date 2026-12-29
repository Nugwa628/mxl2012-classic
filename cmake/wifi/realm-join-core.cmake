# SPDX-License-Identifier: AGPL-3.0-or-later
# d2_realm_join_core_bin  the whole game without a player: signs in, joins a game and takes commands from a file (RealmJoinCoreDriver.cpp).
if(D2_LINUX_MODERN AND TARGET d2_modern AND NOT CMAKE_HOST_WIN32)
    add_library(d2_realm_join_core_obj OBJECT EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmJoinCoreDriver.cpp"
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmJoinCoreCommands.cpp")
    d2_modern_game_setup(d2_realm_join_core_obj)
    target_include_directories(d2_realm_join_core_obj PRIVATE "${CMAKE_SOURCE_DIR}")
    add_executable(d2_realm_join_core_bin EXCLUDE_FROM_ALL
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_modern_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs}
        $<TARGET_OBJECTS:d2_realm_join_core_obj>)
    set_target_properties(d2_realm_join_core_bin PROPERTIES
        OUTPUT_NAME "diablo2_join_core"
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN"
        ENABLE_EXPORTS ON)
    target_link_options(d2_realm_join_core_bin PRIVATE
        "LINKER:--wrap=xp_send" "LINKER:--wrap=xp_recv" "LINKER:--wrap=xp_next_log"
        "LINKER:--wrap=_ZN8D2Client5Input11PadTestCallEv"
        "LINKER:--wrap=_ZN8D2Launch9MainMenus34AppModeLauncherReturnAppModeCallerEP15D2IniConfigStrc"
        "LINKER:--wrap=_ZN7D2Multi12OOGUtilities37AppModeMultiplayerReturnAppModeCallerEP15D2IniConfigStrc")
    target_link_libraries(d2_realm_join_core_bin PRIVATE SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m d2_mbedtls)
endif()
