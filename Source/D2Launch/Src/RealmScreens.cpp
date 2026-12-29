// SPDX-License-Identifier: AGPL-3.0-or-later
// Online realm front-end screens (RealmScreens.h).
// Styled after WifiScreens.cpp in 800x600 using the player's own installed game art.
// Supports touch, controller, mouse, keyboard, and phone soft keyboard; zero touch words on desktop.
// Codes and passwords are never logged, saved in plain text, or placed on the clipboard.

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

// ---- drawing primitives (matching WifiScreens.cpp) ----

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
        const int nHigh = bTop || bBottom ? kEdge : std::min(kSize - 2 * kEdge, tBox.nHeight - kEdge - nY);
        const int nFromY = bTop ? 0 : bBottom ? kSize - kEdge : kEdge;
        for (int nX = 0; nX < tBox.nWidth;) {
            const bool bFirst = nX == 0;
            const bool bLast = nX >= tBox.nWidth - kEdge;
            const int nWide = bFirst || bLast ? kEdge : std::min(kSize - 2 * kEdge, tBox.nWidth - kEdge - nX);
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
    DrawLine(tBox.nX + 12, tBox.nY + (tBox.nHeight - 20) / 2, kTextFont, bPlaceholder ? kGrey : kGold, kLeft, sShown);
    if (bFocused) {
        const int nCaretX = tBox.nX + 12 + (bPlaceholder ? 0 : TextWidth(kTextFont, sShown)) + 2;
        if (nCaretX < tBox.nX + tBox.nWidth - 8) {
            Fill({nCaretX, tBox.nY + 10, 2, tBox.nHeight - 20}, Palette(255, 233, 168), 255);
        }
    }
}

// ---- screen parts and state ----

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

    // Phone keyboard focus tracking: uses a zero-storage silent FORM_EditBox proxy so PadForms::StepTextEntry
    // drives Android's soft keyboard natively and releases focus cleanly when dismissed.
    bool bTextEntryOn = false;
    Box rcTextEntry{};
    D2ControlStrc* pTextProxy = nullptr;
    Part* pKeyboardToggle = nullptr;

    // Scroll state (Licences & Source, character list)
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
bool gbEngineNext = false;  // gfnNext shows an engine screen: Frame() does that, not Tick()

// Sensitive form inputs: ALWAYS wiped with SecureZero via Clear() on submit, cancel, error, or exit.
struct RealmFormState {
    RW::CodeInput tLinkCode{RW::CodeInput::Kind::LinkCode};
    RW::CodeInput tInviteCode{RW::CodeInput::Kind::InviteCode};
    std::string sAccountName;
    RW::SecretInput tPassword{64};
    std::string sOwnerFilePath;
    bool bOwnerFileReady = false;
    int nActiveField = 0;

    // Connecting / wait state
    bool bWaiting = false;
    int64_t nWaitSinceMs = 0;
    bool bWaitScreenShown = false;
    std::string sWaitText;
    std::function<void()> fnReturnOnBack;

    // Error state
    RW::RealmError eError = RW::RealmError::None;
    int32_t nXpReason = XP_REASON_NONE;
    uint32_t nXpDetail = 0;
    std::function<void()> fnRetry;

    // Confirmation state (BACK is always default)
    RW::Message tConfirmMsg;
    std::function<void()> fnConfirmBack;
    std::function<void()> fnConfirmAccept;

    // Licences lines cache
    std::vector<std::string> aLicenceLines;
    std::function<void()> fnLicencesBack;

    // Realm character list (for stub/fake mode)
    std::string sSignedInAccount;
    std::vector<RB::RealmCharacter> aChars;
    int nSelectedChar = 0;
};

RealmFormState gForm;

void Go(std::function<void()> fnNext) {
    gfnNext = std::move(fnNext);
}

// Rejects every character in the silent EditBox proxy so zero secret bytes ever touch D2WinEditBox or clipboard.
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

// Before the controls are freed: nothing may point to them afterwards.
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
    gForm.tLinkCode.Clear();
    gForm.tInviteCode.Clear();
    gForm.tPassword.Clear();
    RW::SecureClearString(gForm.sOwnerFilePath);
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
    const int nMaxTop = std::max(0, gScreen.nCount - gScreen.nVisible);
    gScreen.nScrollTop = std::max(0, std::min(gScreen.nScrollTop + nDelta, nMaxTop));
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
void ShowChooseMethod();
void StartSavedSignIn();
void ShowConfirmScreen(RW::Message tMsg, std::function<void()> fnBack, std::function<void()> fnAccept);

