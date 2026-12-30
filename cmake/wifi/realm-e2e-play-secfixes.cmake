# SPDX-License-Identifier: AGPL-3.0-or-later
# d2_realm_e2e_play_secfixes_test: values a hostile realm server puts into 0x27, 0x59, 0x5A, 0x8A and 0x8E.
if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32)
    add_executable(d2_realm_e2e_play_secfixes_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmE2ePlaySecFixesTest.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_realm_e2e_play_secfixes_test)
    target_link_libraries(d2_realm_e2e_play_secfixes_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
        -Wl,--wrap=D2CRASH_ReportHalt
        -Wl,--wrap=_ZN6D2Lang8StrTable8strtable15GetLocaleStringEt
        -Wl,--wrap=_ZN5D2Win3Src9D2WinFont9DrawText0EPt
        -Wl,--wrap=_ZN5D2Win3Src9D2WinFont20SetAndReturnLastFontEi
        -Wl,--wrap=_ZN5D2Win3Src9D2WinFont20GetStringPixelWidthNEPti
        -Wl,--wrap=_ZN5D2Win3Src9D2WinFont14WordWrapStringEPtPii
        -Wl,--wrap=_ZN8D2Client2UI4Text24HandleEventMessagePacketEP19D2SCmdSystemMsgStrc
        -Wl,--wrap=_ZN8D2Client4UNIT5CUnit12CreatePlayerEiiiiPc
        -Wl,--wrap=_ZN8D2Client4GAME6Roster16AllocRosterOtherEii
        -Wl,--wrap=_ZN8D2Client4GAME6Roster19FreeAllRosterPlayerEii)
    set_target_properties(d2_realm_e2e_play_secfixes_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_realm_e2e_play_secfixes_test d2_realm_e2e_play_secfixes_test)

    # Deferred: the shared test setup writes its own HOME and an empty D2_REGISTRY after this file.
    function(_realm_e2e_play_secfixes_env)
        set(_home "${CMAKE_BINARY_DIR}/test-home/d2_realm_e2e_play_secfixes_test")
        file(MAKE_DIRECTORY "${_home}/data" "${_home}/config")
        get_property(_env TEST d2_realm_e2e_play_secfixes_test PROPERTY ENVIRONMENT)
        list(FILTER _env EXCLUDE REGEX "^(HOME|XDG_DATA_HOME|XDG_CONFIG_HOME|D2_REGISTRY|ASAN_OPTIONS|UBSAN_OPTIONS)=")
        list(APPEND _env "HOME=${_home}" "XDG_DATA_HOME=${_home}/data" "XDG_CONFIG_HOME=${_home}/config"
            "D2_REGISTRY=${_home}/registry"
            "ASAN_OPTIONS=halt_on_error=1:detect_leaks=0:print_stacktrace=1"
            "UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=0")
        set_tests_properties(d2_realm_e2e_play_secfixes_test PROPERTIES ENVIRONMENT "${_env}")
    endfunction()
    if(NOT D2_TEST_LAUNCHER)
        cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _realm_e2e_play_secfixes_env)
    endif()
endif()
