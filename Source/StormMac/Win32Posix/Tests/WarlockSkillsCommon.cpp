// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Headers/d2_platform.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2InventoryStrc.h"
#include "Source/D2Common/D2SkillStrc.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitDataItemStrc.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/DataTbls.h"
#include "Source/D2Common/DataTbls/ItemTbls.h"
#include "Source/D2Common/DataTbls/WarlockTbls.h"
#include "Source/D2Common/Inventory/Inventory.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/Merc.h"
#include "Source/D2Common/MercWarlockSeq.h"
#include "Source/D2Common/Skills/Skills.h"
#include "Source/D2Common/Stats/StatsEx.h"
#include "Source/D2Headers/D2UnitAccess.h"
#include "Source/Fog/Fog.h"

// Weak fallbacks for sibling lanes' symbols so this D2Common test links standalone before I1 fan-in.
namespace D2Client::UNIT::WarlockChains {
__attribute__((weak)) BOOL __fastcall CltDoFuncMiasmaChains(D2UnitStrc*, eD2Skills, int) { return 0; }
}
namespace D2Client::UNIT::WarlockWave {
__attribute__((weak)) void SetWave(D2UnitStrc*, uint32_t) {}
}
namespace D2Client::ENGINE::WarlockGfx {
__attribute__((weak)) void RecordMirrorCast(uint32_t, int32_t, int32_t) {}
}

namespace D2Common::Skills {
int32_t __stdcall GetPassiveStatByIndex(eD2Skills eSkill, int32_t nIndex);
int32_t __stdcall GetPassiveCalcByIndex(eD2Skills eSkill, int32_t nIndex);
}

namespace {

namespace WarlockTbls = D2Common::DATATBLS::WarlockTbls;
using D2Common::DATATBLS::MonsterTbls::sgtDataTable;
using WarlockTbls::FileHeader;
using WarlockTbls::MissileX;
using WarlockTbls::OverlayX;
using WarlockTbls::SkillX;

int s_nChecks = 0;
int s_nFailures = 0;
const char* s_szCase = "";

void Check(bool bOk, const char* szWhat) {
    ++s_nChecks;
    if (!bOk) {
      ++s_nFailures;
      fprintf(stderr, "FAIL: %s: %s\n", s_szCase, szWhat);
    }
}

std::string Disk(const std::string& szName) {
    return "DATA\\GLOBAL\\EXCEL\\" + szName;
}

void WriteFile(const std::string& szName, const void* pData, size_t nSize) {
    FILE* pFile = fopen(Disk(szName).c_str(), "wb");
    if (!pFile || (nSize && fwrite(pData, nSize, 1, pFile) != 1) || fclose(pFile)) {
      fprintf(stderr, "can't write %s\n", szName.c_str());
      exit(1);
    }
}

template <typename T>
void WriteSidecar(const std::string& szName, const std::vector<T>& aRows) {
    FileHeader tHdr = { WarlockTbls::FILE_MAGIC, WarlockTbls::FILE_VERSION, (uint32_t)sizeof(T), (uint32_t)aRows.size() };
    std::vector<uint8_t> aBuf(sizeof(tHdr) + aRows.size() * sizeof(T));
    memcpy(aBuf.data(), &tHdr, sizeof(tHdr));
    if (!aRows.empty()) {
      memcpy(aBuf.data() + sizeof(tHdr), aRows.data(), aRows.size() * sizeof(T));
    }
    WriteFile(szName + ".bin", aBuf.data(), aBuf.size());
}

void RemoveSidecars() {
    for (const char* szName : { "skillsx.bin", "missilesx.bin", "overlayx.bin" }) {
      DeleteFileA(Disk(szName).c_str());
    }
}

} // namespace

