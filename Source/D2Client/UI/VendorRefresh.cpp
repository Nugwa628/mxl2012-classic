// SPDX-License-Identifier: AGPL-3.0-or-later
// The button that restocks a vendor's shop, on a server with the vendor-refresh mod (VendorRefresh.h).
#include "Source/D2Client/UI/VendorRefresh.h"

#include <cstdio>
#include <iterator>
#include <string>

#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/Game/ModChannels.h"
#include "Source/D2Client/UI/Inv.h"
#include "Source/D2Client/UI/ModWire.Rules.h"
#include "Source/D2Client/UI/Text.h"
#include "Source/D2Client/UI/npcmenu.h"
#include "Source/D2Client/UI/ui.h"
#include "Source/D2Lang/D2Lang.h"
#include "Source/D2Win/D2Win.h"
#include "Source/D2Win/Src/D2WinFont.h"
#include "Source/D2gfx/D2gfx.public.h"
#include "xplay/include/d2_xplay_client.h"

namespace D2Client::UI::VendorRefresh {

namespace {

ModWire::Cooldown gCooldown;
bool gPressed = false;

struct Box {
    int nLeft, nTop, nRight, nBottom;
    bool Contains(int nX, int nY) const { return nX >= nLeft && nX < nRight && nY >= nTop && nY < nBottom; }
};

// Left of the native buttons (from 0x74) and under the gold line.
Box CurrentBox() {
    const int nBottom = Inv::ScreenSizeY + Inv::gnPanelOffsetY;
    return {Inv::gnPanelOffsetX + 0x15, nBottom - 0x6c, Inv::gnPanelOffsetX + 0x71, nBottom - 0x41};
}

void Say(const std::string& sText) {
    uint16_t awText[256];
    D2Lang::toUnicode(awText, const_cast<char*>(sText.c_str()), static_cast<int32_t>(std::size(awText)));
    Text::PrintGameString(awText, 1);
}

}  // namespace

bool IsShown() {
#if D2_HOST_CHECKS
    // As Inv::PadIsTradeMode: buying or selling, with no repair or identify cursor.
    return D2Client::GAME::ModChannels::Has(XP_VENDOR_REFRESH_CHANNEL) && ui::GetUIFlag(UI_NPCSHOP) && ui::InvIsCurrentInventoryPage1Or2() &&
           !npcmenu::GetCurrentShopMode();
#else
    return false;
#endif
}

#if D2_BACKEND_POSIX
::Win32Posix::Pad::PadRect ButtonRect() {
    const Box t = CurrentBox();
    return {t.nLeft, t.nTop, t.nRight, t.nBottom};
}
#endif

void Draw() {
    if (!IsShown()) {
        return;
    }
    const Box t = CurrentBox();
    const uint32_t nLeftMs = gCooldown.RemainingMs(GetTickCount());
    char szText[32] = "Refresh";
    if (nLeftMs) {
        std::snprintf(szText, sizeof(szText), "Refresh %u.%us", (nLeftMs + 99) / 100 / 10, (nLeftMs + 99) / 100 % 10);
    }
    const uint8_t nBg = D2Win::Src::D2WinPalette::GetColorFromCurrentPallete(30, 30, 32);
    const uint8_t nBorder = D2Win::Src::D2WinPalette::GetColorFromCurrentPallete(227, 189, 116);
    D2gfx::D2GFX::DrawSolidRectAlpha(t.nLeft, t.nTop, t.nRight, t.nBottom, nBg, 230);
    D2gfx::D2GFX::DrawSolidRectAlpha(t.nLeft, t.nTop, t.nRight, t.nTop + 1, nBorder, 255);
    D2gfx::D2GFX::DrawSolidRectAlpha(t.nLeft, t.nBottom - 1, t.nRight, t.nBottom, nBorder, 255);
    D2gfx::D2GFX::DrawSolidRectAlpha(t.nLeft, t.nTop, t.nLeft + 1, t.nBottom, nBorder, 255);
    D2gfx::D2GFX::DrawSolidRectAlpha(t.nRight - 1, t.nTop, t.nRight, t.nBottom, nBorder, 255);
    const int nPrevFont = D2Win::Src::D2WinFont::SetAndReturnLastFont(6);
    uint16_t awText[32];
    D2Lang::toUnicode(awText, szText, static_cast<int32_t>(std::size(awText)));
    const int nW = D2Win::Src::D2WinFont::DrawText0(awText);
    const int nH = D2Win::Src::D2WinFont::GetCurrentFontHeight();
    D2Win::Src::D2WinFont::D2WinFontDrawText(awText, t.nLeft + (t.nRight - t.nLeft - nW) / 2, t.nTop + (t.nBottom - t.nTop + nH) / 2,
                                             nLeftMs ? 5 : 0, 0);
    D2Win::Src::D2WinFont::SetAndReturnLastFont(nPrevFont);
}

bool Click(int nX, int nY, bool bDown) {
    const bool bOurs = IsShown() && CurrentBox().Contains(nX, nY);
    if (!bDown) {
        const bool bTake = gPressed && bOurs;
        gPressed = false;
        return bTake;
    }
    gPressed = bOurs;
    if (!bOurs) {
        return false;
    }
#if D2_HOST_CHECKS
    const uint32_t nNow = GetTickCount();
    int nNpcGuid;
    if (!gCooldown.RemainingMs(nNow) && npcmenu::GetInteractedUnitGuid(&nNpcGuid)) {
        const ModWire::Frame t = ModWire::EncodeVendorRefreshRequest(static_cast<uint32_t>(nNpcGuid));
        if (D2Client::GAME::ModChannels::Send(XP_VENDOR_REFRESH_CHANNEL, t.aData, t.nLen)) {
            gCooldown.Arm(nNow);
        }
    }
#endif
    return true;
}

void Reset() {
    gCooldown = {};
    gPressed = false;
}

void HandleMessage(const uint8_t* pPayload, int nBytes) {
    ModWire::RerollReply t;
    if (!ModWire::DecodeVendorRefreshReply(pPayload, nBytes, &t)) {
        static bool bLogged = false;
        if (!bLogged) {
            std::fprintf(stderr, "vendor refresh: malformed reply of %d bytes\n", nBytes);
            bLogged = true;
        }
        return;
    }
    if (t.nStatus == ModWire::kRerollOk) {
        Inv::ResetHoverAndContextState();
        return;
    }
    if (t.nStatus == ModWire::kRerollRateLimited) {
        gCooldown.Arm(GetTickCount());
    }
    Say(ModWire::RerollFailureText(t));
}

}  // namespace D2Client::UI::VendorRefresh