void CancelWaiting() {
    RB::ActiveBackend().Cancel();
    gForm.bWaiting = false;
    gForm.bWaitScreenShown = false;
    DismissSoftKeyboard();
    if (gForm.fnReturnOnBack) {
        auto fn = gForm.fnReturnOnBack;
        Go(std::move(fn));
    } else {
        Go(ShowChooseMethod);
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
        // Always release phone soft keyboard before Escape navigates back.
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
            gForm.bWaiting = false;
            gForm.bWaitScreenShown = false;
            if (tRes.eError == RW::RealmError::None && tRes.nXpReason == XP_REASON_NONE) {
                gForm.sSignedInAccount = tRes.sAccount;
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
    // PadForms::StepTextEntry() drives Pad::SetTextEntry() once per frame from pTextProxy.
    // Release the soft keyboard immediately if the player presses controller Back, shoulders, or D-pad.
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
    gScreen.nDeafUntilMs = std::max(nDeaf, NowMs() + kDeafMs);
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
        // Silent zero-storage EditBox proxy so PadForms::StepTextEntry drives Android's soft keyboard
        // without fighting Tick() and without ever storing secrets in D2WinEditBox.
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

// ---- Please wait screen ----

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

// ---- Confirmation screen (BACK is always default) ----

void DrawConfirm() {
    const RW::ConfirmLayout tLay = RW::BuildConfirmLayout();
    DrawPanel(tLay.rcPanel);
    int nTotal = -14;
    for (const std::string& sP : gForm.tConfirmMsg.aParagraphs) {
        const auto aLines = RW::WrapLines(sP, 640, [](const std::string& s) { return TextWidth(kTextFont, s); });
        nTotal += static_cast<int>(aLines.size()) * (kLineHeight + 2) + 14;
    }
    int nY = tLay.rcPanel.nY + std::max(32, (tLay.rcPanel.nHeight - nTotal) / 2);
    for (size_t i = 0; i < gForm.tConfirmMsg.aParagraphs.size(); ++i) {
        nY += DrawWrapped({80, nY, 640, 0}, i == 0 ? kWhite : kGold, kCenter, gForm.tConfirmMsg.aParagraphs[i]) + 14;
    }
}

void ShowConfirmScreen(RW::Message tMsg, std::function<void()> fnBack, std::function<void()> fnAccept) {
    const RW::ConfirmLayout tLay = RW::BuildConfirmLayout();
    gForm.tConfirmMsg = std::move(tMsg);
    gForm.fnConfirmBack = std::move(fnBack);
    gForm.fnConfirmAccept = std::move(fnAccept);
    Begin(gForm.tConfirmMsg.sTitle.empty() ? "Confirm" : gForm.tConfirmMsg.sTitle, DrawConfirm, nullptr);
    Part* pBack = AddBack("BACK", [] {
        auto fn = gForm.fnConfirmBack ? gForm.fnConfirmBack : std::function<void()>(ShowChooseMethod);
        Go(std::move(fn));
    });
    gScreen.pFirst = pBack;
    AddPart(Part::kButton, tLay.rcConfirm,
            gForm.tConfirmMsg.sPrimaryButton.empty() ? "CONTINUE" : gForm.tConfirmMsg.sPrimaryButton, [] {
                if (gForm.fnConfirmAccept) {
                    auto fn = gForm.fnConfirmAccept;
                    Go(std::move(fn));
                }
            });
}

// ---- Error screen ----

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
    int nY = kWholePanel.nY + std::max(32, (kWholePanel.nHeight - nTotal) / 2);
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
        } else if (eBack == RW::ScreenAction::OpenChooseMethod) {
            Go(ShowChooseMethod);
        } else if (gForm.fnReturnOnBack) {
            auto fn = gForm.fnReturnOnBack;
            Go(std::move(fn));
        } else {
            Go(ShowChooseMethod);
        }
    });
    if (tFollow.ePrimary != RW::ScreenAction::None && tMsg.bCanRetry && !tMsg.sPrimaryButton.empty()) {
        gScreen.pFirst = AddNext(tMsg.sPrimaryButton, [ePrimary = tFollow.ePrimary] {
            if (ePrimary == RW::ScreenAction::StartSavedSignIn) {
                Go(StartSavedSignIn);
            } else if (ePrimary == RW::ScreenAction::OpenChooseMethod) {
                Go(ShowChooseMethod);
            } else if (gForm.fnRetry) {
                auto fn = gForm.fnRetry;
                Go(std::move(fn));
            } else {
                Go(ShowChooseMethod);
            }
        });
    }
}

// ---- Licenses & Source screen ----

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
        auto fn = gForm.fnLicencesBack ? gForm.fnLicencesBack : std::function<void()>(ShowChooseMethod);
        Go(std::move(fn));
    });
}

// ---- Sign in by PC link code (works with controller alone via on-screen Crockford keypad, mouse, touch, or keyboard) ----

