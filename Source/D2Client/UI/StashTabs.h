// The bigger stash on the screen: tabs, pages, stacks and what can be pressed. Ours, not reconstructed. The bodies are package 5's.
//
// ---- who calls, and when ---- (all on the main thread; every rectangle is in game pixels, as the mouse code compares them)
//   Inv.cpp         Draw, Click and InventoryRow in place of the original stash while IsShown.
//   Item.cpp        InventoryRow, wherever the client asks for page 4's layout: drawing, hit test, tooltip, drop.
//   SCmd.cpp        HandlePacket, for StashWire::kPacketId.
//   PanelSnap, PanelPages, Hints (7)  ListTargets for the focus, Step..., Press, the current tab.
//   TouchGame, TouchControls (8)      IsShown, IsMoveOn, SetMove; taps arrive as clicks.
//   StashCube (9)   CurrentTab, ListTargets.
#pragma once

#include "Source/D2Headers/d2_platform.h"

#if D2_BACKEND_POSIX

#include "Source/StormMac/Win32Posix/StashWire.h"
#include "Source/StormMac/Win32Posix/Win32PosixPad.h"

namespace D2Client::UI::StashTabs {

// ---- what is open ----

// Whether the stash is open with the bigger stash on. False with the switch off, for a classic character and in a mod whose row 5
// is not 10x10: the original panel is drawn, and nothing below has a meaning then.
bool IsShown();
StashWire::Tab CurrentTab();  // kTabPersonal when not shown
int CurrentPage();            // of kTabShared, 0 to 4; it is remembered while another tab is open
inline uint8_t LastSharedPage() { return static_cast<uint8_t>(CurrentPage()); }  // where "Send to Stash" puts what has no stack
// Why the shared tabs are closed, or kTextNone. The tabs can be opened all the same; the reason stands in them.
StashWire::Text ClosedReason();
// The tabs of this game from left to right; how many (5, or 7 in Median).
int ListTabs(StashWire::Tab (&aeTabs)[StashWire::kTabCount]);

// ---- changing it ----

// These send the command; the tab changes when the server's kState comes. An item on the pointer goes along. False when there is no
// such tab or page, or nothing is shown.
bool OpenTab(StashWire::Tab eTab, int nPage);
bool StepTab(int nStep);   // -1 or 1, round at the ends
bool StepPage(int nStep);  // the same for the pages of kTabShared; false on another tab

// ---- what can be pressed ----

enum TargetKind : uint8_t {
    kTargetTab,       // nCode: the StashWire::Tab
    kTargetPrevPage,
    kTargetNextPage,
    kTargetGrid,      // the whole grid of Personal or the shared page; its squares are the game's own. nCode: the player's page, 4 or 5
    kTargetStack,     // nCode: the item number
    kTargetTakeOne,   // the row of a chosen stack: 1, 3 or Max, then an arrow
    kTargetTakeThree,
    kTargetTakeMax,
    kTargetToBag,
    kTargetToCube,
    kTargetStoreAll,
    kTargetGold,
    kTargetClose,
    kTargetCube,       // Median's button that opens the cube
    kTargetCubeGrid,   // StashCube's
    kTargetTransmute,  // the same
    kTargetSend,       // "Send to Stash", on a realm that has it
};
struct Target {
    ::Win32Posix::Pad::PadRect rc;  // the area Click accepts, and at least the picture's
    TargetKind eKind;
    uint32_t nCode;
};
constexpr int kMaxTargets = 128;  // 100 orbs, seven tabs and the buttons
// Everything that can be pressed now, StashCube's included; how many. 0 when not shown. Made anew from each frame's layout.
int ListTargets(Target* pTargets, int nMax);
// A left click there, as Click does it: the pad's A.
void Press(const Target& tTarget);
// The chosen stack's item number; false without one. X takes from it.
bool ChosenStack(uint16_t* pnItemNumber);
// Items from a stack to the bag, the cube or the pointer.
void TakeFrom(uint16_t nItemNumber, uint8_t nCount, StashWire::Target eTarget);

// ---- Move ----

// While it is on, a click or a tap on an item sends it to the other side at once. Touch's button turns it on and off; it goes off
// when the stash closes. The pad's Y and the mouse's Ctrl do the same for one item with MoveAt, without turning it on.
bool IsMoveOn();
void SetMove(bool bOn);
// Moves what is under this point: an item of either side, or one from a stack. False when nothing is there.
bool MoveAt(int nX, int nY);

// ---- Send to Stash ----

// While it is on, a click or a tap on a bag item sends it to the stash through the server. It and Move exclude each other.
bool IsSendMode();
void SetSendMode(bool bOn);
// Sends the bag item under this point, without the mode. False when there is none or the game has no "Send to Stash".
bool SendAt(int nX, int nY);

// ---- for the game's own code ----

// The row of inventory.txt by which the client lays out one of the player's pages while IsShown: for page 4 in Median, and for
// page 5, the shop panel's row. nRow, unchanged, in every other case. Only the client's layout: the grid itself stays.
int InventoryRow(int nPage, int nRow);
void Draw();
void DrawOnTop();  // the message: after the game's tooltips, which would hide it
// Why this game and character have the original stash whatever the switch says, for the Options row; nullptr when they needn't.
const char* WhyNotHere();
// A mouse button in the panel. True when it was used: the original's click code is then left out.
bool Click(int nX, int nY, ::Win32Posix::Pad::PointerButton eButton, bool bDown);
// The stash has opened or closed.
void NoteOpen(bool bOpen);
// kPacketSize bytes from the server. What StashWire::Decode refuses is ignored.
void HandlePacket(const uint8_t* pBytes);
// How many are on a stack, and the shared gold, as the server last said.
int CountOf(uint16_t nItemNumber);
uint32_t SharedGold();
// The most the shown shared gold may be: a realm counts each page by itself.
uint32_t SharedGoldMax();
bool CanWithdrawGold();

constexpr int32_t kMaxStashDistance = 50;  // server rejects distance >= 0x33
int32_t StashDistance(int32_t nX0, int32_t nY0, int32_t nX1, int32_t nY1);
bool ShouldCloseForWalkAway(int32_t nAnchorX, int32_t nAnchorY, int32_t nPlayerX, int32_t nPlayerY, bool bSameOrAdjacentRoom, bool bSameTownLevel);
bool CheckWalkAway();

}  // namespace D2Client::UI::StashTabs

#endif  // D2_BACKEND_POSIX
