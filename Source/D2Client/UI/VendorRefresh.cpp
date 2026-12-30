// SPDX-License-Identifier: AGPL-3.0-or-later
// The button that restocks a vendor's shop, on a server with the vendor-refresh mod (VendorRefresh.h).
#include "Source/D2Client/UI/VendorRefresh.h"

namespace D2Client::UI::VendorRefresh {

bool IsShown() {
    return false;
}

#if D2_BACKEND_POSIX
::Win32Posix::Pad::PadRect ButtonRect() {
    return {};
}
#endif

void Draw() {}

bool Click(int /*nX*/, int /*nY*/, bool /*bDown*/) {
    return false;
}

void Reset() {}

void HandleMessage(const uint8_t* /*pPayload*/, int /*nBytes*/) {}

}  // namespace D2Client::UI::VendorRefresh