void ShowLinkCode();

void SubmitLinkCode() {
    if (!gForm.tLinkCode.IsComplete()) {
        return;
    }
    std::vector<uint8_t> aCodeBytes;
    if (!gForm.tLinkCode.DecodeBytes(&aCodeBytes)) {
        return;
    }
    RB::ActiveBackend().StartLinkCode(aCodeBytes.data(), aCodeBytes.size(), IsPhoneUi() ? "Phone" : "Desktop");
    RW::SecureZero(aCodeBytes.data(), aCodeBytes.size());
    gForm.tLinkCode.Clear();
    BeginWait("Checking your link code with the realm...", ShowLinkCode, ShowLinkCode);
}

void DrawLinkCode() {
    const RW::LinkCodeLayout tLay = RW::BuildLinkCodeLayout(CurrentPlatform());
    DrawPanel(tLay.rcPanel);
    DrawLine(400, 92, kTextFont, kWhite, kCenter, "Enter the 8-character code shown on your PC.");

    const std::string& sCode = gForm.tLinkCode.RawChars();
    for (int i = 0; i < 8; ++i) {
        const Box& tBx = tLay.aCharBoxes[i];
        const bool bCur = i == static_cast<int>(sCode.size());
        Fill(tBx, Palette(6, 6, 8), 250);
        Frame(tBx, bCur ? Palette(255, 233, 168) : Palette(112, 88, 52), bCur ? 3 : 2);
        if (i < static_cast<int>(sCode.size())) {
            DrawLine(tBx.nX + tBx.nWidth / 2, tBx.nY + (tBx.nHeight - 20) / 2, kTextFont, kGold, kCenter, sCode.substr(i, 1));
        }
    }
    DrawLine(400, tLay.rcCodeBoxes.nY + (tLay.rcCodeBoxes.nHeight - 20) / 2, kTextFont, kGrey, kCenter, "-");
    DrawWrapped(tLay.rcHint, kGold, kCenter, RW::LinkInputHint(CurrentPlatform()));
    DrawWrapped(tLay.rcPrivacy, kGrey, kCenter, RW::LinkPrivacyNotice(CurrentPlatform()));
}

void ShowLinkCode() {
    const RW::LinkCodeLayout tLay = RW::BuildLinkCodeLayout(CurrentPlatform());
    Begin("Link from your PC", DrawLinkCode, [] {
        if (!gScreen.aParts.empty()) {
            gScreen.aParts.back()->bOff = !gForm.tLinkCode.IsComplete();
        }
    });
#if D2_BACKEND_POSIX
    Pad::SetTextInputMode(Pad::kTextInputSecret);
#endif
    const Box rcCodeBoxes = tLay.rcCodeBoxes;
    AddPart(Part::kField, rcCodeBoxes, "", [rcCodeBoxes] { RequestSoftKeyboard(rcCodeBoxes); });

    const auto& aKeys = RW::CrockfordKeypadKeys();
    for (size_t i = 0; i < aKeys.size(); ++i) {
        const char cKey = aKeys[i][0];
        Part* pKey = AddPart(Part::kChoice, tLay.aKeypadKeys[i], aKeys[i], [cKey] { gForm.tLinkCode.Type(cKey); },
                             static_cast<int>(i));
        if (i == 0) {
            gScreen.pFirst = pKey;
        }
    }
    AddPart(Part::kChoice, tLay.rcDel, "Del", [] { gForm.tLinkCode.Delete(); });
    AddPart(Part::kChoice, tLay.rcClear, "Clear", [] { gForm.tLinkCode.Clear(); });

    if (tLay.bHasKeyboardToggle) {
        gScreen.pKeyboardToggle = AddPart(Part::kChoice, tLay.rcKeyboardToggle, "Show keyboard", [rcCodeBoxes] {
            if (gScreen.bTextEntryOn) {
                DismissSoftKeyboard();
            } else {
                RequestSoftKeyboard(rcCodeBoxes);
            }
        });
    }
    AddBack("BACK", [] {
        gForm.tLinkCode.Clear();
        Go(ShowChooseMethod);
    });
    Part* pSignIn = AddNext("SIGN IN", SubmitLinkCode);
    pSignIn->bOff = !gForm.tLinkCode.IsComplete();
    gScreen.pfnType = [](char c) {
        if (c == '\b') {
            gForm.tLinkCode.Delete();
        } else if (c == '\r') {
            SubmitLinkCode();
        } else {
            gForm.tLinkCode.Type(c);
        }
    };
}

// ---- Sign in by invite code (controller-only keypad switches cleanly between Crockford code and account name) ----

void ShowInviteCode();

bool IsInviteFormReady() {
    return gForm.tInviteCode.IsComplete() && RW::IsValidAccountName(gForm.sAccountName);
}

