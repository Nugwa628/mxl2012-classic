// SPDX-License-Identifier: AGPL-3.0-or-later
// The keyboard's own keys for the extra features (HotKeys.h).
#include "Source/D2Client/Input/HotKeys.h"

#if D2_BACKEND_POSIX

#include <stdint.h>

#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/Input/PadGame.h"
#include "Source/D2Client/Message.h"
#include "Source/D2Client/UI/BeltRefill.h"
#include "Source/D2Client/UI/DevMenu.h"
#include "Source/D2Client/UI/EscMenu.h"
#include "Source/D2Client/UI/HudExtras.h"
#include "Source/D2Client/UI/ui.h"
#include "Source/D2gfx/D2gfx.public.h"
#include "Source/Storm/Storm.h"
#include "Source/StormMac/Win32Posix/Win32PosixPad.h"

namespace D2Client::Input::HotKeys {

namespace {

// Does what the virtual key is bound to; false when it is nothing of ours in this game.
bool Act(uint32_t nKey, bool bRepeat) {
    const ::Win32Posix::Pad::Settings& tSettings = ::Win32Posix::Pad::GetSettings();
    if (nKey == 0 || IsTextEntryActive()) {
        return false;
    }
    if (nKey == tSettings.nDevMenuKey && UI::DevMenu::IsAvailable()) {
        if (!bRepeat) {
            UI::DevMenu::Toggle();
        }
    } else if (nKey == tSettings.nBeltRefillKey && UI::BeltRefill::IsAvailable()) {
        if (!bRepeat) {
            UI::BeltRefill::Toggle();
        }
    } else if (nKey == tSettings.nStatsKey) {
        if (!bRepeat) {
            UI::HudExtras::ToggleStats();
        }
    } else {
        return false;
    }
    return true;
}

void __stdcall OnKeyDown(D2UIMouseMsgStrc* pMsg) {
    if (!Act(static_cast<uint32_t>(pMsg->nWParam), (pMsg->uLParam.nLParam & (1u << 30)) != 0)) {
        return;
    }
    pMsg->bHandled = 1;
    pMsg->dwResult = 0;
    // A key down is dispatched twice, as the message and as the key the game's bindings hang on: one break ends each.
    Storm::SMsgBreakHandlerChain(pMsg);
    Storm::SMsgBreakHandlerChain(pMsg);
}

D2UIFlagInitStrc s_tHandler = {0, 0x100, &OnKeyDown};

}  // namespace

// The game's snapshot of the handlers takes this one away when the game is left.
void StartGame() {
    _Message::RegisterEventHandlerBatch(D2gfx::D2GFX::GetHwnd(), &s_tHandler, 1);
}

}  // namespace D2Client::Input::HotKeys

#endif  // D2_BACKEND_POSIX
