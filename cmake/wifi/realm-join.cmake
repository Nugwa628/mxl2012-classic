# SPDX-License-Identifier: AGPL-3.0-or-later

# d2_realm_join_test: the join lane's test hooks and overrides, no game files.

if(COMMAND d2_win32posix_setup)
    add_executable(d2_realm_join_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmJoinTest.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Launch/Src/RealmWords.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Launch/Src/RealmBackend.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Net/Src/RealmLog.cpp")
    d2_win32posix_setup(d2_realm_join_test)
    target_link_libraries(d2_realm_join_test PRIVATE d2_xplay)
    target_compile_definitions(d2_realm_join_test PRIVATE D2_XPLAY_LINKED=1 "D2_SOURCE_ROOT=\"${CMAKE_SOURCE_DIR}\"")
    d2_add_test(d2_realm_join_test d2_realm_join_test)
endif()

# d2_realm_join_fixes_test: the engine's own presses against the scripted library, in the harness of d2_realm_hooks_bnet_test.
if(TARGET d2_realm_hooks_bnet_test)
    get_target_property(_join_sources d2_realm_hooks_bnet_test SOURCES)
    list(FILTER _join_sources EXCLUDE REGEX "RealmHooksBnet\\.cpp$")
    get_target_property(_join_libraries d2_realm_hooks_bnet_test LINK_LIBRARIES)
    add_executable(d2_realm_join_fixes_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmJoinFixesTest.cpp" ${_join_sources})
    d2_modern_game_setup(d2_realm_join_fixes_test)
    target_link_libraries(d2_realm_join_fixes_test PRIVATE ${_join_libraries})
    set_target_properties(d2_realm_join_fixes_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_realm_join_fixes_test d2_realm_join_fixes_test)
endif()
