// SPDX-License-Identifier: GPL-3.0-only
//
// Portions adapted from Iblis-Engine
//   https://github.com/CaptainLegbreak/Iblis-Engine
//   Commit: 515014b13e92bceeda884da80eb01051983c8fb1
//   Source: engine/patches/0040-flame-wave.patch (Source/Include/IblisFlameWave.h, Source/D2Client/UNIT/Missile.cpp)
//   Licensed under the GNU General Public License, version 3 (LICENSE-GPL-3.0.txt).
//   See NOTICE for the D2MOO, Iblis-Codex, SDL and zlib notices.
//
// MODIFIED for mxl2012-classic on 2026-12-31:
//   Adapted to Redivivus structs and APIs, per-game side-map for packed wave state
//   (no D2MissileDataStrc layout change), and sidecar MissileX.RangeCalc support.

#include "Source/D2Client/Unit/WarlockWave.h"

#if D2_HOST_CHECKS

#include <cstring>
#include <unordered_map>

#include "Source/D2Client/Unit/CUnit.h"
#include "Source/D2Client/Unit/Missile.h"
#include "Source/D2Common/Collision.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2DynamicPathStrc.h"
#include "Source/D2Common/D2MissilesTxt.h"
#include "Source/D2Common/D2SkillArgStrc.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/MonsterTbls.h"
#include "Source/D2Common/DataTbls/WarlockTbls.h"
#include "Source/D2Common/Path/DynamicPath.h"
#include "Source/D2Common/Path/Path.h"
#include "Source/D2Common/Skills/Skills.h"
#include "Source/D2Common/Units/Missile.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Common/Units/Units.inline.h"
#include "Source/D2Headers/D2UnitAccess.h"

