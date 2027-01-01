// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "Source/D2Headers/d2_platform.h"

#if D2_HOST_CHECKS

#include <cstdint>
#include <vector>

namespace D2Client::GAME::WarlockWire {

struct Minion {
    uint32_t nUnitId;
    uint16_t nMonster;
    uint16_t nSkill;
    uint8_t nLevel;
    uint8_t bBound;
};

struct Roster {
    uint32_t nOwner;
    std::vector<Minion> aMinions;
};

struct SuccessEvent {
    uint32_t nOwner;
    uint16_t nSkill;
    uint32_t nSerial;
    uint32_t nTarget;
};

using SuccessFn = void (*)(const SuccessEvent&);

void Handle(const uint8_t* pPayload, int nPayload);
void ResetGame();
void RemoveOwner(uint32_t nOwner);
const Roster* RosterOf(uint32_t nOwner);
void OnSuccess(SuccessFn pfn);

}  // namespace D2Client::GAME::WarlockWire

#endif
