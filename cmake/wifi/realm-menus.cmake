# SPDX-License-Identifier: AGPL-3.0-or-later
# Realm menu unit tests (lane: menus). Build settings live in android/app-identity.cmake.

if(COMMAND d2_win32posix_setup)
    add_executable(d2_realm_menus_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmMenusTest.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Launch/Src/RealmWords.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Launch/Src/RealmBackend.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Net/Src/RealmLog.cpp")
    d2_win32posix_setup(d2_realm_menus_test)
    target_link_libraries(d2_realm_menus_test PRIVATE d2_xplay)
    target_compile_definitions(d2_realm_menus_test PRIVATE D2_XPLAY_LINKED=1)
    if(NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub")
        target_compile_definitions(d2_realm_menus_test PRIVATE D2_XPLAY_STUB_TEST=1)
    endif()
    d2_add_test(d2_realm_menus_test d2_realm_menus_test)
endif()
