// SPDX-License-Identifier: AGPL-3.0-or-later
// In-game Online Realm panel and error boxes (RealmBoxes.h).
#include "Source/D2Client/UI/RealmBoxes.h"

#include <algorithm>
#include <string>
#include <vector>

#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/UI/WideLayout.h"
#include "Source/D2Client/UI/ui.h"
#include "Source/D2Lang/D2Lang.h"
#include "Source/D2Launch/Src/RealmBackend.h"
#include "Source/D2Launch/Src/RealmWords.h"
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

namespace {

enum class Shown { None, Panel, Error };

struct BoxState {
    Shown eShown = Shown::None;
    RW::RealmError eError = RW::RealmError::None;
    int32_t nXpReason = XP_REASON_NONE;
    uint64_t nScreenNum = 0;
    int nFocus = 0;
};

BoxState gBox;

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
    const int nBoxW = std::min(520, std::max(240, nW - 40));
    const int nBoxH = std::min(260, std::max(180, nH - 40));
    return {(nW - nBoxW) / 2, (nH - nBoxH) / 2, nBoxW, nBoxH};
}

bool IsOurs() {
    return RB::ActiveBackend().IsInRealmGame();
}

void Frame() {
    if (!IsOurs()) {
        if (gBox.eShown != Shown::None) {
            ClosePanel();
        }
        return;
    }
    const int32_t nXpReason = RB::ActiveBackend().PollInGameXpReason();
    if (nXpReason != XP_REASON_NONE) {
        gBox.eShown = Shown::Error;
        gBox.nXpReason = nXpReason;
        gBox.eError = RW::RealmErrorFromXpReason(nXpReason);
        gBox.nFocus = 0;
        gBox.nScreenNum++;
        return;
    }
    const RW::RealmError eErr = RB::ActiveBackend().PollInGameError();
    if (eErr != RW::RealmError::None) {
        gBox.eShown = Shown::Error;
        gBox.nXpReason = XP_REASON_NONE;
        gBox.eError = eErr;
        gBox.nFocus = 0;
        gBox.nScreenNum++;
    }
}

void OpenPanel() {
    if (!IsOurs()) {
        return;
    }
    gBox.eShown = Shown::Panel;
    gBox.eError = RW::RealmError::None;
    gBox.nXpReason = XP_REASON_NONE;
    gBox.nFocus = 0;
    gBox.nScreenNum++;
}

void ClosePanel() {
    if (gBox.eShown != Shown::None) {
        gBox.eShown = Shown::None;
        gBox.eError = RW::RealmError::None;
        gBox.nXpReason = XP_REASON_NONE;
        gBox.nScreenNum++;
    }
}

bool IsOpen() {
    return gBox.eShown != Shown::None;
}

uint64_t ScreenNumber() {
    return gBox.eShown == Shown::None ? 0 : gBox.nScreenNum;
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
        DrawCenteredLine(nCenterX, nBottom - 40, 5, 7, "Press Escape or Return to go back.");
    } else {
        const RW::Message tMsg = gBox.nXpReason != XP_REASON_NONE
                                     ? RW::ErrorWordsFromXpReason(gBox.nXpReason, 0, CurrentPlatform())
                                     : RW::ErrorWords(gBox.eError, CurrentPlatform());
        DrawCenteredLine(nCenterX, nTop + 20, 2, 1, tMsg.sTitle);
        int nY = nTop + 68;
        for (const std::string& sP : tMsg.aParagraphs) {
            for (const std::string& s : RW::WrapLines(sP, nMaxTextW, fnWidth)) {
                if (nY + 22 < nBottom - 46) {
                    DrawCenteredLine(nCenterX, nY, 5, 0, s);
                }
                nY += 22;
            }
            nY += 8;
        }
        DrawCenteredLine(nCenterX, nBottom - 40, 5, 7, "Press Escape or Return to continue.");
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
        ClosePanel();
    }
    return true;
}
#endif

}  // namespace D2Client::UI::RealmBoxes
