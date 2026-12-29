// The charm page's list of bonuses (D2Client/UI/ExtraPages.Bonuses.cpp), worded by the game's own tooltip code from made-up tables and texts.
// SPDX-License-Identifier: AGPL-3.0-or-later
#define __wrap__ZN6D2Lang8StrTable8strtable15GetLocaleStringEt OneTextForAll  // here each number has its own
#include "Source/StormMac/Win32Posix/Tests/RealmPage6World.h"
#undef __wrap__ZN6D2Lang8StrTable8strtable15GetLocaleStringEt

#include <malloc.h>

#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/UI/ExtraPages.h"
#include "Source/D2Client/Unit/Item.h"

namespace {
std::map<int, std::u16string> g_aTexts;
int g_nDescribed;  // how often the tooltip's code was asked
long g_nPieces;
int g_nTimeOfDay;
}  // namespace

extern "C" int32_t __wrap__ZN8D2Common11Environment28DrlgEnvGetPeriodOfDayFromActEP13D2DrlgActStrcPi(D2DrlgActStrc*, int32_t* pn) {
    *pn = 0;
    return g_nTimeOfDay;
}

extern "C" uint16_t* __wrap__ZN6D2Lang8StrTable8strtable15GetLocaleStringEt(uint16_t n) { return (uint16_t*)g_aTexts[n].c_str(); }
extern "C" int32_t __wrap_xp_has_player_pages() { return 1; }
extern "C" void __real__ZN8D2Client2UI9SkillDesc17BuildStatBuffDescEP10D2UnitStrcPtiijjji(D2UnitStrc*, uint16_t*, int32_t, int32_t, eD2States, eD2States, uint32_t, int32_t);
extern "C" void __wrap__ZN8D2Client2UI9SkillDesc17BuildStatBuffDescEP10D2UnitStrcPtiijjji(D2UnitStrc* p, uint16_t* pwsz, int32_t n, int32_t bUndead, eD2States e1,
                                                                                                      eD2States e2, uint32_t nFlags, int32_t bLine) {
    g_nDescribed++;
    __real__ZN8D2Client2UI9SkillDesc17BuildStatBuffDescEP10D2UnitStrcPtiijjji(p, pwsz, n, bUndead, e1, e2, nFlags, bLine);
}

// The game's own memory, of which mallinfo2 knows nothing: how many pieces are out.
extern "C" void* __real__ZN3Fog6Memory17AllocServerMemoryEP17D2PoolManagerStrcmPcii(D2PoolManagerStrc*, size_t, char*, int32_t, int32_t);
extern "C" void* __real__ZN3Fog6Memory19ReAllocServerMemoryEP17D2PoolManagerStrcPvmPcii(D2PoolManagerStrc*, void*, size_t, char*, int, int);
extern "C" BOOL __real__ZN3Fog6Memory16FreeServerMemoryEP17D2PoolManagerStrcPvPcii(D2PoolManagerStrc*, void*, char*, int32_t, int32_t);
extern "C" void* __wrap__ZN3Fog6Memory17AllocServerMemoryEP17D2PoolManagerStrcmPcii(D2PoolManagerStrc* p, size_t n, char* sz, int32_t nLine, int32_t nNull) {
    g_nPieces++;
    return __real__ZN3Fog6Memory17AllocServerMemoryEP17D2PoolManagerStrcmPcii(p, n, sz, nLine, nNull);
}
extern "C" void* __wrap__ZN3Fog6Memory19ReAllocServerMemoryEP17D2PoolManagerStrcPvmPcii(D2PoolManagerStrc* p, void* pOld, size_t n, char* sz, int nLine, int nUnused) {
    g_nPieces += !pOld;
    return __real__ZN3Fog6Memory19ReAllocServerMemoryEP17D2PoolManagerStrcPvmPcii(p, pOld, n, sz, nLine, nUnused);
}
extern "C" BOOL __wrap__ZN3Fog6Memory16FreeServerMemoryEP17D2PoolManagerStrcPvPcii(D2PoolManagerStrc* p, void* pOld, char* sz, int32_t nLine, int32_t nNull) {
    g_nPieces -= pOld != nullptr;
    return __real__ZN3Fog6Memory16FreeServerMemoryEP17D2PoolManagerStrcPvPcii(p, pOld, sz, nLine, nNull);
}

