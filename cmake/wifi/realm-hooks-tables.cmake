# SPDX-License-Identifier: AGPL-3.0-or-later

if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32
   AND (NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub"))
    add_executable(d2_realm_hooks_tables_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmHooksTables.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_realm_hooks_tables_test)
    target_compile_definitions(d2_realm_hooks_tables_test PRIVATE
        XPLAY_MEDIAN_MAP_PATH="${CMAKE_SOURCE_DIR}/xplay/core/maps/median.map")
    target_link_libraries(d2_realm_hooks_tables_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
        -Wl,--wrap=D2CRASH_ReportHalt
        -Wl,--wrap=xp_set_tables
        -Wl,--wrap=_ZN8D2Client8_Message15MessageGameLoopEPFjjE
        -Wl,--wrap=_ZN3Fog6Source5SFile18SFileOpenFileThunkEPcPP13D2MPQFileStrc
        -Wl,--wrap=_ZN8D2Client5Sound8SoundHdr16GetTxtSoundsSizeEv)
    set_target_properties(d2_realm_hooks_tables_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_realm_hooks_tables_test d2_realm_hooks_tables_test ENV "ASAN_OPTIONS=detect_leaks=0" ARGS unit)
    d2_add_test(d2_realm_hooks_tables_real_test d2_realm_hooks_tables_test DATA SKIP_REGULAR_EXPRESSION "SKIP:" ENV "ASAN_OPTIONS=detect_leaks=0" ARGS real)
    # The same on the mod's files, with the counts of median.map: XPLAY_MEDIAN_MPQ_DIR=<folder> ctest ...
    d2_add_test(d2_realm_hooks_tables_median_test d2_realm_hooks_tables_test DATA SKIP_REGULAR_EXPRESSION "SKIP:" ENV "ASAN_OPTIONS=detect_leaks=0" ARGS median)
endif()