// Wrap D2Hell file calls so WarlockTbls reads our temporary sidecars from the test data directory.
extern "C" {
int __real__ZN6D2Hell17CheckIfFileExistsEP17D2PoolManagerStrcPcPP13D2MPQFileStrci(D2PoolManagerStrc*, char*, void**, int);
int __real__ZN6D2Hell15D2FileCloseFileEP17D2PoolManagerStrcP13D2MPQFileStrc(D2PoolManagerStrc*, void*);
void* __real__ZN6D2Hell24D2FileAllocAndLoadD2FileEP17D2PoolManagerStrcPcPjS2_i(D2PoolManagerStrc*, char*, uint32_t*, uint32_t*, int);

int __wrap__ZN6D2Hell17CheckIfFileExistsEP17D2PoolManagerStrcPcPP13D2MPQFileStrci(
    D2PoolManagerStrc* pPool, char* szPath, void** ppFile, int nFlag) {
    if (szPath && (strstr(szPath, "skillsx.bin") || strstr(szPath, "missilesx.bin") || strstr(szPath, "overlayx.bin"))) {
      FILE* pFile = fopen(szPath, "rb");
      if (!pFile) {
        return 0;
      }
      if (ppFile) {
        *ppFile = pFile;
      } else {
        fclose(pFile);
      }
      return 1;
    }
    return __real__ZN6D2Hell17CheckIfFileExistsEP17D2PoolManagerStrcPcPP13D2MPQFileStrci(pPool, szPath, ppFile, nFlag);
}

int __wrap__ZN6D2Hell15D2FileCloseFileEP17D2PoolManagerStrcP13D2MPQFileStrc(D2PoolManagerStrc* pPool, void* pFile) {
    if (pFile) {
      fclose(static_cast<FILE*>(pFile));
      return 1;
    }
    return __real__ZN6D2Hell15D2FileCloseFileEP17D2PoolManagerStrcP13D2MPQFileStrc(pPool, pFile);
}

void* __wrap__ZN6D2Hell24D2FileAllocAndLoadD2FileEP17D2PoolManagerStrcPcPjS2_i(
    D2PoolManagerStrc* pPool, char* szPath, uint32_t* pnSize, uint32_t* pUnk, int nFlag) {
    if (szPath && (strstr(szPath, "skillsx.bin") || strstr(szPath, "missilesx.bin") || strstr(szPath, "overlayx.bin"))) {
      FILE* pFile = fopen(szPath, "rb");
      if (!pFile) {
        return nullptr;
      }
      fseek(pFile, 0, SEEK_END);
      long nLen = ftell(pFile);
      fseek(pFile, 0, SEEK_SET);
      void* pBuf = Fog::Memory::AllocServerMemory(pPool, (size_t)nLen, (char*)__FILE__, __LINE__, 0);
      if (nLen > 0) {
        (void)fread(pBuf, 1, (size_t)nLen, pFile);
      }
      fclose(pFile);
      if (pnSize) {
        *pnSize = (uint32_t)nLen;
      }
      return pBuf;
    }
    return __real__ZN6D2Hell24D2FileAllocAndLoadD2FileEP17D2PoolManagerStrcPcPjS2_i(pPool, szPath, pnSize, pUnk, nFlag);
}
} // extern "C"

