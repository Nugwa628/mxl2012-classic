// SPDX-License-Identifier: GPL-3.0-only
//
// Portions adapted from Iblis-Engine
//   https://github.com/CaptainLegbreak/Iblis-Engine
//   Commit: 515014b13e92bceeda884da80eb01051983c8fb1
//   Source: engine/patches/0031-blood-boil.patch, 0032-engorge.patch, 0153-skill-requirements.patch, 0167-consume-client-start.patch
//   Licensed under the GNU General Public License, version 3 (LICENSE-GPL-3.0.txt).
//   See NOTICE for the D2MOO, Iblis-Codex, SDL and zlib notices.
//
// MODIFIED for mxl2012-classic on 2026-12-31:
//   Redivivus C++17 types, u16 state lookup by name, WarlockTbls sidecar lookups, native CltSt61/CltDo106 Bind Demon with SetHomeType.

#include "Source/D2Client/Skills/WarlockPets.h"

#if D2_HOST_CHECKS

#include <cstring>

#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/D2Client.h"
#include "Source/D2Client/Engine/Gfx.h"
#include "Source/D2Client/Game/RosterPets.h"
#include "Source/D2Client/Sound/Sound.h"
#include "Source/D2Client/Unit/CUnit.h"
#include "Source/D2Client/Unit/Missile.h"
#include "Source/D2Client/Unit/Player.h"
#include "Source/D2Client/Unit/UnitSnd.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2MonStatsTxt.h"
#include "Source/D2Common/D2SkillArgStrc.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/ItemStats.h"
#include "Source/D2Common/DataTbls/MonsterTbls.h"
#include "Source/D2Common/DataTbls/WarlockTbls.h"
#include "Source/D2Common/Seed.h"
#include "Source/D2Common/Skills/Skills.h"
#include "Source/D2Common/Stats/StatsEx.h"
#include "Source/D2Common/Units/Missile.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Headers/D2UnitAccess.h"
#include "Source/Fog/Fog.h"