void SubmitInviteCode() {
    if (!IsInviteFormReady()) {
        return;
    }
    std::vector<uint8_t> aCodeBytes;
    if (!gForm.tInviteCode.DecodeBytes(&aCodeBytes)) {
        return;
    }
    RB::ActiveBackend().StartInviteRedeem(aCodeBytes.data(), aCodeBytes.size(), gForm.sAccountName,
                                          IsPhoneUi() ? "Phone" : "Desktop");
    RW::SecureZero(aCodeBytes.data(), aCodeBytes.size());
    gForm.tInviteCode.Clear();
    BeginWait("Creating your realm account...", ShowInviteCode, ShowInviteCode);
}

void UpdateInviteTextMode() {
#if D2_BACKEND_POSIX
    Pad::SetTextInputMode(gForm.nActiveField == 0 ? Pad::kTextInputSecret : Pad::kTextInputCode);
#endif
}

void RefreshInviteKeypad(std::vector<Part*>& aPadParts) {
    UpdateInviteTextMode();
    if (gForm.nActiveField == 0) {
        const auto& aCrock = RW::CrockfordKeypadKeys();
        for (size_t i = 0; i < aPadParts.size(); ++i) {
            Part* p = aPadParts[i];
            if (i < aCrock.size()) {
                p->sName = aCrock[i];
                const char c = aCrock[i][0];
                p->fnPress = [c] { gForm.tInviteCode.Type(c); };
                ShowPart(p, true);
            } else if (i == 32) {
                p->sName = "Del";
                p->fnPress = [] { gForm.tInviteCode.Delete(); };
                ShowPart(p, true);
            } else if (i == 33) {
                p->sName = "Clr";
                p->fnPress = [] { gForm.tInviteCode.Clear(); };
                ShowPart(p, true);
            } else if (i == 34) {
                p->sName = "Name";
                p->fnPress = [aPadParts]() mutable {
                    gForm.nActiveField = 1;
                    RefreshInviteKeypad(aPadParts);
                };
                ShowPart(p, true);
            } else {
                ShowPart(p, false);
            }
        }
    } else {
        const auto& aAcc = RW::AccountKeypadKeys();
        for (size_t i = 0; i < aPadParts.size(); ++i) {
            Part* p = aPadParts[i];
            if (i < aAcc.size()) {
                p->sName = aAcc[i];
                const char c = aAcc[i][0];
                p->fnPress = [c] {
                    if (gForm.sAccountName.size() < 15 && RW::IsValidAccountNameChar(c)) {
                        gForm.sAccountName.push_back(c);
                    }
                };
                ShowPart(p, true);
            } else if (i == 38) {
                p->sName = "Del";
                p->fnPress = [] {
                    if (!gForm.sAccountName.empty()) {
                        gForm.sAccountName.pop_back();
                    }
                };
                ShowPart(p, true);
            } else if (i == 39) {
                p->sName = "Code";
                p->fnPress = [aPadParts]() mutable {
                    gForm.nActiveField = 0;
                    RefreshInviteKeypad(aPadParts);
                };
                ShowPart(p, true);
            } else {
                ShowPart(p, false);
            }
        }
    }
}

void DrawInviteCode() {
    const RW::InviteCodeLayout tLay = RW::BuildInviteCodeLayout(CurrentPlatform());
    DrawPanel(tLay.rcPanel);

    DrawLine(46, 98, kTextFont, kGold, kLeft, "Invite code");
    DrawInputBox(tLay.rcInviteField, gForm.tInviteCode.IsEmpty() ? "XXXX-XXXX-XXXX-XXXX" : gForm.tInviteCode.Formatted(),
                 gForm.nActiveField == 0, gForm.tInviteCode.IsEmpty());

    DrawLine(46, 146, kTextFont, kGold, kLeft, "Account name");
    DrawInputBox(tLay.rcAccountField, gForm.sAccountName.empty() ? "Choose a name" : gForm.sAccountName,
                 gForm.nActiveField == 1, gForm.sAccountName.empty());

    DrawWrapped(tLay.rcHint, kGold, kCenter, RW::InviteInputHint(CurrentPlatform()));
    DrawWrapped(tLay.rcPrivacy, kGrey, kCenter, RW::InvitePrivacyNotice(CurrentPlatform()));
}

