// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Headers/d2_platform.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "Source/D2Common/D2CharStatsTxt.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/AnimTbls.h"
#include "Source/D2Common/DataTbls/Class7Art.h"
#include "Source/D2Common/DataTbls/Class7Synth.h"
#include "Source/D2Common/DataTbls/DataTbls.h"
#include "Source/D2Common/DataTbls/ItemTbls.h"
#include "Source/D2Common/DataTbls/MonsterTbls.h"
#include "Source/D2Common/DataTbls/TokTbls.h"
#include "Source/D2Launch/Src/WarlockUnlock.h"
#include "Source/Fog/Fog.h"
#include "Source/Fog/Memory.h"

namespace DataTbls = D2Common::DATATBLS::DataTbls;
namespace TokTbls = D2Common::DATATBLS::TokTbls;
namespace AnimTbls = D2Common::DATATBLS::AnimTbls;
namespace MonsterTbls = D2Common::DATATBLS::MonsterTbls;

namespace {

int s_nChecks = 0;
int s_nFailures = 0;
const char* s_szCase = "";

void Check(bool bOk, const char* szWhat) {
    s_nChecks++;
    if (!bOk) {
        s_nFailures++;
        fprintf(stderr, "FAIL: %s: %s\n", s_szCase, szWhat);
    }
}

void* Alloc(size_t nSize) {
    return Fog::Memory::AllocServerMemory(nullptr, nSize, __FILE__, __LINE__, 0);
}

void Free(void* p) {
    Fog::Memory::FreeServerMemory(nullptr, p, __FILE__, __LINE__, 0);
}

// A table in the compiled form: the row count, then the rows.
D2CharStatsTxt* MakeCharStats(int32_t nRows) {
    char* pBlock = (char*)Alloc(sizeof(int32_t) + nRows * sizeof(D2CharStatsTxt));
    memcpy(pBlock, &nRows, sizeof(nRows));
    D2CharStatsTxt* pRows = (D2CharStatsTxt*)(pBlock + sizeof(int32_t));
    memset(pRows, 0, nRows * sizeof(D2CharStatsTxt));
    for (int32_t i = 0; i < nRows; i++) {
        D2CharStatsTxt& t = pRows[i];
        snprintf(t.szClass, sizeof(t.szClass), "Class%d", i);
        t.str = (uint8_t)(20 + i);
        t.stamina = 84;
        t.LifePerLevel = (uint8_t)(4 + i);
        t.sItem[0].dwItemCode = 0x20786168;
        t.sItem[9].nItemCount = 3;
        t.StartSkill = 36;
    }
    return pRows;
}

const Class7Synth::Strings kStrings = { 11, 12, 13, 14, 15 };

D2CharStatsTxt* Grow(D2CharStatsTxt* pRows, int32_t* pnRows, int* pnFrees) {
    return Class7Synth::Grow(pRows, pnRows, true, kStrings, Alloc, [pnFrees](void* p) { (*pnFrees)++; Free(p); });
}

int32_t Header(const D2CharStatsTxt* pRows) {
    int32_t n;
    memcpy(&n, (const char*)pRows - sizeof(int32_t), sizeof(n));
    return n;
}

void synth_makes_8_rows_from_7() {
    D2CharStatsTxt* pRows = MakeCharStats(7);
    const std::vector<uint8_t> aOld((uint8_t*)pRows, (uint8_t*)(pRows + 7));
    int32_t nRows = 7;
    int nFrees = 0;
    D2CharStatsTxt* pNew = Grow(pRows, &nRows, &nFrees);
    Check(pNew && nRows == 8 && nFrees == 1, "8 rows, old block freed once");
    Check(memcmp(pNew, aOld.data(), aOld.size()) == 0, "rows 0..6 unchanged");
    const D2CharStatsTxt& t = pNew[CLASS_WARLOCK];
    Check(strcmp(t.szClass, "Warlock") == 0 && t.wszClass[0] == 'W' && t.wszClass[6] == 'k' && !t.wszClass[7], "class name");
    Check(t.str == 15 && t.dex == 20 && t._int == 20 && t.vit == 25, "base stats");
    Check(t.StartSkill == -1, "no start skill");
    bool bBlank = true;
    for (const D2CharItemStrc& tItem : t.sItem) {
        bBlank = bBlank && !tItem.dwItemCode && !tItem.nBodyLoc && !tItem.nItemCount;
    }
    Check(bBlank, "blank starting items");
    Check(t.LifePerLevel == pNew[0].LifePerLevel && t.stamina == 84, "other fields are Amazon's");
    Check(t.StrAllSkills == 11 && t.StrSkillTab1 == 12 && t.StrSkillTab2 == 13 && t.StrSkillTab3 == 14 && t.StrClassOnly == 15, "string ids");

    const uint16_t wszText[] = { 'a', 'b', 0 };
    const uint16_t wszMissing[] = { 'x', 0 };
    Check(Class7Synth::StringIdOrNeutral(100, wszText, wszMissing) == 100, "a found string keeps its id");
    Check(Class7Synth::StringIdOrNeutral(0, wszText, wszMissing) == 0x1506, "an unknown key is neutral");
    Check(Class7Synth::StringIdOrNeutral(100, wszMissing, wszMissing) == 0x1506, "the missing text is neutral");
    DataTbls::UnloadBin(pNew);
}

void synth_leaves_8_rows_alone() {
    for (int32_t nCount : { 8, 9 }) {
        D2CharStatsTxt* pRows = MakeCharStats(nCount);
        int32_t nRows = nCount;
        int nFrees = 0;
        Check(Grow(pRows, &nRows, &nFrees) == pRows && nRows == nCount && !nFrees, "data with its own class 7 is untouched");
        DataTbls::UnloadBin(pRows);
    }
}

void count_header_survives_and_frees() {
    int32_t nRows = 7;
    int nFrees = 0;
    D2CharStatsTxt* pNew = Grow(MakeCharStats(7), &nRows, &nFrees);
    Check(pNew && Header(pNew) == 8, "the header holds 8");
    DataTbls::UnloadBin(pNew);

    // The bUseTxt form has no header.
    D2CharStatsTxt* pBare = (D2CharStatsTxt*)Alloc(7 * sizeof(D2CharStatsTxt));
    memset(pBare, 0, 7 * sizeof(D2CharStatsTxt));
    nRows = 7;
    void* pFreed = nullptr;
    D2CharStatsTxt* pGrown = Class7Synth::Grow(pBare, &nRows, false, kStrings, Alloc, [&pFreed](void* p) { pFreed = p; Free(p); });
    Check(pGrown && pFreed == pBare && nRows == 8, "without a header the table itself is freed");
    Free(pGrown);
}

void class7_xp_equals_class0() {
    static D2ExperienceTxt aExp[5];
    memset(aExp, 0, sizeof(aExp));
    for (int c = 0; c < 7; c++) {
        aExp[0].Class[c] = 3;
        for (int i = 1; i < 5; i++) aExp[i].Class[c] = (i - 1) * 100;
    }
    aExp[0].ExpRatio = 10;
    for (int i = 1; i < 5; i++) aExp[i].ExpRatio = 1024;
    D2ExperienceTxt* pOld = MonsterTbls::sgtDataTable.pTxtExperience;
    MonsterTbls::sgtDataTable.pTxtExperience = aExp;
    Check(DataTbls::ExperienceGetMaxLevel(CLASS_WARLOCK) == 3, "max level is class 0's, not ExpRatio");
    for (uint32_t nXp : { 0u, 100u, 250u, 100000u }) {
        Check(DataTbls::GetLevelFromExperience(CLASS_WARLOCK, nXp) == DataTbls::GetLevelFromExperience(0, nXp), "level");
    }
    for (int nLevel = 0; nLevel <= 3; nLevel++) {
        Check(DataTbls::ExperienceGetLineLevel(CLASS_WARLOCK, nLevel) == DataTbls::ExperienceGetLineLevel(0, nLevel), "line");
    }
    MonsterTbls::sgtDataTable.pTxtExperience = pOld;
}

const char* const kTypes[] = { "AM  ", "SO  ", "NE  ", "PA  ", "BA  ", "DZ  ", "AI  " };
const char* const kModes[] = { "DT  ", "NU  ", "WL  ", "RN  " };

void* MakeTokens(const char* const* aTokens, int nRows, int* pnSize) {
    char* pBlock = (char*)Alloc(sizeof(int32_t) + nRows * sizeof(D2PlrTypeModeTxt));
    memcpy(pBlock, &nRows, sizeof(int32_t));
    D2PlrTypeModeTxt* pRows = (D2PlrTypeModeTxt*)(pBlock + sizeof(int32_t));
    memset(pRows, 0, nRows * sizeof(D2PlrTypeModeTxt));
    for (int i = 0; i < nRows; i++) memcpy(pRows[i].szToken, aTokens[i], 4);
    *pnSize = nRows;
    return pRows;
}

int s_nProbes = 0;
bool NoArt(const char*) { s_nProbes++; return false; }
bool AllArt(const char*) { s_nProbes++; return true; }
bool NoBlockArt(const char* szPath) { return !strstr(szPath, "A1HTH"); }

void LoadTokens(Class7ArtProbeFn fnProbe) {
    TokTbls::FreeTokenTables();
    Class7ArtProbe() = fnProbe;
    TokTbls::AllocTxtPlrmodePlrtype(nullptr);
}

std::string Token(uint32_t nIndex, int32_t nKind) {
    D2PlrTypeModeTxt* pLine = TokTbls::TxtGetPlrTypeModeLine(nIndex, nKind);
    return pLine ? std::string(pLine->szToken, 4) : std::string();
}

void plrtype_7_is_NE_without_art() {
    LoadTokens(NoArt);
    Check(Token(CLASS_WARLOCK, 0) == "NE  ", "row 7 is NE");
    LoadTokens(NoBlockArt);
    Check(Token(CLASS_WARLOCK, 0) == "NE  ", "one missing COF keeps the whole class on NE");
}

void plrtype_7_is_WK_with_art() {
    s_nProbes = 0;
    LoadTokens(AllArt);
    Check(Token(CLASS_WARLOCK, 0) == "WK  ", "row 7 is WK");
    Check(Class7ArtPresent() && s_nProbes == 3, "three files probed once, then cached");
}

void modes_still_resolve() {
    LoadTokens(NoArt);
    for (int i = 0; i < 7; i++) Check(Token(i, 0) == kTypes[i], "class token");
    for (int i = 0; i < 4; i++) Check(Token(i, 1) == kModes[i], "mode token");
    Check(*(unsigned int*)D2Common::DATATBLS::ItemTbls::GetPlrTypeModeDataTables() == 8 + 4, "total count");
}

struct Bucket {
    int nCount;
    D2AnimDataRecordStrc aRecords[8];
};

Bucket s_aBuckets[256];
D2AnimDataStrc s_tAnim;

void AddRecord(const char* szName, int nFrames) {
    int nHash = 0;
    for (const char* p = szName; *p; p++) nHash += (uint8_t)*p;
    Bucket& tBucket = s_aBuckets[nHash & 0xff];
    D2AnimDataRecordStrc& tRecord = tBucket.aRecords[tBucket.nCount++];
    memset(&tRecord, 0, sizeof(tRecord));
    memcpy(tRecord.szAnimDataName, szName, strlen(szName));
    tRecord.nFrames = nFrames;
    tRecord.nAnimSpeed = 256;
}

int WarlockFrames() {
    D2UnitStrc tUnit;
    memset((void*)&tUnit, 0, sizeof(tUnit));
    return AnimTbls::AnimDataGetAnimDataForUnit(&tUnit, CLASS_WARLOCK, 0, UNIT_PLAYER, nullptr)->nFrames;
}

int NamedFrames() {
    char szName[8] = "WKDTHTH";
    uint32_t nFrames = 0, nTrigger = 0;
    int nSpeed = 0;
    AnimTbls::AnimDataGetFramesSpeedAndTrigger(szName, &nFrames, &nSpeed, &nTrigger);
    return (int)nFrames;
}

void animdata_7_ignores_object_records() {
    memset(s_aBuckets, 0, sizeof(s_aBuckets));
    memset((void*)&s_tAnim, 0, sizeof(s_tAnim));
    for (int i = 0; i < 256; i++) s_tAnim.pHashTable[i] = (D2AnimDataBucketStrc*)&s_aBuckets[i];
    AddRecord("NEDTHTH", 11);
    AddRecord("WKNUHTH", 22);
    AddRecord("WKDTHTH", 33);
    D2AnimDataStrc* pOld = MonsterTbls::sgtDataTable.pAnimTbls;
    MonsterTbls::sgtDataTable.pAnimTbls = &s_tAnim;

    LoadTokens(AllArt);
    Check(WarlockFrames() == 11, "art without a character animdata.d2 takes the NE record");
    Check(NamedFrames() == 11, "the lookup by name does too");
    AddRecord("WKA1HTH", 44);
    Check(WarlockFrames() == 33, "with WKA1HTH the WK record is used");
    Check(NamedFrames() == 33, "by name too");
    LoadTokens(NoArt);
    Check(WarlockFrames() == 11, "without art it stays NE");

    MonsterTbls::sgtDataTable.pAnimTbls = pOld;
}

void wire_status_never_has_rotw_without_expansion() {
    for (uint32_t nStatus = 0; nStatus <= 0x3fff; nStatus++) {
        for (bool bRealm : { false, true }) {
            const uint32_t nWire = CreateWireStatus(nStatus, bRealm);
            const bool bRotw = bRealm && (nStatus & PLAYERSTATUS_Expansion);
            if (((nWire & PLAYERSTATUS_Rotw) != 0) != bRotw || (nWire & ~0x2000u) != (nStatus & ~0x2000u)) {
                Check(false, "rule broken");
                return;
            }
        }
    }
    Check(CreateWireStatus(0x20, true) == 0x2020, "realm expansion");
    Check(!WarlockUnlocked(), "locked by default");
}

struct Case {
    const char* szName;
    void (*fnRun)();
};

#define CASE(name) { #name, name }
const Case kCases[] = {
    CASE(synth_makes_8_rows_from_7),
    CASE(synth_leaves_8_rows_alone),
    CASE(count_header_survives_and_frees),
    CASE(class7_xp_equals_class0),
    CASE(plrtype_7_is_NE_without_art),
    CASE(plrtype_7_is_WK_with_art),
    CASE(modes_still_resolve),
    CASE(animdata_7_ignores_object_records),
    CASE(wire_status_never_has_rotw_without_expansion),
};

} // namespace

