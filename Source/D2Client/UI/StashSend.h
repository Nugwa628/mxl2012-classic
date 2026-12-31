// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace D2Client::UI::StashSend {

// True iff in a realm game with both stash-send (channel 11) AND shared stash active.
bool IsOffered();
// Sends 6-byte request [1][guid LE][tab] on XP_STASHSEND_CHANNEL (11).
// Returns false if not offered, tab invalid (not 0..4 and not 255), guid synthetic (>= 0xFF000000), or send failed.
bool Send(uint32_t nItemGuid, uint8_t nTab);
void Reset();
void HandleMessage(const uint8_t* pPayload, int nBytes);

}  // namespace D2Client::UI::StashSend
