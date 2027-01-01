# SPDX-License-Identifier: AGPL-3.0-or-later

if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32
   AND (NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub"))
    add_executable(d2_class7_unit_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmClass7Unit.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_class7_unit_test)
    target_link_libraries(d2_class7_unit_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
        -Wl,--wrap=_ZN8D2Client4UNIT5CUnit22GetConfirmedTargetUnitEP10D2UnitStrc
        -Wl,--wrap=_ZN8D2Common5Units27SetTargetUnitForDynamicUnitEP10D2UnitStrcS2_
        -Wl,--wrap=_ZN8D2Common5Stats7StatsEx15GetStatsByStateEP10D2UnitStrcj
        -Wl,--wrap=_ZN8D2Common5Stats7StatsEx22D2AddStatToStatsListExEP16D2StatListExStrcjit
        -Wl,--wrap=_ZN8D2Common6Skills20GetStateTransformGfxEP10D2UnitStrcPjPiS4_Pci
        -Wl,--wrap=_ZN6D2Lang8StrTable8strtable15GetLanguageCodeEv
        -Wl,--wrap=_ZN8D2Common4Chat5AllocEP17D2PoolManagerStrcPci
        -Wl,--wrap=_ZN8D2Common4Chat15SetLanguageCodeEP15D2HoverTextStrch)
    set_target_properties(d2_class7_unit_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_class7_unit_test d2_class7_unit_test)
endif()
