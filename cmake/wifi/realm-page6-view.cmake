# SPDX-License-Identifier: AGPL-3.0-or-later
# d2_realm_page6_view_rules_test: pure geometry, hit squares, wrapping and scrollbar rules.
add_executable(d2_realm_page6_view_rules_test EXCLUDE_FROM_ALL
    "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmPage6ViewRules.cpp")
d2_win32posix_setup(d2_realm_page6_view_rules_test)
d2_add_test(d2_realm_page6_view_rules_test d2_realm_page6_view_rules_test)

# d2_realm_page6_view_panel_test: live charm panel behaviour in the made-up world, no game files.
if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32)
    add_executable(d2_realm_page6_view_panel_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmPage6ViewPanel.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_realm_page6_view_panel_test)
    if(NOT D2_WIFI_PLAY)
        target_compile_definitions(d2_realm_page6_view_panel_test PRIVATE D2_WIFI_PLAY=1 D2_REALM_TEST_NO_WIFI=1)
        target_sources(d2_realm_page6_view_panel_test PRIVATE "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/WifiStream.cpp")
    endif()
    target_link_libraries(d2_realm_page6_view_panel_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
        -Wl,--wrap=D2CRASH_ReportHalt
        -Wl,--wrap=_ZN10Win32Posix4Wifi3NowEv
        -Wl,--wrap=_ZN6D2Lang8StrTable8strtable15GetLocaleStringEt
        -Wl,--wrap=_ZN10Win32Posix4Wifi11ClientFaultEPKc
        -Wl,--wrap=_ZN8D2Client4GAME12HostMessages6HandleEPFvPvS2_ES2_S2_
        -Wl,--wrap=_ZN8D2Client4GAME12HostMessages9StepWorldEPFvvE
        -Wl,--wrap=_ZN8D2Client2UI2ui33ArchiveLoadOverlayImageUsedInGameEPc
        -Wl,--wrap=_ZN5D2gfx5D2GFX16DrawShiftedImageEP13D2GfxDataStrciiijj
        -Wl,--wrap=_ZN5D2Net3SRC6Client11IsConnectedEv
        -Wl,--wrap=_ZN5D2Net3SRC6Client23ExtractPacketSizeTo0xAEEPcj
        -Wl,--wrap=_ZN5D2Net3SRC6Client25ExtractPacketSizeFrom0xAEEPcj
        -Wl,--wrap=_ZN8D2Client4UNIT5CUnit13CreateMonsterEP23D2CreateMonsterUnitStrcPhS4_tsi
        -Wl,--wrap=xp_has_player_pages
        -Wl,--wrap=_ZN8D2Common8DATATBLS7TokTbls17GetGridDimensionsEiiP23D2GridScreenCoordinates
        -Wl,--wrap=_ZN8D2Client4GAME4Game13GetEntryIndexEv
        -Wl,--wrap=_ZN8D2Client4GAME3Msg27NET_D2GS_CLIENT_Send_ExternEPhi
        -Wl,--wrap=_ZN8D2Client4GAME3Msg11D2GSSendIntEhi
        -Wl,--wrap=_ZN8D2Client4GAME3Msg20D2GSSendIntIntIntIntEhiiii
        -Wl,--wrap=_ZN8D2Client4UNIT7UnitSnd15PlayPlayerSoundEP10D2UnitStrct
        -Wl,--wrap=_ZN8D2Client4UNIT18SoundGetIdFromUnitEP10D2UnitStrc
        -Wl,--wrap=_ZN8D2Client5Sound14SoundPlaySoundEjP10D2UnitStrciii
        -Wl,--wrap=_ZN5D2Win3Src9D2WinFont19SetAndReturnLastFontEi
        -Wl,--wrap=_ZN5D2Win3Src9D2WinFont9DrawText0EPt
        -Wl,--wrap=_Z18POSIX_SettingsFilev
        -Wl,--wrap=_ZN8D2Client4GAME4Game17ClearQueuedClicksEv
        -Wl,--wrap=_ZN8D2Client2UI9MiniPanel16PadListMiniPanelEPN10Win32Posix3Pad8SnapItemEi
        -Wl,--wrap=_ZN8D2Client2UI10ExtraPages11ListBonusesEbPPKNS1_9BonusLineE)
    set_target_properties(d2_realm_page6_view_panel_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_realm_page6_view_panel_test d2_realm_page6_view_panel_test)
endif()
