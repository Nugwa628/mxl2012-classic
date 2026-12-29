# Page-6 charm tab view geometry and 256-item grid snap tests.
# SPDX-License-Identifier: AGPL-3.0-or-later
add_executable(d2_realm_page6_view_test EXCLUDE_FROM_ALL
    "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmPage6ViewTest.cpp")
d2_win32posix_setup(d2_realm_page6_view_test)
d2_add_test(d2_realm_page6_view_test d2_realm_page6_view_test)
