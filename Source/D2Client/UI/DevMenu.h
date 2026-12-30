// SPDX-License-Identifier: AGPL-3.0-or-later
// The developer menu of a realm game whose server has the dev-menu mod.
#pragma once

#include <cstdint>

#include "Source/D2Headers/d2_platform.h"

#if D2_BACKEND_POSIX
#include "Source/StormMac/Win32Posix/Win32PosixPad.h"
#endif

namespace D2Client::UI::DevMenu {

bool IsAvailable();
void Toggle();
void Open();
void Close();
bool IsOpen();
void Frame();
void Draw();
void Reset();
#if D2_BACKEND_POSIX
bool StepPad(const ::Win32Posix::Pad::Intent& tIntent, uint64_t nNowMs);
#endif
bool HandleTouchDrag(bool bDown, int nX, int nY);
bool IsEditing();
#if D2_BACKEND_POSIX
bool TextBox(::Win32Posix::Pad::PadRect* pBox);
#endif
uint64_t ScreenNumber();
void HandleMessage(const uint8_t* pPayload, int nBytes);

}  // namespace D2Client::UI::DevMenu