namespace D2Client::SKILLS::WarlockPets {
namespace {

int32_t GetChannelingStateId() {
    return D2Common::DATATBLS::WarlockTbls::SkillChannelingState();
}

void __fastcall BindDemonChannelExpireCallback(D2UnitStrc* pUnit, eD2States eState, D2StatListExStrc*) {
    D2Common::DATATBLS::ItemStats::SetState(pUnit, eState, 0);
}

bool PetTypeMatches(int32_t nTargetType, int32_t nWantedType) {
    if (nWantedType <= 0) {
      return true;
    }
    if (nTargetType == nWantedType) {
      return true;
    }
    auto* pData = D2Common::ITEMS::Items::sgptDataTable;
    if (!pData || !pData->pTxtPetType || nTargetType <= 0 || nTargetType >= pData->nTxtPetTypeSize ||
        nWantedType >= pData->nTxtPetTypeSize) {
      return false;
    }
    const D2PetTypeTxt& rWanted = pData->pTxtPetType[nWantedType];
    const D2PetTypeTxt& rHas = pData->pTxtPetType[nTargetType];
    return rWanted.group != 0 && rWanted.group == rHas.group;
}

bool IsTargetBindableDemon(D2UnitStrc* pTarget) {
    if (!pTarget || UnitGetType(pTarget) != UNIT_MONSTER || UNIT::CUnit::IsAlive(pTarget)) {
      return false;
    }
    if (GAME::RosterPets::FindRosterPet(UnitGetId(pTarget)) != nullptr) {
      return false;
    }
    D2MonStatsTxt* pMonTxt = D2Common::DATATBLS::MonsterTbls::MonStatsGetLine(UnitGetClass(pTarget));
    if (!pMonTxt) {
      return false;
    }
    if (!pMonTxt->demon || pMonTxt->boss || pMonTxt->primeevil || pMonTxt->npc || pMonTxt->inTown) {
      return false;
    }
    return true;
}

} // namespace

void ResetGame() {
}

BOOL __fastcall CheckRequiresPetType(D2UnitStrc* pUnit, eD2Skills eSkill) {
    if (!pUnit || UnitGetType(pUnit) != UNIT_PLAYER) {
      return 1;
    }
    const auto* pSkillX = D2Common::DATATBLS::WarlockTbls::Skill((int)eSkill);
    if (!pSkillX || !(pSkillX->Flags & D2Common::DATATBLS::WarlockTbls::SKILLX_REQUIRES_PETTYPE)) {
      return 1;
    }
    D2SkillsTxt* pSkillTxt = D2Common::Skills::GetLine(eSkill);
    if (!pSkillTxt || pSkillTxt->pettype <= 0) {
      return 1;
    }
    const int32_t nPetType = pSkillTxt->pettype;
    if (GAME::RosterPets::CountRostersForUnitFilterBySkill(pUnit, nPetType) > 0) {
      return 1;
    }
    auto* pData = D2Common::ITEMS::Items::sgptDataTable;
    if (pData && pData->pTxtPetType && nPetType < pData->nTxtPetTypeSize) {
      const int16_t nGroup = pData->pTxtPetType[nPetType].group;
      if (nGroup != 0) {
        for (int32_t t = 1; t < pData->nTxtPetTypeSize; ++t) {
          if (t != nPetType && pData->pTxtPetType[t].group == nGroup &&
              GAME::RosterPets::CountRostersForUnitFilterBySkill(pUnit, t) > 0) {
            return 1;
          }
        }
      }
    }
    return 0;
}

BOOL __fastcall CltSt56Consume(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    D2SkillsTxt* pSkillTxt = D2Common::Skills::GetLine(eSkill);
    D2UnitStrc* pTarget = pUnit ? UNIT::CUnit::GetConfirmedTargetUnit(pUnit) : nullptr;
    if (!pSkillTxt || !pTarget) {
      return 0;
    }

    auto* pData = D2Common::ITEMS::Items::sgptDataTable;
    const int32_t nPetType = pSkillTxt->pettype;
    const int32_t nTargetGuid = UnitGetId(pTarget);
    if (nPetType > 0 && nPetType < pData->nTxtPetTypeSize) {
      if (GAME::RosterPets::GetRosterOwnerGUID(nTargetGuid) != UnitGetId(pUnit)) {
        return 0;
      }
      const int32_t nTargetType = GAME::RosterPets::GetSkillId(nTargetGuid);
      return PetTypeMatches(nTargetType, nPetType) ? 1 : 0;
    }

    const int32_t nTargetType = GAME::RosterPets::GetSkillId(nTargetGuid);
    return (nTargetType > 0 && nTargetType < pData->nTxtPetTypeSize) ? 1 : 0;
}

BOOL __fastcall CltSt61BindDemon(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    if (!pUnit) {
      return 0;
    }
    D2SkillsTxt* pSkillTxt = D2Common::Skills::GetLine(eSkill);
    D2UnitStrc* pTarget = UNIT::CUnit::GetConfirmedTargetUnit(pUnit);
    if (!pSkillTxt || !IsTargetBindableDemon(pTarget)) {
      if (pUnit == UNIT::Player::GetPlayerUnitUI()) {
        UNIT::UnitSnd::PlayPlayerSound(pUnit, 0x14);
      }
      return 0;
    }

    auto* pData = D2Common::ITEMS::Items::sgptDataTable;
    if (!pData) {
      return 0;
    }

    const int32_t nChannelState = GetChannelingStateId();
    const bool bValidState = (nChannelState > 0 && nChannelState < pData->nTxtStatesSize);
    const eD2States eChannelState = (eD2States)nChannelState;
    const BOOL bChanneling = bValidState && D2Common::DATATBLS::ItemStats::StatsGetState(pUnit, eChannelState);
    if (!bChanneling) {
      if (pSkillTxt->prgoverlay > 0 && pSkillTxt->prgoverlay < pData->nTxtOverlaySize) {
        Engine::Gfx::AddOverlayToUnit(pUnit, (eOverlayId)pSkillTxt->prgoverlay, 2, 0, 0, 0, 0, 0);
      }
      if (pSkillTxt->prgsound > 0) {
        Sound::SoundPlaySound((eD2Sounds)pSkillTxt->prgsound, nullptr, 0, 0, 0);
      }
    }

    if (bValidState) {
      D2StatListExStrc* pStatListEx = D2Common::Stats::StatsEx::GetStatsByState(pUnit, eChannelState);
      if (!pStatListEx) {
        pStatListEx = (D2StatListExStrc*)D2Common::Stats::StatsEx::AllocStatList(
            nullptr, 2, 0x14, UnitGetType(pUnit), UnitGetId(pUnit));
        if (!pStatListEx) {
          return 0;
        }
        D2Common::Stats::StatsEx::AttachStatListToUnit(pUnit, pStatListEx, 1);
        D2Common::Stats::StatsEx::SetExpireFunc(pStatListEx, BindDemonChannelExpireCallback);
        D2Common::Stats::StatsEx::SetState(pStatListEx, eChannelState);
        D2Common::DATATBLS::ItemStats::SetState(pUnit, eChannelState, 1);
      } else {
        if (pSkillTxt->seqinput > 0) {
          D2Common::Units::SetSequenceFrame(pUnit, pSkillTxt->seqinput - 1);
          pUnit->nFrameCount = 0x800;
        }
        D2Common::Stats::StatsEx::SetStatListTimeout(pStatListEx, 7);
      }
    }
    return 1;
}

BOOL __fastcall CltDo102Engorge(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    if (pUnit) {
      pUnit->eUnitFlags |= UNITFLAG_SKSRVDOFUNC;
    }
    D2UnitStrc* pTarget = pUnit ? UNIT::CUnit::GetConfirmedTargetUnit(pUnit) : nullptr;
    D2SkillsTxt* pSkillTxt = D2Common::Skills::GetLine(eSkill);
    if (!pTarget || !pSkillTxt) {
      return 0;
    }

    auto* pData = D2Common::ITEMS::Items::sgptDataTable;
    const int32_t nMissile = pSkillTxt->cltmissile[1];
    if (nMissile < 0 || nMissile >= pData->nTxtMissilesSize) {
      return 0;
    }

    const int32_t nX = D2Common::Units::GetXPosFromDynamicPathUnit(pTarget);
    const int32_t nY = D2Common::Units::GetYPosFromDynamicPathUnit(pTarget);
    const int32_t nPetType = (pSkillTxt->pettype > 0 && pSkillTxt->pettype < pData->nTxtPetTypeSize) ? pSkillTxt->pettype : 0;
    const int32_t nOwnerGuid = static_cast<int32_t>(UnitGetId(pUnit));

    for (int i = 0; i < 128; ++i) {
      for (D2UnitStrc* pPetUnit = UNIT::CUnit::ServerSideUnitHashTables[UNIT_MONSTER][i];
           pPetUnit; pPetUnit = pPetUnit->pListNext) {
        D2RosterPetStrc* pPet = GAME::RosterPets::FindRosterPet(UnitGetId(pPetUnit));
        if (!pPet || pPet->nOwnerGUID != nOwnerGuid || pPet->bRemoved || !PetTypeMatches(pPet->nSkillID, nPetType)) {
          continue;
        }
        D2SkillArgStrc sArg;
        memset(&sArg, 0, sizeof(sArg));
        sArg.nFlags = 0x421;
        sArg.pOwner = pPetUnit;
        sArg.pMissile = pTarget;
        sArg.nX = nX;
        sArg.nY = nY;
        sArg.nUnitX = D2Common::Units::GetXPosFromDynamicPathUnit(pPetUnit);
        sArg.nUnitY = D2Common::Units::GetYPosFromDynamicPathUnit(pPetUnit);
        sArg.nMissileTxtNo = (eMissilesId)nMissile;
        sArg.eSkillNo = eSkill;
        sArg.nSkillLevel = nSkillLvl;
        UNIT::Missile::CreateMissile(&sArg);
      }
    }

    const int32_t nCorpseMissile = pSkillTxt->cltmissile[2];
    if (nCorpseMissile >= 0 && nCorpseMissile < pData->nTxtMissilesSize) {
      D2SkillArgStrc sArg;
      memset(&sArg, 0, sizeof(sArg));
      sArg.nFlags = 1;
      sArg.pOwner = pUnit;
      sArg.pMissile = pTarget;
      sArg.nMissileTxtNo = (eMissilesId)nCorpseMissile;
      sArg.nX = nX;
      sArg.nY = nY;
      sArg.eSkillNo = eSkill;
      sArg.nSkillLevel = nSkillLvl;
      UNIT::Missile::CreateMissile(&sArg);
    }
    return 1;
}

BOOL __fastcall CltDo105BloodBoil(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    D2SkillsTxt* pSkillTxt = D2Common::Skills::GetLine(eSkill);
    if (!pUnit || !pSkillTxt) {
      return 0;
    }

    auto* pData = D2Common::ITEMS::Items::sgptDataTable;
    const int32_t nMissile = pSkillTxt->cltmissile[1];
    if (nMissile < 0 || nMissile >= pData->nTxtMissilesSize) {
      return 1;
    }

    const int32_t nPetType = (pSkillTxt->pettype > 0 && pSkillTxt->pettype < pData->nTxtPetTypeSize) ? pSkillTxt->pettype : 0;
    const int32_t nOwnerGuid = static_cast<int32_t>(UnitGetId(pUnit));
    int32_t nPets = 0;
    for (int i = 0; i < 128; ++i) {
      for (D2UnitStrc* pPetUnit = UNIT::CUnit::ServerSideUnitHashTables[UNIT_MONSTER][i];
           pPetUnit; pPetUnit = pPetUnit->pListNext) {
        D2RosterPetStrc* pPet = GAME::RosterPets::FindRosterPet(UnitGetId(pPetUnit));
        if (pPet && pPet->nOwnerGUID == nOwnerGuid && !pPet->bRemoved && PetTypeMatches(pPet->nSkillID, nPetType)) {
          ++nPets;
        }
      }
    }
    const int32_t nMode = nPets == 2 ? 1 : (nPets == 3 ? 2 : 0);

    for (int i = 0; i < 128; ++i) {
      for (D2UnitStrc* pPetUnit = UNIT::CUnit::ServerSideUnitHashTables[UNIT_MONSTER][i];
           pPetUnit; pPetUnit = pPetUnit->pListNext) {
        D2RosterPetStrc* pPet = GAME::RosterPets::FindRosterPet(UnitGetId(pPetUnit));
        if (!pPet || pPet->nOwnerGUID != nOwnerGuid || pPet->bRemoved || !PetTypeMatches(pPet->nSkillID, nPetType)) {
          continue;
        }
        const int32_t nPercent = D2Common::Skills::D2GetSkillCalc(pPetUnit, pSkillTxt->calc[nMode], eSkill, nSkillLvl);
        if (pPet->nHpPercent && pPet->nHpPercent <= nPercent) {
          continue;
        }
        const int32_t nX = D2Common::Units::GetXPosFromDynamicPathUnit(pPetUnit);
        const int32_t nY = D2Common::Units::GetYPosFromDynamicPathUnit(pPetUnit);
        if (!nX || !nY) {
          continue;
        }
        D2SkillArgStrc sArg;
        memset(&sArg, 0, sizeof(sArg));
        sArg.nFlags = 0x2021;
        sArg.pOwner = pUnit;
        sArg.pMissile = pPetUnit;
        sArg.nX = nX;
        sArg.nY = nY;
        sArg.nUnitX = nX - 1 + static_cast<int32_t>(D2Common::Seed::UnitGetModuloFromSeed(&pUnit->sSeed, 3));
        sArg.nUnitY = nY - 1 + static_cast<int32_t>(D2Common::Seed::UnitGetModuloFromSeed(&pUnit->sSeed, 3));
        sArg.nMissileTxtNo = (eMissilesId)nMissile;
        sArg.eSkillNo = eSkill;
        sArg.nSkillLevel = nSkillLvl;
        UNIT::Missile::CreateMissile(&sArg);
      }
    }
    return 1;
}

BOOL __fastcall CltDo106BindDemon(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl) {
    if (!pUnit) {
      return 0;
    }
    pUnit->eUnitFlags &= ~UNITFLAG_SKSRVDOFUNC;

    D2SkillsTxt* pSkillTxt = D2Common::Skills::GetLine(eSkill);
    D2UnitStrc* pTarget = UNIT::CUnit::GetConfirmedTargetUnit(pUnit);
    if (!pSkillTxt || !pTarget || UnitGetType(pTarget) != UNIT_MONSTER) {
      return 0;
    }

    auto* pData = D2Common::ITEMS::Items::sgptDataTable;
    if (!pData) {
      return 0;
    }
    int32_t nMissile = pSkillTxt->cltmissile[2];
    if (nMissile <= 0 || nMissile >= pData->nTxtMissilesSize) {
      nMissile = pSkillTxt->cltmissile[1];
    }
    if (nMissile <= 0 || nMissile >= pData->nTxtMissilesSize) {
      return 0;
    }

    D2SkillArgStrc sArg;
    memset(&sArg, 0, sizeof(sArg));
    sArg.nFlags = 0x21;
    sArg.pOwner = pUnit;
    sArg.pTarget = pTarget;
    sArg.nMissileTxtNo = (eMissilesId)nMissile;
    sArg.nX = D2Common::Units::GetXPosFromDynamicPathUnit(pUnit);
    sArg.nY = D2Common::Units::GetYPosFromDynamicPathUnit(pUnit);
    sArg.nUnitX = D2Common::Units::GetXPosFromDynamicPathUnit(pTarget);
    sArg.nUnitY = D2Common::Units::GetYPosFromDynamicPathUnit(pTarget);
    sArg.eSkillNo = eSkill;
    sArg.nSkillLevel = nSkillLvl;

    D2UnitStrc* pMissile = UNIT::Missile::CreateMissile(&sArg);
    if (pMissile) {
      D2Common::Units::Missile::SetHomeType(pMissile, pTarget);
    }

    const int32_t nChannelState = GetChannelingStateId();
    if (nChannelState > 0 && nChannelState < pData->nTxtStatesSize &&
        D2Common::DATATBLS::ItemStats::StatsGetState(pUnit, (eD2States)nChannelState) &&
        pSkillTxt->seqinput > 0) {
      D2Common::Units::SetSequenceFrame(pUnit, pSkillTxt->seqinput - 1);
      pUnit->nFrameCount = 0x800;
    }
    return 1;
}

} // namespace D2Client::SKILLS::WarlockPets

#endif // D2_HOST_CHECKS
