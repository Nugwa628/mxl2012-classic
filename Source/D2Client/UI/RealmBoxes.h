// SPDX-License-Identifier: AGPL-3.0-or-later
// In-game Online Realm panel and error boxes (modeled on WifiBoxes.h; independent of Wi-Fi play).
#pragma once

#include <cstdint>
#include <string>

#include "Source/D2Headers/d2_platform.h"
#include "Source/D2Launch/Src/RealmWords.h"

#if D2_BACKEND_POSIX
#include "Source/StormMac/Win32Posix/Win32PosixPad.h"
#endif

namespace D2Client::UI::RealmBoxes {

// True when the running game is connected to the online realm (never true for offline SP or Wi-Fi play).
bool IsOurs();

// Called once per game frame before input to check for realm errors/disconnects.
void Frame();

// The game has ended for a reason that the player has not put away yet.
bool HasUnreadEnd();
// After the game, for MessageGameLoop: the reason alone on the screen until the player puts it away. Nothing to read: ends at once.
uint32_t __stdcall StepEndScreen(uint32_t nTurn);

// Opens the in-game Online Realm info panel from the Esc menu.
void OpenPanel();
void ClosePanel();

// True when the realm panel or an error box is currently open over the world.
bool IsOpen();

// Changes whenever the shown box changes (0 when closed), for Pad::SetTouchScreen.
uint64_t ScreenNumber();

// Draws the active panel or error box over the finished frame (800x600 and 1068x600 wide).
void Draw();

#if D2_BACKEND_POSIX
// Handles controller navigation when a realm box is open; returns false if none is open.
bool StepPad(const Win32Posix::Pad::Intent& tIntent, uint64_t nNowMs);
#endif

// Formats the realm panel summary lines (pure, unit-tested).
std::string PanelSummaryLine(const std::string& sRealm, const std::string& sAccount,
                             D2Launch::Src::RealmWords::Platform ePlatform);

// Computes centered panel rectangle fitting cleanly inside 640x480, 800x600, 1068x600, or any larger screen.
D2Launch::Src::RealmWords::Rect ComputeBoxRect(int nScreenW, int nScreenH);

}  // namespace D2Client::UI::RealmBoxes
