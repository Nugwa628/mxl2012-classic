// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Headers/d2_platform.h"
#include "Source/D2Launch/Src/RealmScreens.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "Source/Bnclient/BnRealm.h"
#include "Source/D2Client/D2GfxDataStrc.h"
#include "Source/D2Client/D2IniConfigStrc.h"
#include "Source/D2Lang/D2Lang.h"
#include "Source/D2Launch/D2Launch.globals.h"
#include "Source/D2Launch/Launcher.h"
#include "Source/D2Launch/Src/CharSel.h"
#include "Source/D2Launch/Src/MainMenus.data.h"
#include "Source/D2Launch/Src/MainMenus.h"
#include "Source/D2Launch/Src/RealmBackend.h"
#include "Source/D2Launch/Src/RealmWords.h"
#include "Source/D2Launch/Src/WarlockUnlock.h"
#if D2_WIFI_PLAY
#include "Source/D2Launch/Src/WifiScreens.h"
#endif
#include "Source/D2MCPClient/Src/McpConnect.h"
#include "Source/D2MCPClient/Src/McpRealm.h"
#include "Source/D2Multi/Src/ChatDlg.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/D2Sound/D2Sound.h"
#include "Source/D2Win/D2Win.h"
#include "Source/D2Win/D2WinEditBox.h"
#include "Source/D2Win/Src/D2WinButton.h"
#include "Source/D2Win/Src/D2WinEditBox.h"
#include "Source/D2Win/Src/D2WinFont.h"
#include "Source/D2gfx/D2gfx.public.h"
#include "xplay/include/d2_xplay_client.h"

#if D2_BACKEND_POSIX
#include "Source/StormMac/Win32Posix/Phone.h"
#include "Source/StormMac/Win32Posix/Win32PosixPad.h"
#endif

namespace D2Launch::Src::RealmScreens {

namespace {

namespace RW = RealmWords;
namespace RB = RealmBackend;
#if D2_BACKEND_POSIX
namespace Pad = Win32Posix::Pad;
#endif

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

bool IsPhoneUi() {
#if D2_BACKEND_POSIX
    return Phone::HasLibrary();
#else
    return false;
#endif
}

RW::Platform CurrentPlatform() {
    return IsPhoneUi() ? RW::Platform::Phone : RW::Platform::Desktop;
}

enum Font { kSmallFont = 1, kTitleFont = 2, kTextFont = 5, kButtonFont = 9 };
enum Color { kWhite = 0, kRed = 1, kGreen = 2, kGrey = 5, kGold = 7 };
enum Align { kLeft, kCenter, kRight };

using Box = RW::Rect;

constexpr int kLineHeight = RW::kLineHeight;
constexpr int kButtonsY = RW::kButtonsY;
constexpr int kButtonHeight = RW::kButtonHeight;
constexpr int kRowX = RW::kRowX;
constexpr int kRowWidth = RW::kRowWidth;
constexpr int kArrowWidth = RW::kArrowWidth;
constexpr Box kWholePanel = RW::kWholePanel;
constexpr int kDeafMs = 350;
constexpr int kPleaseWaitAfterMs = 400;

std::vector<uint16_t> Wide(const std::string& sText) {
    std::vector<uint16_t> aText(sText.size() + 1);
    D2Lang::toUnicode(aText.data(), const_cast<char*>(sText.c_str()), static_cast<int32_t>(aText.size()));
    std::replace_if(aText.begin(), aText.end() - 1,
                    [](uint16_t c) { return c && (c < ' ' || c == 0xFF); }, uint16_t('?'));
    return aText;
}

int TextWidth(int nFont, const std::string& sText) {
    D2Win::Src::D2WinFont::SetAndReturnLastFont(nFont);
    return D2Win::Src::D2WinFont::DrawText0(Wide(sText).data());
}

void DrawLine(int nX, int nY, Font eFont, Color eColor, Align eAlign, const std::string& sText) {
    D2Win::Src::D2WinFont::SetAndReturnLastFont(eFont);
    std::vector<uint16_t> aText = Wide(sText);
    const int nWidth = D2Win::Src::D2WinFont::DrawText0(aText.data());
    nX -= eAlign == kCenter ? nWidth / 2 : eAlign == kRight ? nWidth : 0;
    const int nHeight = D2Win::Src::D2WinFont::GetCurrentFontHeight();
    D2Win::Src::D2WinFont::D2WinFontDrawText(aText.data(), nX, nY + nHeight, eColor, 0);
}

int DrawWrapped(const Box& tBox, Color eColor, Align eAlign, const std::string& sText) {
    const int nX = tBox.nX + (eAlign == kCenter ? tBox.nWidth / 2 : eAlign == kRight ? tBox.nWidth : 0);
    int nY = tBox.nY;
    const auto aLines = RW::WrapLines(sText, tBox.nWidth, [](const std::string& s) { return TextWidth(kTextFont, s); });
    for (const std::string& sLine : aLines) {
        DrawLine(nX, nY, kTextFont, eColor, eAlign, sLine);
        nY += kLineHeight;
    }
    return nY - tBox.nY;
}

uint8_t Palette(uint8_t nRed, uint8_t nGreen, uint8_t nBlue) {
    return D2Win::Src::D2WinPalette::GetColorFromCurrentPallete(nRed, nGreen, nBlue);
}

void Fill(const Box& tBox, uint8_t nColor, int nAlpha) {
    D2gfx::D2GFX::DrawSolidRectAlpha(tBox.nX, tBox.nY, tBox.nX + tBox.nWidth, tBox.nY + tBox.nHeight, nColor, nAlpha);
}

void Frame(const Box& tBox, uint8_t nColor, int nThick) {
    Fill({tBox.nX, tBox.nY, tBox.nWidth, nThick}, nColor, 255);
    Fill({tBox.nX, tBox.nY + tBox.nHeight - nThick, tBox.nWidth, nThick}, nColor, 255);
    Fill({tBox.nX, tBox.nY + nThick, nThick, tBox.nHeight - 2 * nThick}, nColor, 255);
    Fill({tBox.nX + tBox.nWidth - nThick, tBox.nY + nThick, nThick, tBox.nHeight - 2 * nThick}, nColor, 255);
}

void DrawPart(DC6* pDC6, int nFrame, const Box& tBox, int nFromX, int nFromY, int nBottom) {
    D2GfxDataStrc tData{};
    tData.pDC6 = pDC6;
    tData.nFrameNumber = nFrame;
    D2GfxTileRectStrc tClip = {tBox.nX, tBox.nX + tBox.nWidth, tBox.nY, tBox.nY + tBox.nHeight};
    D2gfx::D2GFX::DrawSprite6(&tData, tBox.nX - nFromX, tBox.nY - nFromY + nBottom - 1, &tClip, DRAW_SOLID);
}

void DrawPanel(const Box& tBox) {
    constexpr int kSize = 256;
    constexpr int kEdge = 16;
    for (int nY = 0; nY < tBox.nHeight;) {
        const bool bTop = nY == 0;
        const bool bBottom = nY >= tBox.nHeight - kEdge;
        const int nHigh = bTop || bBottom ? kEdge : (std::min)(kSize - 2 * kEdge, tBox.nHeight - kEdge - nY);
        const int nFromY = bTop ? 0 : bBottom ? kSize - kEdge : kEdge;
        for (int nX = 0; nX < tBox.nWidth;) {
            const bool bFirst = nX == 0;
            const bool bLast = nX >= tBox.nWidth - kEdge;
            const int nWide = bFirst || bLast ? kEdge : (std::min)(kSize - 2 * kEdge, tBox.nWidth - kEdge - nX);
            const int nFromX = bFirst ? 0 : bLast ? kSize - kEdge : kEdge;
            DrawPart(DC6_FrontEnd_TileableDialog, 0, {tBox.nX + nX, tBox.nY + nY, nWide, nHigh}, nFromX, nFromY, kSize);
            nX += nWide;
        }
        nY += nHigh;
    }
}

void DrawInputBox(const Box& tBox, const std::string& sShown, bool bFocused, bool bPlaceholder) {
    Fill(tBox, Palette(6, 6, 8), 245);
    Frame(tBox, bFocused ? Palette(255, 233, 168) : Palette(110, 88, 52), bFocused ? 3 : 2);
    const int nInnerWidth = (std::max)(0, tBox.nWidth - 24);
    const std::string sDraw =
        bPlaceholder ? sShown : RW::FitInputTail(sShown, nInnerWidth, [](const std::string& s) { return TextWidth(kTextFont, s); });
    DrawLine(tBox.nX + 12, tBox.nY + (tBox.nHeight - 20) / 2, kTextFont, bPlaceholder ? kGrey : kGold, kLeft, sDraw);
    if (bFocused) {
        const int nCaretX = tBox.nX + 12 + (bPlaceholder ? 0 : TextWidth(kTextFont, sDraw)) + 2;
        if (nCaretX < tBox.nX + tBox.nWidth - 8) {
            Fill({nCaretX, tBox.nY + 10, 2, tBox.nHeight - 20}, Palette(255, 233, 168), 255);
        }
    }
}

struct Part {
    enum Kind { kButton, kRow, kChoice, kField, kArea };
    Kind eKind = kButton;
    Box tBox{};
    std::string sName;
    std::string sDetails;
    std::string sRight;
    std::string sRightBelow;
    Color eRightBelow = kWhite;
    bool bOff = false;
    bool bDim = false;
    bool bChosen = false;
    bool bHidden = false;
    int nWhich = 0;
    std::function<void()> fnPress;
    D2ControlStrc* pControl = nullptr;
};

struct Screen {
    bool bOpen = false;
    std::string sTitle;
    bool bNew = true;
    int64_t nDeafUntilMs = 0;
    bool bStalePress = false;
    void (*pfnDraw)() = nullptr;
    void (*pfnTick)() = nullptr;
    void (*pfnType)(char) = nullptr;
    void (*pfnKey)(WPARAM) = nullptr;
    std::vector<std::unique_ptr<Part>> aParts;
    Part* pFirst = nullptr;
    Part* pBack = nullptr;
    BOOL(__fastcall* pfnDrawBackground)(D2ControlStrc*) = nullptr;

