// The charm page's list of bonuses (ExtraPages.h). Ours, not reconstructed.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The words, the groups and their order are the game's tooltip's: for the sum it describes a made-up unit that has the added stats.
#include "Source/D2Client/UI/ExtraPages.h"

#if D2_BACKEND_POSIX

#include <algorithm>
#include <climits>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/UI/Inv.h"
#include "Source/D2Client/UI/SkillDesc.h"
#include "Source/D2Client/Unit/Player.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2UnitDataItemStrc.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/ItemStats.h"
#include "Source/D2Common/Environment.h"
#include "Source/D2Common/Inventory/CharmPage.h"
#include "Source/D2Common/Inventory/Inventory.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/Stats/StatsEx.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Common/Units/Units.inline.h"
#include "Source/D2Headers/D2UnitAccess.h"
#include "Source/D2Headers/d2_enums.h"

namespace D2Client::UI::ExtraPages {

namespace {

namespace CharmPage = D2Common::INVENTORY::CharmPage;
namespace Inventory = D2Common::INVENTORY::Inventory;
namespace Items = D2Common::ITEMS::Items;
namespace StatsEx = D2Common::Stats::StatsEx;
using Text = std::u16string;

constexpr uint32_t kItemStats = 0x40;  // the list of an item's own properties
constexpr eD2States kLists[] = {STATE_none, STATE_runeword};  // those the tooltip describes
constexpr size_t kMostLine = std::size(BonusLine{}.wsz) - 1;
constexpr size_t kLongestLine = 256;  // the tooltip's own
constexpr size_t kLongestName = 2048;  // three times the longest that GetItemName joins

struct Charm {
    D2UnitStrc* pItem;
    int nX, nY;
    bool bCounts, bIdentified;
};

// What the lines were made from. The same again: they still hold.
struct List {
    std::vector<int> aFrom;
    std::vector<std::pair<int, int>> aBases;  // the player's stats that a bonus is multiplied with, such as the level
    std::vector<BonusLine> aLines;
};
List s_aLists[2];

// From the top, then from the left.
void FindCharms(D2UnitStrc* pPlayer, std::vector<Charm>* pa) {
    for (D2UnitStrc* p = Inventory::GetFirstItem(pPlayer->pInventory); p; p = Inventory::GetNextItem(p)) {
        if (Inventory::ItemGetItemDataD2InventoryGridType(p) == INVENTORY_GRID_TYPE_INVENTORY && Items::ITEMSIsA(p, ITEMTYPE_Charm) && CharmPage::Counts(p)) {
            pa->push_back({p, D2Common::Units::GetXPosFromDynamicPathUnit(p), D2Common::Units::GetYPosFromDynamicPathUnit(p), IsCounting(p),
                           Items::CheckItemFlag(p, ITEMFLAG_IDENTIFIED, __LINE__, __FILE__) != 0});
        }
    }
    std::sort(pa->begin(), pa->end(), [](const Charm& a, const Charm& b) { return a.nY != b.nY ? a.nY < b.nY : a.nX < b.nX; });
}

template <class Fn>
void EachStat(D2UnitStrc* pItem, Fn fn) {
    for (const eD2States eState : kLists) {
        if (const D2StatListExStrc* p = StatsEx::GetStatList(pItem, eState, kItemStats)) {
            const D2StatInfoStrc& t = p->sStatList.sBaseStats;
            std::for_each(t.pStatInfo, t.pStatInfo + t.wStatCount, fn);
        }
    }
}

// A bonus that goes with the time of day has one of these two kinds of line.
bool IsByTime(const D2StatStrc& tStat) {
    const D2ItemStatCostTxt* p = D2Common::DATATBLS::ItemStats::ItemStatCostGetLine(static_cast<eD2UnitStat>(tStat.uKey.nPackedStatId >> 16 & 0xffff));
    return p && (p->descfunc == 17 || p->descfunc == 18);
}

void WriteDown(const std::vector<Charm>& aCharms, std::vector<int>* pa) {
    bool bByTime = false;
    for (const Charm& t : aCharms) {
        const size_t nHead = pa->size();
        pa->insert(pa->end(), {0, static_cast<int>(UnitGetId(t.pItem)), static_cast<int>(UnitGetClass(t.pItem)), static_cast<int>(Items::GetItemQuality(t.pItem)),
                               Items::GetItemDataFileIndex(t.pItem), t.nX, t.nY, t.bCounts, t.bIdentified});
        EachStat(t.pItem, [&](const D2StatStrc& tStat) {
            pa->insert(pa->end(), {tStat.uKey.nPackedStatId, tStat.nStatValue});
            bByTime |= IsByTime(tStat);
        });
        (*pa)[nHead] = static_cast<int>(pa->size() - nHead);
    }
    if (bByTime && GAME::Game::sgpDrlgAct) {
        int32_t nTime = 0;
        const int32_t nPeriod = D2Common::Environment::DrlgEnvGetPeriodOfDayFromAct(GAME::Game::sgpDrlgAct, &nTime);
        pa->insert(pa->end(), {nPeriod, nTime});
    }
}

int BaseValue(int nStat) { return StatsEx::StatsGetCurrentStat(UNIT::Player::GetPlayerUnitUI(), static_cast<eD2UnitStat>(nStat), 0); }

void FindBases(const std::vector<Charm>& aCharms, std::vector<std::pair<int, int>>* pa) {
    std::map<int, int> aBases;
    for (const Charm& t : aCharms) {
        EachStat(t.pItem, [&](const D2StatStrc& tStat) {
            const D2ItemStatCostTxt* p = D2Common::DATATBLS::ItemStats::ItemStatCostGetLine(static_cast<eD2UnitStat>(tStat.uKey.nPackedStatId >> 16 & 0xffff));
            if (p && p->op >= 2 && p->op <= 5) {
                aBases.try_emplace(p->opBase, BaseValue(p->opBase));
            }
        });
    }
    pa->assign(aBases.begin(), aBases.end());
}

void AddLine(std::vector<BonusLine>* pa, BonusLine::Kind eKind, const Text& s) {
    BonusLine& t = pa->emplace_back();
    t.eKind = eKind;
    std::fill(std::begin(t.wsz), std::end(t.wsz), 0);
    std::copy_n(s.begin(), (std::min)(s.size(), kMostLine), t.wsz);
}

// The game writes the bottom line first, and a colour as three characters. Empty lines are left out.
std::vector<Text> LinesFromTheTop(const uint16_t* pwsz) {
    std::vector<Text> a(1);
    for (; *pwsz; pwsz++) {
        if (*pwsz == 0xff && pwsz[1] == 'c') {
            pwsz += pwsz[2] ? 2 : 1;
        } else if (*pwsz == '\n') {
            a.emplace_back();
        } else {
            a.back() += static_cast<char16_t>(*pwsz);
        }
    }
    a.erase(std::remove_if(a.begin(), a.end(), [](const Text& s) { return s.find_first_not_of(u' ') == Text::npos; }), a.end());
    std::reverse(a.begin(), a.end());
    return a;
}

std::vector<Text> Describe(D2UnitStrc* pUnit, size_t nStats) {
    std::vector<uint16_t> a((nStats + 16) * kLongestLine);  // it is never asked how much fits
    SkillDesc::BuildStatBuffDesc(pUnit, a.data(), static_cast<int>(a.size()), 0, kLists[0], kLists[1], kItemStats, 1);
    return LinesFromTheTop(a.data());
}

Text NameOf(D2UnitStrc* pItem) {
    std::vector<uint16_t> a(kLongestName);
    Inv::GetItemName(pItem, a.data(), static_cast<int>(a.size()));
    const std::vector<Text> aLines = LinesFromTheTop(a.data());
    if (aLines.empty()) {
        return Text();
    }
    // Without a prefix or a suffix the game leaves the blank beside it.
    const size_t nFirst = aLines[0].find_first_not_of(u' ');
    return aLines[0].substr(nFirst, aLines[0].find_last_not_of(u' ') + 1 - nFirst);
}

void ListSum(const std::vector<Charm>& aCharms, std::vector<BonusLine>* pa) {
    std::map<int, int64_t> aSum;
    int nUnidentified = 0;
    for (const Charm& t : aCharms) {
        nUnidentified += !t.bIdentified;
        if (t.bCounts && t.bIdentified) {
            EachStat(t.pItem, [&](const D2StatStrc& tStat) { aSum[tStat.uKey.nPackedStatId] += tStat.nStatValue; });
        }
    }

    D2UnitStrc tUnit = {};
    tUnit.eUnitType = UNIT_COUNT;  // no item and no player, whose stats would come in
    StatsEx::AllocStatListEx(&tUnit, 0, nullptr, nullptr);
    auto* pStats = reinterpret_cast<D2StatListExStrc*>(StatsEx::AllocStatList(nullptr, kItemStats, 0, UNIT_COUNT, -1));
    for (const auto& [nKey, nValue] : aSum) {
        StatsEx::SetStatValue(pStats, static_cast<eD2UnitStat>(nKey >> 16 & 0xffff), static_cast<int>(std::clamp<int64_t>(nValue, INT_MIN, INT_MAX)),
                              static_cast<uint16_t>(nKey));
    }
    StatsEx::AttachStatListToUnit(&tUnit, pStats, 1);
    for (const Text& s : Describe(&tUnit, aSum.size())) {
        AddLine(pa, BonusLine::kBonus, s);
    }
    StatsEx::FreeStatListMemory(&tUnit);

    if (nUnidentified) {
        const std::string s = std::to_string(nUnidentified) + (nUnidentified == 1 ? " unidentified item" : " unidentified items");
        AddLine(pa, BonusLine::kMuted, Text(s.begin(), s.end()));
    }
}

void ListEach(const std::vector<Charm>& aCharms, std::vector<BonusLine>* pa) {
    static const Text s_sOff = u" (inactive)";
    for (const Charm& t : aCharms) {
        const Text sName = NameOf(t.pItem);
        AddLine(pa, t.bCounts ? BonusLine::kName : BonusLine::kNameOff, t.bCounts ? sName : sName.substr(0, kMostLine - s_sOff.size()) + s_sOff);
        if (!t.bIdentified) {
            AddLine(pa, BonusLine::kMuted, u"  Unidentified");
            continue;
        }
        size_t nStats = 0;
        EachStat(t.pItem, [&](const D2StatStrc&) { nStats++; });
        for (const Text& s : Describe(t.pItem, nStats)) {
            AddLine(pa, t.bCounts ? BonusLine::kBonus : BonusLine::kBonusOff, u"  " + s);
        }
    }
}

}  // namespace

void ForgetBonuses() {
    for (List& t : s_aLists) {
        t = {};
    }
}

int ListBonuses(bool bByCharm, const BonusLine** ppLines) {
    *ppLines = nullptr;
    D2UnitStrc* pPlayer = UNIT::Player::GetPlayerUnitUI();
    if (!IsReady() || !pPlayer || !pPlayer->pInventory) {
        return 0;
    }
    static std::vector<Charm> s_aCharms;
    static std::vector<int> s_aNow;
    s_aCharms.clear();
    s_aNow.clear();
    FindCharms(pPlayer, &s_aCharms);
    WriteDown(s_aCharms, &s_aNow);

    List& t = s_aLists[bByCharm];
    if (t.aLines.empty() || t.aFrom != s_aNow || std::any_of(t.aBases.begin(), t.aBases.end(), [](const auto& tBase) { return BaseValue(tBase.first) != tBase.second; })) {
        t.aLines.clear();
        FindBases(s_aCharms, &t.aBases);
        (bByCharm ? ListEach : ListSum)(s_aCharms, &t.aLines);
        if (t.aLines.empty()) {
            AddLine(&t.aLines, BonusLine::kMuted, u"No active charms");
        }
        t.aFrom = s_aNow;
    }
    *ppLines = t.aLines.data();
    return static_cast<int>(t.aLines.size());
}

}  // namespace D2Client::UI::ExtraPages

#endif  // D2_BACKEND_POSIX
