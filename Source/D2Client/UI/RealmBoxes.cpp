// SPDX-License-Identifier: AGPL-3.0-or-later
// In-game Online Realm panel and error boxes (RealmBoxes.h).
#include "Source/D2Client/UI/RealmBoxes.h"

#include <algorithm>
#include <bitset>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/Engine/Cursor.h"
#include "Source/D2Client/Message.h"
#include "Source/D2Client/UI/EscMenu.h"
#include "Source/D2Client/UI/WideLayout.h"
#include "Source/D2Client/UI/ui.h"
#include "Source/D2Lang/D2Lang.h"
#include "Source/D2Launch/Src/RealmBackend.h"
#include "Source/D2Launch/Src/RealmWords.h"
#include "Source/D2Net/Src/RealmGame.h"
#include "Source/Storm/Storm.h"
#include "xplay/include/d2_xplay_client.h"
#include "Source/D2Win/D2Win.h"
#include "Source/D2Win/Src/D2WinFont.h"
#include "Source/D2gfx/D2gfx.public.h"

#if D2_BACKEND_POSIX
#include "Source/StormMac/Win32Posix/Phone.h"
#endif

namespace D2Client::UI::RealmBoxes {

namespace RW = D2Launch::Src::RealmWords;
namespace RB = D2Launch::Src::RealmBackend;
namespace RealmGame = D2Net::SRC::RealmGame;

namespace {

enum class Shown { None, Panel, Error };

struct BoxState {
    Shown eShown = Shown::None;
    RealmGame::End tEnd = {};
    uint32_t nReadGame = 0;  // the game whose end was put away
    uint32_t nShownTick = 0;
    uint64_t nScreenNum = 0;
    int nFocus = 0;
    bool bHandlers = false;
    bool bDown = false;
    std::bitset<256> tTaken;  // the keys and buttons whose press a box took, by their virtual key
    bool bTakeUp = false;     // the release that both of the game's ways are asked about
};

BoxState gBox;

constexpr uint32_t kNewBoxMs = 500;  // what the player was doing when the box came does not put it away

RW::Platform CurrentPlatform() {
#if D2_BACKEND_POSIX
    return Phone::HasLibrary() ? RW::Platform::Phone : RW::Platform::Desktop;
#else
    return RW::Platform::Desktop;
#endif
}

std::vector<uint16_t> Wide(const std::string& sText) {
    std::vector<uint16_t> aText(sText.size() + 1);
    D2Lang::toUnicode(aText.data(), const_cast<char*>(sText.c_str()), static_cast<int32_t>(aText.size()));
    return aText;
}

void DrawCenteredLine(int nX, int nY, int nFont, int nColor, const std::string& sText) {
    D2Win::Src::D2WinFont::SetAndReturnLastFont(nFont);
    std::vector<uint16_t> aText = Wide(sText);
    const int nW = D2Win::Src::D2WinFont::DrawText0(aText.data());
    const int nH = D2Win::Src::D2WinFont::GetCurrentFontHeight();
    D2Win::Src::D2WinFont::D2WinFontDrawText(aText.data(), nX - nW / 2, nY + nH, nColor, 0);
}

void DrawBoxFrame(int nLeft, int nTop, int nRight, int nBottom) {
    const uint8_t nBg = D2Win::Src::D2WinPalette::GetColorFromCurrentPallete(10, 10, 12);
    const uint8_t nBorder = D2Win::Src::D2WinPalette::GetColorFromCurrentPallete(227, 189, 116);
    D2gfx::D2GFX::DrawSolidRectAlpha(nLeft, nTop, nRight, nBottom, nBg, 220);
    D2gfx::D2GFX::DrawSolidRectAlpha(nLeft, nTop, nRight, nTop + 2, nBorder, 255);
    D2gfx::D2GFX::DrawSolidRectAlpha(nLeft, nBottom - 2, nRight, nBottom, nBorder, 255);
    D2gfx::D2GFX::DrawSolidRectAlpha(nLeft, nTop, nLeft + 2, nBottom, nBorder, 255);
    D2gfx::D2GFX::DrawSolidRectAlpha(nRight - 2, nTop, nRight, nBottom, nBorder, 255);
}

void Dismiss() {
    if (GetTickCount() - gBox.nShownTick >= kNewBoxMs) {
        ClosePanel();
    }
}

void Take(D2UIMouseMsgStrc* pMsg) {
    pMsg->bHandled = 1;
    pMsg->dwResult = 0;
    Storm::SMsgBreakHandlerChain(pMsg);
}

void __stdcall OnDown(D2UIMouseMsgStrc* pMsg) {
    gBox.bDown = true;
    Take(pMsg);
}

void __stdcall OnUp(D2UIMouseMsgStrc* pMsg) {
    if (std::exchange(gBox.bDown, false)) {
        Take(pMsg);
#if D2_BACKEND_POSIX
        if (pMsg->nWParam & Win32Posix::Pad::kOwnCancelFlag) {
            return;
        }
#endif
        Dismiss();
    }
}

void __stdcall OnTaken(D2UIMouseMsgStrc* pMsg) { Take(pMsg); }

// The virtual key of a message. A wheel has none.
uint8_t KeyOf(const D2UIMouseMsgStrc* pMsg) {
    switch (pMsg->uMsg) {
        case 0x204: case 0x205: case 0x206: return 2;
        case 0x207: case 0x208: case 0x209: return 4;
        case 0x20b: case 0x20c: case 0x20d: return static_cast<uint8_t>(4 + ((pMsg->nWParam >> 16) & 3));
        default: return static_cast<uint8_t>(pMsg->nWParam);
    }
}

void __stdcall OnPress(D2UIMouseMsgStrc* pMsg) {
    gBox.tTaken.set(KeyOf(pMsg));
    Take(pMsg);
}

// What was pressed before the box came is let go in the game, or it would hold on there.
void __stdcall OnRelease(D2UIMouseMsgStrc* pMsg) {
    const uint8_t nKey = KeyOf(pMsg);
    gBox.bTakeUp = gBox.tTaken[nKey];
    gBox.tTaken.reset(nKey);
    if (gBox.bTakeUp) {
        Take(pMsg);
    }
}

void __stdcall OnReleasedKey(D2UIMouseMsgStrc* pMsg) {
    if (gBox.bTakeUp) {
        Take(pMsg);
    }
}

bool IsWayOn(const D2UIMouseMsgStrc* pMsg) { return pMsg->nWParam == 0x1b || pMsg->nWParam == 0xd; }

// The game asks for the message and then for the key: only the second puts the box away, or the game would hear of it.
void __stdcall OnKey(D2UIMouseMsgStrc* pMsg) {
    Take(pMsg);
    if (IsWayOn(pMsg)) {
        Dismiss();
    }
}

D2UIFlagInitStrc s_aHandlers[] = {
    {0, 0x201, &OnDown}, {0, 0x203, &OnDown}, {0, 0x202, &OnUp},
    {0, 0x204, &OnPress}, {0, 0x206, &OnPress}, {0, 0x205, &OnRelease},
    {0, 0x207, &OnPress}, {0, 0x209, &OnPress}, {0, 0x208, &OnRelease},
    {0, 0x20b, &OnPress}, {0, 0x20d, &OnPress}, {0, 0x20c, &OnRelease},
    {0, 0x20a, &OnTaken}, {0, 0x20e, &OnTaken},
    {0, 0x100, &OnPress}, {0, 0x104, &OnPress}, {0, 0x101, &OnRelease}, {0, 0x105, &OnRelease},
    {0, 0x102, &OnTaken}, {0, 0x103, &OnTaken}, {0, 0x106, &OnTaken}, {0, 0x107, &OnTaken},
};

// Each key by itself, as the game's panels ask for it: down and up.
std::vector<D2UIFlagInitStrc>& KeyHandlers() {
    static std::vector<D2UIFlagInitStrc> a = [] {
        std::vector<D2UIFlagInitStrc> aAll;
        for (int32_t nKey = 0; nKey < 256; nKey++) {
            aAll.push_back({3, nKey, &OnKey});
            aAll.push_back({2, nKey, &OnReleasedKey});
        }
        return aAll;
    }();
    return a;
}

void Listen(bool bOn) {
    if (bOn == gBox.bHandlers) {
        return;
    }
    gBox.bHandlers = bOn;
    gBox.bDown = false;
    gBox.tTaken.reset();
    gBox.bTakeUp = false;
    const auto pfn = bOn ? _Message::RegisterEventHandlerBatch : _Message::UnregisterEventHandlerBatch;
    pfn(D2gfx::D2GFX::GetHwnd(), s_aHandlers, static_cast<int32_t>(std::size(s_aHandlers)));
    pfn(D2gfx::D2GFX::GetHwnd(), KeyHandlers().data(), static_cast<int32_t>(KeyHandlers().size()));
}

void Show(Shown eShown, const RealmGame::End& tEnd) {
    gBox.eShown = eShown;
    gBox.tEnd = tEnd;
    gBox.nFocus = 0;
    gBox.nShownTick = GetTickCount();
    gBox.nScreenNum++;
    Listen(true);
}

}  // namespace

std::string PanelSummaryLine(const std::string& sRealm, const std::string& sAccount, RW::Platform ePlatform) {
    (void)ePlatform;
    const std::string sR = sRealm.empty() ? "Median XL Realm" : sRealm;
    const std::string sA = sAccount.empty() ? "Signed in" : ("Account: " + sAccount);
    return sR + " - " + sA + ". Online characters are saved on the realm server.";
}

RW::Rect ComputeBoxRect(int nScreenW, int nScreenH) {
    const int nW = nScreenW > 0 ? nScreenW : 800;
    const int nH = nScreenH > 0 ? nScreenH : 600;
    const int nBoxW = (std::min)(520, (std::max)(240, nW - 40));
    const int nBoxH = (std::min)(260, (std::max)(180, nH - 40));
    return {(nW - nBoxW) / 2, (nH - nBoxH) / 2, nBoxW, nBoxH};
}

bool IsOurs() {
    return RealmGame::IsOurs();  // until the connection is shut down, so also after the channel's end
}

bool HasUnreadEnd() {
    const RealmGame::End tEnd = RealmGame::GetEnd();
    return IsOurs() && tEnd.nReason != XP_REASON_NONE && tEnd.nGame != gBox.nReadGame;
}

void Frame() {
    if (!IsOurs()) {
        if (gBox.eShown != Shown::None) {
            ClosePanel();
        }
        return;
    }
    const RealmGame::End tEnd = RealmGame::GetEnd();
    if (HasUnreadEnd() && (gBox.eShown != Shown::Error || gBox.tEnd.nReason != tEnd.nReason)) {
        Show(Shown::Error, tEnd);
    }
}

void OpenPanel() {
    if (IsOurs()) {
        Show(Shown::Panel, {});
    }
}

void ClosePanel() {
    if (gBox.eShown == Shown::Error) {
        gBox.nReadGame = gBox.tEnd.nGame;
    }
    if (gBox.eShown != Shown::None) {
        gBox.eShown = Shown::None;
        gBox.nScreenNum++;
        Listen(false);
    }
}

bool IsOpen() {
    return gBox.eShown != Shown::None;
}

uint64_t ScreenNumber() {
    return gBox.eShown == Shown::None ? 0 : gBox.nScreenNum * 0x9E3779B97F4A7C15;
}

void Draw() {
    if (gBox.eShown == Shown::None) {
        return;
    }
    const RW::Rect rc = ComputeBoxRect(ui::ScreenSizeX, Inv::ScreenSizeY);
    const int nLeft = rc.nX;
    const int nTop = rc.nY;
    const int nRight = rc.nX + rc.nWidth;
    const int nBottom = rc.nY + rc.nHeight;
    const int nCenterX = rc.nX + rc.nWidth / 2;
    const int nMaxTextW = rc.nWidth - 40;
    DrawBoxFrame(nLeft, nTop, nRight, nBottom);

    auto fnWidth = [](const std::string& s) {
        D2Win::Src::D2WinFont::SetAndReturnLastFont(5);
        return D2Win::Src::D2WinFont::DrawText0(Wide(s).data());
    };
    auto fnTitleWidth = [](const std::string& s) {
        D2Win::Src::D2WinFont::SetAndReturnLastFont(2);
        return D2Win::Src::D2WinFont::DrawText0(Wide(s).data());
    };

    if (gBox.eShown == Shown::Panel) {
        DrawCenteredLine(nCenterX, nTop + 20, 2, 7, "Online Realm");
        int nY = nTop + 68;
        const std::string sLine1 = RB::ActiveBackend().CurrentRealmName() + " - " + RB::ActiveBackend().CurrentAccount();
        for (const std::string& s : RW::WrapLines(sLine1, nMaxTextW, fnWidth)) {
            DrawCenteredLine(nCenterX, nY, 5, 0, s);
            nY += 22;
        }
        nY += 8;
        for (const std::string& s : RW::WrapLines("Your character is saved on the realm server.", nMaxTextW, fnWidth)) {
            DrawCenteredLine(nCenterX, nY, 5, 0, s);
            nY += 22;
        }
        nY += 8;
        for (const std::string& s : RW::WrapLines("Licenses and source code are under Online Realm on the title menu.", nMaxTextW, fnWidth)) {
            DrawCenteredLine(nCenterX, nY, 5, 7, s);
            nY += 22;
        }
        DrawCenteredLine(nCenterX, nBottom - 40, 5, 7, CurrentPlatform() == RW::Platform::Phone ? "Tap to go back." : "Press Escape or Return to go back.");
    } else {
        const RW::Message tMsg = RW::ErrorWordsFromXpReason(gBox.tEnd.nReason, gBox.tEnd.nDetail, CurrentPlatform());
        int nY = nTop + 20;
        for (const std::string& s : RW::WrapLines(tMsg.sTitle, nMaxTextW, fnTitleWidth)) {
            DrawCenteredLine(nCenterX, nY, 2, 1, s);
            nY += 26;
        }
        nY += 22;
        for (const std::string& sP : tMsg.aParagraphs) {
            for (const std::string& s : RW::WrapLines(sP, nMaxTextW, fnWidth)) {
                if (nY + 22 < nBottom - 46) {
                    DrawCenteredLine(nCenterX, nY, 5, 0, s);
                }
                nY += 22;
            }
            nY += 8;
        }
        DrawCenteredLine(nCenterX, nBottom - 40, 5, 7, CurrentPlatform() == RW::Platform::Phone ? "Tap to continue." : "Press Escape or Return to continue.");
    }
}

#if D2_BACKEND_POSIX
bool StepPad(const Win32Posix::Pad::Intent& tIntent, uint64_t /*nNowMs*/) {
    namespace Pad = Win32Posix::Pad;
    if (gBox.eShown == Shown::None) {
        return false;
    }
    if (Pad::IsPressed(tIntent, Pad::kCmdMenuBack) || Pad::IsPressed(tIntent, Pad::kCmdMenuClose) ||
        Pad::IsPressed(tIntent, Pad::kCmdMenuSelect)) {
        Dismiss();
    }
    return true;
}
#endif

uint32_t __stdcall StepEndScreen(uint32_t /*nTurn*/) {
#if D2_BACKEND_POSIX
    namespace Pad = Win32Posix::Pad;
#endif
    if (!HasUnreadEnd()) {
        ClosePanel();
#if D2_BACKEND_POSIX
        Pad::ReleasePointer();
        Pad::ResetTouch();
        Pad::ResetPad();
#endif
        return 1;
    }
    Frame();
#if D2_BACKEND_POSIX
    Pad::SetTouchScreen(ScreenNumber());
    Pad::Intent tIntent;
    const uint64_t nNowMs = Pad::NowMs();
    Pad::ReadIntent(Pad::kContextMenu, nNowMs, &tIntent);
    StepPad(tIntent, nNowMs);
#endif
    if (D2gfx::D2GFX::BeginScene(1, 0, 0, 0)) {
        D2Win::Src::D2WinPalette::DrawSetOrReloadPalleteMain();
        D2gfx::D2GFX::DrawSolidRectEx(0, 0, ui::ScreenSizeX, Inv::ScreenSizeY, D2Win::Src::D2WinPalette::GetColorFromCurrentPallete(0, 0, 0), DRAW_SOLID);
        Draw();
        Cursor::DrawCursor();
        D2gfx::D2GFX::EndScene();
    }
    return 0;
}

}  // namespace D2Client::UI::RealmBoxes
