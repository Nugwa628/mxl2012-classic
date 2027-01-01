// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Client/UI/WarlockPetUI.h"

#if D2_HOST_CHECKS

#include <cstdio>
#include <cstring>

#include "Source/D2Client/Engine/Cursor.h"
#include "Source/D2Client/Engine/Gfx.h"
#include "Source/D2Client/Unit/CUnit.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Headers/d2_enums.h"
#include "Source/D2Lang/D2Lang.h"
#include "Source/D2Win/D2Win.h"

namespace D2Client::UI::WarlockPetUI {

namespace {

constexpr uint32_t kNoTarget = 0xFFFFFFFFu;
uint32_t s_nSkippedNoOwner = 0;

int ResolveSuccessOverlay(uint16_t nSkill) {
    const D2DataTableTxtStrc* pTables = D2Common::ITEMS::Items::sgptDataTable;
    if (!pTables || !pTables->pTxtSkills || (int)nSkill >= pTables->nTxtSkillsCount) {
        return -1;
    }
    const D2SkillsTxt& tSkill = pTables->pTxtSkills[nSkill];
    if (tSkill.srvoverlay > 0) {
        return tSkill.srvoverlay;
    }
    if (tSkill.castoverlay > 0) {
        return tSkill.castoverlay;
    }
    if (tSkill.prgoverlay > 0) {
        return tSkill.prgoverlay;
    }
    if (tSkill.cltoverlaya > 0) {
        return tSkill.cltoverlaya;
    }
    return -1;
}

}  // namespace

void Register() { GAME::WarlockWire::OnSuccess(OnWarlockSuccess); }

void Unregister() { GAME::WarlockWire::OnSuccess(nullptr); }

uint32_t SkippedSuccessCount() { return s_nSkippedNoOwner; }

void ResetStats() { s_nSkippedNoOwner = 0; }

void OnWarlockSuccess(const GAME::WarlockWire::SuccessEvent& tEvent) {
    const int nOverlay = ResolveSuccessOverlay(tEvent.nSkill);
    if (nOverlay <= 0) {
        return;
    }
    D2UnitStrc* pTarget = nullptr;
    if (tEvent.nTarget != kNoTarget) {
        pTarget = UNIT::CUnit::UnitGetFromId(tEvent.nTarget, UNIT_MONSTER);
    }
    if (pTarget) {
        Engine::Gfx::AddOverlayToUnit(pTarget, (eOverlayId)nOverlay, 2, 0, 0, 0, 0, 0);
        return;
    }
    D2UnitStrc* pOwner = UNIT::CUnit::UnitGetFromId(tEvent.nOwner, UNIT_PLAYER);
    if (!pOwner) {
        ++s_nSkippedNoOwner;
        return;
    }
    if (!Engine::Gfx::HasOverlayOfType(pOwner, nOverlay)) {
        Engine::Gfx::AddOverlayToUnit(pOwner, (eOverlayId)nOverlay, 2, 0, 0, 0, 0, 0);
    }
}

const GAME::WarlockWire::Minion* FindMinion(uint32_t nOwnerGuid, uint32_t nUnitGuid) {
    const GAME::WarlockWire::Roster* pRoster = GAME::WarlockWire::RosterOf(nOwnerGuid);
    if (!pRoster) {
        return nullptr;
    }
    for (const GAME::WarlockWire::Minion& tMinion : pRoster->aMinions) {
        if (tMinion.nUnitId == nUnitGuid) {
            return &tMinion;
        }
    }
    return nullptr;
}

void DrawPetOverlayAndTooltip(D2UnitStrc* pPlayer, int32_t nPetGuid, int nDrawX, int nDrawY) {
    if (!pPlayer || nPetGuid == -1) {
        return;
    }
    const GAME::WarlockWire::Minion* pMinion = FindMinion(pPlayer->nUnitGUID, (uint32_t)nPetGuid);
    if (!pMinion) {
        return;
    }
    if (pMinion->bBound) {
        uint16_t wszBound[8] = {};
        D2Lang::toUnicode(wszBound, "B", _countof(wszBound));
        const int32_t nPrevFont = D2Win::Src::D2WinFont::SetAndReturnLastFont(6);
        D2Win::Src::D2WinFont::D2WinFontDrawText(wszBound, nDrawX + 34, 0x37, 4, 0);
        D2Win::Src::D2WinFont::SetAndReturnLastFont(nPrevFont);
    }
    const int nMouseX = Cursor::GetMouseX();
    const int nMouseY = Cursor::GetMouseY();
    if (nMouseX < nDrawX || nMouseX > nDrawX + 0x2e || nMouseY < 0x18 || nMouseY > 0x18 + 0x24) {
        return;
    }
    char szTip[64];
    if (pMinion->bBound) {
        snprintf(szTip, sizeof(szTip), "Bound Demon (Lv. %u)", (unsigned)pMinion->nLevel);
    } else {
        snprintf(szTip, sizeof(szTip), "Demon (Lv. %u)", (unsigned)pMinion->nLevel);
    }
    uint16_t wszTip[64] = {};
    D2Lang::toUnicode(wszTip, szTip, _countof(wszTip));
    D2Win::Src::D2WinFont::TextTooltipSetAttributes(wszTip, nDrawX, nDrawY + 0x24, 0, 0);
}

}  // namespace D2Client::UI::WarlockPetUI

#endif
