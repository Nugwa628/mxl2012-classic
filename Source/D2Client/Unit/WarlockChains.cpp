// SPDX-License-Identifier: GPL-3.0-only
//
// Portions adapted from Iblis-Engine
//   https://github.com/CaptainLegbreak/Iblis-Engine
//   Commit: 515014b13e92bceeda884da80eb01051983c8fb1
//   Source: engine/patches/0255-warlock-client-missiles.patch, engine/patches/0268-echo-client-hit.patch
//   Licensed under the GNU General Public License, version 3 (LICENSE-GPL-3.0.txt).
//   See NOTICE for the D2MOO, Iblis-Codex, SDL and zlib notices.
//
// MODIFIED for mxl2012-classic on 2026-12-31:
//   Adapted to Redivivus structs and APIs, per-game side-map state (no D2MissileDataStrc change),
//   no 0x73 wire change (C4), u16 state lookup by name, Median table lookups, and client-side Miasma Chains (do 120).

#include "Source/D2Client/Unit/WarlockChains.h"

#if D2_HOST_CHECKS

#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "Source/D2Client/Skills/Skills.h"
#include "Source/D2Client/Unit/CUnit.h"
#include "Source/D2Client/Unit/Missile.h"
#include "Source/D2Common/Collision.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2DynamicPathStrc.h"
#include "Source/D2Common/D2MissilesTxt.h"
#include "Source/D2Common/D2SkillArgStrc.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/DataTbls.h"
#include "Source/D2Common/DataTbls/ItemStats.h"
#include "Source/D2Common/DataTbls/MonsterTbls.h"
#include "Source/D2Common/DataTbls/WarlockTbls.h"
#include "Source/D2Common/Dungeon/Dungeon.h"
#include "Source/D2Common/Path/DynamicPath.h"
#include "Source/D2Common/Path/Path.h"
#include "Source/D2Common/Skills/Skills.h"
#include "Source/D2Common/Units/Missile.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Common/Units/Units.inline.h"
#include "Source/D2Headers/D2UnitAccess.h"
#include "Source/Fog/Src/Excel/Excel.h"

