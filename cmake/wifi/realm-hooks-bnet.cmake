# SPDX-License-Identifier: AGPL-3.0-or-later
# The chat server and the realm server over the realm library: d2_realm_hooks_bnet_test, with made-up frames for about a minute
# d2_realm_hooks_bnet_fuzz_test. Both against the scripted library, whose controls only that one has.
if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32
   AND (NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub"))
    add_executable(d2_realm_hooks_bnet_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmHooksBnet.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_realm_hooks_bnet_test)
    target_link_libraries(d2_realm_hooks_bnet_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
        -Wl,--wrap=D2CRASH_ReportHalt -Wl,--wrap=_ZN6D2Lang8StrTable8strtable15GetLocaleStringEt
        -Wl,--wrap=xp_send -Wl,--wrap=xp_recv -Wl,--wrap=xp_get_channel -Wl,--wrap=xp_close_channel -Wl,--wrap=_ZN3Fog6Memory17AllocClientMemoryEmPcii
        -Wl,--wrap=_ZN5D2Win3Src6D2Comp24AllocCharSelectComponentEjiPhPc
        -Wl,--wrap=_ZN5D2Win3Src6D2Comp19CreateCompositeUnitEP17D2CharSelCompStrcjjPhPc
        -Wl,--wrap=_ZN5D2Win3Src6D2Comp20DestroyCompositeUnitEP17D2CharSelCompStrci
        -Wl,--wrap=_ZN3Fog3Src10D2QSSocket7MCPSendEP14D2QSSocketStrcPct
        -Wl,--wrap=socket -Wl,--wrap=connect -Wl,--wrap=sendto -Wl,--wrap=getaddrinfo -Wl,--wrap=gethostbyname)
    set_target_properties(d2_realm_hooks_bnet_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_realm_hooks_bnet_test d2_realm_hooks_bnet_test)
    d2_add_test(d2_realm_hooks_bnet_fuzz_test d2_realm_hooks_bnet_test ARGS fuzz 50)
endif()