// Stands in for the archives: AllocTxtPlrmodePlrtype's two tables.
void* __wrap__ZN8D2Common8DATATBLS8DataTbls10CompileTxtEP17D2PoolManagerStrcPcP19D2BinFieldInputStrcPii(
    D2PoolManagerStrc*, char* szTable, D2BinFieldInputStrc*, int* pnSize, int32_t) __asm__("__wrap__ZN8D2Common8DATATBLS8DataTbls10CompileTxtEP17D2PoolManagerStrcPcP19D2BinFieldInputStrcPii");

void* __wrap__ZN8D2Common8DATATBLS8DataTbls10CompileTxtEP17D2PoolManagerStrcPcP19D2BinFieldInputStrcPii(
    D2PoolManagerStrc*, char* szTable, D2BinFieldInputStrc*, int* pnSize, int32_t) {
    if (strcmp(szTable, "plrtype") == 0) return MakeTokens(kTypes, 7, pnSize);
    if (strcmp(szTable, "plrmode") == 0) return MakeTokens(kModes, 4, pnSize);
    fprintf(stderr, "FAIL: unexpected table %s\n", szTable);
    exit(1);
}

int main() {
    for (const Case& tCase : kCases) {
        s_szCase = tCase.szName;
        const int nBefore = s_nFailures;
        tCase.fnRun();
        printf("%s %s\n", s_nFailures == nBefore ? "ok  " : "FAIL", tCase.szName);
    }
    TokTbls::FreeTokenTables();
    if (s_nFailures) {
        fprintf(stderr, "FAILED: %d of %d checks\n", s_nFailures, s_nChecks);
        return 1;
    }
    printf("PASS: %d checks\n", s_nChecks);
    return 0;
}
