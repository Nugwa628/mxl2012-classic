# SPDX-License-Identifier: AGPL-3.0-or-later
# Realm menu build settings and unit tests (lane: menus). Registered automatically via cmake/tests.cmake glob.

# Single build setting for the AGPL-3.0-or-later Corresponding Source URL shown in Licenses & Source.
# A release build without a valid URL is refused at configure time and marked non-releasable in C++.
set(D2_SOURCE_URL "" CACHE STRING "Public Corresponding Source URL for AGPL-3.0-or-later (required for release builds)")
option(D2_RELEASE_BUILD "Refuse to configure a release build when required settings such as D2_SOURCE_URL are missing" OFF)

if(D2_RELEASE_BUILD)
    if(NOT D2_SOURCE_URL MATCHES "^https?://[^ ]+$")
        message(FATAL_ERROR "D2_RELEASE_BUILD=ON requires -DD2_SOURCE_URL=https://... (AGPL-3.0-or-later Corresponding Source URL)")
    endif()
endif()

if(TARGET d2_modern_objs)
    target_compile_definitions(d2_modern_objs PRIVATE "D2_SOURCE_URL=\"${D2_SOURCE_URL}\"")
    if(D2_RELEASE_BUILD)
        target_compile_definitions(d2_modern_objs PRIVATE D2_RELEASE_BUILD=1)
    endif()
endif()

if(COMMAND d2_win32posix_setup)
    add_executable(d2_realm_menus_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmMenusTest.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Launch/Src/RealmWords.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Launch/Src/RealmBackend.cpp")
    d2_win32posix_setup(d2_realm_menus_test)
    target_link_libraries(d2_realm_menus_test PRIVATE d2_xplay)
    target_compile_definitions(d2_realm_menus_test PRIVATE
        D2_XPLAY_LINKED=1
        "D2_SOURCE_URL=\"${D2_SOURCE_URL}\"")
    if(D2_RELEASE_BUILD)
        target_compile_definitions(d2_realm_menus_test PRIVATE D2_RELEASE_BUILD=1)
    endif()
    if(NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub")
        target_compile_definitions(d2_realm_menus_test PRIVATE D2_XPLAY_STUB_TEST=1)
    endif()
    d2_add_test(d2_realm_menus_test d2_realm_menus_test)
endif()