    // Silent zero-storage FORM_EditBox proxy drives Android's soft keyboard without storing secrets in D2WinEditBox.
    bool bTextEntryOn = false;
    Box rcTextEntry{};
    D2ControlStrc* pTextProxy = nullptr;
    Part* pKeyboardToggle = nullptr;

    int nScrollTop = 0;
    int nVisible = 19;
    int nCount = 0;
    int nStep = kLineHeight;
    Part* pUp = nullptr;
    Part* pDown = nullptr;
    bool bDragDown = false;
    bool bDragMoved = false;
    int nDragFromY = 0;
    int nDragFromTop = 0;
};

Screen gScreen;
std::function<void()> gfnNext;
bool gbEngineNext = false;

struct RealmFormState {
    std::string sUsername;
    std::string sCreateUsername;
    RW::SecretInput tPassword{64};
    RW::SecretInput tConfirmPassword{64};
    std::string sInlineError;
    int nActiveField = 0;

    bool bWaiting = false;
    int64_t nWaitSinceMs = 0;
    bool bWaitScreenShown = false;
    std::string sWaitText;
    std::function<void()> fnReturnOnBack;

    RW::RealmError eError = RW::RealmError::None;
    int32_t nXpReason = XP_REASON_NONE;
    uint32_t nXpDetail = 0;
    std::function<void()> fnRetry;

    std::vector<std::string> aLicenceLines;
    std::function<void()> fnLicencesBack;