void ShowInviteCode() {
    const RW::InviteCodeLayout tLay = RW::BuildInviteCodeLayout(CurrentPlatform());
    gForm.nActiveField = 0;
    Begin("Enter an invite code", DrawInviteCode, [] {
        if (!gScreen.aParts.empty()) {
            gScreen.aParts.back()->bOff = !IsInviteFormReady();
        }
    });
    const Box rcInvite = tLay.rcInviteField;
    const Box rcName = tLay.rcAccountField;

    auto pPadParts = std::make_shared<std::vector<Part*>>();
    pPadParts->reserve(40);
    for (int i = 0; i < 40; ++i) {
        Part* pKey = AddPart(Part::kChoice, tLay.aKeypadKeys[i], "", nullptr, i);
        pPadParts->push_back(pKey);
        if (i == 0) {
            gScreen.pFirst = pKey;
        }
    }
    RefreshInviteKeypad(*pPadParts);

    AddPart(Part::kField, rcInvite, "", [rcInvite, pPadParts] {
        gForm.nActiveField = 0;
        RefreshInviteKeypad(*pPadParts);
        RequestSoftKeyboard(rcInvite
#if D2_BACKEND_POSIX
                            ,
                            Pad::kTextInputSecret
#endif
        );
    });
    AddPart(Part::kField, rcName, "", [rcName, pPadParts] {
        gForm.nActiveField = 1;
        RefreshInviteKeypad(*pPadParts);
        RequestSoftKeyboard(rcName
#if D2_BACKEND_POSIX
                            ,
                            Pad::kTextInputCode
#endif
        );
    });
    if (tLay.bHasKeyboardToggle) {
        gScreen.pKeyboardToggle = AddPart(Part::kChoice, tLay.rcKeyboardToggle, "Show keyboard", [rcInvite, rcName] {
            if (gScreen.bTextEntryOn) {
                DismissSoftKeyboard();
            } else {
                RequestSoftKeyboard(gForm.nActiveField == 0 ? rcInvite : rcName
#if D2_BACKEND_POSIX
                                    ,
                                    gForm.nActiveField == 0 ? Pad::kTextInputSecret : Pad::kTextInputCode
#endif
                );
            }
        });
    }
    AddBack("BACK", [] {
        gForm.tInviteCode.Clear();
        Go(ShowChooseMethod);
    });
    Part* pCreate = AddNext("CREATE ACCOUNT", SubmitInviteCode);
    pCreate->bOff = !IsInviteFormReady();

    static std::weak_ptr<std::vector<Part*>> s_wpInvitePad;
    s_wpInvitePad = pPadParts;
    gScreen.pfnKey = [](WPARAM nKey) {
        if (nKey == kKeyTab || nKey == kKeyDown || nKey == kKeyUp) {
            gForm.nActiveField = (gForm.nActiveField + 1) % 2;
            if (auto p = s_wpInvitePad.lock()) {
                RefreshInviteKeypad(*p);
            }
        }
    };
    gScreen.pfnType = [](char c) {
        if (c == '\r') {
            if (gForm.nActiveField == 0) {
                gForm.nActiveField = 1;
                if (auto p = s_wpInvitePad.lock()) {
                    RefreshInviteKeypad(*p);
                }
            } else {
                SubmitInviteCode();
            }
            return;
        }
        if (gForm.nActiveField == 0) {
            if (c == '\b') {
                gForm.tInviteCode.Delete();
            } else {
                gForm.tInviteCode.Type(c);
            }
        } else {
            if (c == '\b') {
                if (!gForm.sAccountName.empty()) {
                    gForm.sAccountName.pop_back();
                }
            } else if (gForm.sAccountName.size() < 15 && RW::IsValidAccountNameChar(c)) {
                gForm.sAccountName.push_back(c);
            }
        }
    };
}

// ---- Sign in by owner file (desktop only when xp_sign_in_methods sets XP_SIGN_IN_OWNER_FILE) ----

void ShowOwnerFile();

bool IsOwnerFormReady() {
    return gForm.bOwnerFileReady && RW::IsValidSignInAccountName(gForm.sAccountName) && !gForm.tPassword.IsEmpty();
}

void UpdateOwnerTextMode() {
#if D2_BACKEND_POSIX
    Pad::SetTextInputMode(gForm.nActiveField == 0 ? Pad::kTextInputCode : Pad::kTextInputSecret);
#endif
}

void SubmitOwnerFile() {
    if (!IsOwnerFormReady()) {
        return;
    }
    RB::ActiveBackend().StartOwnerFile(gForm.sOwnerFilePath, gForm.sAccountName, gForm.tPassword.UnsafeValue());
    gForm.tPassword.Clear();
    BeginWait("Signing in to the realm...", ShowOwnerFile, ShowOwnerFile);
}

