// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Headers/d2_platform.h"

#include <sys/wait.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "Source/D2Client/D2ClientStrc.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2MissilesTxt.h"
#include "Source/D2Common/D2StatListExStrc.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/AnimTbls.h"
#include "Source/D2Common/DataTbls/DataTbls.h"
#include "Source/D2Common/DataTbls/ItemStats.h"
#include "Source/D2Common/DataTbls/WarlockTbls.h"
#include "Source/D2Game/Game/Clients.h"
#include "Source/D2Game/Skills/SkillAss.h"
#include "Source/D2Game/Unit/SUnitMsg.h"
#include "Source/D2Net/Src/Server.h"
#include "Source/Fog/BitBuffer.h"
#include "Source/Fog/Fog.h"
#include "Source/Fog/Src/ErrorManager.h"

namespace DataTbls = D2Common::DATATBLS::DataTbls;
namespace WarlockTbls = D2Common::DATATBLS::WarlockTbls;
using D2Common::DATATBLS::MonsterTbls::sgtDataTable;
using WarlockTbls::FileHeader;
using WarlockTbls::MissileX;
using WarlockTbls::OverlayX;
using WarlockTbls::SkillX;

// The sidecars are beside these, whose .bin files are read by their row size alone.
static_assert(sizeof(D2SkillsTxt) == 0x23c);
static_assert(sizeof(D2MissilesTxt) == 0x1a4);
static_assert(sizeof(D2StatesTxt) == 0x3c);

namespace {

int s_nChecks = 0;
int s_nFailures = 0;
const char* s_szCase = "";

void Check(bool bOk, const std::string& szWhat) {
    s_nChecks++;
    if (!bOk) {
        s_nFailures++;
        fprintf(stderr, "FAIL: %s: %s\n", s_szCase, szWhat.c_str());
    }
}

// The game's fopen puts a relative path into its data folder (the test's own under ctest).
std::string Disk(const std::string& szName) {
    return "DATA\\GLOBAL\\EXCEL\\" + szName;
}

std::set<std::string> s_aWritten = { "skillsx.bin",      "missilesx.bin",     "overlayx.bin",  "states.bin",
                                     "teststats.bin",    "testskillcalc.bin", "testmisscalc.bin" };

void Write(const std::string& szName, const void* pData, size_t nSize) {
    s_aWritten.insert(szName);
    FILE* pFile = fopen(Disk(szName).c_str(), "wb");
    if (!pFile || (nSize && fwrite(pData, nSize, 1, pFile) != 1) || fclose(pFile)) {
        fprintf(stderr, "can't write %s\n", szName.c_str());
        exit(1);
    }
}

std::vector<uint8_t> ReadPath(const char* szPath) {
    std::vector<uint8_t> aData;
    if (FILE* pFile = fopen(szPath, "rb")) {
        uint8_t aBuffer[4096];
        while (size_t n = fread(aBuffer, 1, sizeof(aBuffer), pFile)) {
            aData.insert(aData.end(), aBuffer, aBuffer + n);
        }
        fclose(pFile);
    }
    return aData;
}

std::vector<uint8_t> Read(const std::string& szName) {
    return ReadPath(Disk(szName).c_str());
}

void WritePath(const char* szPath, const void* pData, size_t nSize) {
    FILE* pFile = fopen(szPath, "wb");
    if (!pFile || (nSize && fwrite(pData, nSize, 1, pFile) != 1) || fclose(pFile)) {
        fprintf(stderr, "can't write %s\n", szPath);
        exit(1);
    }
}

void Remove(const std::string& szName) {
    DeleteFileA(Disk(szName).c_str());
}

void RemoveSidecars() {
    for (const char* szName : { "skillsx", "missilesx", "overlayx" }) {
        Remove(std::string(szName) + ".bin");
        Remove(std::string(szName) + ".txt");
    }
}

// Runs fn in a child and says whether the game halted there with szMessage on stderr.
bool Halts(const std::function<void()>& fn, const std::string& szMessage) {
    int aPipe[2];
    if (pipe(aPipe)) {
        return false;
    }
    fflush(nullptr);
    const pid_t nChild = fork();
    if (nChild == 0) {
        dup2(aPipe[1], 2);
        close(aPipe[0]);
        close(aPipe[1]);
        Fog::Src::ErrorManager::gpfnHostHalt = [](int32_t) { _exit(3); };
        fn();
        _exit(0);
    }
    close(aPipe[1]);
    std::string szOutput;
    char aBuffer[512];
    for (ssize_t n; (n = read(aPipe[0], aBuffer, sizeof(aBuffer))) > 0;) {
        szOutput.append(aBuffer, (size_t)n);
    }
    close(aPipe[0]);
    int nStatus = 0;
    waitpid(nChild, &nStatus, 0);
    const bool bHalted = WIFEXITED(nStatus) && WEXITSTATUS(nStatus) == 3 && szOutput.find(szMessage) != std::string::npos;
    if (!bHalted) {
        fprintf(stderr, "child status %#x, output: %s\n", nStatus, szOutput.c_str());
    }
    return bHalted;
}

struct Counts {
    int32_t nStates, nStats, nSkills, nMonStats, nPetTypes;
};
const Counts kWarlock = { 314, 511, 1078, 1825, 68 };
const Counts kV005 = { 255, 508, 1038, 1822, 66 };
const Counts kStock = { 189, 359, 357, 734, 18 };
constexpr int32_t kMissiles = 4;
constexpr int32_t kOverlays = 3;

// 0 and 4 are formulas, 3 is no opcode, 7 has no terminator.
uint8_t s_aSkillCode[] = { 7, 5, 0, 0x55, 7, 9, 0, 7, 1 };
uint8_t s_aMissileCode[] = { 7, 3, 0, 7, 1 };

void SetCounts(const Counts& t) {
    sgtDataTable.bUseTxt = 0;
    sgtDataTable.nTxtStatesSize = t.nStates;
    sgtDataTable.nTxtItemStatCostSize = t.nStats;
    sgtDataTable.nTxtSkillsCount = t.nSkills;
    sgtDataTable.nTxtMonStatsSize = t.nMonStats;
    sgtDataTable.nTxtPetTypeSize = t.nPetTypes;
    sgtDataTable.nTxtMissilesSize = kMissiles;
    sgtDataTable.nTxtOverlaySize = kOverlays;
    sgtDataTable.pSkillsCode = s_aSkillCode;
    sgtDataTable.nSkillsCodeSize = sizeof(s_aSkillCode);
    sgtDataTable.pMissCode = s_aMissileCode;
    sgtDataTable.nMissCodeSize = sizeof(s_aMissileCode);
}

SkillX BlankSkill() {
    SkillX t = {};
    for (int32_t& n : t.Calc) n = -1;
    for (int16_t& n : t.PassiveStat) n = -1;
    for (int32_t& n : t.PassiveCalc) n = -1;
    t.LocalDelay = -1;
    return t;
}
MissileX BlankMissile() {
    MissileX t = {};
    t.RangeCalc = t.RadiusCalc = -1;
    t.Under = t.Beam = t.DiedSound = t.Burn = -1;
    return t;
}
OverlayX BlankOverlay() {
    OverlayX t = {};
    t.Pair = -1;
    return t;
}

template <typename T>
std::vector<uint8_t> Bin(const std::vector<T>& aRows) {
    const FileHeader tHeader = { WarlockTbls::FILE_MAGIC, WarlockTbls::FILE_VERSION, sizeof(T), (uint32_t)aRows.size() };
    std::vector<uint8_t> aFile(sizeof(tHeader) + aRows.size() * sizeof(T));
    memcpy(aFile.data(), &tHeader, sizeof(tHeader));
    memcpy(aFile.data() + sizeof(tHeader), aRows.data(), aRows.size() * sizeof(T));
    return aFile;
}

struct Sidecars {
    std::vector<SkillX> aSkills;
    std::vector<MissileX> aMissiles = std::vector<MissileX>(kMissiles, BlankMissile());
    std::vector<OverlayX> aOverlays = std::vector<OverlayX>(kOverlays, BlankOverlay());

