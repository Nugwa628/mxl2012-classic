// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Client/Game/RealmTables.h"

#if D2_HOST_CHECKS

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "Source/D2Client/Sound/SoundHdr.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/DataTbls/DataTbls.h"
#include "Source/D2Common/DataTbls/ItemTbls.h"
#include "Source/D2Common/DataTbls/MonsterTbls.h"
#include "Source/D2Common/DataTbls/ObjectTbls.h"
#include "Source/D2Net/Src/ClassicSp.h"
#include "Source/D2Net/Src/RealmGame.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/D2Win/D2Win.globals.h"
#include "Source/Fog/Source/SFile.h"
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"
#include "xplay/include/d2_xplay_client.h"

namespace D2Client::GAME::RealmTables {

namespace {

namespace DataTbls = D2Common::DATATBLS::DataTbls;
namespace ItemTbls = D2Common::DATATBLS::ItemTbls;
namespace MonsterTbls = D2Common::DATATBLS::MonsterTbls;
namespace ObjectTbls = D2Common::DATATBLS::ObjectTbls;

constexpr int kMaxItemTypes = 256;
constexpr DWORD kMaxSoundTxtBytes = 32u * 1024u * 1024u;

struct SoundCacheKey {
    D2FogArchiveStrc* pData = nullptr;
    D2FogArchiveStrc* pExp = nullptr;
    D2FogArchiveStrc* pPatch = nullptr;
    std::string sMpqDir;
    std::string sModMpqDir;
    bool operator==(const SoundCacheKey& o) const {
        return pData == o.pData && pExp == o.pExp && pPatch == o.pPatch && sMpqDir == o.sMpqDir &&
               sModMpqDir == o.sModMpqDir;
    }
};

std::mutex s_tSoundCacheLock;
bool s_bSoundCacheValid = false;
SoundCacheKey s_tSoundCacheKey;
int32_t s_nCachedSounds = 0;

void PutU16(uint8_t* p, uint16_t n) {
    p[0] = (uint8_t)(n & 0xffu);
    p[1] = (uint8_t)((n >> 8) & 0xffu);
}

void PutU32(uint8_t* p, uint32_t n) {
    p[0] = (uint8_t)(n & 0xffu);
    p[1] = (uint8_t)((n >> 8) & 0xffu);
    p[2] = (uint8_t)((n >> 16) & 0xffu);
    p[3] = (uint8_t)((n >> 24) & 0xffu);
}

void PutI32(uint8_t* p, int32_t n) { PutU32(p, (uint32_t)n); }

// Read bool-typed .bin fields as raw bytes so non-0/1 table bytes stay UBSan-clean.
uint8_t RawByte(const void* p) {
    uint8_t n = 0;
    memcpy(&n, p, 1);
    return n;
}

bool ValidCount(int nCount) { return nCount > 0 && nCount <= (int)XP_MAX_TABLE_ROWS; }

bool Fail(uint32_t nKind, const char* szError) {
    fprintf(stderr, "Realm: tables: kind %u: %s\n", nKind, szError);
    return false;
}

bool Push(uint32_t nKind, uint32_t nRowSize, uint32_t nRowCount, const uint8_t* pRows) {
    const int32_t nRc = xp_set_tables(nKind, nRowSize, nRowCount, pRows);
    if (nRc != XP_OK) {
        fprintf(stderr, "Realm: tables: kind %u: xp_set_tables failed (%d)\n", nKind, nRc);
        return false;
    }
    return true;
}

// Reads via Fog::Source::SFile directly so missing, empty, or broken files never halt.
int32_t ReadSoundTxtCount() {
    D2MPQFileStrc* pFile = nullptr;
    if (!Fog::Source::SFile::SFileOpenFileThunk((char*)"DATA\\GLOBAL\\EXCEL\\sounds.txt", &pFile) || !pFile) {
        fprintf(stderr, "Realm: tables: sounds.txt: missing\n");
        return 0;
    }
    DWORD dwHigh = 0;
    const DWORD dwSize = Fog::Source::SFile::ErrorManagerFGetFileSize(pFile, &dwHigh);
    if (dwSize == 0 || dwSize == (DWORD)-1 || dwHigh != 0 || dwSize > kMaxSoundTxtBytes) {
        Fog::Source::SFile::ErrorManagerFCloseFile(pFile);
        fprintf(stderr, "Realm: tables: sounds.txt: empty or invalid size\n");
        return 0;
    }
    std::vector<uint8_t> aBuf(dwSize);
    uint32_t nRead = 0;
    const int nOk = Fog::Source::SFile::ErrorManagerFReadFile(pFile, aBuf.data(), dwSize, &nRead, nullptr, nullptr, 0);
    Fog::Source::SFile::ErrorManagerFCloseFile(pFile);
    if (!nOk || nRead != dwSize) {
        fprintf(stderr, "Realm: tables: sounds.txt: read failed\n");
        return 0;
    }
    const int32_t nRows = CountSoundTxtRows(aBuf.data(), aBuf.size());
    if (nRows <= 0) {
        fprintf(stderr, "Realm: tables: sounds.txt: broken or empty table\n");
        return 0;
    }
    return nRows;
}

bool SendStats(const D2DataTableTxtStrc* pData) {
    if (!pData || !pData->pTxtItemStatCost || !ValidCount(pData->nTxtItemStatCostSize)) {
        return Fail(XP_TABLE_STATS, "missing or invalid table");
    }
    const uint32_t nRows = (uint32_t)pData->nTxtItemStatCostSize;
    std::vector<uint8_t> aBuf((size_t)nRows * XP_ROW_STATS, 0);
    for (uint32_t i = 0; i < nRows; i++) {
        const D2ItemStatCostTxt& r = pData->pTxtItemStatCost[i];
        uint8_t* p = aBuf.data() + (size_t)i * XP_ROW_STATS;
        p[0] = r.sendBits;
        p[1] = r.sendParamBits;
        p[2] = (r.aItemStatFlags[0] & 2u) ? 1u : 0u;
        p[3] = r.encode;
        p[4] = r.saveBits[0];
        p[5] = (r.saveParamBits >= 0 && r.saveParamBits <= 32) ? (uint8_t)r.saveParamBits : 255u;
        p[6] = (uint8_t)r.valshift;
        p[7] = 0;
        PutI32(p + 8, r.saveAdd[0]);
    }
    return Push(XP_TABLE_STATS, XP_ROW_STATS, nRows, aBuf.data());
}

bool SendSkills(const D2DataTableTxtStrc* pData) {
    if (!pData || !pData->pTxtSkills || !ValidCount(pData->nTxtSkillsCount)) {
        return Fail(XP_TABLE_SKILLS, "missing or invalid table");
    }
    const uint32_t nRows = (uint32_t)pData->nTxtSkillsCount;
    std::vector<uint8_t> aBuf((size_t)nRows * XP_ROW_SKILLS, 0);
    for (uint32_t i = 0; i < nRows; i++) {
        const D2SkillsTxt& r = pData->pTxtSkills[i];
        uint8_t* p = aBuf.data() + (size_t)i * XP_ROW_SKILLS;
        p[0] = (uint8_t)r.anim;
        p[1] = (uint8_t)(((r.aFlagBytes[0] & 4u) ? 1u : 0u) | ((r.aFlagBytes[4] & 4u) ? 2u : 0u));
    }
    return Push(XP_TABLE_SKILLS, XP_ROW_SKILLS, nRows, aBuf.data());
}

bool SendMonsters(const D2DataTableTxtStrc* pData) {
    if (!pData || !pData->pTxtMonStats || !ValidCount(pData->nTxtMonStatsSize)) {
        return Fail(XP_TABLE_MONSTERS, "missing or invalid table");
    }
    const uint32_t nRows = (uint32_t)pData->nTxtMonStatsSize;
    std::vector<uint8_t> aBuf((size_t)nRows * XP_ROW_MONSTERS, 0);
    for (uint32_t i = 0; i < nRows; i++) {
        const short nEx = pData->pTxtMonStats[i].MonStatsEx;
        PutU16(aBuf.data() + (size_t)i * XP_ROW_MONSTERS, nEx < 0 ? 0xffffu : (uint16_t)nEx);
    }
    return Push(XP_TABLE_MONSTERS, XP_ROW_MONSTERS, nRows, aBuf.data());
}

bool SendLooks(const D2DataTableTxtStrc* pData) {
    if (!pData || !pData->pTxtMonStatsEx || !ValidCount(pData->nTxtMonStatsExSize)) {
        return Fail(XP_TABLE_LOOKS, "missing or invalid table");
    }
    const uint32_t nRows = (uint32_t)pData->nTxtMonStatsExSize;
    std::vector<uint8_t> aBuf((size_t)nRows * XP_ROW_LOOKS, 0);
    for (uint32_t i = 0; i < nRows; i++) {
        memcpy(aBuf.data() + (size_t)i * XP_ROW_LOOKS, pData->pTxtMonStatsEx[i].aComponents, XP_ROW_LOOKS);
    }
    return Push(XP_TABLE_LOOKS, XP_ROW_LOOKS, nRows, aBuf.data());
}

bool SendObjects() {
    if (!ObjectTbls::sgpTxtObjects || !ValidCount(ObjectTbls::nTxtObjectsSize)) {
        return Fail(XP_TABLE_OBJECTS, "missing or invalid table");
    }
    const uint32_t nRows = (uint32_t)ObjectTbls::nTxtObjectsSize;
    std::vector<uint8_t> aBuf(nRows, 0);
    for (uint32_t i = 0; i < nRows; i++) {
        const D2ObjectsTxt* pObj = ObjectTbls::ObjectsGetLine((int32_t)i);
        if (!pObj) {
            return Fail(XP_TABLE_OBJECTS, "null object row");
        }
        uint8_t nMask = 0;
        for (int m = 0; m < 8; m++) {
            if (RawByte(&pObj->Mode[m]) == 1u) {
                nMask |= (uint8_t)(1u << m);
            }
        }
        aBuf[i] = nMask;
    }
    return Push(XP_TABLE_OBJECTS, XP_ROW_OBJECTS, nRows, aBuf.data());
}

bool SendStates(const D2DataTableTxtStrc* pData) {
    if (!pData || !pData->pTxtStates || !ValidCount(pData->nTxtStatesSize)) {
        return Fail(XP_TABLE_STATES, "missing or invalid table");
    }
    const uint32_t nRows = (uint32_t)pData->nTxtStatesSize;
    std::vector<uint8_t> aBuf(nRows, 0);
    for (uint32_t i = 0; i < nRows; i++) {
        const D2StatesTxt& r = pData->pTxtStates[i];
        aBuf[i] = (r.setfunc <= 0 && r.remfunc <= 0 && (r.aFlagBytes[0] & 8u) == 0u) ? 1u : 0u;
    }
    return Push(XP_TABLE_STATES, XP_ROW_STATES, nRows, aBuf.data());
}

bool SendClasses(const D2DataTableTxtStrc* pData) {
    if (!pData || !pData->pTxtCharStats || !pData->pTxtExperience || !MonsterTbls::sgtDataTable.pTxtExperience ||
        !ValidCount(pData->nTxtCharStatsSize)) {
        return Fail(XP_TABLE_CLASSES, "missing or invalid table");
    }
    const uint32_t nRows = (uint32_t)pData->nTxtCharStatsSize;
    std::vector<uint8_t> aBuf(nRows, 0);
    for (uint32_t i = 0; i < nRows; i++) {
        const int32_t nMax = DataTbls::ExperienceGetMaxLevel((int32_t)i);
        aBuf[i] = nMax < 0 ? 0u : (nMax > 255 ? 255u : (uint8_t)nMax);
    }
    return Push(XP_TABLE_CLASSES, XP_ROW_CLASSES, nRows, aBuf.data());
}

bool SendItems(const D2DataTableTxtStrc* pData) {
    const D2ItemsTableStrc* pItems = ItemTbls::ItemsGetSize();
    if (!pData || !pItems || !pItems->pItems || !ValidCount(pItems->nSize)) {
        return Fail(XP_TABLE_ITEMS, "missing or invalid item table");
    }
    if (!pData->pTxtItemTypes || !pData->pTxtItemTypesUnknown || pData->nTxtItemTypesSize <= 0) {
        return Fail(XP_TABLE_ITEMS, "missing or invalid item types");
    }
    if (pData->nTxtItemTypesSize > kMaxItemTypes) {
        return Fail(XP_TABLE_ITEMS, "more than 256 item types");
    }
    const int nTypes = pData->nTxtItemTypesSize;
    const int nRowDwords = pData->nItemTypesEquivRowDwords;
    if (nRowDwords < (nTypes + 31) / 32 || nRowDwords > (int)XP_MAX_TABLE_ROWS) {
        return Fail(XP_TABLE_ITEMS, "invalid item type equivalence stride");
    }

    const uint32_t* pEquiv = static_cast<const uint32_t*>(pData->pTxtItemTypesUnknown);
    auto HasEquiv = [&](int nType, int nTarget) -> bool {
        if (nType < 0 || nType >= nTypes) {
            return false;
        }
        return (pEquiv[(size_t)nType * (size_t)nRowDwords + (size_t)(nTarget >> 5)] & (1u << (nTarget & 31))) != 0;
    };

    const uint32_t nRows = (uint32_t)pItems->nSize;
    std::vector<uint8_t> aBuf((size_t)nRows * XP_ROW_ITEMS, 0);
    for (uint32_t i = 0; i < nRows; i++) {
        const D2ItemsTxt* pItem = ItemTbls::ItemsGetLine(i);
        if (!pItem) {
            return Fail(XP_TABLE_ITEMS, "null item row");
        }
        uint8_t* p = aBuf.data() + (size_t)i * XP_ROW_ITEMS;
        memcpy(p, &pItem->dwCode, 4);

        uint8_t* pTypes = p + 8;
        const int nType1 = (int)pItem->wType;
        const int nType2 = (int)pItem->wType2;
        for (int t = 0; t < nTypes; t++) {
            if (HasEquiv(nType1, t) || (nType2 > 0 && HasEquiv(nType2, t))) {
                pTypes[t / 8] |= (uint8_t)(1u << (t % 8));
            }
        }
        auto IsType = [&](int t) -> bool { return t < nTypes && ((pTypes[t / 8] >> (t % 8)) & 1u) != 0; };

        uint16_t nFlags = 0;
        if (IsType(50)) nFlags |= 1u << 0;
        if (IsType(45)) nFlags |= 1u << 1;
        if (IsType(4)) nFlags |= 1u << 2;
        if (RawByte(&pItem->bStackable) != 0) nFlags |= 1u << 3;
        if (pItem->bCompactSave != 0) nFlags |= 1u << 4;
        if (pItem->bQuest != 0 && pItem->bQuestDiffCheck != 0) nFlags |= 1u << 5;
        if (IsType(40)) nFlags |= 1u << 6;
        if (IsType(7)) nFlags |= 1u << 7;
        if (IsType(22)) nFlags |= 1u << 8;
        if (IsType(18)) nFlags |= 1u << 9;
        if (IsType(13)) nFlags |= 1u << 10;
        if (nType1 >= 0 && nType1 < nTypes && pData->pTxtItemTypes[nType1].varinvgfx != 0) nFlags |= 1u << 11;
        if (RawByte(&pItem->bHasInv) != 0) nFlags |= 1u << 12;

        PutU16(p + 4, nFlags);
        p[6] = (uint8_t)pItem->bComponent;
        const uint8_t nWidth = (uint8_t)pItem->bInvWidth;
        const uint8_t nHeight = (uint8_t)pItem->bInvHeight;
        // Both 0 is a row that fits no grid, such as Median's cm1 to cm3.
        if (nWidth > 15 || nHeight > 15 || (nWidth == 0) != (nHeight == 0)) {
            return Fail(XP_TABLE_ITEMS, "invalid item size");
        }
        p[7] = (uint8_t)(nWidth | (nHeight << 4));
    }
    return Push(XP_TABLE_ITEMS, XP_ROW_ITEMS, nRows, aBuf.data());
}

bool SendRunes() {
    const D2RunesTxtTableStrc* pRunes = ItemTbls::GetRuneTableSize();
    const D2ItemsTableStrc* pItems = ItemTbls::ItemsGetSize();
    if (!pRunes || !pRunes->pTable || !ValidCount(pRunes->nSize)) {
        return Fail(XP_TABLE_RUNES, "missing or invalid rune table");
    }
    if (!pItems || !pItems->pItems || !ValidCount(pItems->nSize)) {
        return Fail(XP_TABLE_RUNES, "missing or invalid item table");
    }

    const uint32_t nRows = (uint32_t)pRunes->nSize;
    std::vector<uint8_t> aBuf((size_t)nRows * XP_ROW_RUNES, 0);
    for (uint32_t i = 0; i < nRows; i++) {
        const D2RunesTxt& r = pRunes->pTable[i];
        uint8_t* p = aBuf.data() + (size_t)i * XP_ROW_RUNES;
        PutU16(p + 0, r.wStringId);
        p[2] = r.complete != 0 ? 1u : 0u;
        p[3] = 0;
        const short aItypes[6] = {r.itype1, r.itype2, r.itype3, r.itype4, r.itype5, r.itype6};
        for (int k = 0; k < 6; k++) {
            PutU16(p + 4 + 2 * k, aItypes[k] > 0 ? (uint16_t)aItypes[k] : 0u);
        }
        const short aEtypes[3] = {r.etype1, r.etype2, r.etype3};
        for (int k = 0; k < 3; k++) {
            PutU16(p + 16 + 2 * k, aEtypes[k] > 0 ? (uint16_t)aEtypes[k] : 0u);
        }
        PutU16(p + 22, 0);
        const int aRunes[6] = {r.rune1, r.rune2, r.rune3, r.rune4, r.rune5, r.rune6};
        for (int k = 0; k < 6; k++) {
            if (aRunes[k] <= 0) {
                continue;
            }
            if (aRunes[k] >= pItems->nSize) {
                return Fail(XP_TABLE_RUNES, "rune class out of range");
            }
            const D2ItemsTxt* pItem = ItemTbls::ItemsGetLine((uint32_t)aRunes[k]);
            if (!pItem) {
                return Fail(XP_TABLE_RUNES, "null rune item row");
            }
            memcpy(p + 24 + 4 * k, &pItem->dwCode, 4);
        }
    }
    return Push(XP_TABLE_RUNES, XP_ROW_RUNES, nRows, aBuf.data());
}

bool SendCounts(const D2DataTableTxtStrc* pData) {
    const D2BooksTableStrc* pBooks = ItemTbls::BooksGetTableInfo();
    if (!pData || !pBooks) {
        return Fail(XP_TABLE_COUNTS, "missing table metadata");
    }
    const int nSounds = pData->nTxtSoundsSize < 0 ? pData->nTxtSoundsSize : SoundCount();
    const int aCounts[9] = {
        pData->nTxtSetItemsSize,
        pData->nTxtUniqueItemsSize,
        pBooks->nSize,
        pData->nTxtMissilesSize,
        pData->nTxtOverlaySize,
        nSounds,
        pData->nTxtSuperUniquesSize,
        pData->nTxtPetTypeSize,
        pData->nTxtItemTypesSize,
    };
    uint8_t aBuf[XP_ROW_COUNTS] = {};
    for (int i = 0; i < 9; i++) {
        if (!ValidCount(aCounts[i])) {
            return Fail(XP_TABLE_COUNTS, "count out of range");
        }
        PutU32(aBuf + 4 * i, (uint32_t)aCounts[i]);
    }
    return Push(XP_TABLE_COUNTS, XP_ROW_COUNTS, 1, aBuf);
}

}  // namespace

int32_t CountSoundTxtRows(const uint8_t* pData, size_t nSize) {
    if (!pData || nSize == 0) {
        return 0;
    }
    size_t i = 0;
    bool bHaveHeader = false;
    while (i < nSize) {
        if (pData[i] == '\r') {
            if (i + 1 >= nSize || pData[i + 1] != '\n') {
                return 0;
            }
            i += 2;
            bHaveHeader = true;
            break;
        }
        i++;
    }
    if (!bHaveHeader || i >= nSize) {
        return 0;
    }
    int32_t nRows = 0;
    while (i < nSize) {
        const size_t nStart = i;
        bool bLineEnd = false;
        size_t nEnd = i;
        while (i < nSize) {
            if (pData[i] == '\r') {
                if (i + 1 >= nSize || pData[i + 1] != '\n') {
                    return 0;
                }
                nEnd = i;
                i += 2;
                bLineEnd = true;
                break;
            }
            i++;
        }
        if (!bLineEnd) {
            break;
        }
        size_t nFirstTab = nStart;
        while (nFirstTab < nEnd && pData[nFirstTab] != '\t') {
            nFirstTab++;
        }
        if (nFirstTab - nStart == 9 && memcmp(pData + nStart, "Expansion", 9) == 0) {
            continue;
        }
        nRows++;
        if (nRows > (int32_t)XP_MAX_TABLE_ROWS) {
            return 0;
        }
    }
    return nRows;
}

int32_t SoundCount() {
    const D2DataTableTxtStrc* pData = D2Common::ITEMS::Items::sgptDataTable;
    if (pData && pData->nTxtSoundsSize > 0) {
        return pData->nTxtSoundsSize;
    }
    const int32_t nHdr = D2Client::Sound::SoundHdr::GetTxtSoundsSize();
    if (nHdr > 0) {
        return nHdr;
    }
    std::lock_guard<std::mutex> tLock(s_tSoundCacheLock);
    const SoundCacheKey tKey = {
        D2Win::Src::D2WinArchive::MPQ_d2data,
        D2Win::Src::D2WinArchive::MPQ_d2exp,
        D2Win::Src::D2WinArchive::MPQ_patch_d2,
        Win32Posix::MpqDir(),
        Win32Posix::ModMpqDir(),
    };
    if (!s_bSoundCacheValid || !(s_tSoundCacheKey == tKey)) {
        s_tSoundCacheKey = tKey;
        s_nCachedSounds = ReadSoundTxtCount();
        s_bSoundCacheValid = s_nCachedSounds > 0;  // a failed read is tried again
    }
    return s_nCachedSounds;
}

bool Send() {
    if (!D2Net::SRC::RealmLink::IsActive() && !D2Net::SRC::ClassicSp::IsActive()) {
        return false;
    }
    const D2DataTableTxtStrc* pData = D2Common::ITEMS::Items::sgptDataTable;
    bool bOk = true;
    bOk &= SendStats(pData);
    bOk &= SendSkills(pData);
    bOk &= SendMonsters(pData);
    bOk &= SendLooks(pData);
    bOk &= SendObjects();
    bOk &= SendStates(pData);
    bOk &= SendClasses(pData);
    bOk &= SendItems(pData);
    bOk &= SendRunes();
    bOk &= SendCounts(pData);
    D2Net::SRC::RealmGame::NoteTables(bOk);
    return bOk;
}

}  // namespace D2Client::GAME::RealmTables

#endif
