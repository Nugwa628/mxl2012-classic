# SPDX-License-Identifier: AGPL-3.0-or-later
# d2_warlock_wire_test  channel 12 wide states, E1/E2 wire handling, payload limits and WarlockPetUI success overlay.

if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32
   AND (NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub"))
    add_executable(d2_warlock_wire_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/WarlockWireTest.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_warlock_wire_test)
    target_link_libraries(d2_warlock_wire_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
        -Wl,--wrap=_ZN5D2Net3SRC9RealmLink8IsActiveEv
        -Wl,--wrap=_ZN5D2Net3SRC6Client12SetConnectedEi
        -Wl,--wrap=_ZN8D2Client4UNIT5CUnit13UnitGetFromIdEij
        -Wl,--wrap=_ZN8D2Client4UNIT9PlrSkills20StatesSetStateOnUnitEP10D2UnitStrcj
        -Wl,--wrap=_ZN8D2Client4UNIT9PlrSkills21StatesDispatchSetFuncEP10D2UnitStrcj
        -Wl,--wrap=_ZN8D2Client4UNIT9PlrSkills21StatesDispatchRemFuncEP10D2UnitStrcj
        -Wl,--wrap=_ZN8D2Client4UNIT9PlrSkills19RemoveStateFromUnitEP10D2UnitStrcj
        -Wl,--wrap=_ZN8D2Client4UNIT9PlrSkills21D2GSHandleAddSTatUnitEP10D2UnitStrcP16D2StatListExStrcjjjj
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx16HasOverlayOfTypeEP10D2UnitStrci
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx16AddOverlayToUnitEP10D2UnitStrcjiijiii)
    set_target_properties(d2_warlock_wire_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_warlock_wire_test d2_warlock_wire_test)
endif()
