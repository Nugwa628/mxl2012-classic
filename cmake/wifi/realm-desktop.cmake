# SPDX-License-Identifier: AGPL-3.0-or-later
if(COMMAND d2_win32posix_setup AND TARGET d2_win32posix_kernel AND TARGET SDL3::SDL3 AND NOT CMAKE_HOST_WIN32)
    set(_desk_dir "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix")
    find_package(Threads REQUIRED)
    add_executable(d2_realm_desktop_paths_test EXCLUDE_FROM_ALL
        "${_desk_dir}/Tests/RealmDesktopPathsTest.cpp"
        "${_desk_dir}/GameData.cpp"
        "${_desk_dir}/Phone.cpp"
        "${_desk_dir}/ModLibrary.cpp"
        "${_desk_dir}/PhoneSetupFiles.cpp"
        "${_desk_dir}/PhoneSetupSaves.cpp"
        "${_desk_dir}/StashFile.cpp"
        $<TARGET_OBJECTS:d2_win32posix_kernel>)
    d2_win32posix_setup(d2_realm_desktop_paths_test)
    target_link_libraries(d2_realm_desktop_paths_test PRIVATE SDL3::SDL3 Threads::Threads ${CMAKE_DL_LIBS})
    d2_add_test(d2_realm_desktop_paths_test d2_realm_desktop_paths_test)
endif()
