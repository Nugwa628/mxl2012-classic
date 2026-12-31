# SPDX-License-Identifier: AGPL-3.0-or-later

if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32
   AND (NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub"))
    add_executable(d2_class7_ui_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmClass7Ui.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_class7_ui_test)
    target_link_libraries(d2_class7_ui_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
        -Wl,--wrap=_ZN8D2Client4Core7Archive14ImageLoadDC6ExEPci
        -Wl,--wrap=_ZN8D2Client4Core7Archive16DC6FreeAndDeleteEP3DC6
        -Wl,--wrap=_ZN8D2Client4UNIT6Player15GetPlayerUnitUIEv
        -Wl,--wrap=_ZN8D2Client4UNIT5CUnit13UnitGetFromIdEij
        -Wl,--wrap=_ZN8D2Client2UI4Text13ShowNpcDialogEP10D2UnitStrctj
        -Wl,--wrap=_ZN5D2gfx5D2GFX9DrawImageEP13D2GfxDataStrciiijP28D2GamePalShiftGreenBloodStrc
        -Wl,--wrap=_ZN6D2Lang8StrTable8strtable15GetLocaleStringEt)
    set_target_properties(d2_class7_ui_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_class7_ui_test d2_class7_ui_test)
endif()
