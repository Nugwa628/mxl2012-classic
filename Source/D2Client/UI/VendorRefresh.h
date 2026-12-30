// SPDX-License-Identifier: AGPL-3.0-or-later
// The button that restocks a vendor's shop, on a server with the vendor-refresh mod.
#pragma once

#include <cstdint>

#include "Source/D2Headers/d2_platform.h"

#if D2_BACKEND_POSIX
#include "Source/StormMac/Win32Posix/Win32PosixPad.h"
#endif

namespace D2Client::UI::VendorRefresh {

bool IsShown();
#if D2_BACKEND_POSIX
::Win32Posix::Pad::PadRect ButtonRect();
#endif
void Draw();
bool Click(int nX, int nY, bool bDown);
void Reset();
void HandleMessage(const uint8_t* pPayload, int nBytes);

}  // namespace D2Client::UI::VendorRefresh
