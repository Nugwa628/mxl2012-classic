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

    if(TARGET d2_win32posix)
        add_executable(d2_realm_desktop_notouch_test EXCLUDE_FROM_ALL
            "${_desk_dir}/Tests/RealmDesktopNoTouchTest.cpp"
            "${_desk_dir}/Tests/WifiNoArchives.cpp"
            $<TARGET_OBJECTS:d2_win32posix_kernel>
            $<TARGET_OBJECTS:d2_win32posix>)
        d2_win32posix_setup(d2_realm_desktop_notouch_test)
        target_link_libraries(d2_realm_desktop_notouch_test PRIVATE SDL3::SDL3 Threads::Threads ${CMAKE_DL_LIBS} ${_posix_frameworks})
        set_source_files_properties("${_desk_dir}/Tests/RealmDesktopNoTouchTest.cpp" PROPERTIES
            COMPILE_OPTIONS "-include;${CMAKE_SOURCE_DIR}/Source/D2Headers/d2_platform.h")
        d2_add_test(d2_realm_desktop_notouch_test d2_realm_desktop_notouch_test)
    endif()
    if(TARGET d2_win32posix)  # the whole layer on SDL's dummy video driver
        add_executable(d2_realm_desktop_dialogs_test EXCLUDE_FROM_ALL
            "${_desk_dir}/Tests/RealmDesktopDialogsTest.cpp"
            "${_desk_dir}/Tests/WifiNoArchives.cpp"
            $<TARGET_OBJECTS:d2_win32posix_kernel> $<TARGET_OBJECTS:d2_win32posix>)
        d2_win32posix_setup(d2_realm_desktop_dialogs_test)
        target_link_libraries(d2_realm_desktop_dialogs_test PRIVATE SDL3::SDL3 Threads::Threads ${CMAKE_DL_LIBS} ${_posix_frameworks})
        d2_add_test(d2_realm_desktop_dialogs_test d2_realm_desktop_dialogs_test)
    endif()
endif()
