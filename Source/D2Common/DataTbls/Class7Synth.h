// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <cstring>

#include "Source/D2Common/D2CharStatsTxt.h"
#include "Source/D2Headers/d2_enums.h"

namespace Class7Synth {

// The engine's id for a string key it can't find, and the id whose text the string table returns for a bad id.
constexpr uint16_t kNeutralStringId = 0x1506;
constexpr uint16_t kMissingTextId = 0x1507;

struct Strings {
    uint16_t nAllSkills;
    uint16_t nSkillTab1;
    uint16_t nSkillTab2;
    uint16_t nSkillTab3;
    uint16_t nClassOnly;
};

inline uint16_t StringIdOrNeutral(uint16_t nFound, const uint16_t* pwszFound, const uint16_t* pwszMissing) {
    if (!nFound || !pwszFound || !pwszFound[0]) {
        return kNeutralStringId;
    }
    if (pwszMissing) {
        int i = 0;
        while (pwszFound[i] && pwszFound[i] == pwszMissing[i]) {
            i++;
        }
        if (pwszFound[i] == pwszMissing[i]) {
            return kNeutralStringId;
        }
    }
    return nFound;
}

inline void SetWideClassName(D2CharStatsTxt* pRow) {
    static const char szName[] = "Warlock";
    for (int i = 0; i < 16; i++) {
        pRow->wszClass[i] = i < (int)sizeof(szName) ? (uint16_t)szName[i] : 0;
    }
}

inline void BuildRow(D2CharStatsTxt* pRow, const D2CharStatsTxt& tAmazon, const Strings& tStrings) {
    memcpy(pRow, &tAmazon, sizeof(*pRow));
    memset(pRow->szClass, 0, sizeof(pRow->szClass));
    memcpy(pRow->szClass, "Warlock", 7);
    SetWideClassName(pRow);
    pRow->str = 15;
    pRow->dex = 20;
    pRow->_int = 20;
    pRow->vit = 25;
    pRow->StartSkill = -1;
    memset(pRow->sItem, 0, sizeof(pRow->sItem));
    pRow->StrAllSkills = tStrings.nAllSkills;
    pRow->StrSkillTab1 = tStrings.nSkillTab1;
    pRow->StrSkillTab2 = tStrings.nSkillTab2;
    pRow->StrSkillTab3 = tStrings.nSkillTab3;
    pRow->StrClassOnly = tStrings.nClassOnly;
}

// With exactly 7 rows, returns a new 8-row table in the same block form and frees the old block; else returns pRows.
template <typename Alloc, typename Free>
inline D2CharStatsTxt* Grow(D2CharStatsTxt* pRows, int32_t* pnRows, bool bCountHeader, const Strings& tStrings, Alloc&& fnAlloc, Free&& fnFree) {
    constexpr int32_t nOldRows = PLAYER_CLASS_COUNT - 1;
    if (!pRows || *pnRows != nOldRows) {
        return pRows;
    }
    const size_t nHeader = bCountHeader ? sizeof(int32_t) : 0;
    char* pBlock = (char*)fnAlloc(nHeader + (size_t)PLAYER_CLASS_COUNT * sizeof(D2CharStatsTxt));
    if (!pBlock) {
        return nullptr;
    }
    if (bCountHeader) {
        const int32_t nRows = PLAYER_CLASS_COUNT;
        memcpy(pBlock, &nRows, sizeof(nRows));
    }
    D2CharStatsTxt* pNew = (D2CharStatsTxt*)(pBlock + nHeader);
    memcpy(pNew, pRows, (size_t)nOldRows * sizeof(D2CharStatsTxt));
    BuildRow(&pNew[CLASS_WARLOCK], pRows[CLASS_AMAZON], tStrings);
    fnFree((void*)((char*)pRows - nHeader));
    *pnRows = PLAYER_CLASS_COUNT;
    return pNew;
}

} // namespace Class7Synth