namespace D2Client::UNIT::WarlockChains {
namespace {

constexpr uint32_t ECHO_FLAG_RETURN = 0x4u;

struct GameState {
    std::unordered_map<D2UnitStrc*, uint32_t> aEchoFlags;
    std::unordered_map<D2UnitStrc*, int32_t> aChainMaxLength;
    std::unordered_map<uint32_t, std::vector<D2UnitStrc*>> aCasterChains;
    std::unordered_map<D2UnitStrc*, uint32_t> aMissileCasterGuid;
    int32_t nChannelingState = -2;
};

GameState& State() {
    static GameState s_tState;
    return s_tState;
}

D2MissilesTxt* GetMissileTxt(int32_t nMissileId) {
    D2DataTableTxtStrc* pTables = D2Common::ITEMS::Items::sgptDataTable;
    if (!pTables || !pTables->pTxtMissiles || nMissileId < 0 || nMissileId >= pTables->nTxtMissilesSize) {
        return nullptr;
    }
    return &pTables->pTxtMissiles[nMissileId];
}

int32_t GetChannelingStateId() {
    GameState& tState = State();
    if (tState.nChannelingState != -2) {
        return tState.nChannelingState;
    }
    D2DataTableTxtStrc* pTables = D2Common::ITEMS::Items::sgptDataTable;
    if (!pTables || !pTables->pTxtStatesLink) {
        return -1;
    }
    char szName[] = "skill_channeling";
    tState.nChannelingState = Fog::Src::Excel::GetLinkNodeIndex(pTables->pTxtStatesLink, szName, 1);
    return tState.nChannelingState;
}

int32_t EvalMissileRange(D2UnitStrc* pMissile, D2UnitStrc* pOwner, int32_t nMissileId, int32_t nLevel) {
    const D2Common::DATATBLS::WarlockTbls::MissileX* pX = D2Common::DATATBLS::WarlockTbls::Missile(nMissileId);
    if (pX && pX->RangeCalc >= 0) {
        return D2Common::Units::Missile::EvalMissileCalc(pMissile, pOwner, (uint32_t)pX->RangeCalc, nMissileId, nLevel);
    }
    D2MissilesTxt* pTxt = GetMissileTxt(nMissileId);
    if (!pTxt) {
        return 0;
    }
    return (int32_t)pTxt->Range + nLevel * (int32_t)pTxt->LevRange;
}

uint32_t GetEchoFlags(D2UnitStrc* pMissile) {
    const auto& aFlags = State().aEchoFlags;
    auto it = aFlags.find(pMissile);
    return it != aFlags.end() ? it->second : 0u;
}

void UntrackChainMissile(D2UnitStrc* pUnit) {
    GameState& tState = State();
    auto itOwner = tState.aMissileCasterGuid.find(pUnit);
    if (itOwner == tState.aMissileCasterGuid.end()) {
        return;
    }
    const uint32_t nOwnerGuid = itOwner->second;
    tState.aMissileCasterGuid.erase(itOwner);
    auto itList = tState.aCasterChains.find(nOwnerGuid);
    if (itList != tState.aCasterChains.end()) {
        auto& aList = itList->second;
        aList.erase(std::remove(aList.begin(), aList.end(), pUnit), aList.end());
        if (aList.empty()) {
            tState.aCasterChains.erase(itList);
        }
    }
}

void TrackChainMissile(uint32_t nOwnerGuid, D2UnitStrc* pMissile, int32_t nMaxLength) {
    if (!pMissile) {
        return;
    }
    GameState& tState = State();
    tState.aCasterChains[nOwnerGuid].push_back(pMissile);
    tState.aMissileCasterGuid[pMissile] = nOwnerGuid;
    if (nMaxLength > 0) {
        tState.aChainMaxLength[pMissile] = nMaxLength;
    }
}

void TransferChainSlot(D2UnitStrc* pOldMissile, D2UnitStrc* pNewMissile) {
    if (!pOldMissile || !pNewMissile) {
        return;
    }
    GameState& tState = State();
    int32_t nMaxLength = 0;
    auto itLen = tState.aChainMaxLength.find(pOldMissile);
    if (itLen != tState.aChainMaxLength.end()) {
        nMaxLength = itLen->second;
    }
    auto itOwner = tState.aMissileCasterGuid.find(pOldMissile);
    if (itOwner == tState.aMissileCasterGuid.end()) {
        return;
    }
    const uint32_t nOwnerGuid = itOwner->second;
    auto itList = tState.aCasterChains.find(nOwnerGuid);
    if (itList != tState.aCasterChains.end()) {
        for (D2UnitStrc*& pEntry : itList->second) {
            if (pEntry == pOldMissile) {
                pEntry = pNewMissile;
                tState.aMissileCasterGuid.erase(itOwner);
                tState.aMissileCasterGuid[pNewMissile] = nOwnerGuid;
                if (nMaxLength > 0) {
                    tState.aChainMaxLength[pNewMissile] = nMaxLength;
                }
                return;
            }
        }
    }
}

bool HasValidHome(int nHomeType, int nHomeGUID) {
    return nHomeType >= 0 && nHomeType <= 5 && nHomeGUID != 0 && nHomeGUID != -1;
}

D2UnitStrc* FollowHome(D2UnitStrc* pMissile, bool* pbHasHome) {
    int nHomeType = 6;
    int nHomeGUID = -1;
    D2Common::Units::Missile::GetHomeType(pMissile, &nHomeType, &nHomeGUID);
    const bool bHasHome = HasValidHome(nHomeType, nHomeGUID);
    if (pbHasHome) {
        *pbHasHome = bHasHome;
    }
    if (!bHasHome || !pMissile->pPath.pDynamicPath) {
        return nullptr;
    }
    D2UnitStrc* pHome = CUnit::FindServerSideUnit(nHomeGUID, (eD2UnitType)nHomeType);
    D2RoomStrc* pRoom = pHome ? D2Common::Units::UnitGetRoom(pHome) : nullptr;
    if (pRoom) {
        const int32_t nX = D2Common::Units::GetXPosFromDynamicPathUnit(pHome);
        const int32_t nY = D2Common::Units::GetYPosFromDynamicPathUnit(pHome);
        D2Common::PATH::Path::MoveUnitToRoomPosition(pMissile->pPath.pDynamicPath, pMissile, pRoom, (uint16_t)nX, (uint16_t)nY);
    }
    return pHome;
}

bool ExceededChainLength(D2UnitStrc* pMissile) {
    const auto& aLen = State().aChainMaxLength;
    auto it = aLen.find(pMissile);
    if (it == aLen.end() || it->second <= 0) {
        return false;
    }
    D2UnitStrc* pOwner = CUnit::MissileGetOwnerUnit(pMissile);
    if (!pOwner) {
        return true;
    }
    const int32_t nDist = D2Common::Collision::GetDistanceBetweenUnits(pMissile, pOwner);
    return nDist > it->second;
}

int EchoTurnClient(D2UnitStrc* pMissile, D2UnitStrc* pOwner, int nExtra) {
    D2DynamicPathStrc* pPath = pMissile ? pMissile->pPath.pDynamicPath : nullptr;
    if (!pPath || !pOwner) {
        return 0;
    }
    int32_t nDistance = D2Common::Collision::GetDistanceBetweenUnits(pMissile, pOwner);
    if (nDistance > 50) {
        nDistance = 50;
    }
    const int32_t nVelocity = D2Common::PATH::DynamicPath::GetVelocity(pPath);
    const int32_t nSpeed = (nVelocity < 0 ? -nVelocity : nVelocity) << 4;
    if (!nSpeed) {
        return 0;
    }
    int32_t nFrames = (nDistance << 16) / nSpeed;
    if (nFrames < 1) {
        nFrames = 1;
    } else if (nFrames > 0x7FFF) {
        nFrames = 0x7FFF;
    }
    State().aEchoFlags[pMissile] |= ECHO_FLAG_RETURN;
    D2Common::Units::Missile::SetTotalFrames(pMissile, nFrames + nExtra);
    D2Common::Units::Missile::SetCurrentFrame(pMissile, nFrames + nExtra);
    D2Common::PATH::DynamicPath::SetTarget(pPath, pOwner);
    D2Common::PATH::DynamicPath::CalcPath(pPath, pMissile, 0);
    return 1;
}

}  // namespace

void ResetGame() {
    GameState& tState = State();
    tState.aEchoFlags.clear();
    tState.aChainMaxLength.clear();
    tState.aCasterChains.clear();
    tState.aMissileCasterGuid.clear();
    tState.nChannelingState = -2;
}

void OnMissileFree(D2UnitStrc* pUnit) {
    if (!pUnit) {
        return;
    }
    GameState& tState = State();
    tState.aEchoFlags.erase(pUnit);
    tState.aChainMaxLength.erase(pUnit);
    UntrackChainMissile(pUnit);
}

void __fastcall CltDo74_FollowHome(D2UnitStrc* pMissile) {
    if (!pMissile) {
        return;
    }
    D2MissilesTxt* pTxt = GetMissileTxt(UnitGetClass(pMissile));
    if (pTxt && pTxt->nSrvDoFunc == 4) {
        D2UnitStrc* pOwner = CUnit::MissileGetOwnerUnit(pMissile);
        const int32_t nState = GetChannelingStateId();
        if (!pOwner || CUnit::IsActive(pOwner)
            || (nState >= 0 && !D2Common::DATATBLS::ItemStats::StatsGetState(pOwner, (eD2States)nState))) {
            Missile::RemoveClientSide(pMissile);
            return;
        }
        bool bHasHome = false;
        D2UnitStrc* pHome = FollowHome(pMissile, &bHasHome);
        if (bHasHome && (!pHome || CUnit::IsActive(pHome))) {
            Missile::RemoveClientSide(pMissile);
            return;
        }
    } else {
        if (ExceededChainLength(pMissile)) {
            Missile::RemoveClientSide(pMissile);
            return;
        }
        FollowHome(pMissile, nullptr);
    }
    Missile::CltDoFuncBasicMissile(pMissile);
}

void __fastcall CltDo75_EchoingStrike(D2UnitStrc* pMissile) {
    D2MissilesTxt* pTxt = pMissile ? GetMissileTxt(UnitGetClass(pMissile)) : nullptr;
    if (!pTxt) {
        Missile::CltDoFuncBasicMissile(pMissile);
        return;
    }
    D2DynamicPathStrc* pPath = pMissile->pPath.pDynamicPath;
    D2UnitStrc* pOwner = CUnit::MissileGetOwnerUnit(pMissile);
    if (pPath && pOwner) {
        const bool bReturning = (GetEchoFlags(pMissile) & ECHO_FLAG_RETURN) != 0;
        D2RoomStrc* pRoom = D2Common::Units::UnitGetRoom(pMissile);
        if (!bReturning && D2Common::Units::Missile::GetCurrentFrame(pMissile) <= 1
            && !(pRoom && D2Common::DUNGEON::Dungeon::DrlgRoomIsRoomInTown(pRoom))) {
            EchoTurnClient(pMissile, pOwner, 1);
        } else if (bReturning) {
            const int32_t nRate = pTxt->InitSteps > 1 ? (int32_t)pTxt->InitSteps : 1;
            const int32_t nElapsed = D2Common::Units::Missile::GetTotalFrames(pMissile)
                - D2Common::Units::Missile::GetCurrentFrame(pMissile);
            if ((nElapsed % nRate) == 0) {
                D2Common::PATH::DynamicPath::SetTarget(pPath, pOwner);
                D2Common::PATH::DynamicPath::CalcPath(pPath, pMissile, 0);
            }
        }
    }
    Missile::CltDoFuncBasicMissile(pMissile);
}

void __fastcall CltDo76_MiasmaChains(D2UnitStrc* pMissile) {
    if (!pMissile) {
        return;
    }
    if (ExceededChainLength(pMissile)) {
        Missile::RemoveClientSide(pMissile);
        return;
    }
    FollowHome(pMissile, nullptr);
    Missile::CltDoFuncBasicMissile(pMissile);
}

int32_t __fastcall CltHit05_EchoingStrike(D2UnitStrc* pMissile, D2UnitStrc* pTarget) {
    D2MissilesTxt* pTxt = pMissile ? GetMissileTxt(UnitGetClass(pMissile)) : nullptr;
    if (!pTxt || pTxt->nSrvHitFunc != 34) {
        return 1;
    }
    D2RoomStrc* pRoom = D2Common::Units::UnitGetRoom(pMissile);
    D2DynamicPathStrc* pPath = pMissile->pPath.pDynamicPath;
    if ((pRoom && D2Common::DUNGEON::Dungeon::DrlgRoomIsRoomInTown(pRoom)) || !pPath) {
        return 1;
    }
    const bool bWall = !pTarget && ((D2Common::PATH::DynamicPath::CheckAndGetCollisionFlag(pPath) & 4) != 0);
    if ((GetEchoFlags(pMissile) & ECHO_FLAG_RETURN) != 0) {
        return (!bWall && D2Common::Units::Missile::GetCurrentFrame(pMissile) > 0) ? 0 : 1;
    }
    if (!bWall && D2Common::Units::Missile::GetCurrentFrame(pMissile) > 0) {
        return 0;
    }
    return EchoTurnClient(pMissile, CUnit::MissileGetOwnerUnit(pMissile), 0) ? 0 : 1;
}

int32_t __fastcall CltHit65_MiasmaChains(D2UnitStrc* pMissile, D2UnitStrc* pTarget) {
    if (!pMissile) {
        return 1;
    }
    if (pTarget) {
        D2Common::Units::Missile::SetHomeType(pMissile, pTarget);
    }
    D2MissilesTxt* pTxt = GetMissileTxt(UnitGetClass(pMissile));
    D2UnitStrc* pOwner = CUnit::MissileGetOwnerUnit(pMissile);
    if (!pTxt || !pOwner) {
        return 1;
    }
    // Resolve miasmachainscloud through HitSubMissile1 (maker) -> SubMissile1 (cloud).
    int32_t nCloudId = pTxt->HitSubMissile1;
    D2MissilesTxt* pMakerTxt = GetMissileTxt(nCloudId);
    if (pMakerTxt && pMakerTxt->SubMissile1 >= 0 && pMakerTxt->nSrvDoFunc == 43) {
        nCloudId = pMakerTxt->SubMissile1;
    }
    if (!GetMissileTxt(nCloudId)) {
        return 1;
    }
    const eD2Skills eSkill = D2Common::Units::Missile::GetSkillId(pMissile);
    const int32_t nLevel = D2Common::Units::Missile::GetLevel(pMissile);
    const int32_t nRange = EvalMissileRange(pMissile, pOwner, nCloudId, nLevel);
    D2UnitStrc* pAnchor = pTarget ? pTarget : pMissile;
    D2SkillArgStrc sArg;
    memset(&sArg, 0, sizeof(sArg));
    sArg.nFlags = 0x1 | (nRange > 0 ? 0x8000 : 0);
    sArg.pOwner = pOwner;
    sArg.nMissileTxtNo = (eMissilesId)nCloudId;
    sArg.nX = D2Common::Units::GetXPosFromDynamicPathUnit(pAnchor);
    sArg.nY = D2Common::Units::GetYPosFromDynamicPathUnit(pAnchor);
    sArg.eSkillNo = eSkill;
    sArg.nSkillLevel = nLevel;
    sArg.nTotalFrames = (uint32_t)(nRange > 0 ? nRange : 0);
    D2UnitStrc* pCloud = Missile::CreateMissile(&sArg);
    if (pCloud) {
        D2Common::Units::Missile::SetHomeType(pCloud, pTarget);
        TransferChainSlot(pMissile, pCloud);
    }
    return 1;
}

BOOL __fastcall CltDoFuncMiasmaChains(D2UnitStrc* pUnit, eD2Skills eSkill, int nSkillLvl) {
    if (!pUnit) {
        return FALSE;
    }
    pUnit->eUnitFlags |= 0x40;
    D2SkillsTxt* pSkillTxt = D2Common::Skills::GetLine(eSkill);
    if (!pSkillTxt) {
        return FALSE;
    }
    int32_t nMakerId = pSkillTxt->srvmissile[1];
    D2MissilesTxt* pMakerTxt = GetMissileTxt(nMakerId);
    int32_t nChainId = -1;
    if (pMakerTxt && pMakerTxt->SubMissile1 >= 0) {
        nChainId = pMakerTxt->SubMissile1;
    } else if (pSkillTxt->cltmissile[1] >= 0) {
        nChainId = pSkillTxt->cltmissile[1];
    }
    if (!GetMissileTxt(nChainId)) {
        return FALSE;
    }
    int32_t nTargetX = 0;
    int32_t nTargetY = 0;
    if (!SKILLS::Skills::GetCooordinates(pUnit, &nTargetX, &nTargetY)) {
        return FALSE;
    }
    const int32_t nStartX = D2Common::Units::GetXPosFromDynamicPathUnit(pUnit);
    const int32_t nStartY = D2Common::Units::GetYPosFromDynamicPathUnit(pUnit);
    if ((nTargetX == 0 && nTargetY == 0) || (nTargetX == nStartX && nTargetY == nStartY)) {
        return FALSE;
    }
    int32_t nMaxLength = 0;
    int32_t nLimit = 0;
    if (pMakerTxt) {
        if ((int32_t)pMakerTxt->SrvCalc1 >= 0) {
            nMaxLength = D2Common::Units::Missile::EvalMissileCalc(nullptr, pUnit, pMakerTxt->SrvCalc1, nMakerId, nSkillLvl);
        }
        if ((int32_t)pMakerTxt->CltCalc1 >= 0) {
            nLimit = D2Common::Units::Missile::EvalMissileCalc(nullptr, pUnit, pMakerTxt->CltCalc1, nMakerId, nSkillLvl);
        }
    }
    if (nMaxLength > 0 && D2Common::Collision::GetDistanceToXY(pUnit, nTargetX, nTargetY) > nMaxLength) {
        return FALSE;
    }
    const int32_t nRange = EvalMissileRange(nullptr, pUnit, nChainId, nSkillLvl);
    D2SkillArgStrc sArg;
    memset(&sArg, 0, sizeof(sArg));
    sArg.nFlags = 0x21 | (nRange > 0 ? 0x8000 : 0);
    sArg.pOwner = pUnit;
    sArg.nMissileTxtNo = (eMissilesId)nChainId;
    sArg.nX = nStartX;
    sArg.nY = nStartY;
    sArg.nUnitX = nTargetX;
    sArg.nUnitY = nTargetY;
    sArg.eSkillNo = eSkill;
    sArg.nSkillLevel = nSkillLvl;
    sArg.nTotalFrames = (uint32_t)(nRange > 0 ? nRange : 0);
    D2UnitStrc* pMissile = Missile::CreateMissile(&sArg);
    if (!pMissile) {
        return FALSE;
    }
    const uint32_t nOwnerGuid = UnitGetId(pUnit);
    TrackChainMissile(nOwnerGuid, pMissile, nMaxLength);
    if (nLimit > 0) {
        auto& aChains = State().aCasterChains[nOwnerGuid];
        while ((int32_t)aChains.size() > nLimit) {
            D2UnitStrc* pOldest = aChains.front();
            if (!pOldest || pOldest == pMissile) {
                break;
            }
            Missile::RemoveClientSide(pOldest);
        }
    }
    return TRUE;
}

}  // namespace D2Client::UNIT::WarlockChains

#endif  // D2_HOST_CHECKS
