# SPDX-License-Identifier: AGPL-3.0-or-later
# d2_warlock_tables_test  the state limit and the Warlock sidecar tables (WarlockTbls.h), on made-up tables.

if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32
   AND (NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub"))
    add_executable(d2_warlock_tables_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/WarlockTables.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_warlock_tables_test)
    target_link_libraries(d2_warlock_tables_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
        -Wl,--wrap=_ZN6D2Hell17CheckIfFileExistsEP17D2PoolManagerStrcPcPP13D2MPQFileStrci
        -Wl,--wrap=_ZN6D2Hell15D2FileCloseFileEP17D2PoolManagerStrcP13D2MPQFileStrc
        -Wl,--wrap=_ZN6D2Hell24D2FileAllocAndLoadD2FileEP17D2PoolManagerStrcPcPjS2_i)
    set_target_properties(d2_warlock_tables_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_warlock_tables_test d2_warlock_tables_test)
endif()