namespace D2Client::UNIT::WarlockWave {
namespace {

constexpr int WAVE_MAX = 16;

constexpr int kWaveLinger[81] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 1, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 1,
    0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 1, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 1, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0,
};

struct GameState {
    std::unordered_map<D2UnitStrc*, uint32_t> aWaveParams;
};

GameState& State() {
    static GameState s_tState;
    return s_tState;
}

uint32_t WaveGet(D2UnitStrc* pMissile) {
    if (!pMissile || UnitGetType(pMissile) != UNIT_MISSILE) {
        return 0u;
    }
    const auto& aMap = State().aWaveParams;
    auto it = aMap.find(pMissile);
    return it != aMap.end() ? it->second : 0u;
}

uint32_t WavePack(int nArg0, int nArg1, int nArg2, int nArg3, int nArg4) {
    const uint32_t nLanes = (uint32_t)nArg1 < 15u ? (uint32_t)nArg1 : 15u;
    return ((uint32_t)nArg0 & 0xFFu) | ((nLanes & 0xFFu) << 8) | (((uint32_t)nArg2 & 0xFFu) << 16)
        | ((((uint32_t)(nArg3 & 0xF) << 4) | (uint32_t)(nArg4 & 0xF)) << 24);
}

int32_t WaveFramesElapsed(D2UnitStrc* pMissile) {
    return D2Common::Units::Missile::GetTotalFrames(pMissile) - D2Common::Units::Missile::GetCurrentFrame(pMissile);
}

D2MissilesTxt* WaveTxt(int32_t nMissile) {
    D2DataTableTxtStrc* pTables = D2Common::ITEMS::Items::sgptDataTable;
    if (!pTables || !pTables->pTxtMissiles || nMissile < 0 || nMissile >= pTables->nTxtMissilesSize) {
        return nullptr;
    }
    return &pTables->pTxtMissiles[nMissile];
}

int32_t WaveRange(D2UnitStrc* pMissile, D2UnitStrc* pOwner, int32_t nMissileId, D2MissilesTxt* pTxt, int32_t nLevel) {
    const D2Common::DATATBLS::WarlockTbls::MissileX* pX = D2Common::DATATBLS::WarlockTbls::Missile(nMissileId);
    if (pX && pX->RangeCalc >= 0) {
        return D2Common::Units::Missile::EvalMissileCalc(pMissile, pOwner, (uint32_t)pX->RangeCalc, nMissileId, nLevel);
    }
    return (int32_t)pTxt->Range + nLevel * (int32_t)pTxt->LevRange;
}

int WaveOffsets(int nX, int nY, int nTargetX, int nTargetY, int nLanes, int* pOffsets) {
    int nCount = 0;
    pOffsets[0] = 0;
    pOffsets[1] = 0;
    ++nCount;
    int nDX = nTargetX - nX;
    int nDY = nTargetY - nY;
    if (nDY * nDY + nDX * nDX < 4) {
        nDX *= 4;
        nDY *= 4;
    }
    const bool bShort = (nDY * nDY + nDX * nDX) < 16;
    int nPX = bShort ? 2 * nDY : nDY;
    int nPY = -(bShort ? 2 * nDX : nDX);
    while (nPX * nPX + nPY * nPY > 3) {
        nPX /= 2;
        nPY /= 2;
    }
    for (int k = 1; k <= nLanes; ++k) {
        pOffsets[2 * nCount] = k * nPX;
        pOffsets[2 * nCount + 1] = k * nPY;
        ++nCount;
        pOffsets[2 * nCount] = -k * nPX;
        pOffsets[2 * nCount + 1] = -k * nPY;
        ++nCount;
    }
    return nCount;
}

bool WaveIsFree(D2UnitStrc* pMissile, int32_t nMissile, int32_t nX, int32_t nY) {
    D2RoomStrc* pRoom = D2Common::Units::UnitGetRoom(pMissile);
    D2MissilesTxt* pTxt = WaveTxt(nMissile);
    if (!pRoom || !nX || !nY || !pTxt) {
        return false;
    }
    return D2Common::Collision::CheckCollisionBlockAllWidth(pRoom, nX, nY, (eD2CollisionUnitSize)pTxt->Size, 5) == 0;
}

bool WaveReach(D2UnitStrc* pMissile, int32_t nMissile, int nLanes, int* pLeft, int* pRight) {
    const int32_t nX = D2Common::Units::GetXPosFromDynamicPathUnit(pMissile);
    const int32_t nY = D2Common::Units::GetYPosFromDynamicPathUnit(pMissile);
    if (!WaveIsFree(pMissile, nMissile, nX, nY)) {
        return false;
    }
    D2DynamicPathStrc* pPath = pMissile->pPath.pDynamicPath;
    const int32_t nTargetX = (int32_t)D2Common::PATH::DynamicPath::GetXSP1(pPath);
    const int32_t nTargetY = (int32_t)D2Common::PATH::DynamicPath::GetYSP1(pPath);
    int aOffsets[2 * (2 * 15 + 1)];
    const int nCount = WaveOffsets(nX, nY, nTargetX, nTargetY, nLanes, aOffsets);
    *pRight = 0;
    for (int i = 1; i < nCount; i += 2) {
        if (!WaveIsFree(pMissile, nMissile, nX + aOffsets[2 * i], nY + aOffsets[2 * i + 1])) {
            break;
        }
        ++(*pRight);
    }
    *pLeft = 0;
    for (int i = 2; i < nCount; i += 2) {
        if (!WaveIsFree(pMissile, nMissile, nX + aOffsets[2 * i], nY + aOffsets[2 * i + 1])) {
            break;
        }
        ++(*pLeft);
    }
    return true;
}

bool UnveilLayout(D2UnitStrc* pMissile, D2UnitStrc* pOwner, int32_t nMissile, int32_t nRangeMissile,
    D2SkillArgStrc* pParams, uint32_t* pWaves, int* pCount) {
    *pCount = 0;
    D2MissilesTxt* pTxt = pMissile ? WaveTxt(UnitGetClass(pMissile)) : nullptr;
    if (!pTxt || !pMissile->pPath.pDynamicPath) {
        return false;
    }
    uint32_t nWave = WaveGet(pMissile);
    if (!nWave && pOwner) {
        const eD2Skills eSkill = D2Common::Units::Missile::GetSkillId(pMissile);
        const int32_t nLevel = D2Common::Units::Missile::GetLevel(pMissile);
        D2SkillsTxt* pSkillTxt = D2Common::Skills::GetLine(eSkill);
        if (pSkillTxt) {
            const int32_t nLanes = D2Common::Skills::D2GetSkillCalc(pOwner, pSkillTxt->calc[0], eSkill, nLevel);
            const int32_t nDelay = D2Common::Skills::D2GetSkillCalc(pOwner, pSkillTxt->calc[1], eSkill, nLevel);
            const uint32_t nLanesByte = (uint32_t)nLanes < 15u ? (uint32_t)nLanes : 15u;
            nWave = (nLanesByte << 8) | (((uint32_t)nDelay & 0xFFu) << 16);
            SetWave(pMissile, nWave);
        }
    }
    int nMade = (int8_t)(nWave & 0xFFu);
    const int nLanes = (int8_t)((nWave >> 8) & 0xFFu);
    const int nDelay = (int8_t)((nWave >> 16) & 0xFFu);
    int nLeft = ((int8_t)(nWave >> 24) >> 4) & 0xF;
    int nRight = (int)((nWave >> 24) & 0xFu);
    if (nLanes < 0 || (uint32_t)nMade >= (uint32_t)(2 * nLanes + 1)) {
        return false;
    }
    const int nEvery = pTxt->Param1 < 1 ? 1 : pTxt->Param1;
    const int nPerStep = pTxt->Param2 < 1 ? 1 : pTxt->Param2;
    if (!WaveReach(pMissile, nMissile, nLanes, &nLeft, &nRight)) {
        return false;
    }
    if ((WaveFramesElapsed(pMissile) % nEvery) != 0) {
        return false;
    }

    D2DynamicPathStrc* pPath = pMissile->pPath.pDynamicPath;
    const int32_t nX = D2Common::Units::GetXPosFromDynamicPathUnit(pMissile);
    const int32_t nY = D2Common::Units::GetYPosFromDynamicPathUnit(pMissile);
    const int32_t nTargetX = (int32_t)D2Common::PATH::DynamicPath::GetXSP1(pPath);
    const int32_t nTargetY = (int32_t)D2Common::PATH::DynamicPath::GetYSP1(pPath);
    const eD2Skills eSkill = D2Common::Units::Missile::GetSkillId(pMissile);
    const int32_t nLevel = D2Common::Units::Missile::GetLevel(pMissile);
    int aOffsets[2 * (2 * 15 + 1)];
    const int nOffsets = WaveOffsets(nX, nY, nTargetX, nTargetY, nLanes, aOffsets);
    int nLimit = nMade + 2 * nPerStep + (nMade ? 0 : 1);
    if (nLimit > nOffsets) {
        nLimit = nOffsets;
    }

    for (; nMade < nLimit; ++nMade) {
        if (nMade) {
            if ((nMade & 1) ? ((nMade + 1) / 2 > nRight) : (nMade / 2 > nLeft)) {
                continue;
            }
        }
        if (*pCount >= WAVE_MAX) {
            break;
        }
        D2SkillArgStrc* pParam = &pParams[*pCount];
        memset(pParam, 0, sizeof(*pParam));
        pParam->nFlags = 0x21;
        pParam->pOwner = pOwner;
        pParam->nMissileTxtNo = (eMissilesId)nMissile;
        pParam->nX = nX + aOffsets[2 * nMade];
        pParam->nY = nY + aOffsets[2 * nMade + 1];
        pParam->nUnitX = nTargetX + aOffsets[2 * nMade];
        pParam->nUnitY = nTargetY + aOffsets[2 * nMade + 1];
        pParam->eSkillNo = eSkill;
        pParam->nSkillLevel = nLevel;
        if (nDelay) {
            pParam->nVelocityOverride = 1;
            pParam->nFlags = 0x25;
        }

        int32_t nRange = 0;
        D2MissilesTxt* pLaneTxt = WaveTxt(nMissile);
        D2MissilesTxt* pRangeTxt = WaveTxt(nRangeMissile);
        if (pLaneTxt && pRangeTxt) {
            nRange = WaveRange(pMissile, pOwner, nRangeMissile, pRangeTxt, nLevel);
            const int32_t nFalloff = pLaneTxt->Param1;
            if (nMade) {
                const int nHalf = (int)((uint32_t)nLanes >> 1);
                const int nStep = (nMade + 1) / 2;
                const int nInner = nHalf - (nStep < nHalf ? nStep : nHalf);
                const int nAbs = nFalloff < 0 ? -nFalloff : nFalloff;
                const int nKept = nInner < nAbs ? nInner : nAbs;
                nRange -= (nAbs - nKept) * (nFalloff < 0 ? -1 : nFalloff > 0 ? 1 : 0);
            }
            if (nRange < 0) {
                nRange = 0;
            }
        }
        pWaves[*pCount] = ((uint32_t)nMade & 0xFFu) | (((uint32_t)nLanes & 0xFFu) << 8)
            | (((uint32_t)nDelay & 0xFFu) << 16) | (((uint32_t)nRange & 0xFFu) << 24);
        ++(*pCount);
    }

    SetWave(pMissile, WavePack(nMade, nLanes, nDelay, nLeft, nRight));
    return true;
}

bool WaveLayout(D2UnitStrc* pMissile, D2UnitStrc* pOwner, int32_t nMissile, int32_t nSubMissile,
    D2SkillArgStrc* pParams, int* pCount) {
    *pCount = 0;
    D2MissilesTxt* pTxt = pMissile ? WaveTxt(UnitGetClass(pMissile)) : nullptr;
    D2DynamicPathStrc* pPath = pMissile ? pMissile->pPath.pDynamicPath : nullptr;
    if (!pTxt || !pPath) {
        return false;
    }
    const uint32_t nWave = WaveGet(pMissile);
    const int nLane = (int8_t)(nWave & 0xFFu);
    const int nDelay = (int8_t)((nWave >> 16) & 0xFFu);
    const int nRange = (int8_t)((nWave >> 24) & 0xFFu);
    if (!((nWave >> 8) & 0xFFu)) {
        return false;
    }
    const int32_t nFrames = WaveFramesElapsed(pMissile);
    const int32_t nLevel = D2Common::Units::Missile::GetLevel(pMissile);
    if (nDelay && nFrames >= nDelay && D2Common::PATH::DynamicPath::GetVelocity(pPath) <= 0x100) {
        const int32_t nVel = ((int32_t)pTxt->VelLev * nLevel / 8 + (int32_t)pTxt->Vel) << 8;
        D2Common::PATH::DynamicPath::SetVelocities(pPath, nVel, (char*)__FILE__, __LINE__);
    }
    if (nFrames < (int32_t)pTxt->InitSteps + nDelay || !D2Common::PATH::Path::Get8FlagsFromDynamicPath(pPath)) {
        return false;
    }

    D2SkillArgStrc tParam;
    memset(&tParam, 0, sizeof(tParam));
    tParam.nFlags = 0x8001;
    tParam.pOwner = pOwner;
    tParam.nX = D2Common::Units::GetXPosFromDynamicPathUnit(pMissile);
    tParam.nY = D2Common::Units::GetYPosFromDynamicPathUnit(pMissile);
    tParam.eSkillNo = D2Common::Units::Missile::GetSkillId(pMissile);
    tParam.nSkillLevel = nLevel;
    if (nMissile >= 0) {
        tParam.nMissileTxtNo = (eMissilesId)nMissile;
        tParam.nTotalFrames = (uint32_t)(nRange > 0 ? nRange : 0);
        pParams[(*pCount)++] = tParam;
    }

    D2MissilesTxt* pSubTxt = WaveTxt(nSubMissile);
    if (pSubTxt) {
        const int nStep = nFrames - (int)pTxt->InitSteps;
        const int nRow = nStep % 9;
        const int nColumn = (int)((uint32_t)(nStep + nLane) % 9u);
        const int32_t nLinger = (pTxt->Param2 + WaveRange(pMissile, pOwner, nSubMissile, pSubTxt, nLevel))
            * kWaveLinger[nRow * 9 + nColumn];
        if (nLinger > 0) {
            tParam.nMissileTxtNo = (eMissilesId)nSubMissile;
            tParam.nTotalFrames = (uint32_t)nLinger;
            pParams[(*pCount)++] = tParam;
        }
    }
    return true;
}

}  // namespace

