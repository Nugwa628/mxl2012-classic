# d2_realm_page6_messages_test: what a realm's server can send, in the made-up world of d2_server_messages_test. No game files.
# It has to hold without Wi-Fi play too, whose two functions the test then brings itself.
if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32)
    add_executable(d2_realm_page6_messages_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmPage6Messages.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_realm_page6_messages_test)
    if(NOT D2_WIFI_PLAY)
        target_compile_definitions(d2_realm_page6_messages_test PRIVATE D2_WIFI_PLAY=1 D2_REALM_TEST_NO_WIFI=1)
        target_sources(d2_realm_page6_messages_test PRIVATE "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/WifiStream.cpp")
    endif()
    target_link_libraries(d2_realm_page6_messages_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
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
        -Wl,--wrap=_ZN8D2Client2UI10ExtraPages13HandleMessageEPKhi)
    set_target_properties(d2_realm_page6_messages_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_realm_page6_messages_test d2_realm_page6_messages_test)
endif()
