# SPDX-License-Identifier: AGPL-3.0-or-later

# d2_realm_join_test: the join lane's test hooks and overrides, no game files.

if(COMMAND d2_win32posix_setup)
    add_executable(d2_realm_join_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmJoinTest.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Launch/Src/RealmWords.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Launch/Src/RealmBackend.cpp")
    d2_win32posix_setup(d2_realm_join_test)
    target_link_libraries(d2_realm_join_test PRIVATE d2_xplay)
    target_compile_definitions(d2_realm_join_test PRIVATE D2_XPLAY_LINKED=1 "D2_SOURCE_ROOT=\"${CMAKE_SOURCE_DIR}\"")
    d2_add_test(d2_realm_join_test d2_realm_join_test)
endif()