void DrawOwnerFile() {
    const RW::OwnerFileLayout tLay = RW::BuildOwnerFileLayout();
    DrawPanel(tLay.rcPanel);
    DrawWrapped({56, 94, 688, 0}, kWhite, kCenter, RW::OwnerInstructions());

    const bool bHasFile = gForm.bOwnerFileReady;
    Fill(tLay.rcStatusBox, Palette(0, 0, 0), 150);
    Frame(tLay.rcStatusBox, bHasFile ? Palette(120, 165, 95) : Palette(96, 76, 44), 2);
    if (bHasFile) {
        DrawLine(400, tLay.rcStatusBox.nY + 10, kTextFont, kGreen, kCenter, "Login file chosen");
        DrawLine(400, tLay.rcStatusBox.nY + 34, kTextFont, kWhite, kCenter,
                 "Ready to send a one-time proof when you press Sign in");
    } else {
        DrawLine(400, tLay.rcStatusBox.nY + 10, kTextFont, kGold, kCenter, "No file chosen yet");
        DrawWrapped({tLay.rcStatusBox.nX + 12, tLay.rcStatusBox.nY + 32, tLay.rcStatusBox.nWidth - 24, 0}, kWhite, kCenter,
                    RW::OwnerMissingHint(CurrentPlatform()));
    }

    DrawLine(56, tLay.rcAccountField.nY + 11, kTextFont, kGold, kLeft, "Account name");
    DrawInputBox(tLay.rcAccountField, gForm.sAccountName.empty() ? "Your realm account" : gForm.sAccountName,
                 gForm.nActiveField == 0, gForm.sAccountName.empty());

    DrawLine(56, tLay.rcPasswordField.nY + 11, kTextFont, kGold, kLeft, "Password");
    DrawInputBox(tLay.rcPasswordField, gForm.tPassword.IsEmpty() ? "Enter password" : gForm.tPassword.Masked(),
                 gForm.nActiveField == 1, gForm.tPassword.IsEmpty());

    DrawWrapped(tLay.rcPrivacy, kGrey, kCenter, RW::OwnerPrivacyNote(CurrentPlatform()));
}

