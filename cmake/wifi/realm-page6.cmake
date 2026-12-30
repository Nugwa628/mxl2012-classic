# SPDX-License-Identifier: AGPL-3.0-or-later
# d2_realm_page6_rules_test: the page's messages, pace and moves as rules alone.
add_executable(d2_realm_page6_rules_test EXCLUDE_FROM_ALL
    "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmPage6Rules.cpp")
d2_win32posix_setup(d2_realm_page6_rules_test)
d2_add_test(d2_realm_page6_rules_test d2_realm_page6_rules_test)

# The realm's page 6 in the made-up world of d2_server_messages_test, no game files:
#   d2_realm_page6_messages_test  what a realm's server can send.
#   d2_realm_page6_items_test     the page's squares and the bonuses of its charms.
#   d2_realm_page6_bonuses_test   the list of what its charms give.
#   d2_realm_page6_game_test      the page through whole games, one after another.
#   d2_realm_page6_moves_test     the moves to and from it, with a server that is slow or says no.
# They have to hold without Wi-Fi play too, whose two functions the tests then bring themselves.
if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32)
    function(_realm_page6_test _name _file)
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
        target_link_libraries(${_name} PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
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
            ${ARGN})
        set_target_properties(${_name} PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
        d2_add_test(${_name} ${_name})
    endfunction()
    _realm_page6_test(d2_realm_page6_messages_test RealmPage6Messages
        -Wl,--wrap=_ZN8D2Client2UI10ExtraPages13HandleMessageEPKhi
        -Wl,--wrap=_ZN8D2Client4GAME11ModChannels8DispatchEtPKhi
        -Wl,--wrap=_ZN8D2Client4GAME11ModChannels5ResetEv
        -Wl,--wrap=_ZN8D2Client4GAME3Msg27NET_D2GS_CLIENT_Send_ExternEPhi
        -Wl,--wrap=xp_has_dev_menu
        -Wl,--wrap=xp_has_vendor_refresh
        -Wl,--wrap=xp_has_belt_refill)
    _realm_page6_test(d2_realm_page6_items_test RealmPage6Items
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx17ClearAllModeFlagsEP10D2UnitStrci
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx15LoadUnitModeCofEP10D2UnitStrci
        -Wl,--wrap=_ZN8D2Client6Cursor12UIInitCursorEi
        -Wl,--wrap=_ZN8D2Client8_Message25RegisterEventHandlerBatchEPvP16D2UIFlagInitStrci
        -Wl,--wrap=_ZN8D2Client4GAME3Msg14SendCreateGameEPcj
        -Wl,--wrap=_ZN8D2Common8DATATBLS7TokTbls17GetGridDimensionsEiiP23D2GridScreenCoordinates)
    _realm_page6_test(d2_realm_page6_bonuses_test RealmPage6Bonuses
        -Wl,--wrap=xp_has_player_pages
        -Wl,--wrap=_ZN8D2Client2UI9SkillDesc17BuildStatBuffDescEP10D2UnitStrcPtiijjji
        -Wl,--wrap=_ZN8D2Common11Environment28DrlgEnvGetPeriodOfDayFromActEP13D2DrlgActStrcPi
        -Wl,--wrap=_ZN3Fog6Memory17AllocServerMemoryEP17D2PoolManagerStrcmPcii
        -Wl,--wrap=_ZN3Fog6Memory19ReAllocServerMemoryEP17D2PoolManagerStrcPvmPcii
        -Wl,--wrap=_ZN3Fog6Memory16FreeServerMemoryEP17D2PoolManagerStrcPvPcii
        -Wl,--wrap=_ZN8D2Common8DATATBLS7TokTbls17GetGridDimensionsEiiP23D2GridScreenCoordinates)
    _realm_page6_test(d2_realm_page6_moves_test RealmPage6Moves
        -Wl,--wrap=xp_has_player_pages
        -Wl,--wrap=_ZN8D2Common8DATATBLS7TokTbls17GetGridDimensionsEiiP23D2GridScreenCoordinates
        -Wl,--wrap=_ZN8D2Client4GAME4Game13GetEntryIndexEv
        -Wl,--wrap=_ZN8D2Client4GAME3Msg27NET_D2GS_CLIENT_Send_ExternEPhi
        -Wl,--wrap=_ZN8D2Client4GAME3Msg11D2GSSendIntEhi
        -Wl,--wrap=_ZN8D2Client4GAME3Msg20D2GSSendIntIntIntIntEhiiii
        -Wl,--wrap=_ZN8D2Client4UNIT7UnitSnd15PlayPlayerSoundEP10D2UnitStrct
        -Wl,--wrap=_ZN8D2Client4UNIT18SoundGetIdFromUnitEP10D2UnitStrc)
    _realm_page6_test(d2_realm_page6_game_test RealmPage6Game
        -Wl,--wrap=xp_has_player_pages
        -Wl,--wrap=_ZN8D2Client4GAME3Msg14SendCreateGameEPcj
        -Wl,--wrap=_ZN8D2Client4GAME3Msg13SendGameLogonEsi
        -Wl,--wrap=_ZN8D2Client8_Message15MessageGameLoopEPFjjE
        -Wl,--wrap=_ZN8D2Client4UNIT5CUnit12FreeAllUnitsEv
        -Wl,--wrap=_ZN8D2Client8_Message25RegisterEventHandlerBatchEPvP16D2UIFlagInitStrci
        -Wl,--wrap=_ZN8D2Client8_Message27UnregisterEventHandlerBatchEPvP16D2UIFlagInitStrci
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx17ClearAllModeFlagsEP10D2UnitStrci
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx15LoadUnitModeCofEP10D2UnitStrci
        -Wl,--wrap=_ZN8D2Client6Cursor12UIInitCursorEi
        -Wl,--wrap=_ZN8D2Client6Cursor12UIFreeCursorEv
        -Wl,--wrap=_ZN8D2Client6Warden4InitEj
        -Wl,--wrap=_ZN8D2Client5Input5FrameEv
        -Wl,--wrap=_ZN8D2Client5Sound8SoundHdr4InitEi
        -Wl,--wrap=_ZN8D2Client5Sound8SoundHdr8ShutdownEv
        -Wl,--wrap=_ZN8D2Client5Sound8SoundHdr15ShutdownCleanupEv
        -Wl,--wrap=_ZN7D2Sound3Src10D2SoundSmp15FreeSoundBufferEj
        -Wl,--wrap=_ZN8D2Client2UI9MiniPanel13InitMiniPanelEv
        -Wl,--wrap=_ZN8D2Client2UI4Draw14LoadingsScreenEv
        -Wl,--wrap=_ZN8D2Client2UI4Draw8LoadGameEi
        -Wl,--wrap=_ZN8D2Client2UI4Draw18AdjustMemoryBudgetEP17D2PoolManagerStrci
        -Wl,--wrap=_ZN8D2Client2UI4Draw34GfxShutdownSpriteCacheAndCofSystemEi
        -Wl,--wrap=_ZN8D2Client2UI4Draw8FreeDrawEv
        -Wl,--wrap=_ZN8D2Client4GAME8PalShift7InitPalEv
        -Wl,--wrap=_ZN8D2Client4GAME8PalShift16FreeGamePalShiftEv
        -Wl,--wrap=_ZN5D2CMP7Pallete23PaletteInitItemPalettesEv
        -Wl,--wrap=_ZN5D2CMP3SRC11SpriteCache18CancelPendingLoadsEv
        -Wl,--wrap=_ZN5D2CMP3SRC11SpriteCache6UnlockEv
        -Wl,--wrap=_ZN8D2Client4Draw7Weather15FreeDC6GraphicsEv
        -Wl,--wrap=_ZN8D2Client4GAME6Record20SaveGameRecordToFileEv
        -Wl,--wrap=_ZN8D2Common8DATATBLS7TokTbls17GetGridDimensionsEiiP23D2GridScreenCoordinates)
endif()
