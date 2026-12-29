# SPDX-License-Identifier: AGPL-3.0-or-later
# Package lane C++ unit tests: app identity, PC setup page, and backup label isolation.
if(COMMAND d2_win32posix_setup AND TARGET d2_win32posix_kernel AND NOT CMAKE_HOST_WIN32)
    set(_pkg_dir "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix")
    find_package(Threads REQUIRED)
    add_executable(d2_realm_package_test EXCLUDE_FROM_ALL
        "${_pkg_dir}/Tests/RealmPackageTest.cpp"
        "${_pkg_dir}/PhoneSetupPage.cpp"
        "${_pkg_dir}/PhoneSetupFiles.cpp"
        "${_pkg_dir}/PhoneSetupSaves.cpp"
        "${_pkg_dir}/PhoneSetupWords.cpp"
        "${_pkg_dir}/ModLibrary.cpp"
        "${_pkg_dir}/StashFile.cpp"
        $<TARGET_OBJECTS:d2_win32posix_kernel>)
    d2_win32posix_setup(d2_realm_package_test)
    target_link_libraries(d2_realm_package_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    d2_add_test(d2_realm_package_test d2_realm_package_test)
endif()
