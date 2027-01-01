// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Headers/d2_platform.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "Source/D2Client/D2IniConfigStrc.h"
#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/Skills/Skills.h"
#include "Source/D2Client/UI/Text.h"
#include "Source/D2Client/Unit/Missile.h"
#include "Source/D2Client/Unit/UnitSnd.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2DynamicPathStrc.h"
#include "Source/D2Common/D2MissilesTxt.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/MonsterTbls.h"
#include "Source/D2Common/Path/DynamicPath.h"
// The test fills an ItemTables by hand; loading one takes every table file.
#define private public
#include "Source/StormMac/Win32Posix/ItemTables.h"
#undef private
#include "Source/StormMac/Win32Posix/ItemCheck.h"

extern eD2PlayerClassID nD2PlayerClassID;

namespace MonsterTbls = D2Common::DATATBLS::MonsterTbls;
namespace Check7 = Win32Posix::Check;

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

std::vector<std::pair<uint32_t, int32_t>> s_aStats;
std::string s_sHover;
D2HoverTextStrc s_tHover;

struct Unit {
    D2UnitStrc tUnit;
    D2DynamicPathStrc tPath;

    Unit(eD2UnitType eType, int nClassId, bool bPath) {
        memset((void*)&tUnit, 0, sizeof(tUnit));
        memset((void*)&tPath, 0, sizeof(tPath));
        tUnit.eUnitType = eType;
        tUnit.nClassId = nClassId;
        if (bPath) tUnit.pPath.pDynamicPath = &tPath;
    }
};

void null_missile_do_func_returns() {
    static D2MissilesTxt tMissile;
    memset((void*)&tMissile, 0, sizeof(tMissile));
    memset(tMissile.aFlagBytes, 0xff, sizeof(tMissile.aFlagBytes));
    tMissile.nCltDoFunc = 90;  // inside the table, no function
    D2MissilesTxt* pOld = MonsterTbls::sgtDataTable.pTxtMissiles;
    const int nOld = MonsterTbls::sgtDataTable.nTxtMissilesSize;
    MonsterTbls::sgtDataTable.pTxtMissiles = &tMissile;
    MonsterTbls::sgtDataTable.nTxtMissilesSize = 1;
    Unit tMissileUnit(UNIT_MISSILE, 0, false);
    D2Client::UNIT::Missile::ClientFrameUpdate(&tMissileUnit.tUnit);
    Check(true, "returned");
    MonsterTbls::sgtDataTable.pTxtMissiles = pOld;
    MonsterTbls::sgtDataTable.nTxtMissilesSize = nOld;
}

void progressive_func_out_of_range_is_skipped() {
    static D2SkillsTxt tSkill;
    memset((void*)&tSkill, 0, sizeof(tSkill));
    memset(tSkill.aFlagBytes, 0xff, sizeof(tSkill.aFlagBytes));
    tSkill.cltprgfunc[0] = 0x7fff;
    tSkill.cltprgfunc[1] = -1;
    tSkill.cltprgfunc[2] = -1;
    D2SkillsTxt* pOld = MonsterTbls::sgtDataTable.pTxtSkills;
    const int nOldSkills = MonsterTbls::sgtDataTable.nTxtSkillsCount;
    const int nOldStates = MonsterTbls::sgtDataTable.nTxtStatesSize;
    const int nOldStats = MonsterTbls::sgtDataTable.nTxtItemStatCostSize;
    MonsterTbls::sgtDataTable.pTxtSkills = &tSkill;
    MonsterTbls::sgtDataTable.nTxtSkillsCount = 1;
    MonsterTbls::sgtDataTable.nTxtStatesSize = 1;
    MonsterTbls::sgtDataTable.nTxtItemStatCostSize = 1;
    Unit tPlayer(UNIT_PLAYER, CLASS_WARLOCK, true);
    D2Common::PATH::DynamicPath::SetSP1(&tPlayer.tPath, 10, 10);
    s_aStats.clear();
    D2Client::SKILLS::Skills::ExecuteClientProgressWithAura(&tPlayer.tUnit, nullptr, 0, 1, 0, 0, 3);
    Check(s_aStats.size() == 1 && s_aStats[0].second == 3, "no step ran, only the final progress stat");
    MonsterTbls::sgtDataTable.pTxtSkills = pOld;
    MonsterTbls::sgtDataTable.nTxtSkillsCount = nOldSkills;
    MonsterTbls::sgtDataTable.nTxtStatesSize = nOldStates;
    MonsterTbls::sgtDataTable.nTxtItemStatCostSize = nOldStats;
}

void class_7_footstep_does_not_halt() {
    Unit tPlayer(UNIT_PLAYER, CLASS_WARLOCK, true);
    Unit tNecromancer(UNIT_PLAYER, CLASS_NECROMANCER, true);
    const int32_t nSound = D2Client::UNIT::UnitSnd::GetFootstepSound(&tPlayer.tUnit, 0);
    Check(nSound != 0 && nSound == D2Client::UNIT::UnitSnd::GetFootstepSound(&tNecromancer.tUnit, 0), "the Necromancer's footstep");
}

void class_7_speech_does_not_overrun() {
    Unit tPlayer(UNIT_PLAYER, CLASS_WARLOCK, false);
    s_sHover.clear();
    D2Client::UI::Text::SetUnitOverheadFromSoundTable(&tPlayer.tUnit, 0xc25);  // the Necromancer's first line, string 0x42d
    Check(s_sHover == "\xff\xff" "1069", "the Necromancer's text");
    Check(tPlayer.tUnit.pHoverText == &s_tHover, "set over the unit");
}

