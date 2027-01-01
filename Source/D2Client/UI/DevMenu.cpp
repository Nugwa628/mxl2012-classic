// SPDX-License-Identifier: AGPL-3.0-or-later
// The developer menu of a realm game whose server has the dev-menu mod (DevMenu.h).
#include "Source/D2Client/UI/DevMenu.h"

#include <algorithm>
#include <bitset>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/Game/ModChannels.h"
#include "Source/D2Client/Message.h"
#include "Source/D2Client/UI/DevMenu.Rules.h"
#include "Source/D2Client/UI/EscMenu.h"
#include "Source/D2Client/UI/RealmBoxes.h"
#include "Source/D2Client/UI/ui.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Lang/D2Lang.h"
#include "Source/D2Launch/Src/RealmWords.h"
#include "Source/D2Win/D2Win.h"
#include "Source/D2Win/Src/D2WinFont.h"
#include "Source/D2gfx/D2gfx.public.h"
#include "Source/Storm/Storm.h"
#include "xplay/include/d2_xplay_client.h"

#if D2_BACKEND_POSIX
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"
#endif

namespace D2Client::UI::DevMenu {

namespace {

constexpr int kFont = 1;  // font16
constexpr int kWhite = 0, kRed = 1, kGold = 4, kGrey = 5;

Model gModel;
DevCatalog::Catalog gCatalog;
uint64_t gScreenNum = 0;
bool gHandlers = false;
bool gDown = false;
std::bitset<256> gTaken;
bool gTakeUp = false;

int ScreenW() { return ui::ScreenSizeX; }
int ScreenH() { return Inv::ScreenSizeY; }
Layout CurrentLayout() { return gModel.Lay(ScreenW(), ScreenH()); }

void Send(const std::optional<ModWire::Frame>& t) {
#if D2_HOST_CHECKS
    if (t) {
        D2Client::GAME::ModChannels::Send(XP_DEVMENU_CHANNEL, t->aData, t->nLen);
    }
#else
    (void)t;
#endif
}

void Listen(bool bOn);

// The model decides; the handlers go once the panel has closed itself.
void AfterInput() {
    if (!gModel.bOpen) {
        Listen(false);
    }
}

void Take(D2UIMouseMsgStrc* pMsg) {
    pMsg->bHandled = 1;
    pMsg->dwResult = 0;
    Storm::SMsgBreakHandlerChain(pMsg);
}

int MouseX(const D2UIMouseMsgStrc* pMsg) { return static_cast<int16_t>(pMsg->uLParam.sMousePos.nMouseX); }
int MouseY(const D2UIMouseMsgStrc* pMsg) { return static_cast<int16_t>(pMsg->uLParam.sMousePos.nMouseY); }

void __stdcall OnDown(D2UIMouseMsgStrc* pMsg) {
    gDown = true;
    Take(pMsg);
    gModel.Drag(true, MouseX(pMsg), MouseY(pMsg), ScreenW(), ScreenH());
}

void __stdcall OnMove(D2UIMouseMsgStrc* pMsg) {
    if (gDown && gModel.bDragging) {
        gModel.Drag(true, MouseX(pMsg), MouseY(pMsg), ScreenW(), ScreenH());
        Take(pMsg);
    }
}

void __stdcall OnUp(D2UIMouseMsgStrc* pMsg) {
    if (!std::exchange(gDown, false)) {
        return;
    }
    Take(pMsg);
    gModel.Drag(false, 0, 0, ScreenW(), ScreenH());
#if D2_BACKEND_POSIX
    if (pMsg->nWParam & Win32Posix::Pad::kOwnCancelFlag) {
        return;
    }
#endif
    Send(gModel.Click(MouseX(pMsg), MouseY(pMsg), ScreenW(), ScreenH()));
    AfterInput();
}

void __stdcall OnWheel(D2UIMouseMsgStrc* pMsg) {
    Take(pMsg);
    const int nDelta = static_cast<int16_t>(pMsg->nWParam >> 16);
    gModel.Scroll(nDelta > 0 ? -3 : 3, CurrentLayout().nVisibleRows);
}

void __stdcall OnTaken(D2UIMouseMsgStrc* pMsg) { Take(pMsg); }

void __stdcall OnChar(D2UIMouseMsgStrc* pMsg) {
    Take(pMsg);
    gModel.Type(static_cast<uint32_t>(pMsg->nWParam), CurrentLayout().nVisibleRows);
}

uint8_t KeyOf(const D2UIMouseMsgStrc* pMsg) {
    switch (pMsg->uMsg) {
        case 0x204: case 0x205: case 0x206: return 2;
        case 0x207: case 0x208: case 0x209: return 4;
        case 0x20b: case 0x20c: case 0x20d: return static_cast<uint8_t>(4 + ((pMsg->nWParam >> 16) & 3));
        default: return static_cast<uint8_t>(pMsg->nWParam);
    }
}

void __stdcall OnPress(D2UIMouseMsgStrc* pMsg) {
    gTaken.set(KeyOf(pMsg));
    Take(pMsg);
}

// What was pressed before the panel came is let go in the game, or it would hold on there.
void __stdcall OnRelease(D2UIMouseMsgStrc* pMsg) {
    const uint8_t nKey = KeyOf(pMsg);
    gTakeUp = gTaken[nKey];
    gTaken.reset(nKey);
    if (gTakeUp) {
        Take(pMsg);
    }
}

void __stdcall OnReleasedKey(D2UIMouseMsgStrc* pMsg) {
    if (gTakeUp) {
        Take(pMsg);
    }
}

uint8_t MenuKey() {
#if D2_BACKEND_POSIX
    return Win32Posix::Pad::GetSettings().nDevMenuKey;
#else
    return 0x7B;
#endif
}

void __stdcall OnKey(D2UIMouseMsgStrc* pMsg) {
    Take(pMsg);
    const uint32_t nKey = static_cast<uint32_t>(pMsg->nWParam);
    const bool bRepeat = (pMsg->uLParam.nLParam & (1u << 30)) != 0;
    const int nVisible = CurrentLayout().nVisibleRows;
    if (nKey == 0x1b) {
        gModel.Back();
    } else if (nKey != 0 && nKey == MenuKey() && gTaken[nKey & 0xFF]) {  // not the press that opened it
        gModel.Close();
    } else if (nKey == 0x8) {
        gModel.Backspace(nVisible);
    } else if (nKey == 0xd) {
        Send(gModel.OnEnter(bRepeat));
    } else if (gModel.bAsking && (nKey == 0x25 || nKey == 0x27)) {
        gModel.bOnCancel = nKey == 0x27;
    } else if (nKey == 0x26 || nKey == 0x28) {
        gModel.Move(nKey == 0x28 ? 1 : -1, nVisible);
    } else if (nKey == 0x21 || nKey == 0x22) {
        gModel.Scroll(nKey == 0x22 ? nVisible : -nVisible, nVisible);
    }
    AfterInput();
}

D2UIFlagInitStrc s_aHandlers[] = {
    {0, 0x201, &OnDown}, {0, 0x203, &OnDown}, {0, 0x202, &OnUp}, {0, 0x200, &OnMove},
    {0, 0x204, &OnPress}, {0, 0x206, &OnPress}, {0, 0x205, &OnRelease},
    {0, 0x207, &OnPress}, {0, 0x209, &OnPress}, {0, 0x208, &OnRelease},
    {0, 0x20b, &OnPress}, {0, 0x20d, &OnPress}, {0, 0x20c, &OnRelease},
    {0, 0x20a, &OnWheel}, {0, 0x20e, &OnTaken},
    {0, 0x100, &OnPress}, {0, 0x104, &OnPress}, {0, 0x101, &OnRelease}, {0, 0x105, &OnRelease},
    {0, 0x102, &OnChar}, {0, 0x103, &OnTaken}, {0, 0x106, &OnTaken}, {0, 0x107, &OnTaken},
};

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
    if (bOn == gHandlers) {
        return;
    }
    gHandlers = bOn;
    gDown = false;
    gTaken.reset();
    gTakeUp = false;
    const auto pfn = bOn ? _Message::RegisterEventHandlerBatch : _Message::UnregisterEventHandlerBatch;
    pfn(D2gfx::D2GFX::GetHwnd(), s_aHandlers, static_cast<int32_t>(std::size(s_aHandlers)));
    pfn(D2gfx::D2GFX::GetHwnd(), KeyHandlers().data(), static_cast<int32_t>(KeyHandlers().size()));
}

bool OpenedByTouch() {
#if D2_BACKEND_POSIX
    return Win32Posix::Pad::HasTouch() || Win32Posix::Pad::ActiveDevice() == Win32Posix::Pad::kDeviceTouch;
#else
    return false;
#endif
}

// Read on each opening until it has loaded once.
void LoadCatalog() {
#if D2_BACKEND_POSIX
    if (gCatalog.eStatus == DevCatalog::Status::Loaded) {
        return;
    }
    gCatalog = DevCatalog::Load(
        DevCatalog::SearchPaths({Win32Posix::ModMpqDir(), Win32Posix::InstallDir(), Win32Posix::MpqDir(), Win32Posix::SharedDir()}));
    gModel.sCatalogDir = Win32Posix::MpqDir();
#endif
}

std::vector<uint16_t> Wide(const std::string& sText) {
    std::vector<uint16_t> aText(sText.size() + 1);
    D2Lang::toUnicode(aText.data(), const_cast<char*>(sText.c_str()), static_cast<int32_t>(aText.size()));
    return aText;
}

int TextWidth(const std::string& sText) { return D2Win::Src::D2WinFont::DrawText0(Wide(sText).data()); }

std::string Fit(std::string sText, int nMaxW) {
    if (nMaxW <= 0 || sText.empty()) {
        return {};
    }
    constexpr size_t kMaxMeasure = 256;
    if (sText.size() > kMaxMeasure) {
        sText.resize(kMaxMeasure);
    }
    if (TextWidth(sText) <= nMaxW) {
        return sText;
    }
    size_t nLo = 0, nHi = sText.size();
    while (nLo < nHi) {
        const size_t nMid = nLo + (nHi - nLo + 1) / 2;
        if (TextWidth(sText.substr(0, nMid)) <= nMaxW) {
            nLo = nMid;
        } else {
            nHi = nMid - 1;
        }
    }
    sText.resize(nLo);
    return sText;
}

// One line in a box, at its left edge plus nPad, or centred when nPad is negative.
void DrawLine(const Rect& rc, const std::string& sText, int nColor, int nPad = -1) {
    const std::string s = Fit(sText, rc.Width() - 2 * (std::max)(nPad, 2));
    std::vector<uint16_t> aText = Wide(s);
    const int nH = D2Win::Src::D2WinFont::GetCurrentFontHeight();
    const int nX = nPad < 0 ? rc.nLeft + (rc.Width() - D2Win::Src::D2WinFont::DrawText0(aText.data())) / 2 : rc.nLeft + nPad;
    D2Win::Src::D2WinFont::D2WinFontDrawText(aText.data(), nX, rc.nTop + (rc.Height() + nH) / 2, nColor, 0);
}

void DrawWrapped(const Rect& rc, const std::string& sText, int nColor) {
    int nY = rc.nTop;
    for (const std::string& s : D2Launch::Src::RealmWords::WrapLines(sText, rc.Width(), TextWidth)) {
        if (nY + kRowH > rc.nBottom) {
            break;
        }
        DrawLine({rc.nLeft, nY, rc.nRight, nY + kRowH}, s, nColor);
        nY += kRowH;
    }
}

void Fill(const Rect& rc, uint8_t r, uint8_t g, uint8_t b, int nAlpha) {
    D2gfx::D2GFX::DrawSolidRectAlpha(rc.nLeft, rc.nTop, rc.nRight, rc.nBottom, D2Win::Src::D2WinPalette::GetColorFromCurrentPallete(r, g, b),
                                     static_cast<uint8_t>(nAlpha));
}

void DrawBorder(const Rect& rc, bool bOn) {
    const uint8_t r = bOn ? 227 : 90, g = bOn ? 189 : 80, b = bOn ? 116 : 60;
    Fill({rc.nLeft, rc.nTop, rc.nRight, rc.nTop + 1}, r, g, b, 255);
    Fill({rc.nLeft, rc.nBottom - 1, rc.nRight, rc.nBottom}, r, g, b, 255);
    Fill({rc.nLeft, rc.nTop, rc.nLeft + 1, rc.nBottom}, r, g, b, 255);
    Fill({rc.nRight - 1, rc.nTop, rc.nRight, rc.nBottom}, r, g, b, 255);
}

void DrawButton(const Rect& rc, const std::string& sText, bool bSelected, bool bEnabled = true) {
    Fill(rc, bSelected ? 70 : 30, bSelected ? 55 : 30, bSelected ? 30 : 32, 230);
    DrawBorder(rc, bSelected);
    DrawLine(rc, sText, !bEnabled ? kGrey : bSelected ? kGold : kWhite);
}

void DrawTextBox(const Rect& rc, const std::string& sText, const char* szEmpty, bool bFocus) {
    Fill(rc, 0, 0, 0, 230);
    DrawBorder(rc, bFocus);
    DrawLine(rc, sText.empty() && !bFocus ? std::string(szEmpty) : sText + (bFocus ? "_" : ""), sText.empty() && !bFocus ? kGrey : kWhite, 6);
}

void DrawList(const Layout& t) {
    Fill(t.list, 0, 0, 0, 200);
    const std::string sHint = gModel.CatalogHint();
    if (!sHint.empty()) {
        DrawWrapped({t.list.nLeft + 8, t.list.nTop + 20, t.list.nRight - 8, t.list.nBottom}, sHint, kRed);
        return;
    }
    const int nTotal = static_cast<int>(gModel.aRows.size());
    for (int i = 0; i < t.nVisibleRows && gModel.nScroll + i < nTotal; i++) {
        const int nRow = gModel.nScroll + i;
        const Row& tRow = gModel.aRows[nRow];
        const Rect rc = {t.list.nLeft, t.list.nTop + i * kRowH, t.list.nRight, t.list.nTop + (i + 1) * kRowH};
        if (nRow == gModel.nSelected) {
            Fill(rc, 90, 70, 30, 220);
        }
        DrawLine(rc, tRow.sText, tRow.eKind == Row::kHeader ? kGold : kWhite, tRow.eKind == Row::kHeader ? 4 : 12);
    }
    if (nTotal > t.nVisibleRows) {
        Fill(t.track, 40, 40, 40, 255);
        Fill(ExtraPages::ScrollThumbRect(t.track, gModel.nScroll, nTotal, t.nVisibleRows), 227, 189, 116, 255);
    }
}

}  // namespace