namespace {

namespace Pages = D2Client::UI::ExtraPages;
using Line = Pages::BonusLine;

constexpr int kNextText = 6000, kPerLevel = 220, kSkill = 107;

D2UnitStrc* Unit(uint32_t n) { return CUnit::UnitGetFromId((int)n, UNIT_ITEM); }

D2ItemStatCostTxt& Row(int nStat) { return D2Common::DATATBLS::MonsterTbls::sgtDataTable.pTxtItemStatCost[nStat]; }

int NewText(const char16_t* wsz) {
    static int s_n = kNextText;
    g_aTexts[s_n] = wsz;
    return s_n++;
}

// A stat with its line in a tooltip. nPriority: the higher, the further up.
void Describe(int nStat, int nPriority, int nFunction, int nValue, const char16_t* wsz) {
    auto& t = Row(nStat);
    t.descpriority = (short)nPriority, t.descfunc = (uint8_t)nFunction, t.descval = (char)nValue;
    t.descstrpos = t.descstrneg = (uint16_t)NewText(wsz);
}

void MakeTexts() {
    g_aTexts = {{0xf9e, u"\n"}, {0xf9b, u" "}, {0xfa2, u"+"}, {0xfa1, u"%"}, {0xf0c, u","}, {0xe1c, u"Adds %d fire damage\n"}, {0xe1d, u"Adds %d-%d fire damage\n"},
                {0xe24, u"Adds %d poison damage over %d seconds\n"}, {0xe25, u"Adds %d-%d poison damage over %d seconds\n"}};
    Describe(UNITSTAT_strength, 67, 1, 1, u"to Strength");
    Describe(UNITSTAT_dexterity, 65, 1, 1, u"to Dexterity");
    Describe(kStat, 10, 1, 1, u"to Something");
    Describe(kSkill, 81, 19, 0, u"+%d to a \u00ffc4Skill");
    Describe(kPerLevel, 50, 1, 1, u"to Life");
    Row(kPerLevel).op = 2, Row(kPerLevel).opParam = 3, Row(kPerLevel).opBase = UNITSTAT_level;
    const int nAll = NewText(u"All Resists");
    const char16_t* const awsz[] = {u"Fire Resist", u"Lightning Resist", u"Cold Resist", u"Poison Resist"};
    const int anResist[] = {UNITSTAT_fireresist, UNITSTAT_lightresist, UNITSTAT_coldresist, UNITSTAT_poisonresist};
    for (int i = 0; i < 4; i++) {
        Describe(anResist[i], 36 - i, 4, 2, awsz[i]);
        auto& t = Row(anResist[i]);
        t.dgrp = 2, t.dgrpfunc = 4, t.dgrpval = 2, t.dgrpstrpos = t.dgrpstrneg = (short)nAll;
    }
    for (const int nStat : {UNITSTAT_firemindam, UNITSTAT_firemaxdam, UNITSTAT_poisonmindam, UNITSTAT_poisonmaxdam, UNITSTAT_poisonlength}) {
        Describe(nStat, 100, 1, 1, u"not in words of its own");
    }
    auto& t = D2Common::DATATBLS::MonsterTbls::sgtDataTable;
    std::vector<std::pair<int, short>> a;
    for (int i = 0; i < kStats; i++) {
        if (Row(i).descfunc) {
            a.emplace_back(Row(i).descpriority, (short)i);
        }
    }
    std::sort(a.begin(), a.end());
    t.pItemStatCostDescPriority = Zeroed<short>(kStats);
    t.nItemStatCostDescPrioritySize = (int)a.size();
    for (size_t i = 0; i < a.size(); i++) {
        t.pItemStatCostDescPriority[i] = a[i].second;
    }
    t.pTxtUniqueItems[3].wNameStr = (uint16_t)NewText(u" \u00ffc4Laz\u00ffc;arus Notebook ");
    for (const int nClass : {kSmall, kTall, kWide}) {
        ItemTbls::ItemsGetSize()->pItems[nClass].wNameStr = (short)NewText(nClass == kSmall ? u"Small Charm" : nClass == kTall ? u"Tall Charm" : u"Wide Charm");
        ItemTbls::ItemsGetSize()->pItems[nClass].bNoDurability = 1;
    }
}

void Welcome() {
    std::vector<uint8_t> a = {0xec, 6, 0, 22, 0, 101, 0, 1, 0, 0, 1, '1', '.', '0', '.', '0'};
    a.resize(27);
    Give(a);
    Give({0xec, 6, 0, 14, 0, 103, 0, 0, 1, 1, 6, 16, 16, 0, 1, 0, 0, 10, 6});
    Check(Pages::IsReady(), "the page is not ready");
}

void Page(const char* szName, const std::function<void()>& fn) {
    Realm(szName, [&] {
        MakeTexts();
        Welcome();
        fn();
    });
}

// A charm that has nothing but these.
void Charm(uint32_t nGuid, int nX, int nY, std::vector<std::array<int, 3>> aStats, int nClass = kSmall, int nUnique = 3, int nPage = 6) {
    g_aThings[nGuid] = {nClass, nUnique, 1};
    Put(nGuid, nPage, nX, nY);
    auto* p = StatsEx::GetStatList(Unit(nGuid), STATE_none, 0x40);
    Check(p, "no list of its own");
    StatsEx::SetStatValue(p, (eD2UnitStat)kStat, 0, 0);
    for (const auto& t : aStats) {
        StatsEx::SetStatValue(p, (eD2UnitStat)t[0], t[1], (uint16_t)t[2]);
    }
}
void Need(int nClass, int nStrength) { ItemTbls::ItemsGetSize()->pItems[nClass].nReqStr = (short)nStrength; }
void Recalc() { D2Client::UNIT::RecalcAllEquippedItemsECX(g_pPlayer); }

using Lines = std::vector<std::string>;
// Each line with a letter for its kind: Name, name Off, Bonus, bonus off (X), Muted.
Lines Shown(bool bByCharm) {
    const Line* p = nullptr;
    const int n = Pages::ListBonuses(bByCharm, &p);
    Lines a;
    for (int i = 0; i < n; i++) {
        const auto* pEnd = std::find(p[i].wsz, std::end(p[i].wsz), 0);
        Check(pEnd != std::end(p[i].wsz), "a line without an end");
        a.push_back(std::string(1, "NOBXM"[p[i].eKind]) + ":" + std::string(p[i].wsz, pEnd));
    }
    return a;
}
void Is(bool bByCharm, const Lines& aWant, const char* sz) {
    const Lines a = Shown(bByCharm);
    std::string s;
    for (const std::string& t : a) {
        s += "\n      " + t;
    }
    Check(a == aWant, std::string(sz) + ", it says:" + s);
}

int CasesOfTheBonuses() {
    Case("nothing outside the realm and before the page is ready", Role::None, [] {
        for (const bool bRealm : {false, true}) {
            MakeWorld(bRealm);
            const Line* p = (const Line*)1;
            Check(!Pages::ListBonuses(false, &p) && !p && !Pages::ListBonuses(true, &p), "there are lines");
        }
    });
    Page("an empty page, and one with nothing that counts", [] {
        Is(false, {"M:No active charms"}, "the sum");
        Is(true, {"M:No active charms"}, "by charm");
        Need(kSmall, 90);
        Charm(100, 0, 0, {{UNITSTAT_strength, 5, 0}});
        Is(false, {"M:No active charms"}, "the sum of one that doesn't count");
        Is(true, {"O:Lazarus Notebook (inactive)", "X:  +5 to Strength"}, "one that doesn't count");
    });
    Page("the sum: per stat and parameter, only what counts, no zeros, in the tooltip's order", [] {
        Need(kTall, 90);
        Charm(100, 0, 0, {{UNITSTAT_dexterity, 10, 0}, {UNITSTAT_strength, 3, 0}, {kSkill, 1, 5}, {kStat, 4, 0}});
        Charm(101, 1, 0, {{UNITSTAT_dexterity, -7, 0}, {UNITSTAT_strength, 4, 0}, {kSkill, 2, 5}, {kSkill, 1, 6}, {kStat, -4, 0}});
        Charm(102, 2, 0, {{UNITSTAT_strength, 50, 0}}, kTall);
        Is(false, {"B:+1 to a Skill", "B:+3 to a Skill", "B:+7 to Strength", "B:+3 to Dexterity"}, "the sum");
    });
    Page("groups as in a tooltip: all resists, damage from and to, poison by its count", [] {
        const auto Resists = [](int n) {
            return std::vector<std::array<int, 3>>{{UNITSTAT_fireresist, n, 0}, {UNITSTAT_lightresist, n, 0}, {UNITSTAT_coldresist, n, 0}, {UNITSTAT_poisonresist, n, 0}};
        };
        Charm(100, 0, 0, Resists(10));
        Charm(101, 1, 0, Resists(5));
        Is(false, {"B:All Resists +15%"}, "the sum");
        Is(true, {"N:Lazarus Notebook", "B:  All Resists +10%", "N:Lazarus Notebook", "B:  All Resists +5%"}, "by charm");
        Charm(102, 2, 0, {{UNITSTAT_fireresist, 1, 0}, {UNITSTAT_firemindam, 5, 0}, {UNITSTAT_firemaxdam, 10, 0}});
        Charm(103, 3, 0, {{UNITSTAT_firemindam, 1, 0}, {UNITSTAT_firemaxdam, 2, 0}});
        Is(false, {"B:Adds 6-12 fire damage", "B:Fire Resist +16%", "B:Lightning Resist +15%", "B:Cold Resist +15%", "B:Poison Resist +15%"}, "one resist more");
        for (uint32_t n = 100; n < 104; n++) {
            Lift(n, ITEMFLAG_REMOVED);
        }
        // 2 a frame for 2 seconds, twice: twice as much in the same time.
        for (uint32_t n = 104; n < 106; n++) {
            Charm(n, (int)n - 104, 0, {{UNITSTAT_poisonmindam, 512, 0}, {UNITSTAT_poisonmaxdam, 512, 0}, {UNITSTAT_poisonlength, 50, 0}, {UNITSTAT_poison_count, 1, 0}});
        }
        Is(true, {"N:Lazarus Notebook", "B:  Adds 100 poison damage over 2 seconds", "N:Lazarus Notebook", "B:  Adds 100 poison damage over 2 seconds"}, "poison by charm");
        Is(false, {"B:Adds 200 poison damage over 2 seconds"}, "poison");
    });
    Page("by charm: row, then column, only the gold part, and the unidentified ones", [] {
        Charm(105, 0, 3, {{UNITSTAT_strength, 5, 0}});
        Charm(104, 4, 0, {{UNITSTAT_strength, 4, 0}});
        Charm(103, 2, 0, {{UNITSTAT_strength, 3, 0}, {UNITSTAT_dexterity, 3, 0}});
        Charm(200, 12, 0, {{UNITSTAT_strength, 100, 0}});
        Charm(201, 9, 5, {{UNITSTAT_strength, 100, 0}}, kTall);
        Charm(202, 0, 0, {{UNITSTAT_strength, 1, 0}}, kSmall, 3, 0);  // the bag
        g_aThings[203] = {kArmour, 0, 1};
        Put(203, 6, 5, 3);
        Is(true, {"N:Lazarus Notebook", "B:  +3 to Strength", "B:  +3 to Dexterity", "N:Lazarus Notebook", "B:  +4 to Strength", "N:Lazarus Notebook", "B:  +5 to Strength"}, "in order");
        Is(false, {"B:+12 to Strength", "B:+3 to Dexterity"}, "their sum");
        for (const uint32_t n : {103u, 104u}) {
            Items::EditItemDataItemFlag(Unit(n), ITEMFLAG_IDENTIFIED, 0);
            Recalc();
            Check(!Pages::IsCounting(Unit(n)), "an unidentified charm counts");
            Is(false, {"B:+" + std::to_string(n == 103 ? 9 : 5) + " to Strength", n == 103 ? "M:1 unidentified item" : "M:2 unidentified items"}, "the sum");
        }
        Is(true, {"O:Small Charm (inactive)", "M:  Unidentified", "O:Small Charm (inactive)", "M:  Unidentified", "N:Lazarus Notebook", "B:  +5 to Strength"}, "unidentified");
        Lift(105, ITEMFLAG_REMOVED);
        Is(false, {"M:2 unidentified items"}, "nothing else");
    });
    Page("made anew only when something has changed", [] {
        Charm(100, 0, 0, {{UNITSTAT_strength, 5, 0}, {kPerLevel, 8, 0}});
        Charm(101, 1, 0, {{UNITSTAT_strength, 5, 0}}, kTall);
        const auto Asked = [](const char* sz, int nSum, int nEach) {
            const int nWas = g_nDescribed;
            Shown(false);
            const int nMiddle = g_nDescribed;
            Shown(true);
            Check(nMiddle - nWas == nSum && g_nDescribed - nMiddle == nEach, std::string(sz) + ": asked " + std::to_string(nMiddle - nWas) + " and " + std::to_string(g_nDescribed - nMiddle));
        };
        Asked("at first", 1, 2);
        Is(false, {"B:+10 to Strength", "B:+50 to Life"}, "at level 50");
        for (int i = 0; i < 100; i++) {
            Asked("nothing new", 0, 0);
        }
        Charm(300, 5, 5, {}, kSmall, 3, 0);
        Asked("a charm in the bag", 0, 0);
        StatsEx::SetUnitStat(g_pPlayer, UNITSTAT_level, 60, 0);
        Asked("a level", 1, 2);
        Is(false, {"B:+10 to Strength", "B:+60 to Life"}, "at level 60");
        Need(kTall, 90);
        Recalc();
        Asked("one stops counting", 1, 2);
        Is(false, {"B:+5 to Strength", "B:+60 to Life"}, "without it");
        Put(100, 6, 3, 0);
        Asked("a move", 1, 2);
        StatsEx::SetStatValue(StatsEx::GetStatList(Unit(100), STATE_none, 0x40), UNITSTAT_strength, 6, 0);
        Asked("a stat", 1, 2);
        Lift(101, ITEMFLAG_REMOVED);
        Asked("one is gone", 1, 1);
        Lift(100, ITEMFLAG_REMOVED);
        Is(false, {"M:No active charms"}, "all gone");
        Asked("still none", 0, 0);
    });
    Page("made anew in another game, though its items have the same numbers, and with the time of day where a bonus goes with it", [] {
        Charm(100, 0, 0, {{UNITSTAT_strength, 5, 0}});
        const auto Asked = [](const char* sz, int nWant) {
            const int nWas = g_nDescribed;
            Shown(true);
            Check(g_nDescribed - nWas == nWant, std::string(sz) + ": asked " + std::to_string(g_nDescribed - nWas));
        };
        Asked("at first", 1);
        Asked("nothing new", 0);
        Pages::Reset();
        Welcome();
        Asked("another game", 1);
        D2Client::GAME::Game::sgpDrlgAct = (D2DrlgActStrc*)&g_nTimeOfDay;  // only looked at by the function below
        g_nTimeOfDay = 1;
        Asked("no bonus goes with the time", 0);
        Row(kPerLevel).descfunc = 17;
        Charm(101, 1, 0, {{kPerLevel, 8, 0}});
        Asked("a bonus that does", 2);
        Asked("the same time", 0);
        g_nTimeOfDay = 2;
        Asked("another time", 2);
        D2Client::GAME::Game::sgpDrlgAct = nullptr;
    });
    Page("no line is too long, and there may be any number of stats", [] {
        const std::u16string sLong(110, u'x');
        g_aTexts[Row(UNITSTAT_strength).descstrpos] = sLong;
        D2Common::DATATBLS::MonsterTbls::sgtDataTable.pTxtUniqueItems[3].wNameStr = (uint16_t)NewText(std::u16string(200, u'n').c_str());
        Need(kTall, 90);
        Charm(100, 0, 0, {{UNITSTAT_strength, 1, 0}});
        Charm(101, 1, 0, {}, kTall);
        const std::string sName(118 - 2, 'n');
        const Lines a = Shown(true);
        Check(a.size() == 3 && a[0] == "N:" + std::string(127, 'n') && a[1] == "B:  +1 " + std::string(110, 'x') && a[2] == "O:" + sName + " (inactive)", "names are cut elsewhere");
        for (uint32_t n = 102; n < 110; n++) {
            Charm(n, (int)n - 100, 0, {});
            auto* p = StatsEx::GetStatList(Unit(n), STATE_none, 0x40);
            for (int i = 0; i < 500; i++) {
                StatsEx::SetStatValue(p, (eD2UnitStat)kSkill, 1000 + i, (uint16_t)i);
            }
        }
        const Lines aSum = Shown(false);
        Check(aSum.size() == 501 && aSum[0] == "B:+11992 to a Skill" && aSum[499] == "B:+8000 to a Skill", "not all of the sum: " + std::to_string(aSum.size()) + ", " + aSum[0]);
        Check(Shown(true).size() == 3 + 8 * 501, "not all by charm");
        StatsEx::SetStatValue(StatsEx::GetStatList(Unit(102), STATE_none, 0x40), UNITSTAT_dexterity, INT_MAX, 0);
        StatsEx::SetStatValue(StatsEx::GetStatList(Unit(103), STATE_none, 0x40), UNITSTAT_dexterity, INT_MAX, 0);
        Check(Shown(false).back().substr(0, 5) == "B:+21", "a sum past its end");
    });
    Page("no leak", [] {
        Charm(100, 0, 0, {{UNITSTAT_strength, 5, 0}, {UNITSTAT_dexterity, 5, 0}});
        const auto Turn = [](int n) {
            for (int i = 0; i < n; i++) {
                StatsEx::SetStatValue(StatsEx::GetStatList(Unit(100), STATE_none, 0x40), UNITSTAT_strength, 5 + i % 2, 0);
                Shown(false);
                Shown(true);
            }
        };
        Turn(10);
        const size_t nWas = mallinfo2().uordblks;
        const int nAsked = g_nDescribed;
        const long nPieces = g_nPieces;
        Turn(1000);
        Check(g_nDescribed == nAsked + 2000, "not made anew");
        const long nMore = (long)(mallinfo2().uordblks - nWas);
        Check(g_nPieces == nPieces, std::to_string(g_nPieces - nPieces) + " pieces of the game's memory are left");
        Check(nMore < 10000, std::to_string(nMore) + " bytes are left");
    });
    return g_nFailures;
}

}  // namespace

int main() {
    MakeStart();
    const int nFailures = CasesOfTheBonuses();
    printf("%d failed\n", nFailures);
    fflush(nullptr);
    _exit(nFailures ? 1 : 0);
}