void join_class_is_7() {
    static D2IniConfigStrc tIni;
    memset((void*)&tIni, 0, sizeof(tIni));
    const eD2PlayerClassID nOld = nD2PlayerClassID;
    tIni.eCTEMP_eD2PlayerClassID = CLASS_WARLOCK;
    nD2PlayerClassID = CLASS_AMAZON;
    D2Client::GAME::Game::PlayerClass(&tIni);
    Check(nD2PlayerClassID == CLASS_WARLOCK, "class 7 before the join");
    tIni.eCTEMP_eD2PlayerClassID = CLASS_AMAZON;
    tIni.bASSASSIN = true;
    D2Client::GAME::Game::PlayerClass(&tIni);
    Check(nD2PlayerClassID == CLASS_ASSASSIN, "the old classes still come from their flags");
    nD2PlayerClassID = nOld;
}

void ear_of_class_7_is_valid() {
    std::vector<uint8_t> aBytes;
    size_t nBit = 0;
    auto Put = [&](uint32_t nValue, int nBits) {
        for (int i = 0; i < nBits; i++, nBit++) {
            if (nBit % 8 == 0) aBytes.push_back(0);
            aBytes[nBit / 8] |= (uint8_t)((nValue >> i & 1) << (nBit % 8));
        }
    };
    Put(0x4D4A, 16);
    Put(0x10 | 0x10000 | 0x200000, 32);  // identified, ear, compact
    Put(101, 10);
    Put(0, 3);  // stored
    Put(0, 4);
    Put(0, 4);
    Put(0, 4);
    Put(1, 3);  // page 0
    Put(CLASS_WARLOCK, 3);
    Put(1, 7);  // level
    for (const char* p = "Hexer"; *p; p++) Put(*p, 7);
    Put(0, 7);
    Put(0, 1);  // no realm data

    Check7::ItemTables tTables;
    tTables.m_pRows = std::make_unique<Check7::TableRows>();
    Check7::ItemRow tEar = {};
    tEar.nCode = 0x20726165;
    tEar.nVersion = 100;
    tEar.nWidth = tEar.nHeight = 1;
    tEar.bCompact = true;
    tTables.m_pRows->aItems = { tEar };
    tTables.m_pRows->aItemsByCode = { { tEar.nCode, 0 } };
    Check7::ItemFacts tFacts = {};
    Check7::Fault tFault = { "", 0 };
    const bool bOk = Check7::CheckItem(aBytes.data(), aBytes.size(), tTables, &tFacts, &tFault);
    Check(bOk && tFacts.nCode == tEar.nCode && tFacts.nBytes == aBytes.size(), tFault.szRule);
}

struct Case {
    const char* szName;
    void (*fnRun)();
};

#define CASE(name) { #name, name }
const Case kCases[] = {
    CASE(null_missile_do_func_returns),
    CASE(progressive_func_out_of_range_is_skipped),
    CASE(class_7_footstep_does_not_halt),
    CASE(class_7_speech_does_not_overrun),
    CASE(join_class_is_7),
    CASE(ear_of_class_7_is_valid),
};

} // namespace

// What the cases would otherwise need a running game for.
extern "C" {

D2UnitStrc* __wrap__ZN8D2Client4UNIT5CUnit22GetConfirmedTargetUnitEP10D2UnitStrc(D2UnitStrc*) { return nullptr; }

void __wrap__ZN8D2Common5Units27SetTargetUnitForDynamicUnitEP10D2UnitStrcS2_(D2UnitStrc*, D2UnitStrc*) {}

D2StatListExStrc* __wrap__ZN8D2Common5Stats7StatsEx15GetStatsByStateEP10D2UnitStrcj(D2UnitStrc*, uint32_t) {
    static int s_nList;
    return (D2StatListExStrc*)&s_nList;
}

void __wrap__ZN8D2Common5Stats7StatsEx22D2AddStatToStatsListExEP16D2StatListExStrcjit(D2StatListExStrc*, uint32_t nStat, int32_t nValue, uint16_t) {
    s_aStats.push_back({ nStat, nValue });
}

void __wrap__ZN8D2Common6Skills20GetStateTransformGfxEP10D2UnitStrcPjPiS4_Pci(D2UnitStrc*, uint32_t*, int*, int*, char*, int32_t) {}

uint32_t __wrap__ZN6D2Lang8StrTable8strtable15GetLanguageCodeEv() { return 6; }

D2HoverTextStrc* __wrap__ZN8D2Common4Chat5AllocEP17D2PoolManagerStrcPci(D2PoolManagerStrc*, char* szText, int) {
    s_sHover = szText;
    return &s_tHover;
}

void __wrap__ZN8D2Common4Chat15SetLanguageCodeEP15D2HoverTextStrch(D2HoverTextStrc*, uint8_t) {}

}

int main() {
    for (const Case& tCase : kCases) {
        s_szCase = tCase.szName;
        const int nBefore = s_nFailures;
        printf("run  %s\n", tCase.szName);
        fflush(stdout);
        tCase.fnRun();
        printf("%s %s\n", s_nFailures == nBefore ? "ok  " : "FAIL", tCase.szName);
    }
    if (s_nFailures) {
        fprintf(stderr, "FAILED: %d of %d checks\n", s_nFailures, s_nChecks);
        return 1;
    }
    printf("PASS: %d checks\n", s_nChecks);
    return 0;
}
