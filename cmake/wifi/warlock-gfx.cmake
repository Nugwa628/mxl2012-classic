# SPDX-License-Identifier: AGPL-3.0-or-later
# d2_warlock_gfx_test  WarlockGfx nearest-radius fallback, NameTable (.txt/.bin), and Cleave timeline overlay hook.

if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32
   AND (NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub"))
    add_executable(d2_warlock_gfx_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/WarlockGfxTest.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_warlock_gfx_test)
    target_link_libraries(d2_warlock_gfx_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
        -Wl,--wrap=_ZN6D2Hell17CheckIfFileExistsEP17D2PoolManagerStrcPcPP13D2MPQFileStrci
        -Wl,--wrap=_ZN6D2Hell15D2FileCloseFileEP17D2PoolManagerStrcP13D2MPQFileStrc
        -Wl,--wrap=_ZN6D2Hell24D2FileAllocAndLoadD2FileEP17D2PoolManagerStrcPcPjS2_i
        -Wl,--wrap=_ZN5D2CMP3SRC11SpriteCache15GetOrLoadSpriteEP13D2GfxDataStrcii
        -Wl,--wrap=_ZN5D2gfx5D2GFX9DrawImageEP13D2GfxDataStrciiijP28D2GamePalShiftGreenBloodStrc
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx16HasOverlayOfTypeEP10D2UnitStrci
        -Wl,--wrap=_ZN8D2Client6Engine3Gfx16AddOverlayToUnitEP10D2UnitStrcjiijiii)
    set_target_properties(d2_warlock_gfx_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_warlock_gfx_test d2_warlock_gfx_test)
endif()
