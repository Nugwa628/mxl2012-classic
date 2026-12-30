// SPDX-License-Identifier: AGPL-3.0-or-later
// The belt refill switch and its indicator, on a server with the belt-refill mod.
#pragma once

#include <cstdint>

#include "Source/D2Headers/d2_platform.h"

namespace D2Client::UI::BeltRefill {

bool IsAvailable();
bool IsOn();
void Toggle();
void Frame(bool bPlaying);
void DrawIndicator();
void Reset();
void HandleMessage(const uint8_t* pPayload, int nBytes);

}  // namespace D2Client::UI::BeltRefill