void ResetGame() {
    State().aWaveParams.clear();
}

void OnMissileFree(D2UnitStrc* pUnit) {
    if (!pUnit) {
        return;
    }
    State().aWaveParams.erase(pUnit);
}

void SetWave(D2UnitStrc* pMissile, uint32_t nWave) {
    if (pMissile && UnitGetType(pMissile) == UNIT_MISSILE) {
        State().aWaveParams[pMissile] = nWave;
    }
}

void __fastcall CltDo73_FlameWaveUnveiling(D2UnitStrc* pMissile) {
    D2MissilesTxt* pTxt = pMissile ? WaveTxt(UnitGetClass(pMissile)) : nullptr;
    D2MissilesTxt* pSubTxt = pTxt ? WaveTxt(pTxt->CltSubMissile1) : nullptr;
    if (!pSubTxt || !pMissile->pPath.pDynamicPath) {
        Missile::CltDoFuncBasicMissile(pMissile);
        return;
    }
    D2SkillArgStrc aParams[WAVE_MAX];
    uint32_t aWaves[WAVE_MAX];
    int nCount = 0;
    if (UnveilLayout(pMissile, CUnit::MissileGetOwnerUnit(pMissile), pTxt->CltSubMissile1, pSubTxt->CltSubMissile1,
            aParams, aWaves, &nCount)) {
        for (int i = 0; i < nCount; ++i) {
            SetWave(Missile::CreateMissile(&aParams[i]), aWaves[i]);
        }
    }
    Missile::CltDoFuncBasicMissile(pMissile);
}