    std::string sSignedInAccount;
    std::vector<RB::RealmCharacter> aChars;
    int nSelectedChar = 0;
};

RealmFormState gForm;

void Go(std::function<void()> fnNext) {
    gfnNext = std::move(fnNext);
}

// Reject every character in the silent EditBox proxy so zero secret bytes ever touch D2WinEditBox.
int __stdcall RejectProxyChar(::D2WinEditBox*, int, char*) {
    return 0;
}

BOOL __fastcall DrawNoop(D2ControlStrc*) {
    return TRUE;
}

void DismissSoftKeyboard() {
    gScreen.bTextEntryOn = false;
    if (gScreen.pKeyboardToggle) {
        gScreen.pKeyboardToggle->sName = "Show keyboard";
    }
    if (gScreen.pTextProxy) {
        D2Win::Src::D2WinMain::SetFocusedControl(nullptr);
        D2Win::Src::D2WinMain::SetControlActive(gScreen.pTextProxy, FALSE);
        D2Win::Src::D2WinMain::SetControlVisible(gScreen.pTextProxy, FALSE);
    }
#if D2_BACKEND_POSIX
    Pad::SetTextInputMode(Pad::kTextInputNormal);
    Pad::SetTextEntry(false);
#endif
}

void RequestSoftKeyboard(const Box& tBox
#if D2_BACKEND_POSIX
                         ,
                         Pad::TextInputMode eMode = Pad::kTextInputSecret
#endif
) {
#if D2_BACKEND_POSIX
    Pad::SetTextInputMode(eMode);
#endif
    if (!IsPhoneUi()) {
        gScreen.bTextEntryOn = false;
        return;
    }
    gScreen.bTextEntryOn = true;
    gScreen.rcTextEntry = tBox;
    if (gScreen.pKeyboardToggle) {
        gScreen.pKeyboardToggle->sName = "Hide keyboard";
    }
    if (gScreen.pTextProxy) {
        gScreen.pTextProxy->dwPosX = tBox.nX;
        gScreen.pTextProxy->dwPosY = tBox.nY + tBox.nHeight;
        gScreen.pTextProxy->dwSizeX = tBox.nWidth;
        gScreen.pTextProxy->dwSizeY = tBox.nHeight;
        D2Win::Src::D2WinMain::SetControlActive(gScreen.pTextProxy, TRUE);
        D2Win::Src::D2WinMain::SetControlVisible(gScreen.pTextProxy, TRUE);
        D2Win::Src::D2WinMain::SetFocusedControl(gScreen.pTextProxy);
    }
}

void ForgetScreen() {
    if (!gScreen.bOpen) {
        return;
    }
    DismissSoftKeyboard();
    const int64_t nDeaf = gScreen.nDeafUntilMs;
    gScreen = Screen{};
    gScreen.nDeafUntilMs = nDeaf;
}

void SetError(RW::RealmError eError, int32_t nXpReason = XP_REASON_NONE, uint32_t nXpDetail = 0) {
    gForm.eError = eError;
    gForm.nXpReason = nXpReason;
    gForm.nXpDetail = nXpDetail;
}

void WipeSecrets() {
    gForm.tPassword.Clear();
    gForm.tConfirmPassword.Clear();
}

Part* PartOf(const D2ControlStrc* pControl) {
    for (const auto& pPart : gScreen.aParts) {
        if (pPart->pControl == pControl) {
            return pPart.get();
        }
    }
    return nullptr;
}

bool IsUnderPointer(const Part& tPart) {
    const POINT& tAt = D2Win::Src::D2WinMain::gptMouse;
    return tAt.x >= tPart.tBox.nX && tAt.x < tPart.tBox.nX + tPart.tBox.nWidth &&
           tAt.y >= tPart.tBox.nY && tAt.y < tPart.tBox.nY + tPart.tBox.nHeight;
}

void ShowPart(Part* pPart, bool bShown) {
    if (!pPart || !pPart->pControl) {
        return;
    }
    D2Win::Src::D2WinMain::SetControlActive(pPart->pControl, bShown);
    D2Win::Src::D2WinMain::SetControlVisible(pPart->pControl, bShown);
    pPart->bHidden = !bShown;
}

void DrawFocus(const Part& tPart, const Box& t) {
    if (IsUnderPointer(tPart)) {
        Frame({t.nX - 3, t.nY - 3, t.nWidth + 6, t.nHeight + 6}, Palette(255, 233, 168), 3);
    }
}

void DrawButton(const Part& tPart, bool bDown) {
    constexpr int kHeight = 35;
    const int nWidth = tPart.tBox.nWidth;
    const int nY = tPart.tBox.nY + (tPart.tBox.nHeight - kHeight) / 2;
    D2GfxDataStrc tData{};
    const bool bWide = nWidth > 140;
    tData.pDC6 = bWide ? DC6_FrontEnd_WideButtonBlank : DC6_FrontEnd_MediumButtonBlank;
    const int nColumns = bWide ? 2 : 1;
    for (int i = 0; i < nColumns; ++i) {
        tData.nFrameNumber = i + (bDown ? nColumns : 0);
        D2gfx::D2GFX::DrawImage(&tData, tPart.tBox.nX + 256 * i, nY + kHeight - 1, -1,
                                tPart.bOff ? DRAW_TRANSPARENT : DRAW_SOLID, nullptr);
    }
    DrawFocus(tPart, {tPart.tBox.nX, nY, nWidth, kHeight});
    D2Win::Src::D2WinFont::SetAndReturnLastFont(kButtonFont);
    const int nHeight = D2Win::Src::D2WinFont::GetCurrentFontHeight();
    std::vector<uint16_t> aText = Wide(tPart.sName);
    const int nX = tPart.tBox.nX + (nWidth - D2Win::Src::D2WinFont::DrawText0(aText.data())) / 2 - (bDown ? 2 : 0);
    D2Win::Src::D2WinFont::DrawTextWithOptionalBackground(
        aText.data(), nX, nY + kHeight - (kHeight - nHeight) / 2 + 3 + (bDown ? 2 : 0), 0, 0, DRAW_DARKTRANSPARENT);
}

void DrawRow(const Part& tPart) {
    const Box& t = tPart.tBox;
    const bool bDim = tPart.bOff || tPart.bDim;
    DrawPanel(t);
    if (bDim) {
        Fill({t.nX + 3, t.nY + 3, t.nWidth - 6, t.nHeight - 6}, Palette(0, 0, 0), 0x80);
    } else if (tPart.bChosen) {
        Fill({t.nX + 3, t.nY + 3, t.nWidth - 6, t.nHeight - 6}, Palette(72, 44, 12), 0x40);
        Frame(t, Palette(227, 189, 116), 3);
    }
    DrawFocus(tPart, {t.nX + 3, t.nY + 3, t.nWidth - 6, t.nHeight - 6});
    constexpr int kInset = 18;
    const int nTop = t.nY + (t.nHeight - 2 * kLineHeight - 4) / 2;
    const int nBelow = nTop + kLineHeight + 4;
    const int nRight = t.nX + t.nWidth - kInset;
    DrawLine(t.nX + kInset, nTop, kTextFont, bDim ? kGrey : kGold, kLeft, tPart.sName);
    DrawLine(t.nX + kInset, nBelow, kTextFont, bDim ? kGrey : kWhite, kLeft, tPart.sDetails);
    if (!tPart.sRight.empty()) {
        DrawLine(nRight, nTop, kTextFont, bDim ? kGrey : kGold, kRight, tPart.sRight);
    }
    if (!tPart.sRightBelow.empty()) {
        DrawLine(nRight, nBelow, kTextFont, tPart.eRightBelow, kRight, tPart.sRightBelow);
    }
}

void DrawChoice(const Part& tPart, bool bDown) {
    const Box& t = tPart.tBox;
    Fill(t, Palette(0, 0, 0), 0x88);
    if (tPart.bChosen || bDown) {
        Fill(t, Palette(120, 80, 24), 0x80);
    }
    Frame(t, tPart.bChosen ? Palette(227, 189, 116) : Palette(96, 76, 44), tPart.bChosen ? 3 : 2);
    DrawFocus(tPart, {t.nX + 1, t.nY + 1, t.nWidth - 2, t.nHeight - 2});
    DrawLine(t.nX + t.nWidth / 2, t.nY + (t.nHeight - 20) / 2, kTextFont, tPart.bOff ? kGrey : kGold, kCenter, tPart.sName);
}

BOOL __fastcall DrawControl(D2ControlStrc* pControl) {
    const Part* pPart = PartOf(pControl);
    if (!pPart || pPart->bHidden || pPart->eKind == Part::kArea || pPart->eKind == Part::kField) {
        return FALSE;
    }
    D2WinButton* pButton = reinterpret_cast<D2WinButton*>(pControl);
    if (pButton->bPressed) {
        pButton->bPressedInside = IsUnderPointer(*pPart);
    }
    const bool bDown = (pButton->bPressed && pButton->bPressedInside) || pButton->nClickAnimState;
    if (pPart->eKind == Part::kButton) {
        DrawButton(*pPart, bDown);
    } else if (pPart->eKind == Part::kRow) {
        DrawRow(*pPart);
    } else {
        DrawChoice(*pPart, bDown);
    }
    pButton->nClickAnimState = pButton->nClickAnimState == 2 ? 0 : pButton->nClickAnimState ? 2 : 0;
    return TRUE;
}

BOOL __fastcall DrawBackground(D2ControlStrc* pControl) {
    gScreen.pfnDrawBackground(pControl);
    DrawLine(400, 22, kTitleFont, kWhite, kCenter, gScreen.sTitle);
    if (gScreen.pfnDraw) {
        gScreen.pfnDraw();
    }
    return TRUE;
}

void MoveScroll(int nDelta) {
    const int nMaxTop = (std::max)(0, gScreen.nCount - gScreen.nVisible);
    gScreen.nScrollTop = (std::max)(0, (std::min)(gScreen.nScrollTop + nDelta, nMaxTop));
}

void TickArrows() {
    if (gScreen.pUp && gScreen.pDown) {
        const bool bNeed = gScreen.nCount > gScreen.nVisible;
        ShowPart(gScreen.pUp, bNeed);
        ShowPart(gScreen.pDown, bNeed);
        gScreen.pUp->bOff = gScreen.nScrollTop <= 0;
        gScreen.pDown->bOff = gScreen.nScrollTop + gScreen.nVisible >= gScreen.nCount;
    }
}

void PadTo(const Part& t) {
#if D2_BACKEND_POSIX
    Pad::SetPointer(float(t.tBox.nX + t.tBox.nWidth / 2), float(t.tBox.nY + t.tBox.nHeight / 2));
#else
    (void)t;
#endif
}

void ShowWaitScreen();
void ShowErrorScreen();
void ShowCharListScreen();
void ShowEngineCharacters();
void ShowSignIn();
void ShowCreateAccount();

void CancelWaiting() {
    RB::ActiveBackend().Cancel();
    WipeSecrets();
    gForm.bWaiting = false;
    gForm.bWaitScreenShown = false;
    DismissSoftKeyboard();
    if (gForm.fnReturnOnBack) {
        auto fn = gForm.fnReturnOnBack;
        Go(std::move(fn));
    } else {
        Go(ShowSignIn);
    }
}

BOOL __stdcall OnPart(D2ControlMsg* pMsg) {
    const Part* pPart = PartOf(pMsg->pControl);
    if (!pPart || gfnNext || gScreen.bDragMoved) {
        return 1;
    }
    if (gForm.bWaiting) {
        if (gForm.bWaitScreenShown || pPart == gScreen.pBack) {
            CancelWaiting();
        }
        return 1;
    }
    if (!pPart->bOff && pPart->fnPress) {
        if (pPart->eKind != Part::kField && pPart != gScreen.pKeyboardToggle) {
            DismissSoftKeyboard();
        }
        const auto fn = pPart->fnPress;
        fn();
    }
    return 1;
}

BOOL __stdcall OnPush(D2ControlMsg* pMsg) {
    if (NowMs() < gScreen.nDeafUntilMs || gScreen.bStalePress) {
        return 1;
    }
#if D2_BACKEND_POSIX
    if (MainMenus::IsBoxOpen()) {
        return 1;
    }
#endif
    return D2Win::Src::D2WinButton::Push(pMsg);
}

constexpr WPARAM kKeyBack = 0x08;
constexpr WPARAM kKeyTab = 0x09;
constexpr WPARAM kKeyReturn = 0x0D;
constexpr WPARAM kKeyEscape = 0x1B;
constexpr WPARAM kKeyUp = 0x26;
constexpr WPARAM kKeyDown = 0x28;
constexpr WPARAM kKeyDelete = 0x2E;

BOOL __stdcall OnChar(D2ControlMsg* pMsg) {
    const char c = static_cast<char>(pMsg->wParam);
    if (!gScreen.pfnType || gForm.bWaiting || gfnNext || c < ' ') {
        return FALSE;
    }
    gScreen.pfnType(c);
    return TRUE;
}

BOOL __stdcall OnKey(D2ControlMsg* pMsg) {
    if (gForm.bWaiting || gfnNext) {
        return FALSE;
    }
    const WPARAM nKey = pMsg->wParam;
    if (nKey == kKeyEscape) {
        DismissSoftKeyboard();
        return FALSE;
    }
    if (gScreen.pfnKey) {
        gScreen.pfnKey(nKey);
        if (nKey == kKeyTab || nKey == kKeyUp || nKey == kKeyDown) {
            return TRUE;
        }
    }
    if (!gScreen.pfnType) {
        return FALSE;
    }
    if (nKey == kKeyBack || nKey == kKeyDelete) {
        gScreen.pfnType('\b');
        return TRUE;
    }
    if (nKey == kKeyReturn) {
        DismissSoftKeyboard();
        gScreen.pfnType('\r');
        return TRUE;
    }
    return FALSE;
}

BOOL __fastcall Tick(D2ControlStrc*) {
    const bool bHeld = GetKeyState(kKeyEscape) < 0
#if D2_BACKEND_POSIX
                       || Pad::IsTouchPointerDown()
#endif
        ;
    gScreen.bStalePress = bHeld && (gScreen.bStalePress || NowMs() < gScreen.nDeafUntilMs);

    if (gForm.bWaiting && !gfnNext) {
        const RB::AuthResult tRes = RB::ActiveBackend().Poll();
        if (tRes.bDone) {
            WipeSecrets();
            gForm.bWaiting = false;
            gForm.bWaitScreenShown = false;
            if (tRes.eError == RW::RealmError::None && tRes.nXpReason == XP_REASON_NONE) {
                gForm.sSignedInAccount = tRes.sAccount;
                if (!tRes.sAccount.empty()) {
                    gForm.sUsername = tRes.sAccount;
                }
                gForm.aChars = tRes.aCharacters;
                gForm.nSelectedChar = 0;
                gbEngineNext = tRes.bEngineTookOver;
                Go(gbEngineNext ? ShowEngineCharacters : ShowCharListScreen);
            } else {
                SetError(tRes.eError, tRes.nXpReason, tRes.nXpDetail);
                Go(ShowErrorScreen);
            }
        } else if (!gForm.bWaitScreenShown && NowMs() - gForm.nWaitSinceMs >= kPleaseWaitAfterMs) {
            Go(ShowWaitScreen);
        }
    }

    if (gbEngineNext) {
        return 1;
    }
    if (gfnNext) {
        auto fn = std::move(gfnNext);
        gfnNext = nullptr;
        fn();
        return 1;
    }

#if D2_BACKEND_POSIX
    if (gScreen.bTextEntryOn && Pad::ActiveDevice() == Pad::kDevicePad) {
        Pad::PadRaw tRaw{};
        Pad::GetPadRaw(&tRaw);
        const uint32_t nDismissMask = Pad::ButtonBit(Pad::kPadB) | Pad::ButtonBit(Pad::kPadLB) |
                                      Pad::ButtonBit(Pad::kPadRB) | Pad::ButtonBit(Pad::kPadUp) |
                                      Pad::ButtonBit(Pad::kPadDown) | Pad::ButtonBit(Pad::kPadLeft) |
                                      Pad::ButtonBit(Pad::kPadRight);
        if (tRaw.nButtons & nDismissMask) {
            DismissSoftKeyboard();
        }
    }

    if (gScreen.bNew && Pad::ActiveDevice() == Pad::kDevicePad && gScreen.pFirst && !gScreen.pFirst->bHidden) {
        PadTo(*gScreen.pFirst);
    }
#endif

    if (gScreen.pfnTick) {
        gScreen.pfnTick();
    }
    TickArrows();
    gScreen.bNew = false;
    return 1;
}

D2ControlStrc* AddForm(FORMS_PredefinedFormStrc* ptForm) {
#if D2_BACKEND_POSIX
    return MainMenus::AddScreenForm(ptForm);
#else
    return D2Win::Src::D2WinMain::FormsCreateAnyForm(ptForm);
#endif
}

void Begin(const std::string& sTitle, void (*pfnDraw)(), void (*pfnTick)()) {
    DismissSoftKeyboard();
    MainMenus::FormsFreeLists();
    MainMenus::SetPaletteForDraw(const_cast<char*>("palette\\sky\\pal.dat"), const_cast<char*>("palette\\sky\\pal.pl2"));
    const int64_t nDeaf = gScreen.nDeafUntilMs;
    gScreen = Screen{};
    gScreen.bOpen = true;
    gScreen.nDeafUntilMs = (std::max)(nDeaf, NowMs() + kDeafMs);
    gScreen.sTitle = sTitle;
    gScreen.pfnDraw = pfnDraw;
    gScreen.pfnTick = pfnTick;
#if D2_BACKEND_POSIX
    Pad::ShowTouchMenuKeys(false);
#endif
    FORMS_PredefinedFormStrc tForm = {FORM_Image, {0, 0x257, 800, 600}, 0, 0, &DC6_FrontEnd_tcpipbckg_or_tcpipscreen,
                                      nullptr, nullptr, nullptr, 0};
    D2ControlStrc* pBg = AddForm(&tForm);
    gScreen.pfnDrawBackground = pBg->fpDraw;
    pBg->fpDraw = DrawBackground;
    pBg->fpDrawEx = Tick;
    pBg->fpListCheck = OnChar;
    pBg->fpKey = OnKey;

    if (IsPhoneUi()) {
        FORMS_PredefinedFormStrc tProxyForm = {FORM_EditBox, {0, 1, 1, 1}, 0, 0, nullptr, nullptr, nullptr, nullptr, 0};
        D2ControlStrc* pProxy = AddForm(&tProxyForm);
        if (pProxy) {
            pProxy->fpDraw = DrawNoop;
            pProxy->fpPush = nullptr;
            auto* pEdit = reinterpret_cast<::D2WinEditBox*>(pProxy);
            pEdit->nMaxLength = 0;
            D2Win::Src::D2WinEditBox::SetFilterCallback(pEdit, RejectProxyChar);
            D2Win::Src::D2WinMain::SetControlActive(pProxy, FALSE);
            D2Win::Src::D2WinMain::SetControlVisible(pProxy, FALSE);
            gScreen.pTextProxy = pProxy;
        }
    }
}

Part* AddPart(Part::Kind eKind, const Box& tBox, const std::string& sName, std::function<void()> fnPress, int nWhich = 0) {
    auto pPart = std::make_unique<Part>();
    pPart->eKind = eKind;
    pPart->tBox = tBox;
    pPart->sName = sName;
    pPart->fnPress = std::move(fnPress);
    pPart->nWhich = nWhich;
    FORMS_PredefinedFormStrc tForm = {FORM_Button, {tBox.nX, tBox.nY + tBox.nHeight, tBox.nWidth, tBox.nHeight},
                                      0, 0, nullptr, eKind == Part::kArea ? nullptr : OnPart, nullptr, nullptr, 0};
    pPart->pControl = AddForm(&tForm);
    pPart->pControl->fpDraw = DrawControl;
    pPart->pControl->fpPush = OnPush;
    if (eKind == Part::kArea || eKind == Part::kField) {
        reinterpret_cast<D2WinButton*>(pPart->pControl)->nButtonFlags |= 4;
    }
    gScreen.aParts.push_back(std::move(pPart));
    return gScreen.aParts.back().get();
}

Part* AddBack(const std::string& sName, std::function<void()> fnPress, bool bWide = false) {
    Part* pPart = AddPart(Part::kButton, {kRowX, kButtonsY, bWide ? 272 : 128, kButtonHeight}, sName, std::move(fnPress));
    D2Win::Src::D2WinMain::ControlSetEscapeButton(pPart->pControl);
    gScreen.pBack = pPart;
    if (!gScreen.pFirst) {
        gScreen.pFirst = pPart;
    }
    return pPart;
}

Part* AddNext(const std::string& sName, std::function<void()> fnPress) {
    return AddPart(Part::kButton, {508, kButtonsY, 272, kButtonHeight}, sName, std::move(fnPress));
}

void ReturnToTitle() {
    WipeSecrets();
    ForgetScreen();
    gForm.bWaiting = false;
    gForm.bWaitScreenShown = false;
    MainMenus::UIMenuMainMenu();
}

void BeginWait(const std::string& sText, std::function<void()> fnReturn, std::function<void()> fnRetry) {
    DismissSoftKeyboard();
    gForm.bWaiting = true;
    gForm.bWaitScreenShown = false;
    gForm.nWaitSinceMs = NowMs();
    gForm.sWaitText = sText;
    gForm.fnReturnOnBack = std::move(fnReturn);
    gForm.fnRetry = std::move(fnRetry);
}

void DrawWait() {
    const RW::WaitLayout tLay = RW::BuildWaitLayout();
    DrawPanel(tLay.rcPanel);
    DrawLine(400, 228, kTextFont, kGold, kCenter, "Please wait");
    DrawWrapped({180, 268, 440, 90}, kWhite, kCenter, gForm.sWaitText);
}

void ShowWaitScreen() {
    const RW::WaitLayout tLay = RW::BuildWaitLayout();
    Begin(std::string(gScreen.sTitle), DrawWait, nullptr);
    gForm.bWaitScreenShown = true;
    Part* pCancel = AddPart(Part::kButton, tLay.rcCancel, "CANCEL", [] {});
    D2Win::Src::D2WinMain::ControlSetEscapeButton(pCancel->pControl);
    gScreen.pFirst = gScreen.pBack = pCancel;
}

RW::Message ActiveErrorMessage() {
    if (gForm.nXpReason != XP_REASON_NONE) {
        return RW::ErrorWordsFromXpReason(gForm.nXpReason, gForm.nXpDetail, CurrentPlatform());
    }
    return RW::ErrorWords(gForm.eError, CurrentPlatform());
}

void DrawError() {
    const RW::Message tMsg = ActiveErrorMessage();
    DrawPanel(kWholePanel);
    int nTotal = -14;
    for (const std::string& sP : tMsg.aParagraphs) {
        const auto aLines = RW::WrapLines(sP, 640, [](const std::string& s) { return TextWidth(kTextFont, s); });
        nTotal += static_cast<int>(aLines.size()) * (kLineHeight + 2) + 14;
    }
    int nY = kWholePanel.nY + (std::max)(32, (kWholePanel.nHeight - nTotal) / 2);
    for (size_t i = 0; i < tMsg.aParagraphs.size(); ++i) {
        nY += DrawWrapped({80, nY, 640, 0}, i == 0 ? kWhite : kGold, kCenter, tMsg.aParagraphs[i]) + 14;
    }
}

void ShowErrorScreen() {
    const RW::Message tMsg = ActiveErrorMessage();
    const RW::ErrorFollowUp tFollow = RW::ErrorFollowUpForResult(gForm.eError, gForm.nXpReason, CurrentPlatform());
    Begin(tMsg.sTitle.empty() ? "Median XL Realm" : tMsg.sTitle, DrawError, nullptr);
    AddBack("BACK", [eBack = tFollow.eBack] {
        if (eBack == RW::ScreenAction::ReturnToTitle) {
            Go(ReturnToTitle);
        } else if (eBack == RW::ScreenAction::OpenSignIn) {
            Go(ShowSignIn);
        } else if (gForm.fnReturnOnBack) {
            auto fn = gForm.fnReturnOnBack;
            Go(std::move(fn));
        } else {
            Go(ShowSignIn);
        }
    });
    if (tFollow.ePrimary != RW::ScreenAction::None && tMsg.bCanRetry && !tMsg.sPrimaryButton.empty()) {
        gScreen.pFirst = AddNext(tMsg.sPrimaryButton, [ePrimary = tFollow.ePrimary] {
            if (ePrimary == RW::ScreenAction::OpenSignIn) {
                Go(ShowSignIn);
            } else if (gForm.fnRetry) {
                auto fn = gForm.fnRetry;
                Go(std::move(fn));
            } else {
                Go(ShowSignIn);
            }
        });
    }
}

constexpr int kLicenceVisibleLines = 19;

void DrawLicences() {
    const RW::LicencesLayout tLay = RW::BuildLicencesLayout();
    DrawPanel(tLay.rcTextPanel);
    for (int i = 0; i < kLicenceVisibleLines && gScreen.nScrollTop + i < static_cast<int>(gForm.aLicenceLines.size()); ++i) {
        const std::string& sLine = gForm.aLicenceLines[gScreen.nScrollTop + i];
        const bool bHeading = (gScreen.nScrollTop + i == 0) || (!sLine.empty() && sLine.back() == ':');
        DrawLine(tLay.rcTextPanel.nX + 20, 94 + kLineHeight * i, kTextFont, bHeading ? kGold : kWhite, kLeft, sLine);
    }
}

void TickLicences() {
#if D2_BACKEND_POSIX
    if (Pad::ActiveDevice() == Pad::kDevicePad) {
        static int64_t s_nNextScrollMs = 0;
        Pad::PadRaw tRaw{};
        Pad::GetPadRaw(&tRaw);
        const float fStick = tRaw.afAxes[Pad::kAxisLeftY] + tRaw.afAxes[Pad::kAxisRightY];
        const bool bUp = (tRaw.nButtons & Pad::ButtonBit(Pad::kPadUp)) != 0 || fStick < -0.5f;
        const bool bDown = (tRaw.nButtons & Pad::ButtonBit(Pad::kPadDown)) != 0 || fStick > 0.5f;
        if ((bUp || bDown) && NowMs() >= s_nNextScrollMs) {
            MoveScroll(bDown ? 2 : -2);
            s_nNextScrollMs = NowMs() + 80;
        }
        if (gScreen.pBack) {
            PadTo(*gScreen.pBack);
        }
    }
#endif
}

void ShowLicencesScreen(std::function<void()> fnBack) {
    const RW::LicencesLayout tLay = RW::BuildLicencesLayout();
    gForm.fnLicencesBack = std::move(fnBack);
    gForm.aLicenceLines.clear();
    auto aParas = RW::LicencesAndSourceParagraphs(RB::ActiveBackend().SourceOfferUrl());
    const std::string sBuild = RB::ActiveBackend().BuildInfo();
    if (!sBuild.empty() && RW::IsRenderableAscii(sBuild)) {
        aParas.push_back("");
        aParas.push_back("Realm library: " + sBuild);
    }
    const int nMaxW = tLay.rcTextPanel.nWidth - 40;
    for (const std::string& sP : aParas) {
        if (sP.empty()) {
            gForm.aLicenceLines.push_back("");
        } else {
            const auto aWrapped = RW::WrapLines(sP, nMaxW, [](const std::string& s) { return TextWidth(kTextFont, s); });
            gForm.aLicenceLines.insert(gForm.aLicenceLines.end(), aWrapped.begin(), aWrapped.end());
        }
    }
    Begin("Licenses & Source", DrawLicences, TickLicences);
    gScreen.nVisible = kLicenceVisibleLines;
    gScreen.nCount = static_cast<int>(gForm.aLicenceLines.size());
    gScreen.pUp = AddPart(Part::kChoice, tLay.rcUp, "Up", [] { MoveScroll(-(kLicenceVisibleLines - 2)); });
    gScreen.pDown = AddPart(Part::kChoice, tLay.rcDown, "Down", [] { MoveScroll(kLicenceVisibleLines - 2); });
    AddPart(Part::kArea, tLay.rcTextPanel, "", nullptr);
    gScreen.pfnKey = [](WPARAM nKey) {
        if (nKey == kKeyUp) MoveScroll(-2);
        if (nKey == kKeyDown) MoveScroll(2);
    };
    gScreen.pFirst = AddBack("BACK", [] {
        auto fn = gForm.fnLicencesBack ? gForm.fnLicencesBack : std::function<void()>(ShowSignIn);
        Go(std::move(fn));
    });
}

void UpdateSignInTextMode() {
#if D2_BACKEND_POSIX
    Pad::SetTextInputMode(gForm.nActiveField == 0 ? Pad::kTextInputCode : Pad::kTextInputSecret);
#endif
}

bool IsSignInFormReady() {
    return RW::ValidateSignIn(gForm.sUsername, gForm.tPassword.UnsafeValue()).empty();
}

void SubmitSignIn() {
    const std::string sErr = RW::ValidateSignIn(gForm.sUsername, gForm.tPassword.UnsafeValue());
    if (!sErr.empty()) {
        gForm.sInlineError = sErr;
        return;
    }
    gForm.sInlineError.clear();
    RB::ActiveBackend().StartSignIn(gForm.sUsername, gForm.tPassword.UnsafeValue());
    WipeSecrets();
    BeginWait("Signing in to the realm...", ShowSignIn, ShowSignIn);
}

void DrawSignIn() {
    const RW::Platform ePlat = CurrentPlatform();
    const RW::SignInLayout tLay = RW::BuildSignInLayout(ePlat);
    DrawPanel(tLay.rcPanel);
    DrawWrapped({56, 100, 688, 0}, kWhite, kCenter, RW::SignInIntro(ePlat));

    DrawLine(56, tLay.rcAccountField.nY + 11, kTextFont, kGold, kLeft, "Username");
    DrawInputBox(tLay.rcAccountField, gForm.sUsername.empty() ? "Account name" : gForm.sUsername,
                 gForm.nActiveField == 0, gForm.sUsername.empty());

    DrawLine(56, tLay.rcPasswordField.nY + 11, kTextFont, kGold, kLeft, "Password");
    DrawInputBox(tLay.rcPasswordField, gForm.tPassword.IsEmpty() ? "Enter password" : gForm.tPassword.Masked(),
                 gForm.nActiveField == 1, gForm.tPassword.IsEmpty());

    if (!gForm.sInlineError.empty()) {
        DrawWrapped(tLay.rcStatus, kRed, kCenter, gForm.sInlineError);
    }

    DrawWrapped(tLay.rcPrivacy, kGrey, kCenter, RW::SignInPrivacyNotice(ePlat));
}

void ShowSignIn() {
    WipeSecrets();
    gForm.sInlineError.clear();
    const RW::Platform ePlat = CurrentPlatform();
    const RW::SignInLayout tLay = RW::BuildSignInLayout(ePlat);
    gForm.nActiveField = gForm.sUsername.empty() ? 0 : 1;

    Begin("Median XL Realm", DrawSignIn, [] {
        if (!gScreen.aParts.empty()) {
            gScreen.aParts.back()->bOff = !IsSignInFormReady();
        }
    });
    UpdateSignInTextMode();

    const Box rcUser = tLay.rcAccountField;
    const Box rcPass = tLay.rcPasswordField;
    Part* pUserField = AddPart(Part::kField, rcUser, "", [rcUser] {
        gForm.nActiveField = 0;
        gForm.sInlineError.clear();
        RequestSoftKeyboard(rcUser
#if D2_BACKEND_POSIX
                            ,
                            Pad::kTextInputCode
#endif
        );
    });
    Part* pPassField = AddPart(Part::kField, rcPass, "", [rcPass] {
        gForm.nActiveField = 1;
        gForm.sInlineError.clear();
        RequestSoftKeyboard(rcPass
#if D2_BACKEND_POSIX
                            ,
                            Pad::kTextInputSecret
#endif
        );
    });
    gScreen.pFirst = gForm.nActiveField == 0 ? pUserField : pPassField;

    AddPart(Part::kChoice, tLay.rcCreateAccount, "Create new account", [] {
        WipeSecrets();
        gForm.sInlineError.clear();
        Go(ShowCreateAccount);
    });

    if (tLay.bHasKeyboardToggle) {
        gScreen.pKeyboardToggle = AddPart(Part::kChoice, tLay.rcKeyboardToggle, "Show keyboard", [rcUser, rcPass] {
            if (gScreen.bTextEntryOn) {
                DismissSoftKeyboard();
            } else {
                RequestSoftKeyboard(gForm.nActiveField == 0 ? rcUser : rcPass
#if D2_BACKEND_POSIX
                                    ,
                                    gForm.nActiveField == 0 ? Pad::kTextInputCode : Pad::kTextInputSecret
#endif
                );
            }
        });
    }

    AddBack("BACK", ReturnToTitle);
    AddPart(Part::kButton, tLay.rcLicences, "LICENSES & SOURCE", [] {
        WipeSecrets();
        Go([] { ShowLicencesScreen(ShowSignIn); });
    });
    Part* pSignIn = AddNext("SIGN IN", SubmitSignIn);
    pSignIn->bOff = !IsSignInFormReady();

    gScreen.pfnKey = [](WPARAM nKey) {
        if (nKey == kKeyTab || nKey == kKeyDown || nKey == kKeyUp) {
            gForm.nActiveField = (gForm.nActiveField + 1) % 2;
            UpdateSignInTextMode();
        }
    };
    gScreen.pfnType = [](char c) {
        gForm.sInlineError.clear();
        if (c == '\r') {
            if (gForm.nActiveField == 0) {
                gForm.nActiveField = 1;
                UpdateSignInTextMode();
            } else {
                SubmitSignIn();
            }
            return;
        }
        if (gForm.nActiveField == 0) {
            if (c == '\b') {
                if (!gForm.sUsername.empty()) {
                    gForm.sUsername.pop_back();
                }
            } else if (gForm.sUsername.size() < 31 && RW::IsValidAccountNameChar(c)) {
                gForm.sUsername.push_back(c);
            }
        } else {
            if (c == '\b') {
                gForm.tPassword.Delete();
            } else {
                gForm.tPassword.Type(c);
            }
        }
    };
}

void UpdateCreateTextMode() {
#if D2_BACKEND_POSIX
    Pad::SetTextInputMode(gForm.nActiveField == 0 ? Pad::kTextInputCode : Pad::kTextInputSecret);
#endif
}

bool IsCreateFormReady() {
    return RW::ValidateCreateAccount(gForm.sCreateUsername, gForm.tPassword.UnsafeValue(),
                                     gForm.tConfirmPassword.UnsafeValue())
        .empty();
}

void SubmitCreateAccount() {
    const std::string sErr = RW::ValidateCreateAccount(gForm.sCreateUsername, gForm.tPassword.UnsafeValue(),
                                                       gForm.tConfirmPassword.UnsafeValue());
    if (!sErr.empty()) {
        gForm.sInlineError = sErr;
        return;
    }
    gForm.sInlineError.clear();
    gForm.sUsername = gForm.sCreateUsername;
    RB::ActiveBackend().StartCreateAccount(gForm.sCreateUsername, gForm.tPassword.UnsafeValue());
    WipeSecrets();
    BeginWait("Creating your realm account...", ShowCreateAccount, ShowCreateAccount);
}

void DrawCreateAccount() {
    const RW::Platform ePlat = CurrentPlatform();
    const RW::CreateAccountLayout tLay = RW::BuildCreateAccountLayout(ePlat);
    DrawPanel(tLay.rcPanel);
    DrawWrapped({56, 94, 688, 0}, kWhite, kCenter, RW::CreateAccountIntro(ePlat));

    DrawLine(56, tLay.rcAccountField.nY + 11, kTextFont, kGold, kLeft, "Username");
    DrawInputBox(tLay.rcAccountField, gForm.sCreateUsername.empty() ? "Choose a name (1-15)" : gForm.sCreateUsername,
                 gForm.nActiveField == 0, gForm.sCreateUsername.empty());

    DrawLine(56, tLay.rcPasswordField.nY + 11, kTextFont, kGold, kLeft, "Password");
    DrawInputBox(tLay.rcPasswordField, gForm.tPassword.IsEmpty() ? "Choose a password" : gForm.tPassword.Masked(),
                 gForm.nActiveField == 1, gForm.tPassword.IsEmpty());

    DrawLine(56, tLay.rcConfirmField.nY + 11, kTextFont, kGold, kLeft, "Confirm password");
    DrawInputBox(tLay.rcConfirmField,
                 gForm.tConfirmPassword.IsEmpty() ? "Re-enter password" : gForm.tConfirmPassword.Masked(),
                 gForm.nActiveField == 2, gForm.tConfirmPassword.IsEmpty());

    const bool bMismatch = !gForm.tPassword.IsEmpty() && !gForm.tConfirmPassword.IsEmpty() &&
                           gForm.tPassword.UnsafeValue() != gForm.tConfirmPassword.UnsafeValue();
    if (!gForm.sInlineError.empty()) {
        DrawWrapped(tLay.rcStatus, kRed, kCenter, gForm.sInlineError);
    } else if (bMismatch) {
        DrawWrapped(tLay.rcStatus, kRed, kCenter, "Passwords do not match.");
    } else {
        DrawWrapped(tLay.rcStatus, kGold, kCenter, RW::AccountNameHint());
    }

    DrawWrapped(tLay.rcPrivacy, kGrey, kCenter, RW::CreateAccountPrivacyNotice(ePlat));
}

void ShowCreateAccount() {
    WipeSecrets();
    gForm.sInlineError.clear();
    const RW::Platform ePlat = CurrentPlatform();
    const RW::CreateAccountLayout tLay = RW::BuildCreateAccountLayout(ePlat);
    gForm.nActiveField = 0;

    Begin("Create Realm Account", DrawCreateAccount, [] {
        if (!gScreen.aParts.empty()) {
            gScreen.aParts.back()->bOff = !IsCreateFormReady();
        }
    });
    UpdateCreateTextMode();

    const Box rcUser = tLay.rcAccountField;
    const Box rcPass = tLay.rcPasswordField;
    const Box rcConfirm = tLay.rcConfirmField;
    Part* pUserField = AddPart(Part::kField, rcUser, "", [rcUser] {
        gForm.nActiveField = 0;
        gForm.sInlineError.clear();
        RequestSoftKeyboard(rcUser
#if D2_BACKEND_POSIX
                            ,
                            Pad::kTextInputCode
#endif
        );
    });
    AddPart(Part::kField, rcPass, "", [rcPass] {
        gForm.nActiveField = 1;
        gForm.sInlineError.clear();
        RequestSoftKeyboard(rcPass
#if D2_BACKEND_POSIX
                            ,
                            Pad::kTextInputSecret
#endif
        );
    });
    AddPart(Part::kField, rcConfirm, "", [rcConfirm] {
        gForm.nActiveField = 2;
        gForm.sInlineError.clear();
        RequestSoftKeyboard(rcConfirm
#if D2_BACKEND_POSIX
                            ,
                            Pad::kTextInputSecret
#endif
        );
    });
    gScreen.pFirst = pUserField;

    if (tLay.bHasKeyboardToggle) {
        gScreen.pKeyboardToggle = AddPart(Part::kChoice, tLay.rcKeyboardToggle, "Show keyboard",
                                          [rcUser, rcPass, rcConfirm] {
                                              if (gScreen.bTextEntryOn) {
                                                  DismissSoftKeyboard();
                                              } else {
                                                  const Box& rc = gForm.nActiveField == 0   ? rcUser
                                                                  : gForm.nActiveField == 1 ? rcPass
                                                                                            : rcConfirm;
                                                  RequestSoftKeyboard(rc
#if D2_BACKEND_POSIX
                                                                      ,
                                                                      gForm.nActiveField == 0 ? Pad::kTextInputCode
                                                                                              : Pad::kTextInputSecret
#endif
                                                  );
                                              }
                                          });
    }

    AddBack("BACK", [] {
        WipeSecrets();
        gForm.sInlineError.clear();
        Go(ShowSignIn);
    });
    Part* pCreate = AddNext("CREATE ACCOUNT", SubmitCreateAccount);
    pCreate->bOff = !IsCreateFormReady();

    gScreen.pfnKey = [](WPARAM nKey) {
        if (nKey == kKeyTab || nKey == kKeyDown) {
            gForm.nActiveField = (gForm.nActiveField + 1) % 3;
            UpdateCreateTextMode();
        } else if (nKey == kKeyUp) {
            gForm.nActiveField = (gForm.nActiveField + 2) % 3;
            UpdateCreateTextMode();
        }
    };
    gScreen.pfnType = [](char c) {
        gForm.sInlineError.clear();
        if (c == '\r') {
            if (gForm.nActiveField < 2) {
                gForm.nActiveField++;
                UpdateCreateTextMode();
            } else {
                SubmitCreateAccount();
            }
            return;
        }
        if (gForm.nActiveField == 0) {
            if (c == '\b') {
                if (!gForm.sCreateUsername.empty()) {
                    gForm.sCreateUsername.pop_back();
                }
            } else if (gForm.sCreateUsername.size() < 15 && RW::IsValidAccountNameChar(c)) {
                gForm.sCreateUsername.push_back(c);
            }
        } else if (gForm.nActiveField == 1) {
            if (c == '\b') {
                gForm.tPassword.Delete();
            } else {
                gForm.tPassword.Type(c);
            }
        } else {
            if (c == '\b') {
                gForm.tConfirmPassword.Delete();
            } else {
                gForm.tConfirmPassword.Type(c);
            }
        }
    };
}

bool TakeOver(const char* szAccount) {
#if D2_BACKEND_POSIX
    D2IniConfigStrc* pIni = MainMenus::D2IniData_launcher;
    if (!pIni) {
        return false;
    }
    Launcher::InitNetworkLobbyQueue(pIni);
    std::snprintf(pIni->szLastBnetAccount, sizeof(pIni->szLastBnetAccount), "%s", szAccount);
    D2MCPClient::McpRealm::Forget();
    D2MCPClient::McpConnect::SetD2GSJoinResult(0);
    return Bnclient::BnRealm::SignedIn();
#else
    (void)szAccount;
    return false;
#endif
}

void ShowEngineCharacters() {
    WipeSecrets();
    ForgetScreen();
    MainMenus::OogCurrentCharSelectionMode = CHAR_SELECTION_BNET;
    D2Sound::Src::D2SoundFast::FadeOutAllSoundEffects();
    MainMenus::FormsFreeLists();
    CharSel::UIMenuCharacterSelectAllGameTypes();
}

const char* ClassLabel(int nClassId) {
    static const char* const kNames[] = {
        "Amazon", "Sorceress", "Necromancer", "Paladin", "Barbarian", "Druid", "Assassin", "Warlock",
    };
    return (nClassId >= 0 && nClassId <= 7) ? kNames[nClassId] : "Unknown";
}

void DrawCharList() {
    const RW::CharListLayout tLay = RW::BuildCharListLayout();
    const int nSel = gForm.nSelectedChar;
    const bool bValidSel = nSel >= 0 && nSel < static_cast<int>(gForm.aChars.size());
    const bool bWarlock = bValidSel && RW::IsLockedWarlock(gForm.aChars[nSel].nClassId);
    DrawPanel(tLay.rcDetailPanel);
    if (bWarlock) {
        const RW::Message tWhy = RW::WarlockBlockedWords(gForm.aChars[nSel].sName);
        DrawLine(400, 426, kTextFont, kRed, kCenter, tWhy.sTitle);
        DrawWrapped({48, 456, 704, 58}, kWhite, kCenter, tWhy.aParagraphs[0]);
    } else if (bValidSel) {
        DrawLine(400, 434, kTextFont, kGold, kCenter,
                 gForm.aChars[nSel].sName + " - Level " + std::to_string(gForm.aChars[nSel].nLevel) + " " +
                     ClassLabel(gForm.aChars[nSel].nClassId));
        DrawLine(400, 466, kTextFont, kWhite, kCenter, "Ready to enter the Median XL realm.");
    } else {
        DrawLine(400, 452, kTextFont, kWhite, kCenter, "No characters on this account yet.");
    }
}

void TickCharList() {
    const bool bValidSel = gForm.nSelectedChar >= 0 && gForm.nSelectedChar < static_cast<int>(gForm.aChars.size());
    const bool bBlocked = !bValidSel || RW::IsLockedWarlock(gForm.aChars[gForm.nSelectedChar].nClassId) ||
                          gForm.aChars[gForm.nSelectedChar].bDead;
    for (const auto& pPart : gScreen.aParts) {
        if (pPart->eKind == Part::kRow) {
            pPart->bChosen = (pPart->nWhich == gForm.nSelectedChar);
        }
    }
    if (!gScreen.aParts.empty()) {
        gScreen.aParts.back()->bOff = bBlocked;
    }
}

void ShowCharListScreen() {
    const RW::CharListLayout tLay = RW::BuildCharListLayout();
    Begin("Median XL Realm", DrawCharList, TickCharList);
    const int nCount = std::min<int>(static_cast<int>(gForm.aChars.size()), 4);
    for (int i = 0; i < nCount; ++i) {
        const RB::RealmCharacter& tCh = gForm.aChars[i];
        const bool bWarlock = RW::IsLockedWarlock(tCh.nClassId);
        Part* pRow = AddPart(Part::kRow, tLay.aRows[i], tCh.sName, [i] { gForm.nSelectedChar = i; }, i);
        pRow->sDetails = "Level " + std::to_string(tCh.nLevel) + " " + ClassLabel(tCh.nClassId);
        pRow->sRight = tCh.bHardcore ? "Hardcore" : (tCh.bExpansion ? "Expansion" : "Classic");
        pRow->bDim = bWarlock || tCh.bDead;
        pRow->sRightBelow = bWarlock ? RW::WarlockSlotSubtitle() : (tCh.bDead ? "Is dead" : "Ready");
        pRow->eRightBelow = (bWarlock || tCh.bDead) ? kRed : kGreen;
        if (i == 0) {
            gScreen.pFirst = pRow;
        }
    }
    AddBack("BACK", [] { Go(ShowSignIn); });
    AddPart(Part::kButton, tLay.rcSignOut, "SIGN OUT", [] {
        RB::ActiveBackend().SignOut();
        WipeSecrets();
        Go(ShowSignIn);
    });
    AddNext("PLAY", [] {
        if (gForm.nSelectedChar < 0 || gForm.nSelectedChar >= static_cast<int>(gForm.aChars.size())) {
            return;
        }
        const RB::RealmCharacter& tCh = gForm.aChars[gForm.nSelectedChar];
        if (RW::IsLockedWarlock(tCh.nClassId)) {
            return;
        }
        const RW::RealmError eErr = RB::ActiveBackend().SelectCharacter(tCh);
        if (eErr != RW::RealmError::None) {
            SetError(eErr);
            gForm.fnReturnOnBack = ShowCharListScreen;
            gForm.fnRetry = ShowCharListScreen;
            Go(ShowErrorScreen);
        }
    });
    TickCharList();
}

void LetGo() { Launcher::DisconnectFromBnet(); }

}  // namespace

void OpenRealm() {
    WipeSecrets();
    gForm.bWaiting = false;
    gForm.bWaitScreenShown = false;
    gForm.eError = RW::RealmError::None;
    gForm.nXpReason = XP_REASON_NONE;
    gForm.nXpDetail = 0;
    gForm.sInlineError.clear();
    RB::SetEngineLink({TakeOver, LetGo});
    if (!RB::ActiveBackend().OpenSession() && RB::ActiveBackend().LastOpenError() == XP_E_NO_REALM) {
        SetError(RW::RealmError::NoRealm);
        gForm.fnReturnOnBack = ReturnToTitle;
        gForm.fnRetry = nullptr;
        ShowErrorScreen();
        return;
    }
    gForm.sUsername = RB::ActiveBackend().LastUsername();
    ShowSignIn();
}

void Frame() {
    if (gbEngineNext) {
        gbEngineNext = false;
        gfnNext = nullptr;
        if (D2Net::SRC::RealmLink::IsActive()) {
            ShowEngineCharacters();
        }
    }
}

void EndSession() {
    WipeSecrets();
    if (gbEngineNext) {
        gbEngineNext = false;
        gfnNext = nullptr;
    }
    ForgetScreen();
    if (D2Net::SRC::RealmLink::IsActive()) {
        RB::ActiveBackend().CloseSession();
        D2MCPClient::McpRealm::Forget();
        D2MCPClient::McpConnect::SetD2GSJoinResult(0);
    }
}

void LeaveToTitle() {
#if D2_BACKEND_POSIX
    std::string sWhy;
    if (!Launcher::gpBNetCallbacks || !Launcher::gpBNetCallbacks->pfnIsSocketConnected()) {
        sWhy = TroubleWords(D2MCPClient::McpConnect::GetD2GSJoinResult());
        WarlockUnlocked() = false;
    }
    MainMenus::UIMenuMainMenu();
    if (!sWhy.empty()) {
        MainMenus::ShowTextBox(sWhy.c_str());
    }
#endif
}

std::string TroubleWords(int32_t nResult) {
#if D2_BACKEND_POSIX
    uint32_t nDetail = 0;
    int32_t nReason = Bnclient::BnRealm::EndReason(&nDetail);
    if (nReason == XP_REASON_NONE) {
        nReason = D2MCPClient::McpRealm::EndReason(&nDetail);
    }
    if (nReason != XP_REASON_NONE) {
        return EndWords(nReason, nDetail);
    }
    // 0x32 and 0x33 mark game-list completion rather than an error.
    if (nResult == 0 || nResult == 0x32 || nResult == 0x33) {
        return EndWords(XP_REASON_CLOSED, 0);
    }
#endif
    return RW::RefusalWords(nResult);
}

std::string EndWords(int32_t nXpReason, uint32_t nDetail) {
    const RW::Message tMsg = RW::ErrorWordsFromXpReason(nXpReason, nDetail, CurrentPlatform());
    return tMsg.sTitle + ". " + (tMsg.aParagraphs.empty() ? "" : tMsg.aParagraphs[0]);
}

void OpenLicencesFromTitle() {
    WipeSecrets();
    gForm.bWaiting = false;
    gForm.bWaitScreenShown = false;
    ShowLicencesScreen(ReturnToTitle);
}

bool IsOpen() {
    return gScreen.bOpen;
}

void ClearSensitiveState() {
    WipeSecrets();
    DismissSoftKeyboard();
}

}  // namespace D2Launch::Src::RealmScreens