bool IsAvailable() {
#if D2_HOST_CHECKS
    return D2Client::GAME::ModChannels::Has(XP_DEVMENU_CHANNEL);
#else
    return false;
#endif
}

void Toggle() {
    if (gModel.bOpen) {
        Close();
    } else {
        Open();
    }
}

void Open() {
    if (gModel.bOpen || !IsAvailable()) {
        return;
    }
    LoadCatalog();
    const int nMax = D2Common::DATATBLS::DataTbls::ExperienceGetMaxLevel(0);
    const Layout t = gModel.Lay(ScreenW(), ScreenH());
    gModel.Open(&gCatalog, nMax, OpenedByTouch(), t.nVisibleRows);
    gScreenNum++;
    Listen(true);
}

void Close() {
    gModel.Close();
    Listen(false);
}

bool IsOpen() {
    return gModel.bOpen;
}

void Frame() {
    if (gModel.bOpen && (!IsAvailable() || RealmBoxes::HasUnreadEnd() || D2Client::GAME::Game::GetExitFlag3())) {
        Close();
    }
}

void Draw() {
    if (!gModel.bOpen) {
        return;
    }
    const Layout t = CurrentLayout();
    const int nPrevFont = D2Win::Src::D2WinFont::SetAndReturnLastFont(kFont);
    Fill(t.box, 10, 10, 12, 235);
    DrawBorder(t.box, true);
    for (int i = 0; i < kTabCount; i++) {
        DrawButton(t.aTabs[i], kTabNames[i], i == static_cast<int>(gModel.eTab));
    }
    const int nLeft = t.box.nLeft + 10, nTop = t.box.nTop;
    switch (gModel.eTab) {
        case Tab::Items:
            for (int i = 0; i < kCategoryCount; i++) {
                DrawButton(t.aCategories[i], kCategoryNames[i], i == gModel.nCategory);
            }
            [[fallthrough]];
        case Tab::Travel:
            DrawTextBox(t.search, gModel.sSearch, "Search", gModel.eFocus == Focus::Search);
            DrawList(t);
            break;
        case Tab::Character:
            DrawLine({nLeft, t.level.nTop, t.minus.nLeft, t.level.nBottom}, "Target level", kWhite, 10);
            DrawButton(t.minus, "-", false);
            DrawTextBox(t.level, gModel.sLevel, "", gModel.eFocus == Focus::Level);
            DrawButton(t.plus, "+", false);
            DrawLine({nLeft, nTop + 120, t.box.nRight - 10, nTop + 148}, "Levels 1 to " + std::to_string(gModel.nMaxLevel), kGrey);
            break;
        case Tab::Unlocks:
            DrawLine({nLeft, nTop + 80, t.box.nRight - 10, nTop + 108}, "Opens every waypoint of this character.", kWhite);
            break;
        case Tab::Quests:
            if (gModel.bAsking) {
                DrawWrapped({nLeft + 30, nTop + 90, t.box.nRight - 40, nTop + 160}, kQuestWarning, kRed);
                DrawButton(t.confirm, "Confirm", !gModel.bOnCancel);
                DrawButton(t.cancel, "Cancel", gModel.bOnCancel);
            } else {
                DrawLine({nLeft, nTop + 80, t.box.nRight - 10, nTop + 108}, "Completes this difficulty's quests.", kWhite);
            }
            break;
    }
    if (!gModel.bAsking) {
        DrawButton(t.primary, gModel.PrimaryName(), false, gModel.PrimaryEnabled());
    }
    DrawButton(t.close, "Close", false);
    DrawWrapped(t.status, gModel.sStatus, kGold);
    D2Win::Src::D2WinFont::SetAndReturnLastFont(nPrevFont);
}

