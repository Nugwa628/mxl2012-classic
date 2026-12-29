# SPDX-License-Identifier: AGPL-3.0-or-later
# The game channel of the realm library in D2Net:
#   d2_realm_hooks_log_test  the library's lines in the game's log, against a made-up library.
if(COMMAND d2_win32posix_setup)
    add_executable(d2_realm_hooks_log_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmHooksGameLog.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Net/Src/RealmLog.cpp")
    d2_win32posix_setup(d2_realm_hooks_log_test)
    find_package(Threads REQUIRED)
    target_link_libraries(d2_realm_hooks_log_test PRIVATE Threads::Threads)
    d2_add_test(d2_realm_hooks_log_test d2_realm_hooks_log_test)
endif()

# The ways out of a realm game, in the whole engine without game files. After realm-page6.cmake's model.
if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32 AND NOT "${D2_XPLAY}" STREQUAL "rust")
    add_executable(d2_realm_hooks_ends_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmHooksGameEnds.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_realm_hooks_ends_test)
    target_link_libraries(d2_realm_hooks_ends_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
        -Wl,--wrap=D2CRASH_ReportHalt
        -Wl,--wrap=GetTickCount
        -Wl,--wrap=xp_recv
        -Wl,--wrap=xp_send
        -Wl,--wrap=_ZN10Win32Posix3Pad14SetTouchScreenEm
        -Wl,--wrap=_ZN8D2Client4GAME11RealmTables4SendEv
        -Wl,--wrap=_ZN8D2Client8_Message15MessageGameLoopEPFjjE
        -Wl,--wrap=_ZN8D2Client8_Message25RegisterEventHandlerBatchEPvP16D2UIFlagInitStrci
        -Wl,--wrap=_ZN8D2Client8_Message27UnregisterEventHandlerBatchEPvP16D2UIFlagInitStrci
        -Wl,--wrap=_ZN6D2Lang8StrTable8strtable15GetLocaleStringEt
        -Wl,--wrap=_ZN5D2gfx5D2GFX7GetHwndEv
        -Wl,--wrap=_ZN8D2Client2UI2ui17CloseActivePanelsEii
        -Wl,--wrap=_ZN8D2Client4UNIT5CUnit14GetCurrentRoomEv
        -Wl,--wrap=_ZN5D2gfx5D2GFX10BeginSceneEijjj
        -Wl,--wrap=_ZN5D2Win3Src9D2WinFont20SetAndReturnLastFontEi
        -Wl,--wrap=_ZN5D2Win3Src9D2WinFont9DrawText0EPt
        -Wl,--wrap=_ZN5D2Win3Src9D2WinFont20GetCurrentFontHeightEv
        -Wl,--wrap=_ZN5D2Win3Src9D2WinFont17D2WinFontDrawTextEPtiiii
        -Wl,--wrap=_ZN5D2Win3Src12D2WinPalette26GetColorFromCurrentPalleteEhhh
        -Wl,--wrap=_ZN5D2gfx5D2GFX18DrawSolidRectAlphaEiiiijj
        -Wl,--wrap=_ZN8D2Launch3Src10RealmWords22ErrorWordsFromXpReasonEijNS1_8PlatformE
        -Wl,--wrap=_ZN5Storm21SMsgBreakHandlerChainEPv)
    set_target_properties(d2_realm_hooks_ends_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_realm_hooks_ends_test d2_realm_hooks_ends_test)
endif()
