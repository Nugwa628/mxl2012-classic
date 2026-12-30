# SPDX-License-Identifier: AGPL-3.0-or-later
# d2_realm_devmenu_rules_test: the catalog parser, search, filters and layout as rules alone.
add_executable(d2_realm_devmenu_rules_test EXCLUDE_FROM_ALL
    "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmDevMenuRules.cpp"
    "${CMAKE_SOURCE_DIR}/Source/D2Client/UI/DevCatalog.cpp")
d2_win32posix_setup(d2_realm_devmenu_rules_test)
d2_add_test(d2_realm_devmenu_rules_test d2_realm_devmenu_rules_test)

#   d2_realm_mod_wire_test       the three mods' bytes, and the rune letters through the game's own conversion.
#   d2_realm_devmenu_panel_test  the dev menu itself in the made-up world of the page 6 tests, no game files.
if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32)
    function(_realm_devmenu_test _name _file)
        add_executable(${_name} EXCLUDE_FROM_ALL
            "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/${_file}.cpp"
            $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
            $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
            ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
        d2_modern_game_setup(${_name})
        if(NOT D2_WIFI_PLAY)
            target_compile_definitions(${_name} PRIVATE D2_WIFI_PLAY=1 D2_REALM_TEST_NO_WIFI=1)
            target_sources(${_name} PRIVATE "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/WifiStream.cpp")
        endif()
        target_link_libraries(${_name} PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m ${ARGN})
        set_target_properties(${_name} PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
        d2_add_test(${_name} ${_name})
    endfunction()
    _realm_devmenu_test(d2_realm_mod_wire_test RealmModWireRules)
    _realm_devmenu_test(d2_realm_devmenu_panel_test RealmDevMenuPanel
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
        -Wl,--wrap=_ZN8D2Common8DATATBLS7TokTbls17GetGridDimensionsEiiP23D2GridScreenCoordinates
        -Wl,--wrap=xp_has_dev_menu
        -Wl,--wrap=_ZN8D2Client4GAME3Msg27NET_D2GS_CLIENT_Send_ExternEPhi
        -Wl,--wrap=_ZN8D2Common8DATATBLS8DataTbls21ExperienceGetMaxLevelEi
        -Wl,--wrap=_ZN8D2Client8_Message25RegisterEventHandlerBatchEPvP16D2UIFlagInitStrci
        -Wl,--wrap=_ZN8D2Client8_Message27UnregisterEventHandlerBatchEPvP16D2UIFlagInitStrci
        -Wl,--wrap=_ZN8D2Client2UI10RealmBoxes12HasUnreadEndEv)
endif()
