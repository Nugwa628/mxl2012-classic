# SPDX-License-Identifier: AGPL-3.0-or-later
# d2_realm_stash_test: the bigger stash on a realm that shares it, and "Send to Stash". No game files, after realm-page6.cmake's model.
if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32)
    add_executable(d2_realm_stash_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmStashTest.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_realm_stash_test)
    if(NOT D2_WIFI_PLAY)
        target_compile_definitions(d2_realm_stash_test PRIVATE D2_WIFI_PLAY=1 D2_REALM_TEST_NO_WIFI=1)
        target_sources(d2_realm_stash_test PRIVATE "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/WifiStream.cpp")
    endif()
    target_link_libraries(d2_realm_stash_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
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
        -Wl,--wrap=_ZN8D2Client4GAME3Msg27NET_D2GS_CLIENT_Send_ExternEPhi
        -Wl,--wrap=xp_has_shared_stash
        -Wl,--wrap=xp_has_stash_send
        -Wl,--wrap=_ZN8D2Common8DATATBLS7TokTbls17GetGridDimensionsEiiP23D2GridScreenCoordinates
        -Wl,--wrap=_ZN8D2Client4GAME4Game14CheckExpansionEv
        -Wl,--wrap=_ZN8D2Client4GAME4Game15GetD2GSGameTypeEv
        -Wl,--wrap=_ZN8D2Client4GAME3Msg23D2GSSendShortShortShortEhsss
        -Wl,--wrap=_ZN9StashFile4IsOnERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE
        -Wl,--wrap=_ZN8D2Common9INVENTORY9Inventory15GetUnitAndXAndYEP15D2InventoryStrciiPiS4_ih
        -Wl,--wrap=_ZN8D2Common5Units20GetInventoryRecordIdEP10D2UnitStrchi
        -Wl,--wrap=_ZN6D2Game6PLAYER12SharedStacks9FindPlaceEtPN9StashWire3TabEPi
        -Wl,--wrap=_ZN8D2Client2UI3Inv25InitializeiInventoryPagesEv
        -Wl,--wrap=_ZN3Fog6Source5SFile18SFileOpenFileThunkEPcPP13D2MPQFileStrc
        -Wl,--wrap=_ZN3Fog6Source5SFile22ErrorManagerFCloseFileEP13D2MPQFileStrc
        -Wl,--wrap=_ZN8D2Client4Core7Archive14ImageLoadDC6ExEPci
        -Wl,--wrap=_ZN8D2Client4Core7Archive16DC6FreeAndDeleteEP3DC6
        -Wl,--wrap=_Z16GetAsyncKeyStatei
        -Wl,--wrap=_ZN8D2Client6Cursor13GetCursorItemEv
        -Wl,--wrap=_ZN8D2Client2UI5Panel17CalcBeltSlotIndexEP16D2UIMouseMsgStrc
        -Wl,--wrap=_ZN8D2Common5ITEMS5Items25CheckItemsTxtTransmogrifyEP10D2UnitStrc
        -Wl,--wrap=_ZN8D2Common5ITEMS5Items9IsUseableEP10D2UnitStrc
        -Wl,--wrap=_ZN8D2Common5ITEMS5Items8IsUniqueEP10D2UnitStrc
        -Wl,--wrap=_ZN8D2Common8DATATBLS8ItemTbls12ItemsGetLineEj
        -Wl,--wrap=_ZN8D2Common8DATATBLS7TokTbls16GetInvDimensionsEiiP28D2InventoryScreenCoordinates
        -Wl,--wrap=_ZN8D2Common8DATATBLS7TokTbls17GetBodyDimensionsEiiP20D2InventoryEntryStrcj
        -Wl,--wrap=_ZN6D2Game6PLAYER12SharedStacks6ListOfEN9StashWire3TabE)
    set_target_properties(d2_realm_stash_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_realm_stash_test d2_realm_stash_test)
endif()
