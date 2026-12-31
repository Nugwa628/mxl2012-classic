// SPDX-License-Identifier: GPL-3.0-only
//
// Portions adapted from Iblis-Engine
//   https://github.com/CaptainLegbreak/Iblis-Engine
//   Commit: 515014b13e92bceeda884da80eb01051983c8fb1
//   Source: engine/patches/0006-skill-ring-of-fire.patch, 0023-client-periodic-skills.patch, 0033-sigils.patch, 0040-flame-wave.patch, 0261-cleave-client-rate.patch, 0278-mirrored-blades.patch, 0281-sigil-explosion-client.patch, 0284-eldritch-blast-flag.patch
//   Licensed under the GNU General Public License, version 3 (LICENSE-GPL-3.0.txt).
//   See NOTICE for the D2MOO, Iblis-Codex, SDL and zlib notices.
//
// MODIFIED for this repository on 2026-12-31:
//   Redivivus C++17 types, per-game state struct, direct table slot wiring, WarlockTbls sidecar lookups, cross-lane WarlockGfx and WarlockWave hooks.

#include "Source/D2Client/Skills/WarlockCasts.h"

#if D2_HOST_CHECKS

#include <cstring>
#include <vector>

#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/Skills/Skills.h"
#include "Source/D2Client/Skills/SkillsAss.h"
#include "Source/D2Client/Skills/SkillsBar.h"
#include "Source/D2Client/Skills/SkillsNec.h"
#include "Source/D2Client/Skills/SkillsSor.h"
#include "Source/D2Client/Unit/CUnit.h"
#include "Source/D2Client/Unit/Missile.h"
#include "Source/D2Common/Collision.h"
#include "Source/D2Common/Composit/Composit.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2SkillArgStrc.h"
#include "Source/D2Common/D2SkillStrc.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/ItemStats.h"
#include "Source/D2Common/DataTbls/MissileTbls.h"
#include "Source/D2Common/DataTbls/WarlockTbls.h"
#include "Source/D2Common/Merc.h"
#include "Source/D2Common/Skills/Skills.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Headers/D2UnitAccess.h"
#include "Source/Fog/Fog.h"

namespace D2Client::ENGINE::WarlockGfx {
void RecordMirrorCast(uint32_t nUnitId, int32_t nCopies, int32_t nDurationFrames);
void TriggerCleaveOverlay(D2UnitStrc* pUnit);
}

namespace D2Client::UNIT::WarlockWave {
void SetWave(D2UnitStrc* pMissile, uint32_t nWave);
}

