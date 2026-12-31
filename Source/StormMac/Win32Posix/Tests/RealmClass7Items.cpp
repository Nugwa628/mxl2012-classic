// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Headers/d2_platform.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitDataItemStrc.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/ItemTbls.h"
#include "Source/D2Common/DataTbls/MonsterTbls.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/Stats/StatsEx.h"
#include "Source/D2Game/Game/CCmd.h"
#include "Source/D2Game/Game/Clients.h"
#include "Source/D2Game/Game/Server.h"
#include "Source/Fog/Memory.h"

namespace Items = D2Common::ITEMS::Items;
namespace ItemTbls = D2Common::DATATBLS::ItemTbls;
namespace MonsterTbls = D2Common::DATATBLS::MonsterTbls;
namespace StatsEx = D2Common::Stats::StatsEx;
namespace Server = D2Game::GAME::Server;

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

constexpr int kType = 1, kNoRowType = 9, kTypes = 4;
constexpr int kStats = 400, kSkills = 4, kSkill = 1, kNpc = 7;
constexpr int kCost = 1000;

D2ItemTypesTxt s_aTypes[kTypes];
uint32_t s_aEquiv[16 * 4];
D2ItemsTxt s_aItems[2];
D2ItemStatCostTxt s_aStatCost[kStats];
D2SkillsTxt s_aSkills[kSkills];
D2NpcTxt s_aNpc[1];

void MakeTables() {
    auto& t = MonsterTbls::sgtDataTable;
    Items::sgptDataTable = &t;
    t.nTxtItemTypesSize = kTypes;
    t.pTxtItemTypes = s_aTypes;
    t.nItemTypesEquivRowDwords = 4;
    t.pTxtItemTypesUnknown = s_aEquiv;
    t.nTxtItemStatCostSize = kStats;
    t.pTxtItemStatCost = s_aStatCost;
    for (int i = 0; i < kStats; i++) s_aStatCost[i].stat = (uint16_t)i;
    t.nTxtSkillsCount = kSkills;
    t.pTxtSkills = s_aSkills;
    s_aSkills[kSkill].costmult = 1024;
    s_aSkills[kSkill].costadd = 100;
    t.nTxtNpcSize = 1;
    t.pTxtNpc = s_aNpc;
    s_aNpc[0].npc = kNpc;
    s_aNpc[0].sellMult = s_aNpc[0].buyMult = s_aNpc[0].repMult = 1024;
    s_aNpc[0].maxBuy[0] = 1000000;
    ItemTbls::ItemsGetSize()->nSize = 2;
    ItemTbls::ItemsGetSize()->pItems = s_aItems;
    s_aItems[0].wType = kType;
    s_aItems[0].dwCost = kCost;
    s_aItems[1].wType = kNoRowType;
    s_aItems[1].dwCost = kCost;
}

void SetType(uint8_t nClass, uint8_t nStaffMods) {
    s_aTypes[kType]._class = (char)nClass;
    s_aTypes[kType].staffmods = nStaffMods;
}

struct Item {
    D2UnitStrc tUnit;
    D2UnitDataItemStrc tData;

    explicit Item(int nLine) {
        memset((void*)&tUnit, 0, sizeof(tUnit));
        memset((void*)&tData, 0, sizeof(tData));
        tUnit.eUnitType = UNIT_ITEM;
        tUnit.nClassId = nLine;
        tUnit.pUnitData.pUnitDataItem = &tData;
        tData.eQuality = QUALITY_NORMAL;
    }
};

void blank_class_is_none() {
    SetType(0xFF, 0xFF);
    Item tItem(0);
    Item tNoRow(1);
    D2UnitStrc tPlayer;
    memset((void*)&tPlayer, 0, sizeof(tPlayer));
    for (D2UnitStrc* pUnit : { &tItem.tUnit, &tNoRow.tUnit, &tPlayer, (D2UnitStrc*)nullptr }) {
        Check(Items::ItemTypesGetClass(pUnit) == CLASS_NONE, "no class");
        Check(!Items::ItemTypesCheckClass(pUnit), "not a class item");
        Check(Items::GetTxtItemTypesStaffmods(pUnit) == CLASS_NONE, "no staffmods");
    }
    Check(!Items::CheckIfHasClass(0), "blank row has no class");
    SetType(PLAYER_CLASS_COUNT, 0xFF);
    Check(Items::ItemTypesGetClass(&tItem.tUnit) == CLASS_NONE && !Items::ItemTypesCheckClass(&tItem.tUnit), "past the last class");
}

