// SPDX-License-Identifier: AGPL-3.0-or-later
// The developer menu of a realm game whose server has the dev-menu mod (DevMenu.h).
#include "Source/D2Client/UI/DevMenu.h"

namespace D2Client::UI::DevMenu {

bool IsAvailable() {
    return false;
}

void Toggle() {}

void Open() {}

void Close() {}

bool IsOpen() {
    return false;
}

void Frame() {}

void Draw() {}

void Reset() {}

#if D2_BACKEND_POSIX
bool StepPad(const ::Win32Posix::Pad::Intent& /*tIntent*/, uint64_t /*nNowMs*/) {
    return false;
}
#endif

bool HandleTouchDrag(bool /*bDown*/, int /*nX*/, int /*nY*/) {
    return false;
}

bool IsEditing() {
    return false;
}

#if D2_BACKEND_POSIX
bool TextBox(::Win32Posix::Pad::PadRect* /*pBox*/) {
    return false;
}
#endif

uint64_t ScreenNumber() {
    return 0;
}

void HandleMessage(const uint8_t* /*pPayload*/, int /*nBytes*/) {}

}  // namespace D2Client::UI::DevMenu
