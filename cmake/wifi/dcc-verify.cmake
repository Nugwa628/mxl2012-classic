# SPDX-License-Identifier: AGPL-3.0-or-later
# d2_dcc_verify  headless C++ D2CMP offline verifier (DecompressAllFrames + EncodeRLE + 1.14d limits).

if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32)
    add_executable(d2_dcc_verify
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/DccVerify.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_dcc_verify)
    target_link_libraries(d2_dcc_verify PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m)
    set_target_properties(d2_dcc_verify PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
endif()
