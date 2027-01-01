// SPDX-License-Identifier: GPL-3.0-only
//
// Portions adapted from Iblis-Engine
//   https://github.com/CaptainLegbreak/Iblis-Engine
//   Commit: 515014b13e92bceeda884da80eb01051983c8fb1
//   Sources:
//     engine/patches/0254-missile-overlay-sounds.patch
//     engine/patches/0271-overlay-pair.patch
//     engine/patches/0272-overlay-variants.patch
//     engine/patches/0273-missile-layers.patch
//     engine/patches/0274-floor-missiles.patch
//     engine/patches/0275-missile-variants.patch
//     engine/patches/0276-missile-size-variants.patch
//     engine/patches/0277-missile-weapon-types.patch
//     engine/patches/0278-mirrored-blades.patch
//     engine/patches/0279-mirror-layers.patch
//     engine/patches/0280-hex-outline.patch
//   Licensed under the GNU General Public License, version 3 (LICENSE-GPL-3.0.txt).
//   See NOTICE for the D2MOO, Iblis-Codex, SDL and zlib notices.
//
// MODIFIED for classic on 2026-12-31:
//   Adapted to Redivivus C++17 types, u16 states resolved by name, WarlockTbls
//   sidecar row numbers, immutable fixed-address hex palette tables (Trap T9),
//   per-game mirror cast state, and COF frame clamping for both D2OpenGL and D2Uni.

#include "Source/D2Client/Engine/WarlockGfx.h"

#if D2_HOST_CHECKS

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Source/D2CMP/Src/SpriteCache.h"
#include "Source/D2Client/D2GfxDataStrc.h"
#include "Source/D2Client/D2GfxInfoStrc.h"
#include "Source/D2Client/Engine/Gfx.h"
#include "Source/D2Client/Engine/Particle.h"
#include "Source/D2Client/Sound/Sound.h"
#include "Source/D2Client/Unit/CUnit.h"
#include "Source/D2Client/Unit/Missile.h"
#include "Source/D2Common/Composit/Composit.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2MissilesTxt.h"
#include "Source/D2Common/D2SkillArgStrc.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/ItemStats.h"
#include "Source/D2Common/DataTbls/ItemTbls.h"
#include "Source/D2Common/DataTbls/MissileTbls.h"
#include "Source/D2Common/DataTbls/MonsterTbls.h"
#include "Source/D2Common/DataTbls/WarlockTbls.h"
#include "Source/D2Common/Inventory/Inventory.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/Path/Path.h"
#include "Source/D2Common/Skills/Skills.h"
#include "Source/D2Common/Units/Missile.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Headers/D2UnitAccess.h"
#include "Source/D2Headers/d2_enums.h"
#include "Source/D2Hell/D2Hell.h"
#include "Source/D2gfx/Src/D2GFX.h"
#include "Source/Fog/Fog.h"

namespace D2Client::ENGINE::WarlockGfx {
namespace {

constexpr int32_t kWarlockClassId = 7;
constexpr int32_t kMaxBeamPieces = 48;

constexpr uint8_t kHexNone = 0;
constexpr uint8_t kHexBane = 1;
constexpr uint8_t kHexSiphon = 2;
constexpr uint8_t kHexPurge = 3;

constexpr uint8_t kVariantHex = 1u << 0;
constexpr uint8_t kVariantWeapon = 1u << 1;
constexpr uint8_t kVariantRadius = 1u << 3;

constexpr uint32_t kCleaveSpriteUnitToken = 0x434C5657u;
constexpr int32_t kCleaveOverlayIdBase = 0x40000;
constexpr int32_t kCleaveSlotCount = 48;

constexpr const char* kCleaveStems[kCleaveSlotCount] = {
    "cleave", "cleave_back",
    "cleave_1hs", "cleave_1hs_back",
    "cleave_1ht", "cleave_1ht_back",
    "cleave_2hs", "cleave_2hs_back",
    "cleave_2ht", "cleave_2ht_back",
    "cleave_stf", "cleave_stf_back",
    "cleave_bane", "cleave_bane_back",
    "cleave_bane_1hs", "cleave_bane_1hs_back",
    "cleave_bane_1ht", "cleave_bane_1ht_back",
    "cleave_bane_2hs", "cleave_bane_2hs_back",
    "cleave_bane_2ht", "cleave_bane_2ht_back",
    "cleave_bane_stf", "cleave_bane_stf_back",
    "cleave_siphon", "cleave_siphon_back",
    "cleave_siphon_1hs", "cleave_siphon_1hs_back",
    "cleave_siphon_1ht", "cleave_siphon_1ht_back",
    "cleave_siphon_2hs", "cleave_siphon_2hs_back",
    "cleave_siphon_2ht", "cleave_siphon_2ht_back",
    "cleave_siphon_stf", "cleave_siphon_stf_back",
    "cleave_purge", "cleave_purge_back",
    "cleave_purge_1hs", "cleave_purge_1hs_back",
    "cleave_purge_1ht", "cleave_purge_1ht_back",
    "cleave_purge_2hs", "cleave_purge_2hs_back",
    "cleave_purge_2ht", "cleave_purge_2ht_back",
    "cleave_purge_stf", "cleave_purge_stf_back",
};

constexpr uint8_t kHexOutlineFrom[3] = { 139, 143, 155 };
constexpr uint8_t kHexOutlineTo[3][3] = {
    { 63, 81, 85 },    // hexbane
    { 146, 216, 161 }, // hexsiphon
    { 126, 131, 133 }, // hexpurge
};

struct MirrorCastEntry {
    int32_t nCopies = 0;
    int32_t nDurationFrames = 0;
    int32_t nSwing = 0;
};

struct HexPaletteKey {
    uintptr_t pBase;
    uint8_t nHexKind;
    bool operator==(const HexPaletteKey& tOther) const {
        return pBase == tOther.pBase && nHexKind == tOther.nHexKind;
    }
};

struct HexPaletteKeyHash {
    size_t operator()(const HexPaletteKey& tKey) const {
        return (size_t)(tKey.pBase ^ ((uintptr_t)tKey.nHexKind * 0x9e3779b9u));
    }
};

struct VariantKey {
    int32_t nBaseRow;
    uint8_t nHexKind;
    uint32_t nSubKey;
    bool operator==(const VariantKey& tOther) const {
        return nBaseRow == tOther.nBaseRow && nHexKind == tOther.nHexKind && nSubKey == tOther.nSubKey;
    }
};

struct VariantKeyHash {
    size_t operator()(const VariantKey& tKey) const {
        size_t h = (size_t)tKey.nBaseRow * 2654435761u;
        h ^= (size_t)tKey.nHexKind * 40503u;
        h ^= (size_t)tKey.nSubKey * 2246822519u;
        return h;
    }
};

struct NameTable {
    bool bBuilt = false;
    std::vector<std::string> aRowToKey;
    std::unordered_map<std::string, int32_t> mapKeyToRow;