void class_7_item_is_class_7() {
    SetType(CLASS_WARLOCK, CLASS_WARLOCK);
    Item tItem(0);
    Check(Items::ItemTypesGetClass(&tItem.tUnit) == CLASS_WARLOCK, "class 7");
    Check(Items::ItemTypesCheckClass(&tItem.tUnit), "a class item");
    Check(Items::CheckIfHasClass(0), "the row has a class");
    Check(Items::GetTxtItemTypesStaffmods(&tItem.tUnit) == CLASS_WARLOCK, "class 7 staffmods");
}

int BuyPrice(int nLine, int nSkillLevel) {
    D2UnitStrc tPlayer;
    memset((void*)&tPlayer, 0, sizeof(tPlayer));
    Item tItem(nLine);
    StatsEx::AllocStatListEx(&tItem.tUnit, 0, nullptr, nullptr);
    if (nSkillLevel) StatsEx::SetUnitStat(&tItem.tUnit, UNITSTAT_item_singleskill, nSkillLevel, kSkill);
    return Items::CalcTransactionCost(&tPlayer, &tItem.tUnit, 0, nullptr, kNpc, 1);
}

// 1000 + costadd 100 + 1000 * costmult 1024 / 4096, at skill level 1.
void blank_staffmods_price_is_unchanged() {
    SetType(0xFF, 0xFF);
    Check(BuyPrice(0, 0) == kCost, "no skill, no staffmod price");
    Check(BuyPrice(0, 1) == 1350, "blank staffmods still take the price path");
    Check(BuyPrice(1, 1) == kCost, "no item type row, no price path");
    SetType(CLASS_WARLOCK, CLASS_WARLOCK);
    Check(BuyPrice(0, 1) == 1350 / 4, "class 7 staffmods are priced, and a class item is bought at a quarter");
}

int InitChecks(uint8_t nClass) {
    D2GSMsg67GameLogonSPStrc tMsg;
    memset(&tMsg, 0, sizeof(tMsg));
    strcpy(tMsg.szGameName, "game");
    strcpy(tMsg.szCharName, "hero");
    tMsg.ePlayerClass = nClass;
    tMsg.eArenaFlags = ARENAFLAG_ClientUpdate;
    return Server::InitGameChecks(1, &tMsg);
}

void offline_host_refuses_class_7() {
    Check(InitChecks(CLASS_AMAZON), "class 0 joins");
    Check(InitChecks(CLASS_ASSASSIN), "class 6 joins");
    Check(!InitChecks(CLASS_WARLOCK), "class 7 is refused");
    Check(!InitChecks(CLASS_NONE), "no class is refused");
}

struct Case {
    const char* szName;
    void (*fnRun)();
};

#define CASE(name) { #name, name }
const Case kCases[] = {
    CASE(blank_class_is_none),
    CASE(class_7_item_is_class_7),
    CASE(blank_staffmods_price_is_unchanged),
    CASE(offline_host_refuses_class_7),
};

} // namespace

// Stand in for a connected client: InitGameChecks asks both before it looks at the class.
BOOL __fastcall __wrap__ZN6D2Game4GAME7Clients23GetPlayerNameByClientIdEiPc(int32_t, char* szName)
    __asm__("__wrap__ZN6D2Game4GAME7Clients23GetPlayerNameByClientIdEiPc");
BOOL __fastcall __wrap__ZN6D2Game4GAME7Clients23GetPlayerNameByClientIdEiPc(int32_t, char* szName) {
    strcpy(szName, "hero");
    return 1;
}

BOOL __fastcall __wrap__ZN6D2Game4GAME7Clients19IsCharacterNameFreeEPcS2_(char*, char*)
    __asm__("__wrap__ZN6D2Game4GAME7Clients19IsCharacterNameFreeEPcS2_");
BOOL __fastcall __wrap__ZN6D2Game4GAME7Clients19IsCharacterNameFreeEPcS2_(char*, char*) {
    return 1;
}

int main() {
    Fog::Memory::InitMemoryManagers(nullptr);
    Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);
    MakeTables();
    for (const Case& tCase : kCases) {
        s_szCase = tCase.szName;
        const int nBefore = s_nFailures;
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
