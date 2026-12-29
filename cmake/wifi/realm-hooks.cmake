# SPDX-License-Identifier: AGPL-3.0-or-later
# The game channel of the realm library in D2Net:
#   d2_realm_hooks_log_test  the library's lines in the game's log, against a made-up library.
if(COMMAND d2_win32posix_setup)
    add_executable(d2_realm_hooks_log_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmHooksGameLog.cpp"
        "${CMAKE_SOURCE_DIR}/Source/D2Net/Src/RealmLog.cpp")
    d2_win32posix_setup(d2_realm_hooks_log_test)
    find_package(Threads REQUIRED)
    target_link_libraries(d2_realm_hooks_log_test PRIVATE Threads::Threads)
    d2_add_test(d2_realm_hooks_log_test d2_realm_hooks_log_test)
endif()