void ShowOwnerFile() {
    if (!RB::ActiveBackend().SupportsSignInMethod(XP_SIGN_IN_OWNER_FILE)) {
        ShowChooseMethod();
        return;
    }
    const RW::OwnerFileLayout tLay = RW::BuildOwnerFileLayout();
    gForm.nActiveField = 0;
    Begin("Diablo II: Resurrected file", DrawOwnerFile, [] {
        if (!gScreen.aParts.empty()) {
            gScreen.aParts.back()->bOff = !IsOwnerFormReady();
        }
    });
    UpdateOwnerTextMode();
    const Box rcName = tLay.rcAccountField;
    const Box rcPass = tLay.rcPasswordField;
    AddPart(Part::kField, rcName, "", [rcName] {
        gForm.nActiveField = 0;
        RequestSoftKeyboard(rcName
#if D2_BACKEND_POSIX
                            ,
                            Pad::kTextInputCode
#endif
        );
    });
    AddPart(Part::kField, rcPass, "", [rcPass] {
        gForm.nActiveField = 1;
        RequestSoftKeyboard(rcPass
#if D2_BACKEND_POSIX
                            ,
                            Pad::kTextInputSecret
#endif
        );
    });

    auto fnPickFile = [] {
        std::string sPath;
        if (RB::ActiveBackend().PickOwnerFile(&sPath)) {
            gForm.sOwnerFilePath = std::move(sPath);
            gForm.bOwnerFileReady = true;
            Go(ShowOwnerFile);
        }
    };

    Part* pPick = AddPart(Part::kChoice, tLay.rcPickFile,
                          gForm.bOwnerFileReady ? "Choose a different file..." : "Choose login file...", fnPickFile);
    AddBack("BACK", [] {
        gForm.tPassword.Clear();
        gForm.bOwnerFileReady = false;
        RW::SecureClearString(gForm.sOwnerFilePath);
        Go(ShowChooseMethod);
    });
    Part* pSignIn = AddNext("SIGN IN", SubmitOwnerFile);
    pSignIn->bOff = !IsOwnerFormReady();
    gScreen.pFirst = gForm.bOwnerFileReady ? pSignIn : pPick;

    gScreen.pfnKey = [](WPARAM nKey) {
        if (nKey == kKeyTab || nKey == kKeyDown || nKey == kKeyUp) {
            gForm.nActiveField = (gForm.nActiveField + 1) % 2;
            UpdateOwnerTextMode();
        }
    };
    gScreen.pfnType = [](char c) {
        if (c == '\r') {
            if (gForm.nActiveField == 0) {
                gForm.nActiveField = 1;
                UpdateOwnerTextMode();
            } else {
                SubmitOwnerFile();
            }
            return;
        }
        if (gForm.nActiveField == 0) {
            if (c == '\b') {
                if (!gForm.sAccountName.empty()) {
                    gForm.sAccountName.pop_back();
                }
            } else if (gForm.sAccountName.size() < 31 && RW::IsValidAccountNameChar(c)) {
                gForm.sAccountName.push_back(c);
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

// ---- The realm's characters: the engine's own screen ----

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

// As the engine's own login goes on.
void ShowEngineCharacters() {
    WipeSecrets();
    ForgetScreen();
    MainMenus::OogCurrentCharSelectionMode = CHAR_SELECTION_BNET;
    D2Sound::Src::D2SoundFast::FadeOutAllSoundEffects();
    MainMenus::FormsFreeLists();
    CharSel::UIMenuCharacterSelectAllGameTypes();
}

// ---- Character list without the engine (FakeBackend) ----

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
    const bool bWarlock = bValidSel && RW::IsWarlockClass(gForm.aChars[nSel].nClassId);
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
    const bool bBlocked = !bValidSel || RW::IsWarlockClass(gForm.aChars[gForm.nSelectedChar].nClassId) ||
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
        const bool bWarlock = RW::IsWarlockClass(tCh.nClassId);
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
    AddBack("BACK", [] { Go(ShowChooseMethod); });
    AddPart(Part::kButton, tLay.rcSignOut, "SIGN OUT", [] {
        std::string sSaved;
        RB::ActiveBackend().HasSavedLogin(&sSaved);
        if (sSaved.empty()) {
            sSaved = gForm.sSignedInAccount;
        }
        Go([sSaved] {
            ShowConfirmScreen(RW::SignOutConfirmWords(sSaved, CurrentPlatform()), ShowCharListScreen, [] {
                RB::ActiveBackend().SignOut();
                ShowChooseMethod();
            });
        });
    });
    AddNext("PLAY", [] {
        if (gForm.nSelectedChar < 0 || gForm.nSelectedChar >= static_cast<int>(gForm.aChars.size())) {
            return;
        }
        const RB::RealmCharacter& tCh = gForm.aChars[gForm.nSelectedChar];
        if (RW::IsWarlockClass(tCh.nClassId)) {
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

// ---- Sign-in method chooser ----

void DrawChooseMethod() {
    const uint32_t nMethods = RB::ActiveBackend().SignInMethods();
    const bool bHasSaved = RB::ActiveBackend().HasSavedLogin();
    const bool bHasOwner = (nMethods & (1u << XP_SIGN_IN_OWNER_FILE)) != 0;
    const RW::Platform ePlat = CurrentPlatform();
    const RW::ChooseMethodLayout tLay = RW::BuildChooseMethodLayout(nMethods, bHasSaved);
    if (tLay.bHasIntro) {
        DrawPanel(tLay.rcIntro);
        DrawWrapped({tLay.rcIntro.nX + 22, tLay.rcIntro.nY + 8, tLay.rcIntro.nWidth - 44, tLay.rcIntro.nHeight - 12},
                    kWhite, kCenter, RW::ChooseMethodIntro(bHasOwner, ePlat));
    }
    DrawPanel(tLay.rcPrivacy);
    DrawWrapped({tLay.rcPrivacy.nX + 22, tLay.rcPrivacy.nY + 14, tLay.rcPrivacy.nWidth - 44, tLay.rcPrivacy.nHeight - 20},
                kGold, kCenter, RW::ChooseMethodPrivacyNotice(ePlat, bHasOwner));
}

void StartSavedSignIn() {
    RB::ActiveBackend().StartSavedLogin();
    BeginWait("Signing in to the realm...", ShowChooseMethod, StartSavedSignIn);
}

void RunChooseMethodAction(uint32_t nMethod, const std::string& sSavedAccount) {
    const uint32_t nMethods = RB::ActiveBackend().SignInMethods();
    const bool bHasSaved = RB::ActiveBackend().HasSavedLogin();
    const RW::ScreenAction eAct = RW::ChooseMethodAction(nMethod, nMethods, bHasSaved);
    switch (eAct) {
        case RW::ScreenAction::StartSavedSignIn:
            StartSavedSignIn();
            break;
        case RW::ScreenAction::OpenLinkCode:
            Go(ShowLinkCode);
            break;
        case RW::ScreenAction::OpenInviteCode:
            Go(ShowInviteCode);
            break;
        case RW::ScreenAction::OpenConfirmReplaceLink:
            Go([sSavedAccount] {
                ShowConfirmScreen(RW::ReplaceLoginConfirmWords(sSavedAccount, false, CurrentPlatform()),
                                  ShowChooseMethod, ShowLinkCode);
            });
            break;
        case RW::ScreenAction::OpenConfirmReplaceInvite:
            Go([sSavedAccount] {
                ShowConfirmScreen(RW::ReplaceLoginConfirmWords(sSavedAccount, true, CurrentPlatform()),
                                  ShowChooseMethod, ShowInviteCode);
            });
            break;
        case RW::ScreenAction::OpenOwnerFile:
            gForm.bOwnerFileReady = false;
            RW::SecureClearString(gForm.sOwnerFilePath);
            Go(ShowOwnerFile);
            break;
        default:
            break;
    }
}

void ShowChooseMethod() {
    WipeSecrets();
    gForm.bOwnerFileReady = false;
    const RW::Platform ePlat = CurrentPlatform();
    const uint32_t nMethods = RB::ActiveBackend().SignInMethods();
    std::string sSavedAccount;
    const bool bHasSaved = RB::ActiveBackend().HasSavedLogin(&sSavedAccount);
    const RW::ChooseMethodLayout tLay = RW::BuildChooseMethodLayout(nMethods, bHasSaved);

    Begin("Median XL Realm", DrawChooseMethod, nullptr);

    if (tLay.bHasSavedRow) {
        const std::string sContinue = sSavedAccount.empty() ? "Continue saved login" : ("Continue as " + sSavedAccount);
        Part* pSaved = AddPart(Part::kRow, tLay.rcSavedRow, sContinue,
                               [sSavedAccount] { RunChooseMethodAction(XP_SIGN_IN_SAVED, sSavedAccount); }, 10);
        pSaved->sDetails = RW::SavedLoginSubtitle(ePlat);
        pSaved->sRight = "Saved";
        pSaved->sRightBelow = "Sign in";
        pSaved->eRightBelow = kGreen;
        gScreen.pFirst = pSaved;

        AddPart(Part::kChoice, tLay.rcSignOutBtn, "Sign out", [sSavedAccount] {
            Go([sSavedAccount] {
                ShowConfirmScreen(RW::SignOutConfirmWords(sSavedAccount, CurrentPlatform()), ShowChooseMethod, [] {
                    RB::ActiveBackend().SignOut();
                    ShowChooseMethod();
                });
            });
        }, 11);
    }

    for (const RW::MethodRowLayout& tRow : tLay.aMethods) {
        Part* pRow = nullptr;
        if (tRow.nMethod == XP_SIGN_IN_LINK_CODE) {
            pRow = AddPart(Part::kRow, tRow.rc, "Link from your PC",
                           [sSavedAccount] { RunChooseMethodAction(XP_SIGN_IN_LINK_CODE, sSavedAccount); }, 1);
            pRow->sDetails = RW::LinkMethodSubtitle(ePlat);
            pRow->sRight = ePlat == RW::Platform::Phone ? "Recommended" : "";
            pRow->sRightBelow = ePlat == RW::Platform::Phone ? "No files to copy" : "Quick setup";
            pRow->eRightBelow = kGreen;
        } else if (tRow.nMethod == XP_SIGN_IN_INVITE) {
            pRow = AddPart(Part::kRow, tRow.rc, "Enter an invite code",
                           [sSavedAccount] { RunChooseMethodAction(XP_SIGN_IN_INVITE, sSavedAccount); }, 2);
            pRow->sDetails = RW::InviteMethodSubtitle();
            pRow->sRightBelow = "New account";
            pRow->eRightBelow = kGold;
        } else if (tRow.nMethod == XP_SIGN_IN_OWNER_FILE) {
            pRow = AddPart(Part::kRow, tRow.rc, "Use your Diablo II: Resurrected file",
                           [sSavedAccount] { RunChooseMethodAction(XP_SIGN_IN_OWNER_FILE, sSavedAccount); }, 3);
            pRow->sDetails = RW::OwnerMethodSubtitle(ePlat);
            pRow->sRightBelow = "This PC only";
            pRow->eRightBelow = kGold;
        }
        if (pRow && !gScreen.pFirst) {
            gScreen.pFirst = pRow;
        }
    }

    AddBack("BACK", ReturnToTitle);
    AddNext("LICENSES & SOURCE", [] { Go([] { ShowLicencesScreen(ShowChooseMethod); }); });
}

}  // namespace

void OpenRealm() {
    gForm.bWaiting = false;
    gForm.bWaitScreenShown = false;
    gForm.eError = RW::RealmError::None;
    gForm.nXpReason = XP_REASON_NONE;
    gForm.nXpDetail = 0;
    RB::SetEngineLink({TakeOver, Launcher::DisconnectFromBnet});
    if (!RB::ActiveBackend().OpenSession() && RB::ActiveBackend().LastOpenError() == XP_E_NO_REALM) {
        SetError(RW::RealmError::NoRealm);
        gForm.fnReturnOnBack = ReturnToTitle;
        gForm.fnRetry = nullptr;
        ShowErrorScreen();
        return;
    }
    ShowChooseMethod();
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
    // 0x32 and 0x33: a game was described, the list of games is complete.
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
