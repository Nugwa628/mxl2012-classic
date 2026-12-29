# SPDX-License-Identifier: AGPL-3.0-or-later
# The chat server and the realm server over the realm library: d2_realm_hooks_bnet_test, with made-up frames for about a minute
# d2_realm_hooks_bnet_fuzz_test. Both against the scripted library, whose controls only that one has.
if(D2_LINUX_MODERN AND TARGET d2_uni_objs AND TARGET d2_stack_test_main_obj AND NOT CMAKE_HOST_WIN32
   AND (NOT D2_XPLAY OR D2_XPLAY STREQUAL "stub"))
    add_executable(d2_realm_hooks_bnet_test EXCLUDE_FROM_ALL
        "${CMAKE_SOURCE_DIR}/Source/StormMac/Win32Posix/Tests/RealmHooksBnet.cpp"
        $<TARGET_OBJECTS:d2_modern_objs> $<TARGET_OBJECTS:d2_stack_test_main_obj>
        $<TARGET_OBJECTS:d2_uni_objs> $<TARGET_OBJECTS:d2_win32posix_kernel>
        ${_posix_rest_objs} $<TARGET_OBJECTS:d2_modern_link_deps> ${_media_objs} ${_ogl_objs})
    d2_modern_game_setup(d2_realm_hooks_bnet_test)
    target_link_libraries(d2_realm_hooks_bnet_test PRIVATE d2_mbedtls SDL3::SDL3 OpenGL::GL OpenGL::GLU Threads::Threads ${CMAKE_DL_LIBS} m
        -Wl,--wrap=D2CRASH_ReportHalt -Wl,--wrap=_ZN6D2Lang8StrTable8strtable15GetLocaleStringEt
        -Wl,--wrap=xp_send -Wl,--wrap=xp_recv -Wl,--wrap=xp_get_channel -Wl,--wrap=xp_close_channel -Wl,--wrap=_ZN3Fog6Memory17AllocClientMemoryEmPcii
        -Wl,--wrap=_ZN5D2Win3Src6D2Comp24AllocCharSelectComponentEjiPhPc
        -Wl,--wrap=_ZN5D2Win3Src6D2Comp19CreateCompositeUnitEP17D2CharSelCompStrcjjPhPc
        -Wl,--wrap=_ZN5D2Win3Src6D2Comp20DestroyCompositeUnitEP17D2CharSelCompStrci
        -Wl,--wrap=_ZN5D2Win3Src6D2Comp25SetSelectionAndAuraImagesEP3DC6S3_
        -Wl,--wrap=_ZN5D2Win3Src10D2WinImage8SetTextWEP12D2WinTextBoxPt
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox12ClearLineRowEP12D2WinTextBoxi
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox12ScrollToLineEP12D2WinTextBoxi
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox12SetLineColorEP12D2WinTextBoxii
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox13ClearAllLinesEP12D2WinTextBox
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox16SetLineCellTextAEP12D2WinTextBoxPcii
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox17SetScrollbarStyleEP12D2WinTextBoxi
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox22SetLineCellTextWDirectEP12D2WinTextBoxPtii
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox8AddLinesEP12D2WinTextBoxPtiib
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain16FormsFreeAnyFormEPP13D2ControlStrc
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain18FormsCreateAnyFormEP24FORMS_PredefinedFormStrc
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain22ControlSetEscapeButtonEP13D2ControlStrc
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox7SetTextEP12D2WinTextBoxPtibi
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox15SetTextFromAnsiEP12D2WinTextBoxPci
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain11MessagePumpEPFiiE
        -Wl,--wrap=_ZN5D2Win3Src12D2WinArchive12ImageLoadDC6EPci
        -Wl,--wrap=_ZN6D2Lang8StrTable8strtable17TablesLoadStringsEP17D2PoolManagerStrcPci
        -Wl,--wrap=_ZN6D2Lang8StrTable8strtable27StringTableFreeStringTablesEv
        -Wl,--wrap=_ZN7D2Sound3Src11D2SoundFast22InitSoundEffectBuffersEv
        -Wl,--wrap=_ZN7D2Sound3Src11D2SoundFast22FreeSoundEffectBuffersEv
        -Wl,--wrap=_ZN7D2Sound3Src11D2SoundFast11LoadWavFileEPc
        -Wl,--wrap=_ZN7D2Sound3Src11D2SoundFast15SetMusicEnabledEi
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain16SetControlActiveEP13D2ControlStrci
        -Wl,--wrap=_ZN3Fog3Src10D2QSSocket7MCPSendEP14D2QSSocketStrcPct
        -Wl,--wrap=_ZN11D2MCPClient10McpConnect11HasPeerNameEv
        -Wl,--wrap=_ZN3Fog20D2CheckExpansionGameEv
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain20ClearMessageLoopFlagEv
        -Wl,--wrap=_ZN8D2Launch9MainMenus11ShowTextBoxEPKcPFvvE
        -Wl,--wrap=_ZN8D2Launch9MainMenus14UIMenuMainMenuEv
        -Wl,--wrap=_ZN8D2Launch9MainMenus17SetPaletteForDrawEPcS1_
        -Wl,--wrap=_ZN5D2Win3Src9D2WinFont9DrawText0EPt
        -Wl,--wrap=_ZN5D2Win3Src6D2Comp16SetAnimationModeEP17D2CharSelCompStrci
        -Wl,--wrap=_ZN5D2Win3Src9D2WinMain17SetFocusedControlEP13D2ControlStrc
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox25SetScrollbarLinkedTextBoxEP12D2WinTextBoxS3_
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox21SetScrollbarCallbackBEP12D2WinTextBoxPFvP16D2UIMouseMsgStrcE
        -Wl,--wrap=_ZN5D2Win3Src12D2WinTextBox21SetTextFromAnsiSimpleEP12D2WinTextBoxPc
        -Wl,--wrap=socket -Wl,--wrap=connect -Wl,--wrap=sendto -Wl,--wrap=getaddrinfo -Wl,--wrap=gethostbyname)
    set_target_properties(d2_realm_hooks_bnet_test PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN" ENABLE_EXPORTS ON)
    d2_add_test(d2_realm_hooks_bnet_test d2_realm_hooks_bnet_test)
    d2_add_test(d2_realm_hooks_bnet_fuzz_test d2_realm_hooks_bnet_test ARGS fuzz 50)
endif()