void __fastcall CltDo71_FlameWave(D2UnitStrc* pMissile) {
    D2MissilesTxt* pTxt = pMissile ? WaveTxt(UnitGetClass(pMissile)) : nullptr;
    if (!pTxt || pTxt->CltSubMissile1 < 0 || !pMissile->pPath.pDynamicPath) {
        Missile::CltDoFuncBasicMissile(pMissile);
        return;
    }
    const int32_t nMissile = pTxt->CltSubMissile1;
    const int32_t nSubMissile = pTxt->CltSubMissile2 < 0 ? nMissile : pTxt->CltSubMissile2;
    D2SkillArgStrc aParams[2];
    int nCount = 0;
    if (WaveLayout(pMissile, CUnit::MissileGetOwnerUnit(pMissile), nMissile, nSubMissile, aParams, &nCount)) {
        for (int i = 0; i < nCount; ++i) {
            aParams[i].nSubLoopMult = (uint32_t)pTxt->CltParam1;
            D2UnitStrc* pFire = Missile::CreateMissile(&aParams[i]);
            if (pFire && pFire->pPath.pDynamicPath) {
                D2Common::PATH::DynamicPath::SetDirectionAndNewDirection(
                    pFire->pPath.pDynamicPath, D2Common::PATH::DynamicPath::GetDirection(pMissile->pPath.pDynamicPath));
                D2Common::PATH::DynamicPath::SetPrecisionX(
                    pFire->pPath.pDynamicPath, D2Common::Units::GetPrecisionX(pMissile));
                D2Common::PATH::DynamicPath::SetPrecisionY(
                    pFire->pPath.pDynamicPath, D2Common::Units::GetPrecisionY(pMissile));
            }
        }
    }
    Missile::CltDoFuncBasicMissile(pMissile);
}

}  // namespace D2Client::UNIT::WarlockWave

#endif  // D2_HOST_CHECKS