    void Clear() {
        bBuilt = false;
        aRowToKey.clear();
        mapKeyToRow.clear();
    }
};

struct RadiusTierList {
    std::vector<int32_t> aRadii;
    std::vector<int32_t> aRows;
};

struct WarlockGfxState {
    // Immutable fixed-address palette nodes required by D2OpenGL pointer-keyed cache (Trap T9).
    std::deque<std::array<uint8_t, 256>> aHexPalettes;
    std::unordered_map<HexPaletteKey, uint8_t*, HexPaletteKeyHash> mapHexPalettes;
    std::unordered_map<VariantKey, int32_t, VariantKeyHash> mapOverlayVariants;
    std::unordered_map<VariantKey, int32_t, VariantKeyHash> mapMissileVariants;
    std::unordered_map<uint32_t, MirrorCastEntry> mapMirrorCasts;
    std::deque<std::string> aTileCelNames;
    std::unordered_map<std::string, const char*> mapTileCelNames;
    NameTable tOverlayNames;
    NameTable tMissileNames;
    std::unordered_map<int32_t, RadiusTierList> mapRadiusTiers;
    std::array<int8_t, kCleaveSlotCount> anCleaveExists = [] {
        std::array<int8_t, kCleaveSlotCount> a{};
        a.fill(-1);
        return a;
    }();
    bool bInOverlayPair = false;
};

WarlockGfxState& State() {
    static WarlockGfxState s_tState;
    return s_tState;
}

std::string ToLowerAscii(const char* szText, size_t nLen) {
    std::string sOut;
    sOut.reserve(nLen);
    for (size_t i = 0; i < nLen; ++i) {
        const unsigned char c = (unsigned char)szText[i];
        sOut.push_back((char)(c >= 'A' && c <= 'Z' ? c + 32 : c));
    }
    return sOut;
}

void EnsureNameTable(NameTable& tTable, D2TxtLinkStrc* pLink, const char* szTableName, int32_t nTableSize) {
    if (tTable.bBuilt) {
        return;
    }
    tTable.bBuilt = true;
    if (nTableSize <= 0) {
        return;
    }
    tTable.aRowToKey.resize((size_t)nTableSize);
    if (pLink && pLink->pTxtLinkNode) {
        std::vector<const D2TxtLinkNodeStrc*> aStack;
        aStack.push_back(pLink->pTxtLinkNode);
        while (!aStack.empty()) {
            const D2TxtLinkNodeStrc* pNode = aStack.back();
            aStack.pop_back();
            if (pNode->nLinkIndex >= 0 && pNode->nLinkIndex < nTableSize) {
                const size_t nLen = strnlen(pNode->szText, sizeof(pNode->szText));
                if (nLen > 0) {
                    std::string sKey = ToLowerAscii(pNode->szText, nLen);
                    tTable.aRowToKey[(size_t)pNode->nLinkIndex] = sKey;
                    tTable.mapKeyToRow.emplace(std::move(sKey), pNode->nLinkIndex);
                }
            }
            if (pNode->pPrevious) {
                aStack.push_back(pNode->pPrevious);
            }
            if (pNode->pNext) {
                aStack.push_back(pNode->pNext);
            }
        }
        return;
    }
    char szPath[128];
    snprintf(szPath, sizeof(szPath), "DATA\\GLOBAL\\EXCEL\\%s.txt", szTableName);
    D2MPQFileStrc* pCheck = nullptr;
    if (!D2Hell::CheckIfFileExists(nullptr, szPath, &pCheck, 1)) {
        return;
    }
    D2Hell::D2FileCloseFile(nullptr, pCheck);
    uint32_t nSize = 0;
    char* pData = (char*)D2Hell::D2FileAllocAndLoadD2File(nullptr, szPath, &nSize, (char*)__FILE__, __LINE__);
    if (!pData || nSize == 0) {
        if (pData) {
            Fog::Memory::FreeServerMemory(nullptr, pData, (char*)__FILE__, __LINE__, 0);
        }
        return;
    }
    const char* pCur = pData;
    const char* pEnd = pData + nSize;
    while (pCur < pEnd && *pCur != '\n') {
        ++pCur;
    }
    if (pCur < pEnd) {
        ++pCur;
    }
    int32_t nRow = 0;
    while (pCur < pEnd && nRow < nTableSize) {
        const char* pLineStart = pCur;
        while (pCur < pEnd && *pCur != '\n') {
            ++pCur;
        }
        const char* pLineEnd = pCur;
        if (pCur < pEnd) {
            ++pCur;
        }
        if (pLineEnd > pLineStart && pLineEnd[-1] == '\r') {
            --pLineEnd;
        }
        const char* pColEnd = pLineStart;
        while (pColEnd < pLineEnd && *pColEnd != '\t') {
            ++pColEnd;
        }
        size_t nColLen = (size_t)(pColEnd - pLineStart);
        if (nColLen == 9 && memcmp(pLineStart, "Expansion", 9) == 0) {
            continue;
        }
        if (nColLen >= 2 && pLineStart[0] == '"' && pColEnd[-1] == '"') {
            ++pLineStart;
            nColLen -= 2;
        }
        if (nColLen > 0) {
            std::string sKey = ToLowerAscii(pLineStart, nColLen);
            tTable.aRowToKey[(size_t)nRow] = sKey;
            tTable.mapKeyToRow.emplace(std::move(sKey), nRow);
        }
        ++nRow;
    }
    Fog::Memory::FreeServerMemory(nullptr, pData, (char*)__FILE__, __LINE__, 0);
}

int32_t FindNamedRow(const NameTable& tTable, const char* szKey, int32_t nTableSize) {
    const std::string sLower = ToLowerAscii(szKey, strlen(szKey));
    const auto it = tTable.mapKeyToRow.find(sLower);
    if (it == tTable.mapKeyToRow.end() || it->second < 0 || it->second >= nTableSize) {
        return -1;
    }
    return it->second;
}

const RadiusTierList& GetMissileRadiusTiers(WarlockGfxState& tState, int32_t nBaseRow, int32_t nTableSize) {
    const auto it = tState.mapRadiusTiers.find(nBaseRow);
    if (it != tState.mapRadiusTiers.end()) {
        return it->second;
    }
    RadiusTierList& tList = tState.mapRadiusTiers[nBaseRow];
    if (nBaseRow < 0 || (size_t)nBaseRow >= tState.tMissileNames.aRowToKey.size()) {
        return tList;
    }
    const std::string& sBase = tState.tMissileNames.aRowToKey[(size_t)nBaseRow];
    if (sBase.empty()) {
        return tList;
    }
    const std::string sPrefix = sBase + "_r";
    std::vector<std::pair<int32_t, int32_t>> aPairs;
    for (const auto& tEntry : tState.tMissileNames.mapKeyToRow) {
        if (tEntry.second < 0 || tEntry.second >= nTableSize || tEntry.second == nBaseRow) {
            continue;
        }
        const std::string& sKey = tEntry.first;
        if (sKey.size() <= sPrefix.size() || sKey.compare(0, sPrefix.size(), sPrefix) != 0) {
            continue;
        }
        int32_t nTier = 0;
        bool bDigits = true;
        for (size_t i = sPrefix.size(); i < sKey.size(); ++i) {
            const char c = sKey[i];
            if (c < '0' || c > '9') {
                bDigits = false;
                break;
            }
            if (nTier > 100000) {
                bDigits = false;
                break;
            }
            nTier = nTier * 10 + (c - '0');
        }
        if (bDigits && nTier > 0) {
            aPairs.emplace_back(nTier, tEntry.second);
        }
    }
    std::sort(aPairs.begin(), aPairs.end());
    tList.aRadii.reserve(aPairs.size());
    tList.aRows.reserve(aPairs.size());
    for (const auto& tPair : aPairs) {
        tList.aRadii.push_back(tPair.first);
        tList.aRows.push_back(tPair.second);
    }
    return tList;
}

int32_t CleaveWeaponClassIndex(uint32_t nWeaponClassCode) {
    char szCode[4] = {};
    for (int i = 0; i < 3; ++i) {
        const unsigned char c = (unsigned char)((nWeaponClassCode >> (8 * i)) & 0xFFu);
        szCode[i] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    if (memcmp(szCode, "1hs", 3) == 0) {
        return 1;
    }
    if (memcmp(szCode, "1ht", 3) == 0) {
        return 2;
    }
    if (memcmp(szCode, "2hs", 3) == 0) {
        return 3;
    }
    if (memcmp(szCode, "2ht", 3) == 0) {
        return 4;
    }
    if (memcmp(szCode, "stf", 3) == 0) {
        return 5;
    }
    return 0;
}

bool CleaveOverlayExists(int32_t nSlot, const char* szStem) {
    if (nSlot < 0 || nSlot >= kCleaveSlotCount || !szStem || !szStem[0]) {
        return false;
    }
    WarlockGfxState& tState = State();
    if (tState.anCleaveExists[(size_t)nSlot] >= 0) {
        return tState.anCleaveExists[(size_t)nSlot] != 0;
    }
    char szPath[128];
    snprintf(szPath, sizeof(szPath), "DATA\\GLOBAL\\OVERLAYS\\%s.dcc", szStem);
    D2MPQFileStrc* pFile = nullptr;
    const bool bFound = D2Hell::CheckIfFileExists(nullptr, szPath, &pFile, 1) != 0;
    if (bFound) {
        D2Hell::D2FileCloseFile(nullptr, pFile);
    }
    tState.anCleaveExists[(size_t)nSlot] = bFound ? 1 : 0;
    return bFound;
}

bool HasActiveCleaveTableOverlay(D2UnitStrc* pUnit) {
    D2GfxInfoStrc* pGfxInfo = D2Client::UNIT::CUnit::GetGfxInfo(pUnit);
    if (!pGfxInfo || !D2Common::ITEMS::Items::sgptDataTable || !D2Common::ITEMS::Items::sgptDataTable->pTxtOverlay) {
        return false;
    }
    const int32_t nCount = D2Common::ITEMS::Items::sgptDataTable->nTxtOverlaySize;
    for (D2GfxUnknown_0xa8* pCur = pGfxInfo->pOverlayList; pCur; pCur = pCur->pNext) {
        const int32_t nId = (int32_t)pCur->neOverlayId;
        if (nId >= 0 && nId < nCount) {
            const char* szFile = D2Common::ITEMS::Items::sgptDataTable->pTxtOverlay[nId].Filename;
            if (strncasecmp(szFile, "cleave", 6) == 0) {
                return true;
            }
        }
    }
    return false;
}

uint8_t GetActiveHexKind(D2UnitStrc* pUnit) {
    if (!pUnit || !D2Common::DATATBLS::WarlockTbls::Present()) {
        return kHexNone;
    }
    for (int i = 0; i < 3; ++i) {
        const int32_t nState = D2Common::DATATBLS::WarlockTbls::HexAuraState(i);
        if (nState >= 0 && D2Common::DATATBLS::ItemStats::StatsGetState(pUnit, (eD2States)nState)) {
            return (uint8_t)(i + 1);
        }
    }
    return kHexNone;
}

const char* HexKindSuffix(uint8_t nHexKind) {
    switch (nHexKind) {
        case kHexBane:
            return "bane";
        case kHexSiphon:
            return "siphon";
        case kHexPurge:
            return "purge";
        default:
            return nullptr;
    }
}

bool QueryMirrorCast(D2UnitStrc* pUnit, int32_t* pnSwing, int32_t* pnMirrors) {
    if (!pUnit || UnitGetType(pUnit) != UNIT_PLAYER || pUnit->eAnimMode.ePlayerMode != eD2PlayerAnimMode_ns::Sequence) {
        return false;
    }
    D2SkillStrc* pSkill = D2Common::Units::GetCurrentSkill(pUnit);
    const int32_t nSkillId = pSkill ? (int32_t)D2Common::Skills::GetSkillId(pSkill, (char*)__FILE__, __LINE__) : -1;
    D2SkillsTxt* pSkillsTxt = nSkillId >= 0 ? D2Common::Skills::GetLine(nSkillId) : nullptr;
    if (!pSkillsTxt || pSkillsTxt->cltstfunc != 57) {
        return false;
    }
    const WarlockGfxState& tState = State();
    const auto it = tState.mapMirrorCasts.find(UnitGetId(pUnit));
    if (it != tState.mapMirrorCasts.end()) {
        if (pnSwing) {
            *pnSwing = it->second.nSwing;
        }
        if (pnMirrors) {
            *pnMirrors = it->second.nCopies;
        }
        return true;
    }
    if (pnSwing) {
        *pnSwing = 0;
    }
    if (pnMirrors) {
        *pnMirrors = 0;
    }
    return true;
}

const char* WeaponKindFromItem(D2UnitStrc* pOwner, uint32_t* pnKindKey) {
    D2UnitStrc* pWeapon = D2Common::Units::GetWeaponBySkill(pOwner, 1);
    if (!pWeapon) {
        *pnKindKey = 1;
        return "sword";
    }
    D2ItemsTxt* pTxt = D2Common::DATATBLS::ItemTbls::ItemsGetLine(UnitGetClass(pWeapon));
    if (!pTxt) {
        *pnKindKey = 1;
        return "sword";
    }
    static const struct {
        eD2ItemTypes eType;
        uint32_t nKey;
        const char* szKind;
    } kKinds[] = {
        { ITEMTYPE_Scepter, 2, "scepter" },
        { ITEMTYPE_Wand, 3, "wand" },
        { ITEMTYPE_Staff, 4, "staff" },
        { ITEMTYPE_Axe, 5, "axe" },
        { ITEMTYPE_Club, 6, "club" },
        { ITEMTYPE_Sword, 1, "sword" },
        { ITEMTYPE_Hammer, 7, "hammer" },
        { ITEMTYPE_Knife, 8, "knife" },
        { ITEMTYPE_Spear, 9, "spear" },
        { ITEMTYPE_Polearm, 10, "polearm" },
        { ITEMTYPE_Mace, 11, "mace" },
        { ITEMTYPE_ThrowingKnife, 8, "knife" },
        { ITEMTYPE_ThrowingAxe, 5, "axe" },
        { ITEMTYPE_Javelin, 12, "javelin" },
    };
    for (const auto& tKind : kKinds) {
        if (pTxt->wType == (short)tKind.eType) {
            *pnKindKey = tKind.nKey;
            return tKind.szKind;
        }
    }
    *pnKindKey = 13;
    return "other";
}

uint32_t IntegerSqrt64(uint64_t nValue) {
    uint64_t nRest = nValue;
    uint64_t nResult = 0;
    uint64_t nBit = uint64_t{1} << 62;
    while (nBit > nRest) {
        nBit >>= 2;
    }
    while (nBit) {
        if (nRest >= nResult + nBit) {
            nRest -= nResult + nBit;
            nResult = (nResult >> 1) + nBit;
        } else {
            nResult >>= 1;
        }
        nBit >>= 2;
    }
    return (uint32_t)nResult;
}

void DrawMissileCel(int32_t nMissileId, uint32_t nDirection, int32_t nFrame, int32_t nX, int32_t nY, uint32_t dwColor) {
    if (nMissileId < 0 || nMissileId >= D2Common::DATATBLS::MonsterTbls::sgtDataTable.nTxtMissilesSize) {
        return;
    }
    D2MissilesTxt* pTxt = D2Common::DATATBLS::MissileTbls::GetMissleById(nMissileId);
    if (!pTxt || !pTxt->CelFile[0]) {
        return;
    }
    D2GfxDataStrc tGfx = {};
    tGfx.eUnitType = UNIT_MISSILE;
    tGfx.nClassId = nMissileId;
    tGfx.szFilename = pTxt->CelFile;
    tGfx.nDirection = (int32_t)nDirection;
    tGfx.nFrameNumber = 0;
    if (!D2CMP::SRC::SpriteCache::GetOrLoadSprite(&tGfx, 0, 1)) {
        return;
    }
    const int32_t nFrameCount = tGfx.nFrameCount > 0 ? tGfx.nFrameCount : 1;
    const int32_t nWrappedFrame = ((nFrame % nFrameCount) + nFrameCount) % nFrameCount;
    if (nWrappedFrame != 0) {
        memset(&tGfx, 0, sizeof(tGfx));
        tGfx.eUnitType = UNIT_MISSILE;
        tGfx.nClassId = nMissileId;
        tGfx.szFilename = pTxt->CelFile;
        tGfx.nDirection = (int32_t)nDirection;
        tGfx.nFrameNumber = nWrappedFrame;
        if (!D2CMP::SRC::SpriteCache::GetOrLoadSprite(&tGfx, 0, 1)) {
            return;
        }
    }
    DRAWMODE eDrawMode = DRAW_SOLID;
    if (pTxt->Trans == 1) {
        eDrawMode = DRAW_LIGHTTRANSPARENT;
    } else if (pTxt->Trans == 2) {
        eDrawMode = DRAW_DARKTRANSPARENT;
    }
    D2gfx::D2GFX::DrawImage(&tGfx, nX, nY, dwColor, eDrawMode, nullptr);
}

}  // namespace

void ResetGame() {
    WarlockGfxState& tState = State();
    tState.mapMirrorCasts.clear();
    tState.bInOverlayPair = false;
}

void OnTablesFreed() {
    WarlockGfxState& tState = State();
    tState.mapHexPalettes.clear();
    tState.aHexPalettes.clear();
    tState.mapOverlayVariants.clear();
    tState.mapMissileVariants.clear();
    tState.mapMirrorCasts.clear();
    tState.mapTileCelNames.clear();
    tState.aTileCelNames.clear();
    tState.tOverlayNames.Clear();
    tState.tMissileNames.Clear();
    tState.mapRadiusTiers.clear();
    tState.anCleaveExists.fill(-1);
    tState.bInOverlayPair = false;
}

void RecordMirrorCast(uint32_t nUnitId, int32_t nCopies, int32_t nDurationFrames) {
    if (nCopies < 0) {
        nCopies = 0;
    } else if (nCopies > 4) {
        nCopies = 4;
    }
    WarlockGfxState& tState = State();
    MirrorCastEntry& tEntry = tState.mapMirrorCasts[nUnitId];
    tEntry.nCopies = nCopies;
    tEntry.nDurationFrames = nDurationFrames;
    tEntry.nSwing = tEntry.nSwing ? 0 : 1;
}

int32_t ResolveMirrorMode(D2UnitStrc* pUnit, int32_t nClassId, int32_t nMode, int32_t* pnMirrors) {
    if (!pUnit || nClassId != kWarlockClassId || nMode != (int32_t)eD2PlayerAnimMode_ns::Cast) {
        return nMode;
    }
    if (!D2Common::DATATBLS::WarlockTbls::Present()) {
        return nMode;
    }
    int32_t nSwing = 0;
    int32_t nMirrors = 0;
    if (!QueryMirrorCast(pUnit, &nSwing, &nMirrors)) {
        return nMode;
    }
    if (pnMirrors) {
        *pnMirrors = nMirrors;
    }
    return nSwing ? (int32_t)eD2PlayerAnimMode_ns::Attack2 : (int32_t)eD2PlayerAnimMode_ns::Attack1;
}

bool IsMirrorCastMode(D2UnitStrc* pUnit, int32_t nClassId, int32_t nMode, int32_t* pnMirrors) {
    if (nMode == (int32_t)eD2PlayerAnimMode_ns::Cast) {
        return false;
    }
    int32_t nMirrors = -1;
    const int32_t nResolved = ResolveMirrorMode(pUnit, nClassId, (int32_t)eD2PlayerAnimMode_ns::Cast, &nMirrors);
    if (nResolved != nMode || nMirrors < 0) {
        return false;
    }
    if (pnMirrors) {
        *pnMirrors = nMirrors;
    }
    return true;
}

D2UnitStrc* GetMirrorWeapon(D2UnitStrc* pUnit, int32_t nComponent) {
    if (!pUnit || UnitGetType(pUnit) != UNIT_PLAYER || nComponent < 12 || nComponent > 15 || !pUnit->pInventory) {
        return nullptr;
    }
    if (D2Common::Units::GetAnimOrSeqMode(pUnit) != (int32_t)eD2PlayerAnimMode_ns::Cast) {
        return nullptr;
    }
    int32_t nMirrors = -1;
    if (ResolveMirrorMode(pUnit, UnitGetClass(pUnit), (int32_t)eD2PlayerAnimMode_ns::Cast, &nMirrors) == (int32_t)eD2PlayerAnimMode_ns::Cast) {
        return nullptr;
    }
    if (nComponent - 12 >= nMirrors) {
        return nullptr;
    }
    for (int32_t nSlot = 5; nSlot <= 6; ++nSlot) {
        D2UnitStrc* pWeapon = D2Common::INVENTORY::Inventory::FindWornItemByType(pUnit->pInventory, (uint32_t)nSlot);
        if (pWeapon && D2Common::ITEMS::Items::CheckIfItemIsNotBrokenAndNotDisabled(pWeapon) &&
            D2Common::ITEMS::Items::ITEMSIsA(pWeapon, ITEMTYPE_Weapon)) {
            return pWeapon;
        }
    }
    return nullptr;
}

uint8_t* ApplyHexWeaponOutline(D2UnitStrc* pUnit, int32_t nBodyLoc, uint8_t* pBase) {
    if (!pUnit || UnitGetType(pUnit) != UNIT_PLAYER || UnitGetClass(pUnit) != kWarlockClassId) {
        return pBase;
    }
    if (!D2Common::DATATBLS::WarlockTbls::Present()) {
        return pBase;
    }
    if (nBodyLoc != 5 && nBodyLoc != 6 && !GetMirrorWeapon(pUnit, nBodyLoc)) {
        return pBase;
    }
    if (nBodyLoc == 6) {
        D2UnitStrc* pLeft = pUnit->pInventory ? D2Common::INVENTORY::Inventory::FindWornItemByType(pUnit->pInventory, 6) : nullptr;
        if (!pLeft || !D2Common::ITEMS::Items::ITEMSIsA(pLeft, ITEMTYPE_Weapon)) {
            return pBase;
        }
    }
    const uint8_t nHexKind = GetActiveHexKind(pUnit);
    if (nHexKind == kHexNone) {
        return pBase;
    }
    WarlockGfxState& tState = State();
    const HexPaletteKey tKey = { (uintptr_t)pBase, nHexKind };
    const auto it = tState.mapHexPalettes.find(tKey);
    if (it != tState.mapHexPalettes.end()) {
        return it->second;
    }
    tState.aHexPalettes.emplace_back();
    std::array<uint8_t, 256>& aTable = tState.aHexPalettes.back();
    for (int i = 0; i < 256; ++i) {
        aTable[i] = pBase ? pBase[i] : (uint8_t)i;
    }
    const uint8_t* pTo = kHexOutlineTo[nHexKind - 1];
    for (int i = 0; i < 3; ++i) {
        aTable[kHexOutlineFrom[i]] = pTo[i];
    }
    uint8_t* pFixedAddr = aTable.data();
    tState.mapHexPalettes.emplace(tKey, pFixedAddr);
    return pFixedAddr;
}

int32_t SelectNearestRadiusVariant(int32_t nRequestedRadius, const int32_t* pAvailableRadii, const int32_t* pAvailableRows, int32_t nCount, int32_t nBaseRow) {
    if (nRequestedRadius <= 0 || !pAvailableRadii || !pAvailableRows || nCount <= 0) {
        return nBaseRow;
    }
    int32_t nBestRow = nBaseRow;
    int32_t nBestTier = -1;
    int64_t nBestDiff = INT64_MAX;
    // Break exact distance ties toward the larger tier so AoE visuals never under-report coverage.
    for (int32_t i = 0; i < nCount; ++i) {
        const int32_t nTier = pAvailableRadii[i];
        if (nTier <= 0) {
            continue;
        }
        const int64_t nDiff = std::llabs((int64_t)nTier - (int64_t)nRequestedRadius);
        if (nDiff < nBestDiff || (nDiff == nBestDiff && nTier > nBestTier)) {
            nBestDiff = nDiff;
            nBestTier = nTier;
            nBestRow = pAvailableRows[i];
        }
    }
    return nBestRow;
}

const char* FormatCleaveOverlayStem(uint8_t nHexKind, uint32_t nWeaponClassCode, bool bBack, int32_t* pnSlot) {
    const int32_t nHexIdx = (nHexKind >= kHexBane && nHexKind <= kHexPurge) ? (int32_t)nHexKind : 0;
    const int32_t nWClassIdx = CleaveWeaponClassIndex(nWeaponClassCode);
    const int32_t nSlot = (nHexIdx * 6 + nWClassIdx) * 2 + (bBack ? 1 : 0);
    if (pnSlot) {
        *pnSlot = nSlot;
    }
    return kCleaveStems[nSlot];
}

void TriggerCleaveOverlay(D2UnitStrc* pUnit) {
    if (!pUnit || UnitGetType(pUnit) != UNIT_PLAYER || UnitGetClass(pUnit) != kWarlockClassId) {
        return;
    }
    if (!D2Common::DATATBLS::WarlockTbls::Present()) {
        return;
    }
    const int32_t nOverlayCount = D2Common::DATATBLS::MonsterTbls::sgtDataTable.nTxtOverlaySize;
    if (nOverlayCount <= 0) {
        return;
    }
    WarlockGfxState& tState = State();
    EnsureNameTable(tState.tOverlayNames, D2Common::DATATBLS::MonsterTbls::sgtDataTable.pTxtOverlayLink, "overlay", nOverlayCount);
    const int32_t nCastRow = FindNamedRow(tState.tOverlayNames, "warlock_cleave_cast", nOverlayCount);
    if (nCastRow >= 0 && !D2Client::Engine::Gfx::HasOverlayOfType(pUnit, nCastRow)) {
        D2Client::Engine::Gfx::AddOverlayToUnit(pUnit, (eOverlayId)nCastRow, 2, 0, 0, 0, 0, 0);
    }
    const int32_t nCleaveRow = FindNamedRow(tState.tOverlayNames, "cleave", nOverlayCount);
    if (nCleaveRow >= 0) {
        D2Client::Engine::Gfx::AddOverlayToUnit(pUnit, (eOverlayId)nCleaveRow, 2, 0, 0, 0, 0, 0);
    }
}

void DrawCleaveOverlay(D2UnitStrc* pUnit, uint32_t nLightColor, bool bBackPass, int32_t nDrawX, int32_t nDrawY) {
    if (!pUnit || UnitGetType(pUnit) != UNIT_PLAYER || UnitGetClass(pUnit) != kWarlockClassId) {
        return;
    }
    if (!D2Common::DATATBLS::WarlockTbls::Present()) {
        return;
    }
    if (pUnit->eAnimMode.ePlayerMode != eD2PlayerAnimMode_ns::Sequence) {
        return;
    }
    D2SkillStrc* pSkill = D2Common::Units::GetCurrentSkill(pUnit);
    const int32_t nSkillId = pSkill ? (int32_t)D2Common::Skills::GetSkillId(pSkill, (char*)__FILE__, __LINE__) : -1;
    D2SkillsTxt* pSkillsTxt = nSkillId >= 0 ? D2Common::Skills::GetLine(nSkillId) : nullptr;
    if (!pSkillsTxt || (pSkillsTxt->cltstfunc != 59 && pSkillsTxt->cltdofunc != 103)) {
        return;
    }
    if (HasActiveCleaveTableOverlay(pUnit)) {
        return;
    }
    const int32_t nSeqFrame = (int32_t)(pUnit->nSeqFrame >> 8);
    if (nSeqFrame < 0) {
        return;
    }
    const uint8_t nHexKind = GetActiveHexKind(pUnit);
    uint32_t nWClassIdx = 0;
    const uint32_t nWClassCode = D2Common::COMPOSIT::Composit::GetWeaponClassWithTransform(
        pUnit, pUnit->pInventory, &nWClassIdx, (int32_t)eD2PlayerAnimMode_ns::Cast, 0);
    const struct {
        uint8_t nHex;
        uint32_t nWClass;
    } aFallbacks[4] = {
        { nHexKind, nWClassCode },
        { nHexKind, 0u },
        { kHexNone, nWClassCode },
        { kHexNone, 0u },
    };
    int32_t nSlot = -1;
    const char* szStem = nullptr;
    for (const auto& tCand : aFallbacks) {
        int32_t nTrySlot = -1;
        const char* szTry = FormatCleaveOverlayStem(tCand.nHex, tCand.nWClass, bBackPass, &nTrySlot);
        if (CleaveOverlayExists(nTrySlot, szTry)) {
            nSlot = nTrySlot;
            szStem = szTry;
            break;
        }
    }
    if (!szStem || nSlot < 0) {
        return;
    }
    const int32_t nDirection = (int32_t)D2Common::Units::GetDirection(pUnit);
    D2GfxDataStrc tGfx = {};
    tGfx.eUnitType = UNIT_COUNT;
    tGfx.dwFlags = 2;
    tGfx.nUnitToken = kCleaveSpriteUnitToken;
    tGfx.nOverlayId = kCleaveOverlayIdBase + nSlot;
    tGfx.szFilename = const_cast<char*>(szStem);
    tGfx.nDirection = nDirection;
    tGfx.nFrameNumber = 0;
    if (!D2CMP::SRC::SpriteCache::GetOrLoadSprite(&tGfx, 0, 1)) {
        return;
    }
    if (nSeqFrame >= (int32_t)tGfx.nFrameCount) {
        return;
    }
    if (nSeqFrame > 0) {
        memset(&tGfx, 0, sizeof(tGfx));
        tGfx.eUnitType = UNIT_COUNT;
        tGfx.dwFlags = 2;
        tGfx.nUnitToken = kCleaveSpriteUnitToken;
        tGfx.nOverlayId = kCleaveOverlayIdBase + nSlot;
        tGfx.szFilename = const_cast<char*>(szStem);
        tGfx.nDirection = nDirection;
        tGfx.nFrameNumber = nSeqFrame;
        if (!D2CMP::SRC::SpriteCache::GetOrLoadSprite(&tGfx, 0, 1)) {
            return;
        }
    }
    D2gfx::D2GFX::DrawImage(&tGfx, nDrawX, nDrawY, nLightColor, DRAW_LIGHTTRANSPARENT, nullptr);
}

int32_t ResolveOverlayVariant(D2UnitStrc* pUnit, int32_t nOverlay) {
    const auto* pOverlayX = D2Common::DATATBLS::WarlockTbls::Overlay(nOverlay);
    if (!pOverlayX || pOverlayX->Variants == 0 || !pUnit) {
        return nOverlay;
    }
    const int32_t nOverlayCount = D2Common::DATATBLS::MonsterTbls::sgtDataTable.nTxtOverlaySize;
    if (nOverlay < 0 || nOverlay >= nOverlayCount) {
        return nOverlay;
    }
    const uint8_t nHexKind = (pOverlayX->Variants & kVariantHex) ? GetActiveHexKind(pUnit) : kHexNone;
    uint32_t nWClassCode = 0;
    char szClass[5] = {};
    if (pOverlayX->Variants & kVariantWeapon) {
        if (UnitGetType(pUnit) == UNIT_PLAYER && pUnit->pInventory) {
            uint32_t nWClassIdx = 0;
            const uint32_t nResolvedCode = D2Common::COMPOSIT::Composit::GetWeaponClassWithTransform(
                pUnit, pUnit->pInventory, &nWClassIdx, (int32_t)eD2PlayerAnimMode_ns::Cast, 0);
            if (nResolvedCode && nResolvedCode != 0x20687468u) {
                nWClassCode = nResolvedCode;
            }
        }
        if (!nWClassCode) {
            D2UnitStrc* pWeapon = D2Common::Units::GetWeaponBySkill(pUnit, 1);
            D2ItemsTxt* pItemTxt = pWeapon ? D2Common::DATATBLS::ItemTbls::ItemsGetLine(UnitGetClass(pWeapon)) : nullptr;
            if (pItemTxt && pItemTxt->dwWClass) {
                nWClassCode = (uint32_t)pItemTxt->dwWClass;
            }
        }
        if (nWClassCode) {
            for (int i = 0; i < 4; ++i) {
                const char c = (char)((nWClassCode >> (8 * i)) & 0xFF);
                if (c == ' ' || !c) {
                    break;
                }
                szClass[i] = c;
            }
        }
    }
    if (nHexKind == kHexNone && !szClass[0]) {
        return nOverlay;
    }
    WarlockGfxState& tState = State();
    const VariantKey tKey = { nOverlay, nHexKind, nWClassCode };
    const auto it = tState.mapOverlayVariants.find(tKey);
    if (it != tState.mapOverlayVariants.end()) {
        return it->second;
    }
    EnsureNameTable(tState.tOverlayNames, D2Common::DATATBLS::MonsterTbls::sgtDataTable.pTxtOverlayLink, "overlay", nOverlayCount);
    int32_t nResolved = nOverlay;
    const std::string& sBase = (size_t)nOverlay < tState.tOverlayNames.aRowToKey.size()
        ? tState.tOverlayNames.aRowToKey[(size_t)nOverlay] : std::string();
    if (!sBase.empty()) {
        const char* szHex = HexKindSuffix(nHexKind);
        const char* szWeapon = szClass[0] ? szClass : nullptr;
        const char* aParts[3][2] = { { szHex, szWeapon }, { szHex, nullptr }, { szWeapon, nullptr } };
        char szTry[96];
        for (int i = 0; i < 3; ++i) {
            if (!aParts[i][0] || (i == 0 && !aParts[i][1])) {
                continue;
            }
            if (aParts[i][1]) {
                snprintf(szTry, sizeof(szTry), "%s_%s_%s", sBase.c_str(), aParts[i][0], aParts[i][1]);
            } else {
                snprintf(szTry, sizeof(szTry), "%s_%s", sBase.c_str(), aParts[i][0]);
            }
            const int32_t nVariant = FindNamedRow(tState.tOverlayNames, szTry, nOverlayCount);
            if (nVariant >= 0) {
                nResolved = nVariant;
                break;
            }
        }
    }
    tState.mapOverlayVariants.emplace(tKey, nResolved);
    return nResolved;
}

void OnOverlayAdded(D2UnitStrc* pUnit, int32_t nOverlay, int32_t nOverlayType, int32_t nColorScale, uint32_t nValue0, int32_t nValue1, int32_t nValue2, int32_t nRandomMod) {
    if (nOverlayType != 2 || !pUnit) {
        return;
    }
    WarlockGfxState& tState = State();
    if (tState.bInOverlayPair) {
        return;
    }
    const auto* pOverlayX = D2Common::DATATBLS::WarlockTbls::Overlay(nOverlay);
    if (!pOverlayX || pOverlayX->Pair < 0 || pOverlayX->Pair == nOverlay) {
        return;
    }
    if (D2Client::Engine::Gfx::HasOverlayOfType(pUnit, pOverlayX->Pair)) {
        return;
    }
    tState.bInOverlayPair = true;
    D2Client::Engine::Gfx::AddOverlayToUnit(pUnit, (eOverlayId)pOverlayX->Pair, nOverlayType, nColorScale, nValue0, nValue1, nValue2, nRandomMod);
    tState.bInOverlayPair = false;
}

int32_t ResolveMissileVariant(D2UnitStrc* pMissile, int32_t nClassId) {
    const auto* pMissileX = D2Common::DATATBLS::WarlockTbls::Missile(nClassId);
    if (!pMissileX || pMissileX->Variants == 0 || !pMissile) {
        return nClassId;
    }
    const int32_t nMissileCount = D2Common::DATATBLS::MonsterTbls::sgtDataTable.nTxtMissilesSize;
    if (nClassId < 0 || nClassId >= nMissileCount) {
        return nClassId;
    }
    WarlockGfxState& tState = State();
    if ((pMissileX->Variants & kVariantRadius) && pMissile->pUnitData.pUnitDataMissile) {
        const int16_t nRadius = (int16_t)((uint32_t)pMissile->pUnitData.pUnitDataMissile->dwStreamMissileAndRange >> 16);
        if (nRadius > 0) {
            const VariantKey tRadKey = { nClassId, 0xFF, (uint32_t)nRadius };
            const auto itRad = tState.mapMissileVariants.find(tRadKey);
            if (itRad != tState.mapMissileVariants.end()) {
                if (itRad->second != nClassId) {
                    return itRad->second;
                }
            } else {
                EnsureNameTable(tState.tMissileNames, D2Common::DATATBLS::MonsterTbls::sgtDataTable.pTxtMissilesLink, "missiles", nMissileCount);
                const RadiusTierList& tTiers = GetMissileRadiusTiers(tState, nClassId, nMissileCount);
                const int32_t nResolved = SelectNearestRadiusVariant(
                    (int32_t)nRadius, tTiers.aRadii.data(), tTiers.aRows.data(), (int32_t)tTiers.aRadii.size(), nClassId);
                tState.mapMissileVariants.emplace(tRadKey, nResolved);
                if (nResolved != nClassId) {
                    return nResolved;
                }
            }
        }
    }
    D2UnitStrc* pOwner = D2Client::UNIT::CUnit::MissileGetOwnerUnit(pMissile);
    if (!pOwner || pOwner == pMissile) {
        return nClassId;
    }
    const uint8_t nHexKind = (pMissileX->Variants & kVariantHex) ? GetActiveHexKind(pOwner) : kHexNone;
    uint32_t nKindKey = 0;
    const char* szKind = (pMissileX->Variants & kVariantWeapon) ? WeaponKindFromItem(pOwner, &nKindKey) : nullptr;
    if (nHexKind == kHexNone && !szKind) {
        return nClassId;
    }
    const VariantKey tKey = { nClassId, nHexKind, nKindKey };
    const auto it = tState.mapMissileVariants.find(tKey);
    if (it != tState.mapMissileVariants.end()) {
        return it->second;
    }
    EnsureNameTable(tState.tMissileNames, D2Common::DATATBLS::MonsterTbls::sgtDataTable.pTxtMissilesLink, "missiles", nMissileCount);
    int32_t nResolved = nClassId;
    const std::string& sBase = (size_t)nClassId < tState.tMissileNames.aRowToKey.size()
        ? tState.tMissileNames.aRowToKey[(size_t)nClassId] : std::string();
    if (!sBase.empty()) {
        const char* szHex = HexKindSuffix(nHexKind);
        const char* aParts[3][2] = { { szHex, szKind }, { szHex, nullptr }, { szKind, nullptr } };
        char szTry[96];
        for (int i = 0; i < 3; ++i) {
            if (!aParts[i][0] || (i == 0 && !aParts[i][1])) {
                continue;
            }
            if (aParts[i][1]) {
                snprintf(szTry, sizeof(szTry), "%s_%s_%s", sBase.c_str(), aParts[i][0], aParts[i][1]);
            } else {
                snprintf(szTry, sizeof(szTry), "%s_%s", sBase.c_str(), aParts[i][0]);
            }
            const int32_t nVariant = FindNamedRow(tState.tMissileNames, szTry, nMissileCount);
            if (nVariant >= 0) {
                nResolved = nVariant;
                break;
            }
        }
    }
    tState.mapMissileVariants.emplace(tKey, nResolved);
    return nResolved;
}

namespace {

const char* InternTileCelName(const char* szStem, int32_t nTileIndex) {
    char szBuf[96];
    snprintf(szBuf, sizeof(szBuf), "%s_t%d", szStem, (int)nTileIndex);
    WarlockGfxState& tState = State();
    const std::string sKey(szBuf);
    const auto it = tState.mapTileCelNames.find(sKey);
    if (it != tState.mapTileCelNames.end()) {
        return it->second;
    }
    tState.aTileCelNames.push_back(sKey);
    const char* szInterned = tState.aTileCelNames.back().c_str();
    tState.mapTileCelNames.emplace(sKey, szInterned);
    return szInterned;
}

uint8_t ResolveMissileTileCount(int32_t nBaseClassId, int32_t nVariantClassId) {
    const auto* pVariantX = D2Common::DATATBLS::WarlockTbls::Missile(nVariantClassId);
    if (pVariantX && pVariantX->Tiles > 1) {
        return pVariantX->Tiles;
    }
    const auto* pBaseX = D2Common::DATATBLS::WarlockTbls::Missile(nBaseClassId);
    return (pBaseX && pBaseX->Tiles > 1) ? pBaseX->Tiles : 0;
}

void DrawMissileTileCel(int32_t nVariantId, int32_t nTileIndex, const char* szTileCel, uint32_t nDirection, int32_t nFrame, int32_t nX, int32_t nY, uint32_t dwColor, DRAWMODE eDrawMode, D2GamePalShiftGreenBloodStrc* pPalette) {
    D2GfxDataStrc tGfx = {};
    tGfx.eUnitType = UNIT_MISSILE;
    tGfx.nClassId = nVariantId;
    tGfx.nCompositToken = nTileIndex;
    tGfx.szFilename = const_cast<char*>(szTileCel);
    tGfx.nDirection = (int32_t)nDirection;
    tGfx.nFrameNumber = 0;
    if (!D2CMP::SRC::SpriteCache::GetOrLoadSprite(&tGfx, 0, 1)) {
        return;
    }
    const int32_t nFrameCount = tGfx.nFrameCount > 0 ? tGfx.nFrameCount : 1;
    const int32_t nWrappedFrame = ((nFrame % nFrameCount) + nFrameCount) % nFrameCount;
    if (nWrappedFrame != 0) {
        memset(&tGfx, 0, sizeof(tGfx));
        tGfx.eUnitType = UNIT_MISSILE;
        tGfx.nClassId = nVariantId;
        tGfx.nCompositToken = nTileIndex;
        tGfx.szFilename = const_cast<char*>(szTileCel);
        tGfx.nDirection = (int32_t)nDirection;
        tGfx.nFrameNumber = nWrappedFrame;
        if (!D2CMP::SRC::SpriteCache::GetOrLoadSprite(&tGfx, 0, 1)) {
            return;
        }
    }
    D2gfx::D2GFX::DrawImage(&tGfx, nX, nY, dwColor, eDrawMode, pPalette);
}

}  // namespace

const char* ResolveMissileCelFile(D2UnitStrc* pMissile, int32_t nClassId, int32_t* pnResolvedClassId) {
    const int32_t nVariant = ResolveMissileVariant(pMissile, nClassId);
    if (pnResolvedClassId) {
        *pnResolvedClassId = nVariant;
    }
    if (nVariant < 0 || nVariant >= D2Common::DATATBLS::MonsterTbls::sgtDataTable.nTxtMissilesSize) {
        return nullptr;
    }
    D2MissilesTxt* pTxt = D2Common::DATATBLS::MissileTbls::GetMissleById(nVariant);
    if (!pTxt || !pTxt->CelFile[0]) {
        return nullptr;
    }
    if (ResolveMissileTileCount(nClassId, nVariant) > 1 && strcasecmp(pTxt->CelFile, "null") != 0) {
        return InternTileCelName(pTxt->CelFile, 0);
    }
    return pTxt->CelFile;
}

void InitMissileRadius(D2UnitStrc* pMissile) {
    if (!pMissile || UnitGetType(pMissile) != UNIT_MISSILE) {
        return;
    }
    const int32_t nClassId = UnitGetClass(pMissile);
    const auto* pMissileX = D2Common::DATATBLS::WarlockTbls::Missile(nClassId);
    if (!pMissileX || pMissileX->RadiusCalc < 0) {
        return;
    }
    D2UnitStrc* pOwner = D2Client::UNIT::CUnit::MissileGetOwnerUnit(pMissile);
    const int32_t nLevel = D2Common::Units::Missile::GetLevel(pMissile);
    const int32_t nRadius = D2Common::Units::Missile::EvalMissileCalc(pMissile, pOwner, (uint32_t)pMissileX->RadiusCalc, nClassId, nLevel);
    if (nRadius > 0 && nRadius <= INT16_MAX) {
        D2Common::Units::Missile::SetStreamRange(pMissile, (int16_t)nRadius);
    }
}

void OnMissileExpired(D2UnitStrc* pMissile) {
    if (!pMissile || UnitGetType(pMissile) != UNIT_MISSILE) {
        return;
    }
    const int32_t nClassId = UnitGetClass(pMissile);
    const auto* pMissileX = D2Common::DATATBLS::WarlockTbls::Missile(nClassId);
    if (!pMissileX) {
        return;
    }
    if (pMissileX->DiedSound > 0) {
        D2Client::Sound::SoundPlaySound((eD2Sounds)pMissileX->DiedSound, pMissile, 0, 0, 0);
    }
    if (pMissileX->Burn < 0 || pMissileX->Burn == nClassId || pMissileX->Burn >= D2Common::DATATBLS::MonsterTbls::sgtDataTable.nTxtMissilesSize) {
        return;
    }
    D2MissilesTxt* pBurnTxt = D2Common::DATATBLS::MissileTbls::GetMissleById(pMissileX->Burn);
    const auto* pBurnX = D2Common::DATATBLS::WarlockTbls::Missile(pMissileX->Burn);
    if (!pBurnTxt || !pBurnTxt->CelFile[0] || (strcasecmp(pBurnTxt->CelFile, "null") == 0 && !(pBurnX && pBurnX->Variants))) {
        return;
    }
    D2SkillArgStrc sArg = {};
    sArg.nFlags = 1;
    sArg.nMissileTxtNo = (eMissilesId)pMissileX->Burn;
    sArg.pOwner = D2Client::UNIT::CUnit::MissileGetOwnerUnit(pMissile);
    sArg.nX = D2Common::Units::GetXPosFromDynamicPathUnit(pMissile);
    sArg.nY = D2Common::Units::GetYPosFromDynamicPathUnit(pMissile);
    sArg.eSkillNo = (eD2Skills)D2Common::Units::Missile::GetSkillId(pMissile);
    sArg.nSkillLevel = D2Common::Units::Missile::GetLevel(pMissile);
    D2UnitStrc* pBurn = D2Client::UNIT::Missile::CreateMissile(&sArg);
    if (!pBurn) {
        return;
    }
    const int32_t nRadius = D2Common::Units::Missile::GetStreamRange(pMissile);
    if (nRadius > 0 && nRadius <= INT16_MAX) {
        D2Common::Units::Missile::SetStreamRange(pBurn, (int16_t)nRadius);
    }
    D2Client::Engine::Particle::SetPosVectorShifted(
        pBurn,
        D2Client::Engine::Particle::GetPosXShifted(pMissile),
        D2Client::Engine::Particle::GetPosYShifted(pMissile),
        D2Client::Engine::Particle::GetPosZShifted(pMissile));
}

void DrawMissileLayers(D2UnitStrc* pMissile, uint32_t nDirection, int32_t nFrame, int32_t nDrawX, int32_t nDrawY, uint32_t dwColor, uint32_t bPerspective, uint32_t eDrawMode, void* pPalette) {
    if (!pMissile || UnitGetType(pMissile) != UNIT_MISSILE) {
        return;
    }
    const int32_t nClassId = UnitGetClass(pMissile);
    const auto* pMissileX = D2Common::DATATBLS::WarlockTbls::Missile(nClassId);
    if (!pMissileX) {
        return;
    }
    if (pMissileX->Under >= 0) {
        DrawMissileCel(pMissileX->Under, nDirection, nFrame, nDrawX, nDrawY, dwColor);
    }
    const int32_t nVariant = ResolveMissileVariant(pMissile, nClassId);
    const uint8_t nTiles = ResolveMissileTileCount(nClassId, nVariant);
    if (nTiles > 1 && nVariant >= 0 && nVariant < D2Common::DATATBLS::MonsterTbls::sgtDataTable.nTxtMissilesSize) {
        D2MissilesTxt* pTxt = D2Common::DATATBLS::MissileTbls::GetMissleById(nVariant);
        if (pTxt && pTxt->CelFile[0] && strcasecmp(pTxt->CelFile, "null") != 0) {
            for (int32_t nTile = 1; nTile < (int32_t)nTiles; ++nTile) {
                DrawMissileTileCel(nVariant, nTile, InternTileCelName(pTxt->CelFile, nTile), nDirection, nFrame, nDrawX, nDrawY, dwColor, (DRAWMODE)eDrawMode, (D2GamePalShiftGreenBloodStrc*)pPalette);
            }
        }
    }
    if (pMissileX->Beam < 0 || pMissileX->BeamStep <= 0 || bPerspective) {
        return;
    }
    D2UnitStrc* pOwner = D2Client::UNIT::CUnit::MissileGetOwnerUnit(pMissile);
    if (!pOwner || pOwner == pMissile) {
        return;
    }
    const int32_t nDX = D2Common::Units::GetScreenX(pOwner) - D2Common::Units::GetScreenX(pMissile);
    const int32_t nDY = D2Common::Units::GetScreenY(pOwner) - D2Common::Units::GetScreenY(pMissile);
    const uint64_t nAX = nDX < 0 ? (uint64_t)(-(int64_t)nDX) : (uint64_t)nDX;
    const uint64_t nAY = nDY < 0 ? (uint64_t)(-(int64_t)nDY) : (uint64_t)nDY;
    const uint32_t nDist = IntegerSqrt64(nAX * nAX + 4 * nAY * nAY);
    const int32_t nStep = pMissileX->BeamStep;
    if ((int32_t)nDist < nStep) {
        return;
    }
    const int32_t nPrecX = (D2Common::Units::GetPrecisionX(pMissile) >> 12) - (D2Common::Units::GetPrecisionX(pOwner) >> 12);
    const int32_t nPrecY = (D2Common::Units::GetPrecisionY(pMissile) >> 12) - (D2Common::Units::GetPrecisionY(pOwner) >> 12);
    if (nPrecX < -4000 || nPrecX > 4000 || nPrecY < -4000 || nPrecY > 4000) {
        return;
    }
    const uint32_t nBeamDir = D2Common::PATH::Path::DrlgPathGetDirectionFromCoords(5000, 5000, 5000 + nPrecX, 5000 + nPrecY);
    int32_t nCount = (int32_t)nDist / nStep;
    if (nCount > kMaxBeamPieces) {
        nCount = kMaxBeamPieces;
    }
    for (int32_t i = 0; i < nCount; ++i) {
        const int64_t nAt = (int64_t)nStep * (2 * i + 1) / 2;
        const int32_t nX = nDrawX + (int32_t)((int64_t)nDX * nAt / (int64_t)nDist);
        const int32_t nY = nDrawY + (int32_t)((int64_t)nDY * nAt / (int64_t)nDist);
        DrawMissileCel(pMissileX->Beam, nBeamDir, nFrame, nX, nY, dwColor);
    }
}

bool IsFloorMissile(D2UnitStrc* pUnit) {
    if (!pUnit || UnitGetType(pUnit) != UNIT_MISSILE) {
        return false;
    }
    const auto* pMissileX = D2Common::DATATBLS::WarlockTbls::Missile(UnitGetClass(pUnit));
    return pMissileX != nullptr && pMissileX->Floor != 0;
}

void PlayMissileDiedSound(D2UnitStrc* pMissile) {
    if (!pMissile || UnitGetType(pMissile) != UNIT_MISSILE) {
        return;
    }
    const auto* pMissileX = D2Common::DATATBLS::WarlockTbls::Missile(UnitGetClass(pMissile));
    if (pMissileX && pMissileX->DiedSound > 0) {
        D2Client::Sound::SoundPlaySound((eD2Sounds)pMissileX->DiedSound, pMissile, 0, 0, 0);
    }
}

}  // namespace D2Client::ENGINE::WarlockGfx

#endif  // D2_HOST_CHECKS
