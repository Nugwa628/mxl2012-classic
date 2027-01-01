# SPDX-License-Identifier: AGPL-3.0-or-later
# By hand, in xplay/: cargo run -p xplay-world --example recording -- /tmp/rec.bin, then d2_realm_world_test /tmp/rec.bin.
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
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx26AnimResetMonsterFrameCacheEP10D2UnitStrc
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
        -Wl,--wrap=_ZN8D2Client2UI4Text24HandleEventMessagePacketEP19D2SCmdSystemMsgStrc
        -Wl,--wrap=_ZN8D2Client2UI7npcmenu26HandleNpcInteractionPacketEhiPch
        -Wl,--wrap=_ZN8D2Client4GAME3Msg14D2GSSendIntIntEhii
        -Wl,--wrap=_ZN8D2Client5Sound14SoundPlaySoundEjP10D2UnitStrciii
        -Wl,--wrap=_ZN8D2Client4UNIT22HandleItemCursorAssignEP22D2SCmdSetSpellIconStrc)
    set_target_properties(d2_realm_world_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    # The recording is made where cargo and the realm's crates are; elsewhere the test skips, or fails with D2_REALM_WORLD_REQUIRED=1.
    set(_recording)
    set(_d2_cargo_hints)
    if(DEFINED ENV{CARGO_HOME} AND NOT "$ENV{CARGO_HOME}" STREQUAL "")
        list(APPEND _d2_cargo_hints "$ENV{CARGO_HOME}/bin")
    endif()
    if(DEFINED ENV{HOME} AND NOT "$ENV{HOME}" STREQUAL "")
        list(APPEND _d2_cargo_hints "$ENV{HOME}/.cargo/bin")
    endif()
    find_program(_d2_cargo_exe cargo HINTS ${_d2_cargo_hints})
    set(_no_cargo 1)
    if(_d2_cargo_exe)
        execute_process(COMMAND "${_d2_cargo_exe}" +1.99.1 --version RESULT_VARIABLE _no_cargo OUTPUT_QUIET ERROR_QUIET)
    endif()
    if(NOT _no_cargo AND EXISTS "${CMAKE_SOURCE_DIR}/../d2-proto/crates/d2-gs/Cargo.toml")
        set(_recording "${CMAKE_BINARY_DIR}/realm-world.bin")
        get_filename_component(_d2_cargo_dir "${_d2_cargo_exe}" DIRECTORY)
        set(_env "CARGO_TARGET_DIR=${CMAKE_BINARY_DIR}/realm-world-cargo")
        if(DEFINED ENV{PATH} AND NOT "$ENV{PATH}" STREQUAL "")
            list(APPEND _env "PATH=${_d2_cargo_dir}:$ENV{PATH}")
        else()
            list(APPEND _env "PATH=${_d2_cargo_dir}:/usr/bin:/bin")
        endif()
        foreach(_home CARGO_HOME:.cargo RUSTUP_HOME:.rustup)
            string(REPLACE ":" ";" _home "${_home}")
            list(GET _home 0 _name)
            list(GET _home 1 _folder)
            if(DEFINED ENV{${_name}})
                list(APPEND _env "${_name}=$ENV{${_name}}")
            else()
                list(APPEND _env "${_name}=$ENV{HOME}/${_folder}")
            endif()
        endforeach()
        add_test(NAME d2_realm_world_recording
            COMMAND "${CMAKE_COMMAND}" -E env ${_env} "${_d2_cargo_exe}" +1.99.1 run --locked -p xplay-world --example recording -- "${_recording}"
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/xplay")
        set_tests_properties(d2_realm_world_recording PROPERTIES LABELS unit FIXTURES_SETUP realm_world TIMEOUT 1200)
    endif()
    d2_add_test(d2_realm_world_test d2_realm_world_test ARGS ${_recording})
    set_tests_properties(d2_realm_world_test PROPERTIES SKIP_RETURN_CODE 77 FIXTURES_REQUIRED realm_world)
endif()
