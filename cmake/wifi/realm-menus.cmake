# SPDX-License-Identifier: AGPL-3.0-or-later
# Realm menu unit tests (lane: menus). Registered automatically via cmake/tests.cmake glob.
if(COMMAND d2_win32posix_setup)
    add_executable(d2_realm_menus_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmMenusTest.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Launch/Src/RealmWords.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Launch/Src/RealmBackend.cpp")
    d2_win32posix_setup(d2_realm_menus_test)
    d2_add_test(d2_realm_menus_test d2_realm_menus_test)
endif()
