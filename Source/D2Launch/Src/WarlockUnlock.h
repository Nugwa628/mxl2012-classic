// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>

#include "Source/D2Headers/d2_enums.h"

inline bool& WarlockUnlocked() {
    static bool bUnlocked = false;
    return bUnlocked;
}

// The create request's status: every new realm Expansion hero is Edition 3; store the input, never this value.
inline uint32_t CreateWireStatus(uint32_t status, bool bRealm) {
    status &= ~(uint32_t)PLAYERSTATUS_Rotw;
    if (bRealm && (status & PLAYERSTATUS_Expansion)) {
        status |= PLAYERSTATUS_Rotw;
    }
    return status;
}