void Reset() {
    gModel.Reset();
    Listen(false);
}

#if D2_BACKEND_POSIX
bool StepPad(const ::Win32Posix::Pad::Intent& tIntent, uint64_t /*nNowMs*/) {
    namespace Pad = Win32Posix::Pad;
    if (!gModel.bOpen) {
        return false;
    }
    PadInput t;
    t.bPrevTab = Pad::IsPressed(tIntent, Pad::kCmdMenuPrevTab);
    t.bNextTab = Pad::IsPressed(tIntent, Pad::kCmdMenuNextTab);
    t.bLeft = Pad::IsPressed(tIntent, Pad::kCmdMenuLeft);
    t.bRight = Pad::IsPressed(tIntent, Pad::kCmdMenuRight);
    t.bUp = Pad::IsPressed(tIntent, Pad::kCmdMenuUp);
    t.bDown = Pad::IsPressed(tIntent, Pad::kCmdMenuDown);
    t.bSelect = Pad::IsPressed(tIntent, Pad::kCmdMenuSelect);
    t.bBack = Pad::IsPressed(tIntent, Pad::kCmdMenuBack) || Pad::IsPressed(tIntent, Pad::kCmdMenuClose);
    Send(gModel.Pad(t, ScreenW(), ScreenH()));
    AfterInput();
    return true;
}
#endif

bool HandleTouchDrag(bool bDown, int nX, int nY) {
    return gModel.Drag(bDown, nX, nY, ScreenW(), ScreenH());
}

bool IsEditing() {
    return gModel.bOpen && gModel.eFocus != Focus::None;
}

#if D2_BACKEND_POSIX
bool TextBox(::Win32Posix::Pad::PadRect* pBox) {
    if (!IsEditing() || !pBox) {
        return false;
    }
    const Layout t = CurrentLayout();
    const Rect& rc = gModel.eFocus == Focus::Search ? t.search : t.level;
    if (rc.Empty()) {
        return false;
    }
    *pBox = {rc.nLeft, rc.nTop, rc.nRight, rc.nBottom};
    return true;
}
#endif

uint64_t ScreenNumber() {
    return gModel.bOpen ? gScreenNum * 0xD6E8FEB86659FD93 : 0;
}

void HandleMessage(const uint8_t* pPayload, int nBytes) {
    gModel.HandleReply(pPayload, nBytes);
}

}  // namespace D2Client::UI::DevMenu
