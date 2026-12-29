# SPDX-License-Identifier: AGPL-3.0-or-later
if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32)
    set(_e2e_safe_wraps
        -Wl,--wrap=D2CRASH_ReportHalt
        -Wl,--wrap=_ZN6D2Lang8StrTable8strtable15GetLocaleStringEt
        -Wl,--wrap=_ZN8D2Client2UI2ui33ArchiveLoadOverlayImageUsedInGameEPc
        -Wl,--wrap=_ZN5D2gfx5D2GFX16DrawShiftedImageEP13D2GfxDataStrciiijj
        -Wl,--wrap=_ZN8D2Client2UI2ui18LoadAllPanelAssetsEv
        -Wl,--wrap=_ZN8D2Client2UI2ui18FreeAllPanelAssetsEv
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx17ClearAllModeFlagsEP10D2UnitStrci
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx26AnimResetMonsterFrameCacheEP10D2UnitStrc
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx15LoadUnitModeCofEP10D2UnitStrci
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx19EnsureUnitCofLoadedEP10D2UnitStrcii
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx23PrecacheMonsterAllModesEii
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx21LoadMonsterCofArchiveEh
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
        -Wl,--wrap=_ZN8D2Client4GAME3Msg14D2GSSendIntIntEhii
        -Wl,--wrap=_ZN8D2Client4GAME3Msg27NET_D2GS_CLIENT_Send_ExternEPhi
        -Wl,--wrap=_ZN5D2Win3Src12D2WinArchive12ImageLoadDC6EPci
        -Wl,--wrap=_ZN7D2Sound3Src11D2SoundFast22InitSoundEffectBuffersEv
        -Wl,--wrap=_ZN7D2Sound3Src11D2SoundFast22FreeSoundEffectBuffersEv
        -Wl,--wrap=_ZN7D2Sound3Src11D2SoundFast11LoadWavFileEPc
        -Wl,--wrap=_ZN7D2Sound3Src11D2SoundFast15SetMusicEnabledEi)

    function(_realm_e2e_safe_add _name _file)
        add_executable(${_name} EXCLUDE_FROM_ALL
            "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/${_file}"
            $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
            $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
            ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
        d2_modern_game_setup(${_name})
        target_link_libraries(${_name} PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
            ${_e2e_safe_wraps} ${ARGN})
        set_target_properties(${_name} PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
        d2_add_test(${_name} ${_name}
            ENV "ASAN_OPTIONS=halt_on_error=1:detect_leaks=0:print_stacktrace=1"
                "UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=0")
    endfunction()

    function(_realm_e2e_safe_finalize_env)
        foreach(_name IN ITEMS d2_realm_e2e_safe_hostile_engine_test d2_realm_e2e_safe_hostile_quic_test)
            if(TEST ${_name})
                get_property(_env TEST ${_name} PROPERTY ENVIRONMENT)
                set(_home "${CMAKE_BINARY_DIR}/test-home/${_name}")
                string(REGEX REPLACE "(^|;)D2_REGISTRY=(;|$)" "\\1D2_REGISTRY=${_home}/registry\\2" _env "${_env}")
                set_tests_properties(${_name} PROPERTIES ENVIRONMENT "${_env}")
            endif()
        endforeach()
    endfunction()

    _realm_e2e_safe_add(d2_realm_e2e_safe_hostile_engine_test RealmE2eSafeHostileEngine.cpp)

    if(D2_XPLAY STREQUAL "rust")
        _realm_e2e_safe_add(d2_realm_e2e_safe_hostile_quic_test RealmE2eSafeHostileQuic.cpp)
        set_tests_properties(d2_realm_e2e_safe_hostile_quic_test PROPERTIES
            SKIP_REGULAR_EXPRESSION "SKIP:"
            TIMEOUT 300)
    endif()

    if(NOT D2_TEST_LAUNCHER AND NOT WIN32)
        cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _realm_e2e_safe_finalize_env)
    endif()
endif()
