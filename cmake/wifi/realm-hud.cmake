# SPDX-License-Identifier: AGPL-3.0-or-later
# The extra HUD lines and their settings (lane: HUD quick-wins):
#   d2_realm_hud_rules_test       the clock, area level and placement rules.
#   d2_realm_wave1_settings_test  the new ini keys and the Chat and Dev touch buttons.
if(COMMAND d2_win32posix_setup)
    add_executable(d2_realm_hud_rules_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmHudRules.cpp")
    d2_win32posix_setup(d2_realm_hud_rules_test)
    d2_add_test(d2_realm_hud_rules_test d2_realm_hud_rules_test)

    add_executable(d2_realm_wave1_settings_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmWave1Settings.cpp"
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/PadSettings.cpp"
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/TouchLogic.cpp"
        $<TARGET_OBJECTS:d2_win32posix_kernel>)
    d2_win32posix_setup(d2_realm_wave1_settings_test)
    find_package(Threads REQUIRED)
    target_link_libraries(d2_realm_wave1_settings_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    d2_add_test(d2_realm_wave1_settings_test d2_realm_wave1_settings_test)
endif()