namespace {

void TestSequences() {
    s_szCase = "sequences-24-25-26";
    struct Expected {
        int nRows;
        int nAction;
    };
    const Expected aExp24[14] = {
        {19, 12}, {16, 9}, {20, 10}, {16, 9}, {18, 10}, {19, 12}, {19, 12},
        {22, 10}, {19, 12}, {19, 12}, {19, 12}, {19, 12}, {19, 12}, {19, 12},
    };
    const Expected aExp25[14] = {
        {17, 12}, {16, 10}, {21, 11}, {16, 10}, {19, 12}, {18, 11}, {18, 11},
        {17, 8}, {16, 10}, {16, 10}, {16, 10}, {16, 10}, {17, 12}, {17, 12},
    };
    const D2MonSeqMonsterTbls* aTables[3] = {
        D2Common::Merc::gaPlayerSeqTblsWarlock24,
        D2Common::Merc::gaPlayerSeqTblsWarlock25,
        D2Common::Merc::gaPlayerSeqTblsWarlock26,
    };
    for (int nSeq = 0; nSeq < 3; ++nSeq) {
      for (int nW = 0; nW < 14; ++nW) {
        const D2MonSeqMonsterTbls& rTbl = aTables[nSeq][nW];
        const int nExpRows = nSeq == 0 ? aExp24[nW].nRows : (nSeq == 1 ? aExp25[nW].nRows : 15);
        const int nExpAct = nSeq == 0 ? aExp24[nW].nAction : (nSeq == 1 ? aExp25[nW].nAction : 10);
        Check(rTbl.nCounter1 == nExpRows && rTbl.nCounter2 == nExpRows, "row count matches server");
        Check(rTbl.pMonSeqTxt != nullptr, "seq data non-null");
        int nActionsFound = 0;
        for (int r = 0; r < rTbl.nCounter1; ++r) {
          const D2MonSeqTxt& rRow = rTbl.pMonSeqTxt[r];
          Check(rRow.mode == 10, "mode is 10");
          Check(rRow.frame <= 15, "frame capped at <= 15 (T20)");
          if (rRow.event == 1) {
            Check(r == nExpAct, "action row matches server");
            ++nActionsFound;
          }
        }
        Check(nActionsFound == 1, "exactly one action row");
      }
    }
}

void TestFormulasAndPassivesAndReq() {
    s_szCase = "formulas-passives-req";
    static D2SkillsTxt aSkills[WarlockTbls::WARLOCK_SKILLS];
    static D2ItemStatCostTxt aStats[WarlockTbls::WARLOCK_STATS];
    static D2StatesTxt aStates[WarlockTbls::WARLOCK_STATES];
    static D2MonStatsTxt aMons[WarlockTbls::WARLOCK_MONSTATS];
    static D2PetTypeTxt aPets[WarlockTbls::WARLOCK_PETTYPES];
    static D2MissilesTxt aMissiles[16];
    static D2OverlayTxt aOverlays[16];
    static D2SkillDescTxt aSkillDesc[4];
    static uint8_t aSkillCode[48];

    memset(aSkills, 0, sizeof(aSkills));
    memset(aStats, 0, sizeof(aStats));
    memset(aStates, 0, sizeof(aStates));
    memset(aMons, 0, sizeof(aMons));
    memset(aPets, 0, sizeof(aPets));
    memset(aMissiles, 0, sizeof(aMissiles));
    memset(aOverlays, 0, sizeof(aOverlays));
    memset(aSkillDesc, 0, sizeof(aSkillDesc));
    memset(aSkillCode, 0, sizeof(aSkillCode));
    // Six distinct constant bytecodes (AST_Raw_Int8 <byte> 0x00) at offsets 0, 3, 6, 9, 12, 15.
    const uint8_t aConsts[6] = { 77, 11, 22, 33, 44, 55 };
    for (int i = 0; i < 6; ++i) {
      aSkillCode[i * 3 + 0] = (uint8_t)AST_Raw_Int8;
      aSkillCode[i * 3 + 1] = aConsts[i];
      aSkillCode[i * 3 + 2] = 0x00;
    }
    // Offset 18: (0 - 1) * min(ln78, 50) matching Levitation Mastery passivecalc2.
    const uint8_t aLevitateReqCode[] = {
        (uint8_t)AST_Raw_Int8, 0,
        (uint8_t)AST_Raw_Int8, 1,
        (uint8_t)AST_Substraction,
        (uint8_t)AST_Callback_Param_UInt8, 0x06,
        (uint8_t)AST_Raw_Int8, 50,
        (uint8_t)AST_CallbackTable, 0,
        (uint8_t)AST_Multiplication,
        0x00,
    };
    memcpy(aSkillCode + 18, aLevitateReqCode, sizeof(aLevitateReqCode));

    for (int i = 0; i < WarlockTbls::WARLOCK_SKILLS; ++i) {
      aSkills[i].skill = (short)i;
      aSkills[i].skilldesc = -1;
      for (int p = 0; p < 5; ++p) {
        aSkills[i].passivestat[p] = -1;
        aSkills[i].passivecalc[p] = -1;
      }
    }
    aSkills[391].passivestat[0] = 10;
    aSkills[391].passivestat[1] = 11;
    aSkills[391].passivecalc[0] = 0;
    aSkills[391].skilldesc = 1;
    aSkills[385].aurastate = 268;
    aSkills[385].auratargetstate = 269;
    aSkills[386].aurastate = 270;
    aSkills[386].auratargetstate = 271;
    aSkills[389].aurastate = 272;
    aSkills[389].auratargetstate = 273;
    aSkills[1048].Param[6] = 2;
    aSkills[1048].Param[7] = 2;
    aSkills[1048].passivestat[1] = 508;
    aSkills[1048].passivecalc[1] = 18;

    aSkillDesc[1].descmissile[0] = 1;
    aSkillDesc[1].descmissile[1] = 2;
    aSkillDesc[1].descmissile[2] = 3;
    for (int m = 1; m <= 3; ++m) {
      aMissiles[m].EType = (uint8_t)ELEMENTAL_FIRE;
      aMissiles[m].HitShift = 8;
      aMissiles[m].EMin = m * 100;
      aMissiles[m].EMax = m * 200;
      aMissiles[m].EDmgSymPerCalc = -1;
    }

    sgtDataTable.pTxtSkills = aSkills;
    sgtDataTable.nTxtSkillsCount = WarlockTbls::WARLOCK_SKILLS;
    sgtDataTable.pTxtSkillDesc = aSkillDesc;
    sgtDataTable.nTxtSkillDescSize = 4;
    sgtDataTable.pTxtItemStatCost = aStats;
    sgtDataTable.nTxtItemStatCostSize = WarlockTbls::WARLOCK_STATS;
    sgtDataTable.pTxtStates = aStates;
    sgtDataTable.nTxtStatesSize = WarlockTbls::WARLOCK_STATES;
    sgtDataTable.pTxtStatesLink = nullptr;
    sgtDataTable.pTxtMonStats = aMons;
    sgtDataTable.nTxtMonStatsSize = WarlockTbls::WARLOCK_MONSTATS;
    sgtDataTable.pTxtPetType = aPets;
    sgtDataTable.nTxtPetTypeSize = WarlockTbls::WARLOCK_PETTYPES;
    sgtDataTable.pTxtMissiles = aMissiles;
    sgtDataTable.nTxtMissilesSize = 16;
    sgtDataTable.pTxtOverlay = aOverlays;
    sgtDataTable.nTxtOverlaySize = 16;
    sgtDataTable.pSkillsCode = aSkillCode;
    sgtDataTable.nSkillsCodeSize = sizeof(aSkillCode);

    std::vector<SkillX> aSkillsX(WarlockTbls::WARLOCK_SKILLS);
    for (auto& r : aSkillsX) {
      memset(&r, 0, sizeof(r));
      for (int& c : r.Calc) c = -1;
      for (int16_t& s : r.PassiveStat) s = -1;
      for (int& c : r.PassiveCalc) c = -1;
      r.LocalDelay = -1;
    }
    // Populate skill 391 (Cleave) with Param9..Param20 = 10,2, 20,3, 30,4, 40,5, 50,6, 60,7
    for (int p = 0; p < 12; ++p) {
      aSkillsX[391].Param[p] = (p % 2 == 0) ? (10 * (p / 2 + 1)) : (p / 2 + 2);
    }
    for (int c = 0; c < 6; ++c) {
      aSkillsX[391].Calc[c] = c * 3;
    }
    aSkillsX[391].PassiveStat[0] = 25;   // passivestat6 (index 5)
    aSkillsX[391].PassiveCalc[0] = 0;    // passivecalc6 -> constant 77
    aSkillsX[391].PassiveStat[8] = 42;   // passivestat14 (index 13)
    aSkillsX[391].PassiveCalc[8] = 0;    // passivecalc14 -> constant 77
    aSkillsX[391].Flags = WarlockTbls::SKILLX_REQUIRES_WEAPON;
    aSkillsX[385].VfxWeaponState = 1;
    aSkillsX[386].VfxWeaponState = 2;
    aSkillsX[389].VfxWeaponState = 4;

    std::vector<MissileX> aMissilesX(16);
    for (auto& r : aMissilesX) {
      memset(&r, 0, sizeof(r));
      r.RangeCalc = -1;
      r.RadiusCalc = -1;
      r.Under = -1;
      r.Beam = -1;
      r.DiedSound = -1;
      r.Burn = -1;
    }
    std::vector<OverlayX> aOverlaysX(16);
    for (auto& r : aOverlaysX) {
      memset(&r, 0, sizeof(r));
      r.Pair = -1;
    }

    CreateDirectoryA("DATA", nullptr);
    CreateDirectoryA("DATA\\GLOBAL", nullptr);
    CreateDirectoryA("DATA\\GLOBAL\\EXCEL", nullptr);
    WriteSidecar("skillsx", aSkillsX);
    WriteSidecar("missilesx", aMissilesX);
    WriteSidecar("overlayx", aOverlaysX);

    WarlockTbls::LoadSkills(nullptr);
    WarlockTbls::LoadMissiles(nullptr);
    WarlockTbls::LoadOverlays(nullptr);
    WarlockTbls::Validate();
    Check(WarlockTbls::Present(), "WarlockTbls::Present() is true");
    Check(WarlockTbls::HexAuraState(0) == 268 && WarlockTbls::HexTargetState(0) == 269, "bin-mode hexbane states");
    Check(WarlockTbls::HexAuraState(1) == 270 && WarlockTbls::HexTargetState(1) == 271, "bin-mode hexsiphon states");
    Check(WarlockTbls::HexAuraState(2) == 272 && WarlockTbls::HexTargetState(2) == 273, "bin-mode hexpurge states");
    Check(WarlockTbls::SkillChannelingState() == 286, "bin-mode skill_channeling state");

    // Test clc5..clc10 (88, 89, 101..104).
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 88, (eD2Skills)391, 5) == 77, "clc5 (88)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 89, (eD2Skills)391, 5) == 11, "clc6 (89)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 101, (eD2Skills)391, 5) == 22, "clc7 (101)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 102, (eD2Skills)391, 5) == 33, "clc8 (102)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 103, (eD2Skills)391, 5) == 44, "clc9 (103)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 104, (eD2Skills)391, 5) == 55, "clc0 (104)");

    // Test m1nm..m3xm (121..126) without mastery.
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 121, (eD2Skills)391, 1) == 100, "m1nm (121) base");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 122, (eD2Skills)391, 1) == 200, "m1xm (122) base");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 123, (eD2Skills)391, 1) == 200, "m2nm (123) base");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 124, (eD2Skills)391, 1) == 400, "m2xm (124) base");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 125, (eD2Skills)391, 1) == 300, "m3nm (125) base");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 126, (eD2Skills)391, 1) == 600, "m3xm (126) base");

    // Test formula codes 80..83 (par9..pa12) and 105..112 (pa13..pa20).
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 80, (eD2Skills)391, 5) == 10, "par9 (80)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 81, (eD2Skills)391, 5) == 2, "pa10 (81)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 82, (eD2Skills)391, 5) == 20, "pa11 (82)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 83, (eD2Skills)391, 5) == 3, "pa12 (83)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 105, (eD2Skills)391, 5) == 30, "pa13 (105)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 112, (eD2Skills)391, 5) == 7, "pa20 (112)");

    // Linear codes: 84 (ln91), 86 (ln21), 113..116 (ln43..ln92) at level 5: A + 4*B.
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 84, (eD2Skills)391, 5) == 10 + 4 * 2, "ln91 (84)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 86, (eD2Skills)391, 5) == 20 + 4 * 3, "ln21 (86)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 113, (eD2Skills)391, 5) == 30 + 4 * 4, "ln43 (113)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 116, (eD2Skills)391, 5) == 60 + 4 * 7, "ln92 (116)");

    // Diminishing codes: 85 (dm91), 87 (dm21), 117..120 (dm43..dm92) match CalcDiminishingReturns.
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 85, (eD2Skills)391, 5) ==
              D2Common::Skills::CalcDiminishingReturns(5, 10, 2), "dm91 (85)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 87, (eD2Skills)391, 5) ==
              D2Common::Skills::CalcDiminishingReturns(5, 20, 3), "dm21 (87)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 117, (eD2Skills)391, 5) ==
              D2Common::Skills::CalcDiminishingReturns(5, 30, 4), "dm43 (117)");
    Check(D2Common::Skills::EvalDescCalcValue(nullptr, 120, (eD2Skills)391, 5) ==
              D2Common::Skills::CalcDiminishingReturns(5, 60, 7), "dm92 (120)");

    // 14 passive stat accessors (0..13) and pst6 (90) / ps14 (98).
    Check(D2Common::Skills::GetPassiveStatByIndex((eD2Skills)391, 0) == 10, "passivestat1");
    Check(D2Common::Skills::GetPassiveStatByIndex((eD2Skills)391, 5) == 25, "passivestat6");
    Check(D2Common::Skills::GetPassiveStatByIndex((eD2Skills)391, 13) == 42, "passivestat14");
    Check(D2Common::Skills::GetPassiveStatByIndex((eD2Skills)391, 14) == -1, "passivestat OOB");
    Check(D2Common::Skills::GetPassiveCalcByIndex((eD2Skills)391, 5) == 0, "passivecalc6");
    Check(D2Common::Skills::GetPassiveCalcByIndex((eD2Skills)391, 13) == 0, "passivecalc14");

    // Levitation Mastery mair (calc index 99) evaluates passivecalc for stat 508.
    Check((int32_t)D2Common::Skills::EvalDescCalcValue(nullptr, 99, (eD2Skills)1048, 0) == 0, "mair (99) slvl 0");
    Check((int32_t)D2Common::Skills::EvalDescCalcValue(nullptr, 99, (eD2Skills)1048, 1) == -2, "mair (99) slvl 1");
    Check((int32_t)D2Common::Skills::EvalDescCalcValue(nullptr, 99, (eD2Skills)1048, 5) == -10, "mair (99) slvl 5");
    Check((int32_t)D2Common::Skills::EvalDescCalcValue(nullptr, 99, (eD2Skills)1048, 30) == -50, "mair (99) slvl 30 cap");
    Check((int32_t)D2Common::Skills::EvalDescCalcValue(nullptr, 99, (eD2Skills)391, 5) == 0, "mair (99) without stat 508");

    // Null item returns 0 for ITEMSGetEffectiveReqPercent.
    Check(D2Common::ITEMS::ITEMSGetEffectiveReqPercent(nullptr, nullptr) == 0, "req% null item");

    // Setup item types (45=weapon, 3=armor) and items for stat 508 req% and requiresweapon tests.
    static D2ItemTypesTxt aTypes[64];
    static uint32_t aEquiv[64 * 4];
    static D2ItemsTxt aItems[4];
    memset(aTypes, 0, sizeof(aTypes));
    memset(aEquiv, 0, sizeof(aEquiv));
    memset(aItems, 0, sizeof(aItems));
    // Equiv matrix: row t has bit t set (stride = 4 dwords).
    aEquiv[ITEMTYPE_Weapon * 4 + (ITEMTYPE_Weapon >> 5)] = 1u << (ITEMTYPE_Weapon & 31);
    aEquiv[ITEMTYPE_Armor * 4 + (ITEMTYPE_Armor >> 5)] = 1u << (ITEMTYPE_Armor & 31);
    sgtDataTable.nTxtItemTypesSize = 64;
    sgtDataTable.pTxtItemTypes = aTypes;
    sgtDataTable.nItemTypesEquivRowDwords = 4;
    sgtDataTable.pTxtItemTypesUnknown = aEquiv;
    for (int i = 0; i < WarlockTbls::WARLOCK_STATS; ++i) {
      aStats[i].stat = (uint16_t)i;
    }
    D2Common::DATATBLS::ItemTbls::ItemsGetSize()->nSize = 4;
    D2Common::DATATBLS::ItemTbls::ItemsGetSize()->pItems = aItems;
    aItems[0].wType = ITEMTYPE_Weapon;
    aItems[1].wType = ITEMTYPE_Armor;

    D2UnitStrc tPlayer = {};
    tPlayer.eUnitType = UNIT_PLAYER;
    tPlayer.nUnitGUID = 1;
    tPlayer.pStatsEx = D2Common::Stats::StatsEx::AllocStatListEx(&tPlayer, 0, nullptr, nullptr);
    D2Common::Stats::StatsEx::D2AddStatToStatsListEx(tPlayer.pStatsEx, (eD2UnitStat)508, -30, ITEMTYPE_Weapon);
    D2Common::Stats::StatsEx::D2AddStatToStatsListEx(tPlayer.pStatsEx, UNITSTAT_passive_fire_mastery, 50, 0);
    Check(D2Common::Skills::EvalDescCalcValue(&tPlayer, 121, (eD2Skills)391, 1) == 150, "m1nm (121) with +50% fire mastery");
    Check(D2Common::Skills::EvalDescCalcValue(&tPlayer, 122, (eD2Skills)391, 1) == 300, "m1xm (122) with +50% fire mastery");
    Check(D2Common::Skills::EvalDescCalcValue(&tPlayer, 125, (eD2Skills)391, 1) == 450, "m3nm (125) with +50% fire mastery");
    Check(D2Common::Skills::EvalDescCalcValue(&tPlayer, 126, (eD2Skills)391, 1) == 900, "m3xm (126) with +50% fire mastery");

    D2UnitStrc tMonster = {};
    tMonster.eUnitType = UNIT_MONSTER;
    tMonster.nUnitGUID = 2;
    tMonster.pStatsEx = tPlayer.pStatsEx;

    D2UnitStrc tWeapon = {};
    D2UnitDataItemStrc tWeaponData = {};
    tWeapon.eUnitType = UNIT_ITEM;
    tWeapon.nClassId = 0;
    tWeapon.nUnitGUID = 10;
    tWeapon.pUnitData.pUnitDataItem = &tWeaponData;
    tWeapon.pStatsEx = D2Common::Stats::StatsEx::AllocStatListEx(&tWeapon, 0, nullptr, nullptr);
    D2Common::Stats::StatsEx::D2AddStatToStatsListEx(tWeapon.pStatsEx, UNITSTAT_item_req_percent, -15, 0);

    D2UnitStrc tArmor = {};
    D2UnitDataItemStrc tArmorData = {};
    tArmor.eUnitType = UNIT_ITEM;
    tArmor.nClassId = 1;
    tArmor.nUnitGUID = 11;
    tArmor.pUnitData.pUnitDataItem = &tArmorData;
    tArmor.pStatsEx = D2Common::Stats::StatsEx::AllocStatListEx(&tArmor, 0, nullptr, nullptr);
    D2Common::Stats::StatsEx::D2AddStatToStatsListEx(tArmor.pStatsEx, UNITSTAT_item_req_percent, -15, 0);

    Check(D2Common::ITEMS::ITEMSGetEffectiveReqPercent(&tPlayer, &tWeapon) == -45, "req% player weapon adds stat 508");
    Check(D2Common::ITEMS::ITEMSGetEffectiveReqPercent(&tPlayer, &tArmor) == -15, "req% player armor never adds stat 508");
    Check(D2Common::ITEMS::ITEMSGetEffectiveReqPercent(&tMonster, &tWeapon) == -15, "req% non-player never adds stat 508");

    // requiresweapon check via CanUseSkill (0 = allowed, 2 = weapon requirement failed).
    static D2ExperienceTxt aExp[2] = {};
    aExp[0].Class[0] = 99;
    sgtDataTable.pTxtExperience = aExp;
    aSkills[391].charclass = -1;
    aSkills[391].restrict = 1;
    aSkills[391].aFlagBytes[1] = 0x5; // inTown | InGame
    D2SkillStrc tSkill = {};
    tSkill.pRecord = &aSkills[391];
    tSkill.nLevel = 1;
    tSkill.nOwnerGUID = -1;
    D2InventoryStrc* pInv = D2Common::INVENTORY::Inventory::CreatePlayerInventory(nullptr, &tPlayer);
    tPlayer.pInventory = pInv;
    (void)D2Common::INVENTORY::Inventory::GetItemByGridOffset(pInv, 4);

    Check(D2Common::Skills::CanUseSkill(&tPlayer, &tSkill) == 2, "requiresweapon blocks empty hands");
    pInv->pGrids[0].pGridCells[4] = &tArmor;
    Check(D2Common::Skills::CanUseSkill(&tPlayer, &tSkill) == 2, "requiresweapon blocks armor-only");
    pInv->pGrids[0].pGridCells[4] = &tWeapon;
    Check(D2Common::Skills::CanUseSkill(&tPlayer, &tSkill) == 0, "requiresweapon allows right-hand weapon");
    pInv->pGrids[0].pGridCells[4] = nullptr;
    pInv->pGrids[0].pGridCells[5] = &tWeapon;
    Check(D2Common::Skills::CanUseSkill(&tPlayer, &tSkill) == 0, "requiresweapon allows left-hand weapon");
    pInv->pGrids[0].pGridCells[5] = nullptr;
    D2Common::INVENTORY::Inventory::FreeInventory(pInv);
    tPlayer.pInventory = nullptr;

    WarlockTbls::Free();
    Check(D2Common::ITEMS::ITEMSGetEffectiveReqPercent(&tPlayer, &tWeapon) == -15, "req% v005 ignores stat 508");
    Check((int32_t)D2Common::Skills::EvalDescCalcValue(nullptr, 99, (eD2Skills)1048, 5) == 0, "mair (99) v005 returns 0");
    D2Common::Stats::StatsEx::FreeStatListEx(tPlayer.pStatsEx);
    D2Common::Stats::StatsEx::FreeStatListEx(tWeapon.pStatsEx);
    D2Common::Stats::StatsEx::FreeStatListEx(tArmor.pStatsEx);
    RemoveSidecars();
}

} // namespace

int main() {
    TestSequences();
    TestFormulasAndPassivesAndReq();
    printf("WarlockSkillsCommon: %d checks, %d failures\n", s_nChecks, s_nFailures);
    return s_nFailures ? 1 : 0;
}
