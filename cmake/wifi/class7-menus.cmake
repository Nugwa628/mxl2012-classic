# SPDX-License-Identifier: AGPL-3.0-or-later
# Campfire and Edition-3 hero creation. The test includes MainMenus.cpp, so its object stays out of the link.

if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32
   AND (NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub"))
    add_executable(d2_class7_menus_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmClass7Menus.cpp"
        "$<FILTER:$<TARGET_OBJECTS:d2_modern_objs>,EXCLUDE,/MainMenus\\.cpp\\.o>"
        $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_class7_menus_test)
    target_link_libraries(d2_class7_menus_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
        -Wl,--wrap=_ZN3Fog20D2CheckExpansionGameEv
        -Wl,--wrap=_ZN8D2Launch7CharSel16GetPreferedRealmEv
        -Wl,--wrap=_ZN8D2Launch7CharSel18FreeAllCharEntriesEv
        -Wl,--wrap=_ZN8D2Launch7CharSel19FreeCachedRealmDataEv
        -Wl,--wrap=_ZN11D2MCPClient10McpConnect11HasPeerNameEv
        -Wl,--wrap=_ZN11D2MCPClient10McpConnect17GetD2GSJoinResultEv
        -Wl,--wrap=_ZN11D2MCPClient10McpConnect7FreeMCPEv
        -Wl,--wrap=_ZN11D2MCPClient10McpConnect14SendCharCreateEPcjj
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain11MessagePumpEPFiiE
        -Wl,--wrap=_ZN6D2Lang9toUnicodeEPtPci
        -Wl,--wrap=_ZN6D2Lang8StrTable8strtable15GetLocaleStringEt
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain18FormsCreateAnyFormEP24FORMS_PredefinedFormStrc
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain16FormsFreeAnyFormEPP13D2ControlStrc
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain16SetControlActiveEP13D2ControlStrci
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain17SetControlVisibleEP13D2ControlStrci
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain17SetFocusedControlEP13D2ControlStrc
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain16SetUnsetFlag0x08EP13D2ControlStrci
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain22ControlSetEscapeButtonEP13D2ControlStrc
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain23FormsSetGlobalFormImageEP13D2ControlStrci
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain16SetBackgroundDC6EP3DC6
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain16SetCursorVisibleEi
        -Wl,--wrap=_ZN5D2Win3Src12D2WinPalette11LoadPaletteEPcS2_
        -Wl,--wrap=_ZN5D2Win3Src12D2WinArchive12ImageLoadDC6EPci
        -Wl,--wrap=_ZN5D2Win3Src12D2WinArchive14ImageFreeImageEP3DC6
        -Wl,--wrap=_ZN5D2Win3Src12D2WinEditBox12SetMaxLengthEP12D2WinEditBoxi
        -Wl,--wrap=_ZN5D2Win3Src12D2WinEditBox17SetFilterCallbackEP12D2WinEditBoxPFiS3_iPcE
        -Wl,--wrap=_ZN5D2Win3Src12D2WinEditBox17SetChangeCallbackEP12D2WinEditBoxPFiPvE
        -Wl,--wrap=_ZN5D2Win3Src12D2WinEditBox22FormsTextInputGetValueEP13D2ControlStrc
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox7SetTextEP12D2WinTextBoxPtibi
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox15SetTextFromAnsiEP12D2WinTextBoxPci
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox13ClearAllLinesEP12D2WinTextBox
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox14SetLinePaddingEP12D2WinTextBoxii
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox17GetScrollPositionEP12D2WinTextBox
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox19GetVisibleLineCountEP12D2WinTextBox
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox12ScrollToLineEP12D2WinTextBoxi
        -Wl,--wrap=_ZN5D2Win3Src10D2WinImage8SetTextWEP12D2WinTextBoxPt
        -Wl,--wrap=_ZN5D2Win3Src11D2WinButton10SetPressedEP11D2WinButtoni
        -Wl,--wrap=_ZN5D2Win3Src11D2WinButton15SetTextWithFontEP11D2WinButtoniPti
        -Wl,--wrap=_ZN5D2Win15GetCurrentStateEP14D2WinAnimImage
        -Wl,--wrap=_ZN5D2Win19TryAdvanceToPlayingEP14D2WinAnimImage
        -Wl,--wrap=_ZN7D2Sound3Src11D2SoundFast22FadeOutAllSoundEffectsEv
        -Wl,--wrap=_ZN7D2Sound3Src11D2SoundFast15PlaySoundEffectEPh
        -Wl,--wrap=xp_sp_server_available)
    set_target_properties(d2_class7_menus_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_class7_menus_test d2_class7_menus_test)
endif()
