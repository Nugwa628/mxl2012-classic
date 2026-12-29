// The realm's own page of the player's inventory, page 6: players see its gold part, 10x6 squares for charms only. Ours, not reconstructed.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The server keeps 16x16 squares. What lies past the gold part stays there, as in D2R: players don't see it, and no command names it or puts it there.
// The server owns the page. A move is asked for with 0xEC and is done when the item's own messages say so; nothing here changes the inventory.
//   ExtraPages.Rules.h    the messages' bytes, the moves under way, what fits where. No game header.
//   ExtraPages.cpp        the messages and the moves.
//   ExtraPages.Bonuses.cpp  the list of what the charms give.
//   ExtraPages.Panel.cpp  the panel: picture, mouse, places for the controller.
// All on the main thread. Outside the realm IsReady is false, and nothing of this is seen or sent.
#pragma once

#include "Source/D2Headers/d2_platform.h"

#if D2_BACKEND_POSIX

#include <stdint.h>

#include "Source/StormMac/Win32Posix/Win32PosixPad.h"

struct D2UnitStrc;

namespace D2Client::UI::ExtraPages {

constexpr int kPage = 6;     // eInventoryPage; pGrids[8]
constexpr int kColumns = 16;  // what the server keeps
constexpr int kRows = 16;
constexpr int kCharmColumns = 10;  // the gold part, from the first square: all that players see
constexpr int kCharmRows = 6;

// ---- messages and moves (ExtraPages.cpp) ----

// In a realm game whose server has accepted us and has this page in its layout.
bool IsReady();
// A whole 0xEC message. One that is broken or unknown is left out.
void HandleMessage(const uint8_t* pBytes, int nBytes);
// Every frame, and with each new game. UI::QuickMove calls both: nobody else has to.
void Step(bool bPlaying);
void Reset();
// No page 6 from here on: before any game starts, when one has ended, and with each new connection, which then switches a realm's on again.
void SwitchOff();

enum Place : uint8_t {
    kPlaceNo,    // not wholly in the gold part, no charm, or on two items
    kPlaceFree,
    kPlaceSwap,  // on one item, which comes to the pointer
};
// What the server would say to pItem with its first square there. Only a guess for the colour: the server decides.
Place WhatFits(D2UnitStrc* pItem, int nColumn, int nRow);
// A click on a square of the gold part: lifts the item there, or puts down the one on the pointer with its first square there. False: nothing was sent,
// and the game's sound tells when it can't be done. Outside the gold part and on an empty square nothing happens.
bool ClickSquare(int nColumn, int nRow);
// To the other side, the bag or the gold part, where there is room for it. False as above.
bool QuickMove(D2UnitStrc* pItem);
// This charm's bonuses are in the player's numbers now: its needs are met, it lies in the bag or the gold part, and it is the one copy that counts.
bool IsCounting(D2UnitStrc* pItem);
struct BonusLine {
    enum Kind : uint8_t {
        kName,
        kNameOff,  // of a charm that doesn't count, as kBonusOff
        kBonus,
        kBonusOff,
        kMuted,
    };
    Kind eKind;
    uint16_t wsz[128];
};
// The bonus page's lines, not wrapped and without colour codes: the sum of the charms that count, or each charm under its name.
// Good until the next call of the same kind. Cheap to call each frame. None while the page isn't ready.
int ListBonuses(bool bByCharm, const BonusLine** ppLines);
// Reset calls it: the next game's items may have the same numbers, and its player another class.
void ForgetBonuses();
// The pointer is a move's own: nothing the player presses may use it.
bool IsUnderWay();
// No other command may go out for this item.
bool IsWaiting(D2UnitStrc* pItem);
// For the test steps alone (Input/PadTestCall.cpp): plays the page's server in a game that has none, and gets every command of a move. Null: no more.
// False on the realm and in Wi-Fi play, where there is never one. It goes with the game.
using TestServer = void (*)(const uint8_t* pBytes, int nBytes);
bool SetTestServer(TestServer pfn);

// ---- the panel (ExtraPages.Panel.cpp) ----

enum Page : uint8_t {
    kPageGrid,
    kPageBonuses,
};

// Drawn now, beside the inventory. Never while the stash, the cube, a shop, a trade or another panel has the left side.
bool IsShown();
// The inventory is open and nothing else has the left side: SetOpen(true) would show the panel now.
bool CanOpen();
// The button in the inventory; hidden when the Options switch is off, while key and controller still open the panel.
bool IsButtonShown();
bool IsButtonOptionOn();
void SetButtonOption(bool bOn);
void SetOpen(bool bOpen);
bool IsOpen();
Page CurrentPage();
void SetPage(Page ePage);
bool IsByCharm();
void SetByCharm(bool bByCharm);
// Shift+I with the inventory open: closed -> grid -> bonuses -> closed.
bool CycleByKey();
// Scroll the bonus list by nDeltaLines (negative = up, positive = down). True when the scroll offset moved.
bool CanScrollBonuses(int nDeltaLines);
bool ScrollBonuses(int nDeltaLines);
// With the inventory's picture, and after the game's tooltips.
void Draw();
void DrawTip();
void DrawOnTop();
// True when it was used: the original's click/wheel/key code is then left out.
bool Click(int nX, int nY, ::Win32Posix::Pad::PointerButton eButton, bool bDown);
bool Wheel(int nX, int nY, int nDelta);
bool HandleKeyDown(uint32_t nVirtualKey, bool bRepeat);
bool HandleTouchDrag(bool bFingerDown, int nX, int nY);
void Hover(int nX, int nY);
bool IsDraggingScroll();
// The left button went down on something of ours: its release is ours too, wherever it comes.
bool HoldsMouse();
bool Contains(int nX, int nY);
uint64_t PanelKey();
void NoteHidden();
void FreeResources();
// The item of the page under this point, or null.
D2UnitStrc* ItemAt(int nX, int nY);
// Touch's button: while it is on, a tap on an item sends it to the other side. It goes off when the panel closes.
bool IsMoveOn();
void SetMove(bool bOn);
bool MoveAt(int nX, int nY);

enum TargetKind : uint8_t {
    kTargetSquares,    // the 10x6 squares; the first one is nColumn, nRow of the page
    kTargetButton,     // the button in the inventory
    kTargetClose,      // close button on the charm panel
    kTargetPageGrid,   // switch to grid page
    kTargetPageStats,  // switch to bonuses page
    kTargetListMode,   // sum / by charm toggle (bonus page only)
    kTargetBonusList,  // the bonus text box (for controller D-pad scroll-then-step)
};
struct Target {
    ::Win32Posix::Pad::PadRect rc;
    TargetKind eKind;
    int nCode;
    int nColumn, nRow, nColumns, nRows;
};
constexpr int kMaxTargets = 12;
int ListTargets(Target* pTargets, int nMax);
void Press(const Target& tTarget);

}  // namespace D2Client::UI::ExtraPages

#endif  // D2_BACKEND_POSIX
