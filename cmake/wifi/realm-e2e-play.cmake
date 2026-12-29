# SPDX-License-Identifier: AGPL-3.0-or-later
# d2_realm_e2e_play_bin  the whole game without a player for end-to-end play (RealmE2ePlayDriver.cpp, RealmE2ePlayCommands.cpp).
if(D2_LINUX_MODERN AND TARGET d2_modern AND NOT CMAKE_HOST_WIN32)
    add_library(d2_realm_e2e_play_obj OBJECT EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmE2ePlayDriver.cpp"
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmE2ePlayCommands.cpp")
    d2_modern_game_setup(d2_realm_e2e_play_obj)
    target_include_directories(d2_realm_e2e_play_obj PRIVATE "${CMAKE_SOURCE_DIR}")
    add_executable(d2_realm_e2e_play_bin EXCLUDE_FROM_ALL
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_modern_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs}
        $<TARGET_OBJECTS:d2_realm_e2e_play_obj>)
    set_target_properties(d2_realm_e2e_play_bin PROPERTIES
        OUTPUT_NAME "diablo2_e2e_play"
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN"
        ENABLE_EXPORTS ON)
    target_link_options(d2_realm_e2e_play_bin PRIVATE
        "LINKER:--wrap=xp_send" "LINKER:--wrap=xp_recv" "LINKER:--wrap=xp_next_log"
        "LINKER:--wrap=_ZN8D2Client5Input11PadTestCallEv"
        "LINKER:--wrap=_ZN8D2Launch9MainMenus34AppModeLauncherReturnAppModeCallerEP15D2IniConfigStrc"
        "LINKER:--wrap=_ZN7D2Multi12OOGUtilities37AppModeMultiplayerReturnAppModeCallerEP15D2IniConfigStrc")
    target_link_libraries(d2_realm_e2e_play_bin PRIVATE SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m d2_mbedtls)
endif()

# The measuring parts alone: no game code and no game files.
if(COMMAND d2_add_test AND NOT WIN32)
    add_executable(d2_realm_e2e_play_selftest EXCLUDE_FROM_ALL "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmE2ePlayDriver.cpp")
    set_target_properties(d2_realm_e2e_play_selftest PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    target_compile_definitions(d2_realm_e2e_play_selftest PRIVATE D2_E2E_PLAY_SELFTEST)
    d2_add_test(d2_realm_e2e_play_selftest d2_realm_e2e_play_selftest)
    # Deferred, so it comes after the tree's own home for every test (cmake/tests.cmake) and wins over it.
    function(d2_realm_e2e_play_isolate)
        set(_home "${CMAKE_BINARY_DIR}/e2e-play-home")
        file(MAKE_DIRECTORY "${_home}/data" "${_home}/config" "${_home}/registry")
        set_property(TEST d2_realm_e2e_play_selftest APPEND PROPERTY ENVIRONMENT
            "HOME=${_home}" "XDG_DATA_HOME=${_home}/data" "XDG_CONFIG_HOME=${_home}/config" "D2_REGISTRY=${_home}/registry/Registry.ini")
    endfunction()
    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL d2_realm_e2e_play_isolate)
endif()
