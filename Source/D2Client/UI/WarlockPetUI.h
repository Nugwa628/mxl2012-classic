// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "Source/D2Headers/d2_platform.h"

#if D2_HOST_CHECKS

#include <cstdint>

#include "Source/D2Client/Game/WarlockWire.h"

struct D2UnitStrc;

namespace D2Client::UI::WarlockPetUI {

void Register();
void Unregister();
void OnWarlockSuccess(const GAME::WarlockWire::SuccessEvent& tEvent);
uint32_t SkippedSuccessCount();
void ResetStats();

const GAME::WarlockWire::Minion* FindMinion(uint32_t nOwnerGuid, uint32_t nUnitGuid);
void DrawPetOverlayAndTooltip(D2UnitStrc* pPlayer, int32_t nPetGuid, int nDrawX, int nDrawY);

}  // namespace D2Client::UI::WarlockPetUI

#endif
