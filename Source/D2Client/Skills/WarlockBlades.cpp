// SPDX-License-Identifier: MIT
//
// Copyright (c) 2026 CaptainLegbreak
// Portions adapted from Iblis-2R-Debug
//   https://github.com/CaptainLegbreak/Iblis-2R-Debug
//   Commit: 7b4dc083eff8a1782cb1411d35b40dcb6b419faf
//   Source: Source/D2Client/Skills/SkillsWar.cpp:478-502,732-771
//   Licensed under the MIT License (3rdparty/iblis-2r-debug/LICENSE).
//   See NOTICE for the D2MOO notice.
//
// MODIFIED for mxl2012-classic on 2026-12-31:
//   Redivivus C++17 types, WarlockTbls calc5 lookup, classic missile spawn APIs.

#include "Source/D2Client/Skills/WarlockBlades.h"

#if D2_HOST_CHECKS

#include "Source/D2Client/Skills/Skills.h"
#include "Source/D2Client/Unit/Missile.h"
#include "Source/D2Common/Composit/Composit.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/WarlockTbls.h"
#include "Source/D2Common/Skills/Skills.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/Fog/Fog.h"

namespace D2Client::SKILLS::WarlockBlades {
namespace {

BOOL SpawnBladeFan(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl, int32_t nCount,
                   eMissilesId eMissileId, bool bUseOffsetSpawn) {
    int32_t nTargetX = 0;
    int32_t nTargetY = 0;
    if (!Skills::GetCooordinates(pUnit, &nTargetX, &nTargetY)) {
      return 0;
    }

    const int32_t nOriginX = D2Common::Units::GetXPosFromDynamicPathUnit(pUnit);
    const int32_t nOriginY = D2Common::Units::GetYPosFromDynamicPathUnit(pUnit);
    int32_t nDX = nTargetX - nOriginX;
    int32_t nDY = nTargetY - nOriginY;
    if (nDX * nDX + nDY * nDY < 4) {
      nDX *= 4;
      nDY *= 4;
    }
    const bool bShort = (nDX * nDX + nDY * nDY) < 16;
    int32_t nPerpX = bShort ? 2 * nDY : nDY;
    int32_t nPerpY = -(bShort ? 2 * nDX : nDX);
    while (nPerpX * nPerpX + nPerpY * nPerpY > 3) {
      nPerpX /= 2;
      nPerpY /= 2;
    }

    int32_t nSign = -1;
    for (int32_t i = 0; i < nCount; ++i) {
      int32_t nOffsetX = 0;
      int32_t nOffsetY = 0;
      if (i > 0) {
        const int32_t nStep = (i + 1) / 2;
        nOffsetX = nPerpX * nSign * nStep;
        nOffsetY = nPerpY * nSign * nStep;
        nSign = -nSign;
      }
      if (bUseOffsetSpawn) {
        UNIT::Missile::CreateFromUnitWithOffset(pUnit, eMissileId, nOffsetX, nOffsetY, nTargetX, nTargetY, eSkill, nSkillLvl, 0);
      } else {
        Skills::CreateMissile(eMissileId, pUnit, eSkill, nSkillLvl, nOffsetX, nOffsetY, nTargetX, nTargetY);
      }
    }
    return 1;
}

} // namespace

BOOL __fastcall CltDo104WeaponFan(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    D2SkillsTxt* pSkillTxt = D2Common::Skills::GetLine(eSkill);
    if (!pUnit || !pSkillTxt) {
      return 0;
    }

    pUnit->eUnitFlags |= UNITFLAG_SKSRVDOFUNC;

    const auto* pSkillX = D2Common::DATATBLS::WarlockTbls::Skill((int)eSkill);
    const int32_t nCalc5 = pSkillX ? pSkillX->Calc[0] : -1;
    const int32_t nCount = nCalc5 >= 0 ? D2Common::Skills::D2GetSkillCalc(pUnit, nCalc5, eSkill, nSkillLvl) : 0;
    if (nCount <= 0) {
      return 0;
    }

    const int32_t nCltMissileA = pSkillTxt->cltmissile[1];
    if (nCltMissileA > -1 && nCltMissileA < D2Common::ITEMS::Items::sgptDataTable->nTxtMissilesSize) {
      const bool bUseOffset = (pSkillTxt->aFlagBytes[0] & (uint8_t)Fog::BitBuffer::gadwBitMasks[1]) != 0;
      return SpawnBladeFan(pUnit, eSkill, nSkillLvl, nCount, (eMissilesId)nCltMissileA, bUseOffset);
    }
    if (D2Common::COMPOSIT::Composit::HasWeaponDrawn(pUnit)) {
      int32_t nModLvl = nSkillLvl;
      const eMissilesId eBowMissile = D2Common::Skills::GetArrowModifierSkill(pUnit, &nModLvl);
      if (eBowMissile != ~MISSILE_Arrow) {
        return SpawnBladeFan(pUnit, eSkill, nModLvl, nCount, eBowMissile, false);
      }
    }
    return 1;
}

} // namespace D2Client::SKILLS::WarlockBlades

#endif // D2_HOST_CHECKS
