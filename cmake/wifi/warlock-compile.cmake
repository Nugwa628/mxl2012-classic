# SPDX-License-Identifier: AGPL-3.0-or-later
# d2_warlock_compile_test  headless -txt compiler, .bin verifier, and overlay priority 5000 < 5500 < 6000 test.

if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32
   AND (NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub"))
    add_executable(d2_warlock_compile_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/WarlockCompile.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_warlock_compile_test)
    target_link_libraries(d2_warlock_compile_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m)
    set_target_properties(d2_warlock_compile_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_warlock_compile_test d2_warlock_compile_test)
endif()
