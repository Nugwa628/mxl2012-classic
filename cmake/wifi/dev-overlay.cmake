# SPDX-License-Identifier: AGPL-3.0-or-later

if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32
   AND (NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub"))
    set(_dev_overlay_tests "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests")

    add_library(d2_dev_overlay_release STATIC EXCLUDE_FROM_ALL "${_dev_overlay_tests}/DevOverlayRelease.cpp")
    set_target_properties(d2_dev_overlay_release PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    target_include_directories(d2_dev_overlay_release PRIVATE "${CMAKE_SOURCE_DIR}")
    target_compile_definitions(d2_dev_overlay_release PRIVATE D2_RELEASE_BUILD=1)

    add_executable(d2_dev_overlay_test EXCLUDE_FROM_ALL
        "${_dev_overlay_tests}/DevOverlayTest.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_dev_overlay_test)
    target_link_libraries(d2_dev_overlay_test PRIVATE d2_dev_overlay_release
        d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m)
    set_target_properties(d2_dev_overlay_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_dev_overlay_test d2_dev_overlay_test ARGS "$<TARGET_FILE:d2_dev_overlay_release>")
endif()