    explicit Sidecars(int32_t nSkills) : aSkills(nSkills, BlankSkill()) {}

    void Write(int nWhich = 7) const {
        RemoveSidecars();
        const std::vector<uint8_t> aS = Bin(aSkills), aM = Bin(aMissiles), aO = Bin(aOverlays);
        if (nWhich & 1) ::Write("skillsx.bin", aS.data(), aS.size());
        if (nWhich & 2) ::Write("missilesx.bin", aM.data(), aM.size());
        if (nWhich & 4) ::Write("overlayx.bin", aO.data(), aO.size());
    }
};

const char* const kNames[] = { "skillsx", "missilesx", "overlayx" };

void LoadAll() {
    WarlockTbls::LoadOverlays(nullptr);
    WarlockTbls::LoadMissiles(nullptr);
    WarlockTbls::LoadSkills(nullptr);
    WarlockTbls::Validate();
}

std::string StatesTxt(int nRows) {
    std::string szText = "state\taura\r\n";
    for (int i = 0; i < nRows; i++) {
        szText += "s" + std::to_string(i) + (i == 313 || i == 0 ? "\t1\r\n" : "\t0\r\n");
    }
    return szText;
}

void LoadStates(int nRows) {
    const std::string szText = StatesTxt(nRows);
    Write("states.txt", szText.data(), szText.size());
    sgtDataTable.bUseTxt = 1;
    DataTbls::AllocTxtStates(nullptr);
}

void state_table_takes_314_and_512_rows_but_not_513() {
    for (int nRows : { 256, 314, 512 }) {
        LoadStates(nRows);
        Check(sgtDataTable.nTxtStatesSize == nRows, "rows " + std::to_string(nRows));
        if (nRows > 313) {
            // Flag 1 is aura: the masks are sized by the rows, so state 313 has its own bit.
            const uint32_t* pMask = (const uint32_t*)sgtDataTable.pSingleStateDataTbl[1];
            const uint32_t* pNext = (const uint32_t*)sgtDataTable.pSingleStateDataTbl[2];
            Check(pNext - pMask == (nRows + 31) / 32, "mask words");
            Check((pMask[313 / 32] >> (313 % 32)) & 1, "state 313 is in the mask");
            Check(!((pMask[312 / 32] >> (312 % 32)) & 1), "state 312 is not");
        }
    }
    Check(Halts([] { LoadStates(513); }, ""), "513 rows halt");
}

void warlock_tables_with_all_sidecars_are_present() {
    SetCounts(kWarlock);
    Sidecars tFiles(kWarlock.nSkills);
    SkillX& tSkill = tFiles.aSkills[1077];
    tSkill.Param[0] = -7;
    tSkill.Calc[5] = 0;
    tSkill.PassiveCalc[8] = 4;
    tSkill.PassiveStat[8] = 510;
    tSkill.Flags = WarlockTbls::SKILLX_REQUIRES_PETTYPE;
    tSkill.LocalDelay = 0;
    tFiles.aMissiles[1].RangeCalc = 0;
    tFiles.aMissiles[1].Under = 3;
    tFiles.aMissiles[1].Beam = 0;
    tFiles.aOverlays[2].Pair = 1;
    tFiles.Write();
    Check(!WarlockTbls::Present() && !WarlockTbls::Skill(0), "nothing before the load");
    LoadAll();
    Check(WarlockTbls::Present(), "present");
    const SkillX* pSkill = WarlockTbls::Skill(1077);
    Check(pSkill && !memcmp(pSkill, &tSkill, sizeof(tSkill)), "the skill row as written");
    Check(WarlockTbls::Missile(1) && WarlockTbls::Missile(1)->Under == 3, "missile row");
    Check(WarlockTbls::Overlay(2) && WarlockTbls::Overlay(2)->Pair == 1, "overlay row");
    Check(!WarlockTbls::Skill(-1) && !WarlockTbls::Skill(1078), "no such skill");
    Check(!WarlockTbls::Missile(kMissiles) && !WarlockTbls::Overlay(kOverlays), "no such missile or overlay");
    WarlockTbls::Free();
    Check(!WarlockTbls::Present() && !WarlockTbls::Skill(0), "nothing after Free");
}

void warlock_counts_need_all_three_sidecars() {
    SetCounts(kWarlock);
    const Sidecars tFiles(kWarlock.nSkills);
    for (int nWhich = 0; nWhich < 7; nWhich++) {
        tFiles.Write(nWhich);
        int nMissing = 0;
        while (nWhich & (1 << nMissing)) nMissing++;
        Check(Halts(LoadAll, std::string("Warlock data incomplete: ") + kNames[nMissing] + ".bin is missing"),
              "sidecar set " + std::to_string(nWhich));
    }
}

void damaged_sidecars_halt() {
    SetCounts(kWarlock);
    const Sidecars tFiles(kWarlock.nSkills);
    for (const char* szName : kNames) {
        const std::string szFile = std::string(szName) + ".bin";
        const auto Damaged = [&](const std::function<void(std::vector<uint8_t>&)>& fnDamage, const std::string& szWhy) {
            tFiles.Write();
            std::vector<uint8_t> aData = Read(szFile);
            fnDamage(aData);
            Write(szFile, aData.data(), aData.size());
            Check(Halts(LoadAll, "Warlock data incomplete: " + szFile + " " + szWhy), szFile + " " + szWhy);
        };
        Damaged([](auto& a) { a[0] ^= 1; }, "has a bad magic");
        Damaged([](auto& a) { a[4] ^= 2; }, "has a wrong version");
        Damaged([](auto& a) { a[8] += 4; }, "has a wrong row size");
        Damaged([](auto& a) { a[12] -= 1; }, "has a wrong row count");
        Damaged([](auto& a) { a.resize(a.size() - 1); }, "has a wrong length");
        Damaged([](auto& a) { a.push_back(0); }, "has a wrong length");
        Damaged([](auto& a) { a.resize(15); }, "is cut");
    }
}

void v005_tables_without_sidecars_are_not_warlock() {
    for (const Counts& tCounts : { kV005, kStock }) {
        SetCounts(tCounts);
        RemoveSidecars();
        LoadAll();
        Check(!WarlockTbls::Present(), "not present");
        Check(!WarlockTbls::Skill(0) && !WarlockTbls::Missile(0) && !WarlockTbls::Overlay(0), "null accessors");
    }
}

void sidecars_without_their_base_tables_halt() {
    for (const Counts& tCounts : { kV005, kStock }) {
        SetCounts(tCounts);
        const Sidecars tFiles(tCounts.nSkills);
        for (int nWhich : { 1, 2, 4, 7 }) {
            tFiles.Write(nWhich);
            const int nFirst = nWhich == 2 ? 1 : nWhich == 4 ? 2 : 0;
            Check(Halts(LoadAll, std::string("Warlock data without its base tables: ") + kNames[nFirst] + ".bin"),
                  "sidecar set " + std::to_string(nWhich));
        }
        // The Warlock's own skillsx on the older tables: still the base tables that are wrong.
        Sidecars(kWarlock.nSkills).Write(1);
        Check(Halts(LoadAll, "without its base tables: skillsx.bin"), "with 1078 rows");
    }
}

void mixed_base_tables_halt() {
    int32_t Counts::*const aFields[] = { &Counts::nStates, &Counts::nStats, &Counts::nSkills, &Counts::nMonStats, &Counts::nPetTypes };
    const char* const aTables[] = { "states", "itemstatcost", "skills", "monstats", "pettype" };
    for (int i = 0; i < 5; i++) {
        Counts tOneOld = kWarlock;
        tOneOld.*aFields[i] = kV005.*aFields[i];
        SetCounts(tOneOld);
        Sidecars(tOneOld.nSkills).Write();
        Check(Halts(LoadAll, std::string("mixed Median tables: ") + aTables[i]), std::string("old ") + aTables[i]);
        Counts tOneNew = kV005;
        tOneNew.*aFields[i] = kWarlock.*aFields[i];
        SetCounts(tOneNew);
        RemoveSidecars();
        Check(Halts(LoadAll, "mixed Median tables: "), std::string("new ") + aTables[i]);
    }
}

void offsets_and_row_numbers_are_checked() {
    SetCounts(kWarlock);
    const auto Bad = [](const std::function<void(Sidecars&)>& fnDamage, const std::string& szMessage) {
        Sidecars tFiles(kWarlock.nSkills);
        fnDamage(tFiles);
        tFiles.Write();
        Check(Halts(LoadAll, szMessage), szMessage);
    };
    for (int32_t nOffset : { (int32_t)sizeof(s_aSkillCode), 1000000, -2, 7, 3 }) {
        Bad([=](Sidecars& t) { t.aSkills[5].Calc[0] = nOffset; }, "skillsx row 5: formula offset " + std::to_string(nOffset) + " ");
    }
    Bad([](Sidecars& t) { t.aSkills[5].PassiveCalc[0] = 7; }, "skillsx row 5: formula offset 7 ");
    Bad([](Sidecars& t) { t.aSkills[5].LocalDelay = 7; }, "skillsx row 5: formula offset 7 ");
    Bad([](Sidecars& t) { t.aMissiles[2].RangeCalc = 5; }, "missilesx row 2: formula offset 5 ");
    Bad([](Sidecars& t) { t.aMissiles[2].RadiusCalc = 3; }, "missilesx row 2: formula offset 3 ");
    Bad([](Sidecars& t) { t.aSkills[5].PassiveStat[0] = 511; }, "skillsx row 5: stat 511 does not exist");
    Bad([](Sidecars& t) { t.aMissiles[2].Under = kMissiles; }, "under missile 4 does not exist");
    Bad([](Sidecars& t) { t.aMissiles[2].Beam = -2; }, "beam missile -2 does not exist");
    Bad([](Sidecars& t) { t.aOverlays[1].Pair = kOverlays; }, "pair overlay 3 does not exist");
}

D2TxtLinkStrc* MakeLink(const char* szTable, const char* szColumn, eD2BinFieldInputType eType, const std::string& szRows) {
    D2TxtLinkStrc* pLink = Fog::Src::Excel::CreateTxtLinkStrc((char*)__FILE__, __LINE__);
    const std::string szText = std::string(szColumn) + "\r\n" + szRows;
    Write(std::string(szTable) + ".txt", szText.data(), szText.size());
    std::string szName = szTable, szField = szColumn, szEnd = "end";
    D2BinFieldInputStrc aFields[2] = { { szField.data(), eType, 0, 0, &pLink }, { szEnd.data(), FIELDTYPE_END, 0, 0, 0 } };
    int nRows = 0;
    sgtDataTable.bUseTxt = 1;
    DataTbls::CompileTxt(nullptr, szName.data(), aFields, &nRows, 4);
    return pLink;
}

int32_t Value(const void* pCode, int32_t nSize, int32_t nOffset) {
    return (int32_t)Fog::Skills::EvaluateCalcExpression((uint32_t*)((uint8_t*)pCode + nOffset), nSize - nOffset, nullptr, nullptr, 0, nullptr);
}

void WriteTxt(const char* szName, const std::string& szHead, int nRows, const std::vector<std::string>& aFirst) {
    std::string szEmpty;
    for (char c : szHead) {
        if (c == '\t') szEmpty += '\t';
    }
    std::string szText = szHead + "\r\n";
    for (int i = 0; i < nRows; i++) {
        szText += (i < (int)aFirst.size() ? aFirst[i] : "r" + std::to_string(i) + szEmpty) + "\r\n";
    }
    Write(std::string(szName) + ".txt", szText.data(), szText.size());
}

void txt_is_compiled_into_the_code_buffers() {
    SetCounts(kWarlock);
    RemoveSidecars();
    sgtDataTable.pTxtItemStatCostLink = MakeLink("teststats", "stat", FIELDTYPE_NAME_I_WORD, "strength\r\nmaxhp\r\n");
    sgtDataTable.pTxtSkillCalcLink = MakeLink("testskillcalc", "code", FIELDTYPE_CODE4, "lvl\r\n");
    sgtDataTable.pTxtMissCalcLink = MakeLink("testmisscalc", "code", FIELDTYPE_CODE4, "lvl\r\n");
    sgtDataTable.pSkillsCode = sgtDataTable.pMissCode = nullptr;
    sgtDataTable.nSkillsCodeSize = sgtDataTable.nSkillsCodeCapacity = 0;
    sgtDataTable.nMissCodeSize = sgtDataTable.nMissCodeCapacity = 0;
    sgtDataTable.bUseTxt = 1;

    const std::string szHead = "skill\tParam9\tParam20\tcalc5\tcalc10\tpassivestat6\tpassivecalc6\trequiresweapon\trequirespettype\t"
                               "passivereqweaponcount\tvfxweaponstate\tlocaldelay";
    WriteTxt("skillsx", szHead, kWarlock.nSkills, { "a\t100\t-3\t5+3\tlvl*2\tmaxhp\t7*2\t1\t\t1\t4\t15", "b\t\t\t\t\t\t\t\t1\t\t\t" });
    WriteTxt("missilesx", "missile\tRange\tRadius\tunder\tbeam\tbeamstep\tdiedsound\tburn\tfloor\tvariants\ttiles", kMissiles,
             { "m\t90+25*lvl\t6\t3\t\t12\t0\t2\t1\t3\t4x2" });
    WriteTxt("overlayx", "overlay\tpair\tvariants", kOverlays, { "o\t2\t5" });
    LoadAll();

    Check(WarlockTbls::Present(), "present");
    const SkillX* p = WarlockTbls::Skill(0);
    const SkillX* pBlank = WarlockTbls::Skill(1);
    if (!p || !pBlank) {
        Check(false, "rows");
        return;
    }
    const int32_t nSize = sgtDataTable.nSkillsCodeSize;
    Check(p->Param[0] == 100 && p->Param[11] == -3 && p->Param[1] == 0, "params");
    Check(Value(sgtDataTable.pSkillsCode, nSize, p->Calc[0]) == 8, "calc5 is 5+3");
    Check(p->Calc[5] > p->Calc[0], "calc10 has its own formula");
    Check(p->Calc[1] == -1, "a column the file does not have has no formula");
    Check(p->PassiveStat[0] == 1 && p->PassiveStat[1] == -1, "stat by name");
    Check(Value(sgtDataTable.pSkillsCode, nSize, p->PassiveCalc[0]) == 14 && p->PassiveCalc[1] == -1, "passivecalc6");
    Check(Value(sgtDataTable.pSkillsCode, nSize, p->LocalDelay) == 15, "localdelay");
    Check(p->Flags == WarlockTbls::SKILLX_REQUIRES_WEAPON && pBlank->Flags == WarlockTbls::SKILLX_REQUIRES_PETTYPE, "flags");
    Check(p->WeaponCount == 1 && p->VfxWeaponState == 4, "bytes");
    Check(pBlank->Calc[0] == -1 && pBlank->PassiveStat[0] == -1 && pBlank->LocalDelay == -1 && pBlank->Param[0] == 0, "an empty row");

    const MissileX* pMissile = WarlockTbls::Missile(0);
    Check(pMissile && pMissile->RangeCalc >= 0 && Value(sgtDataTable.pMissCode, sgtDataTable.nMissCodeSize, pMissile->RadiusCalc) == 6, "missile formulas");
    Check(pMissile && pMissile->Under == 3 && pMissile->Beam == -1 && pMissile->BeamStep == 12 && pMissile->DiedSound == 0 &&
          pMissile->Burn == 2 && pMissile->Floor == 1 && pMissile->Variants == 3 && pMissile->Tiles == 8, "missile columns");
    Check(WarlockTbls::Missile(1) && WarlockTbls::Missile(1)->RangeCalc == -1 && WarlockTbls::Missile(1)->Under == -1 &&
          WarlockTbls::Missile(1)->Burn == -1 && WarlockTbls::Missile(1)->Tiles == 0, "empty missile");
    Check(WarlockTbls::Overlay(0) && WarlockTbls::Overlay(0)->Pair == 2 && WarlockTbls::Overlay(0)->Variants == 5, "overlay columns");
    Check(WarlockTbls::Overlay(1) && WarlockTbls::Overlay(1)->Pair == -1, "empty overlay");

    // The .bin files it wrote load the same rows with the same code, without the compiler.
    const SkillX tCompiled = *p;
    sgtDataTable.bUseTxt = 0;
    LoadAll();
    Check(WarlockTbls::Present() && !memcmp(WarlockTbls::Skill(0), &tCompiled, sizeof(tCompiled)), "bin reload");
    Check(sgtDataTable.nSkillsCodeSize == nSize, "no code added");

    // In -txt mode a .bin that is left over does not stand in for a missing .txt.
    sgtDataTable.bUseTxt = 1;
    Remove("overlayx.txt");
    Check(Halts(LoadAll, "Warlock data incomplete: overlayx.txt is missing"), "stale bin");

    const auto BadCell = [&](const char* szColumn, const char* szValue, const std::string& szMessage) {
        WriteTxt("skillsx", std::string("skill\t") + szColumn, kWarlock.nSkills, { std::string("a\t") + szValue });
        Check(Halts([] { sgtDataTable.bUseTxt = 1; WarlockTbls::LoadSkills(nullptr); }, szMessage), szMessage);
    };
    BadCell("passivestat6", "nosuchstat", "unknown stat 'nosuchstat'");
    BadCell("calc5", "1+2)", "bad formula '1+2)'");
    WriteTxt("overlayx", "overlay\tpair", kOverlays, { "o\tname" });
    Check(Halts([] { WarlockTbls::LoadOverlays(nullptr); }, "bad row number 'name'"), "a name where a row number belongs");

    // A short table is incomplete too.
    WriteTxt("skillsx", szHead, kWarlock.nSkills, {});
    WriteTxt("overlayx", "overlay\tpair", kOverlays - 1, {});
    Check(Halts(LoadAll, "overlayx.bin has a wrong row count"), "short overlayx.txt");
}

void animdata_wk_merge_validates_bounds_and_tokens() {
    namespace AnimTbls = D2Common::DATATBLS::AnimTbls;
    const char* const szAnimPath = "DATA\\GLOBAL\\AnimData.d2";
    const char* const szWkPath = "DATA\\GLOBAL\\animdata\\wk.txt";

    auto MakeRecord = [](const char* szName, int nFrames, uint32_t nSpeed, uint8_t nFlag0) {
        D2AnimDataRecordStrc tRec = {};
        std::strncpy(tRec.szAnimDataName, szName, sizeof(tRec.szAnimDataName) - 1);
        tRec.nFrames = nFrames;
        tRec.nAnimSpeed = nSpeed;
        tRec.pFrameFlags[0] = nFlag0;
        return tRec;
    };
    auto HashName = [](const char* szName) {
        int nHash = 0;
        for (int i = 0; i < 8 && szName[i]; ++i) {
            nHash += (uint8_t)szName[i];
        }
        return nHash & 0xff;
    };
    auto MakeArchive = [&](const std::vector<D2AnimDataRecordStrc>& aRecs) {
        std::vector<D2AnimDataRecordStrc> aBuckets[256];
        for (const auto& r : aRecs) {
            aBuckets[HashName(r.szAnimDataName)].push_back(r);
        }
        std::vector<uint8_t> aOut;
        for (int i = 0; i < 256; ++i) {
            uint32_t nCount = (uint32_t)aBuckets[i].size();
            const uint8_t* pC = (const uint8_t*)&nCount;
            aOut.insert(aOut.end(), pC, pC + sizeof(uint32_t));
            if (nCount > 0) {
                const uint8_t* pR = (const uint8_t*)aBuckets[i].data();
                aOut.insert(aOut.end(), pR, pR + nCount * sizeof(D2AnimDataRecordStrc));
            }
        }
        return aOut;
    };
    auto FindRec = [&](D2AnimDataBucketStrc* pArch, const char* szName) -> const D2AnimDataRecordStrc* {
        char szPadded[8] = {};
        std::strncpy(szPadded, szName, sizeof(szPadded) - 1);
        D2AnimDataBucketStrc* pCur = pArch;
        const int nTarget = HashName(szPadded);
        for (int i = 0; i < 256; ++i) {
            if (i == nTarget) {
                for (uint32_t j = 0; j < pCur->nCount; ++j) {
                    if (std::memcmp(pCur->aRecords[j].szAnimDataName, szPadded, 8) == 0) {
                        return &pCur->aRecords[j];
                    }
                }
                return nullptr;
            }
            pCur = (D2AnimDataBucketStrc*)(pCur->aRecords + pCur->nCount);
        }
        return nullptr;
    };

    const std::string szGoodWk =
        "CofName\tFramesPerDirection\tAnimationSpeed\tFrameData000\tFrameData001\r\n"
        "wka1hth\t16\t256\t0\t1\r\n"
        "WKWLHTH\t12\t200\r\n"
        "WKA1HTH\t\t999\r\n"
        "WKA1HTH\t18\t\r\n"
        "WKA1HTH\t18x\t256\r\n"
        "WKA1HTH\t4294967296\t256\r\n"
        "WKA1HTH\t2147483648\t256\r\n"
        "WKA1HTH\t2049\t256\r\n"
        "WKA1HTH\t18\t256\t256\r\n"
        "WKA1HTH\t18\t256\t\t1\r\n"
        "WKA1HTHXX\t18\t256\r\n"
        "WKBAD1\t10\r\n"
        "WKTAIL\t8\t128\t2";
    WritePath(szWkPath, szGoodWk.data(), szGoodWk.size());

    // 1. Truncated or overflowing base animdata.d2 returns nullptr from merge and halts in AllocTxtAnimTbls before traversal.
    std::vector<uint8_t> aShort(128, 0);
    Check(AnimTbls::MergeWkAnimDataTxt(nullptr, (D2AnimDataBucketStrc*)aShort.data(), (uint32_t)aShort.size()) == nullptr,
          "short animdata.d2 rejected");
    WritePath(szAnimPath, aShort.data(), aShort.size());
    Check(Halts([] { AnimTbls::AllocTxtAnimTbls(nullptr); }, ""),
          "short animdata.d2 halts before bucket traversal");
    std::vector<uint8_t> aBadCount(256 * sizeof(uint32_t), 0);
    uint32_t nHuge = 0xffffffffu;
    std::memcpy(aBadCount.data(), &nHuge, sizeof(nHuge));
    Check(AnimTbls::MergeWkAnimDataTxt(nullptr, (D2AnimDataBucketStrc*)aBadCount.data(), (uint32_t)aBadCount.size()) == nullptr,
          "overflowing bucket count rejected");
    WritePath(szAnimPath, aBadCount.data(), aBadCount.size());
    Check(Halts([] { AnimTbls::AllocTxtAnimTbls(nullptr); }, ""),
          "overflowing animdata.d2 halts before bucket traversal");

    // 2. Valid base + mixed valid/malformed wk.txt rows (without trailing NUL in loader buffer).
    const std::vector<uint8_t> aBase = MakeArchive({ MakeRecord("WKA1HTH", 9, 100, 7) });
    WritePath(szAnimPath, aBase.data(), aBase.size());
    D2AnimDataStrc* pTbl = AnimTbls::AllocTxtAnimTbls(nullptr);
    Check(pTbl != nullptr && pTbl->pRecords != nullptr, "AllocTxtAnimTbls succeeded");
    const D2AnimDataRecordStrc* pA1 = FindRec((D2AnimDataBucketStrc*)pTbl->pRecords, "WKA1HTH");
    const D2AnimDataRecordStrc* pWl = FindRec((D2AnimDataBucketStrc*)pTbl->pRecords, "WKWLHTH");
    const D2AnimDataRecordStrc* pTail = FindRec((D2AnimDataBucketStrc*)pTbl->pRecords, "WKTAIL");
    const D2AnimDataRecordStrc* pBad = FindRec((D2AnimDataBucketStrc*)pTbl->pRecords, "WKBAD1");
    Check(pA1 && pA1->nFrames == 16 && pA1->nAnimSpeed == 256 && pA1->pFrameFlags[0] == 0 && pA1->pFrameFlags[1] == 1,
          "valid row replaced existing record; malformed rows did not overwrite it");
    Check(pWl && pWl->nFrames == 12 && pWl->nAnimSpeed == 200, "3-column row inserted");
    Check(pTail && pTail->nFrames == 8 && pTail->nAnimSpeed == 128 && pTail->pFrameFlags[0] == 2,
          "final non-newline-terminated row parsed without reading past buffer");
    Check(pBad == nullptr, "2-column malformed row ignored");
    AnimTbls::AnimDataFreeAnimDataRecord(pTbl);
    DeleteFileA(szWkPath);
    DeleteFileA(szAnimPath);
}

void sp_state_packets_and_chargeups_handle_314_and_512_states() {
    for (int nRows : { 314, 512 }) {
        LoadStates(nRows);
        const int nWords = (nRows + 31) / 32;
        std::vector<int> aStateBuf((size_t)(nWords * 2), 0);
        auto setBit = [&](int nBase, int nState) {
            aStateBuf[(size_t)(nBase + (nState >> 5))] |= (int)(1u << (nState & 31));
        };
        auto hasBit = [&](int nBase, int nState) {
            return (aStateBuf[(size_t)(nBase + (nState >> 5))] & (int)(1u << (nState & 31))) != 0;
        };

        D2StatListExStrc tStats{};
        tStats.sStatList.nFlags = 0x80000000u;
        tStats.pStateFlags = aStateBuf.data();
        D2UnitStrc tUnit{};
        tUnit.eUnitType = UNIT_MONSTER;
        tUnit.nUnitGUID = 0x12345678u;
        tUnit.pStatsEx = &tStats;

        setBit(0, 5);
        setBit(0, 255);
        setBit(0, 313);
        setBit(nWords, 5);
        setBit(nWords, 255);
        setBit(nWords, 313);
        if (nRows == 512) {
            setBit(0, 511);
            setBit(nWords, 511);
        }

        D2ClientStrc tClient{};
        D2PacketListStrc tPacketList{};
        tClient.pEmpty = &tPacketList;

        D2Game::UNIT::SUnitMsg::PlayerSendStateListToClient(&tUnit, &tClient);
        Check(tClient.pPacketList == &tPacketList, "0xAA packet queued");
        Check(tPacketList.nSize >= 8, "0xAA size valid");
        Check((uint8_t)tPacketList.pBytes[0] == 0xaa, "0xAA opcode preserved");
        Check((uint8_t)tPacketList.pBytes[1] == UNIT_MONSTER, "0xAA unit type preserved");
        uint32_t nGuid = 0;
        memcpy(&nGuid, tPacketList.pBytes + 2, sizeof(nGuid));
        Check(nGuid == 0x12345678u, "0xAA unit GUID preserved");
        Check((uint8_t)tPacketList.pBytes[6] == (uint8_t)tPacketList.nSize, "0xAA length matches");
        int nParsedSize = 0;
        Check(D2Net::Game::Server::GetIncomingPacketSizeFromTableAndVariableSize(
                  tPacketList.pBytes, (size_t)tPacketList.nSize, &nParsedSize) == 1 &&
                  nParsedSize == tPacketList.nSize,
              "0xAA parses cleanly in D2Net");
        D2BitBufferStrc tBits{};
        Fog::BitBuffer::InitBitBuffer(&tBits, (uint8_t*)tPacketList.pBytes + 7, tPacketList.nSize - 7);
        Check(Fog::BitBuffer::ReadUnsigned(&tBits, 8) == 5, "0xAA carries state 5");
        Check(Fog::BitBuffer::ReadUnsigned(&tBits, 1) == 0, "0xAA state 5 has no stats");
        Check(Fog::BitBuffer::ReadUnsigned(&tBits, 8) == 0xff, "0xAA terminates after low states without wide truncation");

        tPacketList.nSize = 0;
        D2Game::UNIT::SUnitMsg::PlayerSendStateDeltaToClient(&tUnit, &tClient);
        Check(tPacketList.nSize == 7, "0xA7 delta emits only low state 5");
        Check((uint8_t)tPacketList.pBytes[0] == 0xa7 && (uint8_t)tPacketList.pBytes[6] == 5, "0xA7 header and state id");

        // Mark wide states as remhit (flag bit 6) and verify ClearAllChargeUpStates clears them safely.
        sgtDataTable.pSingleStateDataTbl[6]->nStateBitmask[313 >> 5] |= 1u << (313 & 31);
        if (nRows == 512) {
            sgtDataTable.pSingleStateDataTbl[6]->nStateBitmask[511 >> 5] |= 1u << (511 & 31);
        }
        D2Game::SKILLS::SkillAss::ClearAllChargeUpStates(&tUnit);
        Check(!hasBit(0, 313), "ClearAllChargeUpStates clears state 313");
        if (nRows == 512) {
            Check(!hasBit(0, 511), "ClearAllChargeUpStates clears state 511");
        }
        Check(hasBit(0, 5), "ClearAllChargeUpStates preserves non-remhit state 5");
    }
}

struct Case {
    const char* szName;
    void (*fnRun)();
};

#define CASE(name) { #name, name }
const Case kCases[] = {
    CASE(state_table_takes_314_and_512_rows_but_not_513),
    CASE(sp_state_packets_and_chargeups_handle_314_and_512_states),
    CASE(warlock_tables_with_all_sidecars_are_present),
    CASE(warlock_counts_need_all_three_sidecars),
    CASE(damaged_sidecars_halt),
    CASE(v005_tables_without_sidecars_are_not_warlock),
    CASE(sidecars_without_their_base_tables_halt),
    CASE(mixed_base_tables_halt),
    CASE(offsets_and_row_numbers_are_checked),
    CASE(txt_is_compiled_into_the_code_buffers),
    CASE(animdata_wk_merge_validates_bounds_and_tokens),
};

} // namespace

