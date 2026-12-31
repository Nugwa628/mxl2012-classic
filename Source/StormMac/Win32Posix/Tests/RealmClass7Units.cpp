// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Headers/d2_platform.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "Source/D2Common/Composit/Composit.h"
#include "Source/D2Common/D2CharStatsTxt.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2SkillStrc.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/Merc.h"
#include "Source/D2Common/Skills/Skills.h"
#include "Source/D2Common/Units/Units.h"

namespace D2Common::Units {
extern uint32_t gaClassWeaponFrameBonus[14 * PLAYER_CLASS_COUNT];
}

namespace Composit = D2Common::COMPOSIT::Composit;
namespace Merc = D2Common::Merc;
namespace Skills = D2Common::Skills;
namespace Units = D2Common::Units;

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

// The 14 x 7 table as it was before class 7.
const uint32_t kOldFrameBonus[14][7] = {
    { 1, 1, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
    { 2, 2, 0, 0, 0, 0, 0 },
    { 2, 2, 0, 0, 0, 0, 0 },
    { 2, 2, 0, 0, 0, 0, 0 },
    { 2, 2, 0, 0, 0, 0, 0 },
    { 2, 2, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

uint32_t UnarmedAttackBonus(int nClass) {
    D2UnitStrc tUnit;
    memset((void*)&tUnit, 0, sizeof(tUnit));
    tUnit.eUnitType = UNIT_PLAYER;
    tUnit.nClassId = nClass;
    tUnit.eAnimMode.ePlayerMode = eD2PlayerAnimMode_ns::Attack1;
    return Units::GetFrameBonus(&tUnit);
}

void frame_bonus_same_for_old_classes() {
    for (int nWeapon = 0; nWeapon < 14; nWeapon++) {
        for (int nClass = 0; nClass < 7; nClass++) {
            Check(Units::gaClassWeaponFrameBonus[nWeapon * PLAYER_CLASS_COUNT + nClass] == kOldFrameBonus[nWeapon][nClass], "entry");
        }
    }
    for (int nClass = 0; nClass < 7; nClass++) {
        Check(UnarmedAttackBonus(nClass) == kOldFrameBonus[0][nClass], "through GetFrameBonus");
    }
}

void frame_bonus_class_7_is_0() {
    for (int nWeapon = 0; nWeapon < 14; nWeapon++) {
        Check(Units::gaClassWeaponFrameBonus[nWeapon * PLAYER_CLASS_COUNT + CLASS_WARLOCK] == 0, "entry");
    }
    Check(UnarmedAttackBonus(CLASS_WARLOCK) == 0, "through GetFrameBonus");
}

void every_class_has_an_inventory_record() {
    const int anRecord[PLAYER_CLASS_COUNT] = { 0, 1, 2, 3, 4, 14, 15, 2 };
    D2UnitStrc tUnit;
    memset((void*)&tUnit, 0, sizeof(tUnit));
    tUnit.eUnitType = UNIT_PLAYER;
    for (int nClass = 0; nClass < PLAYER_CLASS_COUNT; nClass++) {
        tUnit.nClassId = nClass;
        Check(Units::GetInventoryRecordId(&tUnit, 0, TRUE) == anRecord[nClass], "record");
    }
}

void sequence_24_and_255_are_null() {
    for (int nSequence : { 24, 255 }) {
        D2SkillsTxt tTxt;
        D2SkillStrc tSkill;
        D2SkillListStrc tList;
        D2UnitStrc tUnit;
        memset((void*)&tTxt, 0, sizeof(tTxt));
        memset((void*)&tSkill, 0, sizeof(tSkill));
        memset((void*)&tList, 0, sizeof(tList));
        memset((void*)&tUnit, 0, sizeof(tUnit));
        tTxt.seqnum = (char)nSequence;
        tSkill.pRecord = &tTxt;
        tList.pCurrentSkill = &tSkill;
        tUnit.eUnitType = UNIT_PLAYER;
        tUnit.pSkillsList = &tList;
        Check(!Merc::GetSequenceTxt(&tUnit), "no sequence past the table");
    }
}

D2DataTableTxtStrc s_tTables;

void composite_without_row_uses_row_0() {
    static D2CharStatsTxt aRows[7];
    memset(aRows, 0, sizeof(aRows));
    memcpy(aRows[0].basewclass, "hth ", 4);
    memcpy(aRows[1].basewclass, "stf ", 4);
    memset((void*)&s_tTables, 0, sizeof(s_tTables));
    s_tTables.pTxtCharStats = aRows;
    s_tTables.nTxtCharStatsSize = 7;
    D2DataTableTxtStrc* pOld = D2Common::ITEMS::Items::sgptDataTable;
    D2Common::ITEMS::Items::sgptDataTable = &s_tTables;

    D2UnitStrc tUnit;
    memset((void*)&tUnit, 0, sizeof(tUnit));
    int32_t nIndex = -1;
    Check(Composit::ResolveWeaponClass(&tUnit, UNIT_PLAYER, 1, 1, nullptr, &nIndex) == *(uint32_t*)aRows[1].basewclass, "a class with a row keeps it");
    for (int nClass : { -1, (int)CLASS_WARLOCK, 255 }) {
        Check(Composit::ResolveWeaponClass(&tUnit, UNIT_PLAYER, nClass, 1, nullptr, &nIndex) == *(uint32_t*)aRows[0].basewclass, "row 0");
    }

    D2Common::ITEMS::Items::sgptDataTable = pOld;
}

void skill_without_class_is_none() {
    static D2SkillsTxt aSkills[3];
    memset((void*)aSkills, 0, sizeof(aSkills));
    aSkills[0].charclass = -1;
    aSkills[1].charclass = CLASS_WARLOCK;
    aSkills[2].charclass = 2;
    memset((void*)&s_tTables, 0, sizeof(s_tTables));
    s_tTables.pTxtSkills = aSkills;
    s_tTables.nTxtSkillsCount = 3;
    D2DataTableTxtStrc* pOld = D2Common::ITEMS::Items::sgptDataTable;
    D2Common::ITEMS::Items::sgptDataTable = &s_tTables;

    for (int nSkill : { -1, 0, 3 }) {
        int nClass = -1;
        Check(!Skills::GetCharClassFromSkillIdValidated(nSkill, &nClass) && nClass == CLASS_NONE, "validated: none");
        Check(Skills::GetCharClassFromSkillId(nSkill) == CLASS_NONE, "plain: none");
    }
    for (int nSkill : { 1, 2 }) {
        int nClass = -1;
        Check(Skills::GetCharClassFromSkillIdValidated(nSkill, &nClass) && nClass == aSkills[nSkill].charclass, "validated: the skill's class");
        Check(Skills::GetCharClassFromSkillId(nSkill) == aSkills[nSkill].charclass, "plain: the skill's class");
    }

    D2Common::ITEMS::Items::sgptDataTable = pOld;
}

struct Case {
    const char* szName;
    void (*fnRun)();
};

#define CASE(name) { #name, name }
const Case kCases[] = {
    CASE(frame_bonus_same_for_old_classes),
    CASE(frame_bonus_class_7_is_0),
    CASE(sequence_24_and_255_are_null),
    CASE(every_class_has_an_inventory_record),
    CASE(composite_without_row_uses_row_0),
    CASE(skill_without_class_is_none),
};

} // namespace

int main() {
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