namespace D2Client::SKILLS::WarlockCasts {
namespace {

struct PeriodicState {
    uint32_t nFrame = 0;
    int32_t nPeriodicDepth = 0;
    const D2SkillsTxt* pLastSkillsTable = nullptr;
    std::vector<int32_t> aPeriodicSkills;
};

PeriodicState s_tState;

void EnsurePeriodicList() {
    auto* pData = D2Common::ITEMS::Items::sgptDataTable;
    if (!pData || !pData->pTxtSkills) {
      s_tState.pLastSkillsTable = nullptr;
      s_tState.aPeriodicSkills.clear();
      return;
    }
    if (s_tState.pLastSkillsTable == pData->pTxtSkills) {
      return;
    }
    s_tState.pLastSkillsTable = pData->pTxtSkills;
    s_tState.aPeriodicSkills.clear();
    for (int32_t nSkill = 0; nSkill < pData->nTxtSkillsCount; ++nSkill) {
      const D2SkillsTxt& rTxt = pData->pTxtSkills[nSkill];
      if (rTxt.cltdofunc == 109 && rTxt.aurastate > 0 &&
          (rTxt.aFlagBytes[0] & (uint8_t)Fog::BitBuffer::gadwBitMasks[6])) {
        s_tState.aPeriodicSkills.push_back(nSkill);
      }
    }
}

} // namespace

void ResetGame() {
    s_tState.nFrame = 0;
    s_tState.nPeriodicDepth = 0;
    s_tState.pLastSkillsTable = nullptr;
    s_tState.aPeriodicSkills.clear();
}

void TickPeriodic() {
    ++s_tState.nFrame;
    EnsurePeriodicList();
    if (s_tState.aPeriodicSkills.empty()) {
      return;
    }
    auto* pData = D2Common::ITEMS::Items::sgptDataTable;
    if (!pData || !pData->pTxtSkills) {
      return;
    }

    for (int32_t nSkill : s_tState.aPeriodicSkills) {
      const D2SkillsTxt& rTxt = pData->pTxtSkills[nSkill];
      for (int i = 0; i < 128; ++i) {
        for (D2UnitStrc* pUnit = UNIT::CUnit::ServerSideUnitHashTables[UNIT_PLAYER][i];
             pUnit; pUnit = pUnit->pListNext) {
          if (!D2Common::DATATBLS::ItemStats::StatsGetState(pUnit, rTxt.aurastate)) {
            continue;
          }
          D2SkillStrc* pSkill = D2Common::Skills::GetSkillByIdAndOwner(pUnit, (eD2Skills)nSkill, -1);
          const int32_t nLevel = pSkill ? D2Common::Skills::GetSkillLevel(pUnit, pSkill, 1) : 1;
          int32_t nDelay = D2Common::Skills::D2GetSkillCalc(pUnit, rTxt.perdelay, (eD2Skills)nSkill, nLevel);
          if (nDelay < 1) {
            nDelay = 25;
          }
          if (s_tState.nFrame % static_cast<uint32_t>(nDelay) != 0) {
            continue;
          }
          ++s_tState.nPeriodicDepth;
          CltDo109EldritchBlast(pUnit, (eD2Skills)nSkill, nLevel);
          --s_tState.nPeriodicDepth;
        }
      }
    }
}

BOOL __fastcall CltSt57MirroredBlades(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    D2SkillsTxt* pSkillTxt = D2Common::Skills::GetLine(eSkill);
    if (pUnit && pSkillTxt) {
      const BOOL bBow = D2Common::COMPOSIT::Composit::HasWeaponDrawn(pUnit);
      int32_t nCopies = 0;
      const auto* pSkillX = D2Common::DATATBLS::WarlockTbls::Skill((int)eSkill);
      const int32_t nCalc5 = pSkillX ? pSkillX->Calc[0] : -1;
      const int32_t nAttacks = nCalc5 >= 0 ? D2Common::Skills::D2GetSkillCalc(pUnit, nCalc5, eSkill, nSkillLvl) : 0;
      if (nAttacks > 0 && !bBow) {
        const int32_t nMax = D2Common::Skills::D2GetSkillCalc(pUnit, pSkillTxt->cltcalc[1], eSkill, nSkillLvl);
        nCopies = nAttacks - 1;
        if (nCopies > nMax) {
          nCopies = nMax;
        }
        if (nCopies < 0) {
          nCopies = 0;
        }
      }
      int32_t nDuration = D2Common::Merc::GetCounter1(pUnit);
      if (nDuration <= 0) {
        nDuration = 20;
      }
      ENGINE::WarlockGfx::RecordMirrorCast(UnitGetId(pUnit), nCopies, nDuration);
    }

    return SkillsBar::CltStFuncAllocStatListByCltCalc(pUnit, eSkill, nSkillLvl);
}

BOOL __fastcall CltSt59Cleave(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    ENGINE::WarlockGfx::TriggerCleaveOverlay(pUnit);
    return SkillsBar::CltStFuncAllocStatListByCltCalc(pUnit, eSkill, nSkillLvl);
}

BOOL __fastcall CltSt60EldritchBlast(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    if (!pUnit) {
      return 0;
    }
    D2SkillStrc* pSkill = D2Common::Skills::GetSkillByIdAndOwner(pUnit, eSkill, -1);
    if (!pSkill) {
      pSkill = D2Common::Units::GetCurrentSkill(pUnit);
      if (!pSkill || D2Common::Skills::GetSkillId(pSkill, __FILE__, __LINE__) != eSkill) {
        return 0;
      }
    }
    D2Common::Skills::SetParam1(pSkill, static_cast<int32_t>(s_tState.nFrame));
    return 1;
}

BOOL __fastcall CltDo98SigilDeathExplosion(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    D2UnitStrc* pTarget = pUnit ? UNIT::CUnit::GetConfirmedTargetUnit(pUnit) : nullptr;
    if (!pTarget || UnitGetType(pTarget) != UNIT_MONSTER) {
      return 0;
    }
    const int32_t nTargetX = D2Common::Units::GetXPosFromDynamicPathUnit(pTarget);
    const int32_t nTargetY = D2Common::Units::GetYPosFromDynamicPathUnit(pTarget);
    return SkillsNec::CltCreateTeethMissiles(pUnit, eSkill, nSkillLvl, nTargetX, nTargetY, UnitGetClass(pTarget));
}

BOOL __fastcall CltDo99RingOfFire(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    D2SkillsTxt* pSkillTxt = D2Common::Skills::GetLine(eSkill);
    if (!pUnit || !pSkillTxt) {
      return 0;
    }

    const eMissilesId eMissileId = SkillsAss::GetCltMissileByAuraLevel(pUnit, eSkill);
    if ((int)eMissileId < 0 || (int)eMissileId >= D2Common::ITEMS::Items::sgptDataTable->nTxtMissilesSize) {
      return 0;
    }

    pUnit->eUnitFlags |= UNITFLAG_SKSRVDOFUNC;

    int32_t nVelocity = D2Common::DATATBLS::MissileTbls::CalcVelocity(eMissileId, nSkillLvl);
    nVelocity += D2Common::Skills::D2GetSkillCalc(pUnit, pSkillTxt->calc[2], eSkill, nSkillLvl);
    const int32_t nCount = D2Common::Skills::D2GetSkillCalc(pUnit, pSkillTxt->calc[1], eSkill, nSkillLvl);

    static constexpr int32_t kRingX[64] = {
        30, 29, 29, 28, 27, 26, 24, 23, 21, 19, 16, 14, 11, 8, 5, 2, 0, -2, -5, -8, -11, -14, -16, -19, -21, -23, -24,
        -26, -27, -28, -29, -29, -30, -29, -29, -28, -27, -26, -24, -23, -21, -19, -16, -14, -11, -8, -5, -2, 0, 2, 5,
        8, 11, 14, 16, 19, 21, 23, 24, 26, 27, 28, 29, 29
    };
    static constexpr int32_t kRingY[64] = {
        0, 2, 5, 8, 11, 14, 16, 19, 21, 23, 24, 26, 27, 28, 29, 29, 30, 29, 29, 28, 27, 26, 24, 23, 21, 19, 16, 14, 11,
        8, 5, 2, 0, -2, -5, -8, -11, -14, -16, -19, -21, -23, -24, -26, -27, -28, -29, -29, -30, -29, -29, -28, -27,
        -26, -24, -23, -21, -19, -16, -14, -11, -8, -5, -2
    };

    int32_t nRounded = 1;
    while (nRounded < nCount && nRounded < 64) {
      nRounded *= 2;
    }
    const int32_t nStride = 64 / nRounded;

    D2SkillArgStrc sArg;
    memset(&sArg, 0, sizeof(sArg));
    sArg.nFlags = 3;
    sArg.nX = D2Common::Units::GetXPosFromDynamicPathUnit(pUnit);
    sArg.nY = D2Common::Units::GetYPosFromDynamicPathUnit(pUnit);
    sArg.nMissileTxtNo = eMissileId;
    sArg.pOwner = pUnit;
    sArg.eSkillNo = eSkill;
    sArg.nSkillLevel = nSkillLvl;
    if (nVelocity) {
      sArg.nFlags |= 4;
      sArg.nVelocityOverride = nVelocity;
    }

    for (int32_t i = 0; i < 64; i += nStride) {
      sArg.nUnitX = kRingX[i];
      sArg.nUnitY = kRingY[i];
      UNIT::Missile::CreateMissile(&sArg);
    }
    return 1;
}

BOOL __fastcall CltDo100FlameWave(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    if (!pUnit) {
      return 0;
    }
    pUnit->eUnitFlags |= UNITFLAG_SKSRVDOFUNC;

    D2SkillsTxt* pSkillTxt = D2Common::Skills::GetLine(eSkill);
    if (!pSkillTxt) {
      return 0;
    }
    const int32_t nMissile = pSkillTxt->cltmissile[1];
    if (nMissile < 0 || nMissile >= D2Common::ITEMS::Items::sgptDataTable->nTxtMissilesSize) {
      return 0;
    }

    int32_t nTargetX = 0;
    int32_t nTargetY = 0;
    if (!Skills::GetCooordinates(pUnit, &nTargetX, &nTargetY)) {
      return 0;
    }

    const int32_t nLanes = D2Common::Skills::D2GetSkillCalc(pUnit, pSkillTxt->calc[0], eSkill, nSkillLvl);
    const int32_t nDelay = D2Common::Skills::D2GetSkillCalc(pUnit, pSkillTxt->calc[1], eSkill, nSkillLvl);

    D2SkillArgStrc sArg;
    memset(&sArg, 0, sizeof(sArg));
    sArg.nFlags = 0x21;
    sArg.pOwner = pUnit;
    sArg.nMissileTxtNo = (eMissilesId)nMissile;
    sArg.nX = D2Common::Units::GetXPosFromDynamicPathUnit(pUnit);
    sArg.nY = D2Common::Units::GetYPosFromDynamicPathUnit(pUnit);
    sArg.nUnitX = nTargetX;
    sArg.nUnitY = nTargetY;
    sArg.eSkillNo = eSkill;
    sArg.nSkillLevel = nSkillLvl;
    if (nDelay > 0) {
      sArg.nFlags |= 4;
      sArg.nVelocityOverride = 1;
    }

    D2UnitStrc* pMissile = UNIT::Missile::CreateMissile(&sArg);
    if (pMissile) {
      const uint32_t nLanesByte = static_cast<uint32_t>(nLanes) < 15u ? static_cast<uint32_t>(nLanes) : 15u;
      const uint32_t nWave = (nLanesByte << 8) | ((static_cast<uint32_t>(nDelay) & 0xFFu) << 16);
      UNIT::WarlockWave::SetWave(pMissile, nWave);
    }
    return 1;
}

BOOL __fastcall CltDo101Sigil(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    D2SkillsTxt* pSkillTxt = D2Common::Skills::GetLine(eSkill);
    if (!pUnit || !pSkillTxt) {
      return 0;
    }
    pUnit->eUnitFlags |= UNITFLAG_SKSRVDOFUNC;

    const int32_t nSize = D2Common::Skills::D2GetSkillCalc(pUnit, pSkillTxt->prgcalc[0], eSkill, nSkillLvl);
    const int32_t nMissile = nSize >= 3 ? pSkillTxt->cltmissile[3] : (nSize == 2 ? pSkillTxt->cltmissile[2] : pSkillTxt->cltmissile[1]);
    if (nMissile < 0 || nMissile >= D2Common::ITEMS::Items::sgptDataTable->nTxtMissilesSize) {
      return 0;
    }

    int32_t nTargetX = 0;
    int32_t nTargetY = 0;
    if (!Skills::GetCooordinates(pUnit, &nTargetX, &nTargetY)) {
      return 0;
    }

    POINT tCoord = { nTargetX, nTargetY };
    D2RoomStrc* pRoom = D2Common::Collision::DungeonFindRoomGame(D2Common::Units::UnitGetRoom(pUnit), tCoord.x, tCoord.y);
    if (!pRoom || !D2Common::Collision::GetFreeCoordinatesWithNeighboorRooms(pRoom, &tCoord, 2, 0x1000, 1)) {
      return 0;
    }

    D2SkillArgStrc sArg;
    memset(&sArg, 0, sizeof(sArg));
    sArg.nFlags = 0x2001;
    sArg.pOwner = pUnit;
    sArg.eSkillNo = eSkill;
    sArg.nSkillLevel = nSkillLvl;
    sArg.nMissileTxtNo = (eMissilesId)nMissile;
    sArg.nX = tCoord.x;
    sArg.nY = tCoord.y;
    UNIT::Missile::CreateMissile(&sArg);
    return 1;
}

BOOL __fastcall CltDo103Cleave(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    if (pUnit) {
      pUnit->eUnitFlags |= UNITFLAG_SKSRVDOFUNC;
    }
    return 1;
}

BOOL __fastcall CltDo109EldritchBlast(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    if (!s_tState.nPeriodicDepth) {
      return 1;
    }
    const uint32_t dwOldFlags = pUnit ? pUnit->eUnitFlags : 0;
    const BOOL nResult = SkillsSor::CltDoFuncNova(pUnit, eSkill, nSkillLvl);
    if (pUnit) {
      pUnit->eUnitFlags = (pUnit->eUnitFlags & ~UNITFLAG_SKSRVDOFUNC) | (dwOldFlags & UNITFLAG_SKSRVDOFUNC);
    }
    return nResult;
}

} // namespace D2Client::SKILLS::WarlockCasts

#endif // D2_HOST_CHECKS