// Stand in for the archives: the files of the test's folder.
int32_t WrapExists(D2PoolManagerStrc*, char* szPath, D2MPQFileStrc** ppFile, int32_t)
    __asm__("__wrap__ZN6D2Hell17CheckIfFileExistsEP17D2PoolManagerStrcPcPP13D2MPQFileStrci");
void WrapClose(D2PoolManagerStrc*, D2MPQFileStrc*)
    __asm__("__wrap__ZN6D2Hell15D2FileCloseFileEP17D2PoolManagerStrcP13D2MPQFileStrc");
void* WrapLoad(D2PoolManagerStrc*, char* szPath, uint32_t* pnSize, char*, int32_t)
    __asm__("__wrap__ZN6D2Hell24D2FileAllocAndLoadD2FileEP17D2PoolManagerStrcPcPjS2_i");

static bool Readable(const char* szPath) {
    FILE* pFile = fopen(szPath, "rb");
    return pFile && !fclose(pFile);
}

int32_t WrapExists(D2PoolManagerStrc*, char* szPath, D2MPQFileStrc** ppFile, int32_t) {
    *ppFile = nullptr;
    return Readable(szPath);
}

void WrapClose(D2PoolManagerStrc*, D2MPQFileStrc*) {}

void* WrapLoad(D2PoolManagerStrc*, char* szPath, uint32_t* pnSize, char*, int32_t) {
    if (!Readable(szPath)) {
        return nullptr;
    }
    const std::vector<uint8_t> aData = ReadPath(szPath);
    void* pData = Fog::Memory::AllocClientMemory(aData.size() + 800, (char*)__FILE__, __LINE__, 0);
    std::memset(pData, '9', aData.size() + 800);
    memcpy(pData, aData.data(), aData.size());
    if (pnSize) {
        *pnSize = (uint32_t)aData.size();
    }
    return pData;
}

int main() {
    // A halt that no case expects ends the run here; Halts() sets its own hook in the child.
    Fog::Src::ErrorManager::gpfnHostHalt = [](int32_t nLine) {
        fprintf(stderr, "FAIL: %s: unexpected halt, line %d\n", s_szCase, nLine);
        fflush(nullptr);
        _exit(2);
    };
    for (const Case& tCase : kCases) {
        s_szCase = tCase.szName;
        const int nBefore = s_nFailures;
        tCase.fnRun();
        printf("%s %s\n", s_nFailures == nBefore ? "ok  " : "FAIL", tCase.szName);
    }
    for (const std::string& szName : s_aWritten) {
        Remove(szName);
    }
    if (s_nFailures) {
        fprintf(stderr, "FAILED: %d of %d checks\n", s_nFailures, s_nChecks);
        return 1;
    }
    printf("PASS: %d checks\n", s_nChecks);
    return 0;
}
