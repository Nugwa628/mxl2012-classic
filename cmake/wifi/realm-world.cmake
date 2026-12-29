# d2_realm_world_test: run `cargo run -p xplay-world --example recording -- /tmp/rec.bin && d2_realm_world_test /tmp/rec.bin` (see RealmWorld.cpp for --real, --break, XPLAY_STANDIN_CHECK).
if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32)
    add_executable(d2_realm_world_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmWorld.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_realm_world_test)
    target_compile_definitions(d2_realm_world_test PRIVATE XPLAY_MEDIAN_MAP_PATH="${CMAKE_SOURCE_DIR}/xplay/core/maps/median.map")
    if(NOT D2_WIFI_PLAY)
        target_compile_definitions(d2_realm_world_test PRIVATE D2_WIFI_PLAY=1 D2_REALM_TEST_NO_WIFI=1)
        target_sources(d2_realm_world_test PRIVATE "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/WifiStream.cpp")
    endif()
    target_link_libraries(d2_realm_world_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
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
        -Wl,--wrap=_ZN8D2Client4UNIT7Missile13CreateMissileEP14D2SkillArgStrc
        -Wl,--wrap=_ZN8D2Client2UI2ui18LoadAllPanelAssetsEv
        -Wl,--wrap=_ZN8D2Client2UI2ui18FreeAllPanelAssetsEv
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx17ClearAllModeFlagsEP10D2UnitStrci
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx15LoadUnitModeCofEP10D2UnitStrci
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx19EnsureUnitCofLoadedEP10D2UnitStrcii
        -Wl,--wrap=_ZN8D2Common8DATATBLS8AnimTbls26AnimDataGetAnimDataForUnitEP10D2UnitStrcjjjP15D2InventoryStrc
        -Wl,--wrap=_ZN8D2Common8DATATBLS8AnimTbls27AnimDataSetAnimSpeedForUnitEP10D2UnitStrci
        -Wl,--wrap=_ZN8D2Client4UNIT7UnitSnd15PlayPlayerSoundEP10D2UnitStrct
        -Wl,--wrap=_ZN8D2Client4UNIT18SoundGetIdFromUnitEP10D2UnitStrc
        -Wl,--wrap=_ZN5D2CMP3SRC11SpriteCache15GetOrLoadSpriteEP13D2GfxDataStrcii
        -Wl,--wrap=_ZN8D2Client2UI4Text15PrintGameStringEPth
        -Wl,--wrap=_ZN8D2Client8_Message25RegisterEventHandlerBatchEPvP16D2UIFlagInitStrci
        -Wl,--wrap=_ZN8D2Client8_Message27UnregisterEventHandlerBatchEPvP16D2UIFlagInitStrci
        -Wl,--wrap=_ZN8D2Client20ExitGamePlayCutSceneEi
        -Wl,--wrap=_ZN5D2Win3Src9D2WinFont19GetStringPixelWidthEPti
        -Wl,--wrap=_ZN5D2Win3Src9D2WinFont20GetStringPixelWidthNEPti
        -Wl,--wrap=_ZN8D2Client2UI9MiniPanel13InitMiniPanelEv
        -Wl,--wrap=_ZN8D2Client2UI4Draw6InitUIEv
        -Wl,--wrap=_ZN8D2Client4GAME4Game8AllocActEhiij
        -Wl,--wrap=_ZN8D2Common7DUNGEON7Dungeon11AddRoomDataEP13D2DrlgActStrcjiiP10D2RoomStrc
        -Wl,--wrap=_ZN8D2Common7DUNGEON7Dungeon14RemoveRoomDataEP13D2DrlgActStrcjiiP10D2RoomStrc
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx21LoadMonsterCofArchiveEh
        -Wl,--wrap=_ZN8D2Client4UNIT5CUnit13UnitGetFromIdEij
        -Wl,--wrap=_ZN8D2Client4UNIT6Player15GetPlayerUnitUIEv
        -Wl,--wrap=_ZN8D2Client4UNIT6Player18UnitGetControlUnitEv
        -Wl,--wrap=_ZN8D2Client4UNIT22HandleStatUpdatePacketEjcjit
        -Wl,--wrap=_ZN8D2Client2UI8SpellSel12SetSkillSlotEiiii
        -Wl,--wrap=_ZN8D2Client6SKILLS9SkillsPal21ExecuteItemCastOnUnitEP10D2UnitStrcjiS3_t
        -Wl,--wrap=_ZN8D2Client6SKILLS9SkillsPal23ExecuteItemCastAtCoordsEP10D2UnitStrcjiiit
        -Wl,--wrap=_ZN8D2Client6SKILLS6Skills25ExecuteClientProgressFuncEP10D2UnitStrcS3_jiiih
        -Wl,--wrap=_ZN8D2Client6SKILLS6Skills29ExecuteClientProgressWithAuraEP10D2UnitStrcS3_jiiii
        -Wl,--wrap=_ZN8D2Client6SKILLS9SkillsBar17StopAndClearSoundEP10D2UnitStrcj
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx23PrecacheMonsterAllModesEii
        -Wl,--wrap=_ZN8D2Client4UNIT22HandleItemCursorAssignEP22D2SCmdSetSpellIconStrc)
    set_target_properties(d2_realm_world_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/realm-world-home/data" "${CMAKE_BINARY_DIR}/realm-world-home/config" "${CMAKE_BINARY_DIR}/realm-world-home/reg")
    d2_add_test(d2_realm_world_test d2_realm_world_test)
    set_tests_properties(d2_realm_world_test PROPERTIES SKIP_RETURN_CODE 77)
    set_property(TEST d2_realm_world_test APPEND PROPERTY ENVIRONMENT
        "HOME=${CMAKE_BINARY_DIR}/realm-world-home"
        "XDG_DATA_HOME=${CMAKE_BINARY_DIR}/realm-world-home/data"
        "XDG_CONFIG_HOME=${CMAKE_BINARY_DIR}/realm-world-home/config"
        "D2_REGISTRY=${CMAKE_BINARY_DIR}/realm-world-home/reg")
endif()
