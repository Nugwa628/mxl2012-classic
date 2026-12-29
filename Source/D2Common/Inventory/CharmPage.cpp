// Which charms count with the realm's own page (CharmPage.h). The rules are the server's.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Common/Inventory/CharmPage.h"

#if D2_BACKEND_POSIX

#include <algorithm>
#include <cstring>
#include <tuple>
#include <vector>

#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2InventoryStrc.h"
#include "Source/D2Common/D2UnitDataItemStrc.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/Inventory/Inventory.h"
#include "Source/D2Common/DataTbls/ItemStats.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/Stats/StatsEx.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Common/Units/Units.inline.h"
#include "Source/D2Headers/D2UnitAccess.h"

namespace D2Common::INVENTORY::CharmPage {

namespace {

bool IsStored(D2UnitStrc* pItem) { return Inventory::ItemGetItemDataD2InventoryGridType(pItem) == INVENTORY_GRID_TYPE_INVENTORY; }

// The row of a unique the player may have the use of only once, or -1.
int CarryOneRow(D2UnitStrc* pItem) {
    const int nRow = ITEMS::Items::GetItemQuality(pItem) == QUALITY_UNIQUE ? ITEMS::Items::GetItemDataFileIndex(pItem) : -1;
    const auto& tTables = *ITEMS::Items::sgptDataTable;
    return nRow >= 0 && nRow < tTables.nTxtUniqueItemsSize && tTables.pTxtUniqueItems[nRow].carry1 ? nRow : -1;
}

// The page's copy before the bag's, then the top one, then the left one.
std::tuple<bool, int, int, uint32_t> Order(D2UnitStrc* pItem) {
    return {ITEMS::Items::GetContainingInventoryPage(pItem) != kPage, Units::GetYPosFromDynamicPathUnit(pItem), Units::GetXPosFromDynamicPathUnit(pItem),
            (uint32_t)pItem->nUnitGUID};
}

constexpr uint32_t kExtended = 0x80000000;  // a list with lists of its own: a unit's

// Copies of the player's lists, those of charms, skills and states left out. The game's own lists stay as they are.
class WithoutCharms {
public:
    explicit WithoutCharms(const D2StatListExStrc& tOf) : m_tRoot(tOf) {
        for (const D2StatListExStrc* p = tOf.pActiveHead; p; p = p->sStatList.pPrevLink) {
            const bool bUnit = (uint32_t)p->sStatList.nFlags & kExtended;
            if (bUnit ? p->pOwner && UnitGetType(p->pOwner) == UNIT_ITEM && !ITEMS::Items::ITEMSIsA(p->pOwner, ITEMTYPE_Charm) : p->sStatList.eOwnerType == UNIT_ITEM) {
                D2StatListExStrc& t = m_aWorn.emplace_back();
                memcpy((void*)&t, (const void*)p, bUnit ? sizeof(D2StatListExStrc) : sizeof(D2StatListStrc));  // the short one ends there
            }
        }
        m_tRoot.pActiveHead = nullptr;
        for (D2StatListExStrc& t : m_aWorn) {
            t.sStatList.pPrevLink = m_tRoot.pActiveHead;
            m_tRoot.pActiveHead = &t;
        }
        Share();
    }

    int Get(int nStat) {
        Fill(nStat, 0);
        return Stats::StatsEx::GetStatValueByIdAndLayer(&m_tRoot, (eD2UnitStat)nStat, 0);
    }

private:
    // The sum of a stat asks the full stats for what its formula multiplies with, such as the level: that has to be there first.
    void Fill(int nStat, int nDepth) {
        const D2ItemStatCostTxt* pLine = DATATBLS::ItemStats::ItemStatCostGetLine((eD2UnitStat)nStat);
        const auto it = std::lower_bound(m_aFull.begin(), m_aFull.end(), nStat << 16, [](const D2StatStrc& t, int nKey) { return t.uKey.nPackedStatId < nKey; });
        if (!pLine || nDepth > 4 || (it != m_aFull.end() && it->uKey.nPackedStatId == nStat << 16)) {
            return;
        }
        for (const D2ItemStatCostOpRelationStrc& t : pLine->aOpRelations) {
            if (!pLine->bReferencedByOpStat || !t.nSourceOp) {
                break;
            }
            for (short nOther : {t.nOpBaseStat, t.nSourceStat}) {
                if (nOther >= 0 && nOther != nStat) {
                    Fill(nOther, nDepth + 1);
                }
            }
        }
        D2StatStrc tNew;
        tNew.uKey.nPackedStatId = nStat << 16;
        tNew.nStatValue = Stats::StatsEx::CalcCombinedStatValue(&m_tRoot, nStat << 16);
        m_aFull.insert(std::upper_bound(m_aFull.begin(), m_aFull.end(), nStat << 16, [](int nKey, const D2StatStrc& o) { return nKey < o.uKey.nPackedStatId; }), tNew);
        Share();
    }
    void Share() {
        m_tRoot.sFullStats.pStatInfo = m_aFull.data();
        m_tRoot.sFullStats.wStatCount = m_tRoot.sFullStats.wStatCapacity = (short)m_aFull.size();
    }

    D2StatListExStrc m_tRoot;
    std::vector<D2StatListExStrc> m_aWorn;
    std::vector<D2StatStrc> m_aFull;
};

}  // namespace

bool Counts(D2UnitStrc* pItem) {
    if (!IsOn() || ITEMS::Items::GetContainingInventoryPage(pItem) != kPage) {
        return false;
    }
    char nWidth, nHeight;
    ITEMS::Items::GetItemsTxtWidthAndHeight(pItem, &nWidth, &nHeight, __FILE__, __LINE__);
    return IsInCharmPart(Units::GetXPosFromDynamicPathUnit(pItem), Units::GetYPosFromDynamicPathUnit(pItem), nWidth, nHeight);
}

bool IsSpareCopy(D2UnitStrc* pPlayer, D2UnitStrc* pItem) {
    const int nRow = CarryOneRow(pItem);
    if (nRow < 0) {
        return false;
    }
    for (D2UnitStrc* p = Inventory::GetFirstItem(pPlayer->pInventory); p; p = Inventory::GetNextItem(p)) {
        if (p != pItem && IsStored(p) && CarryOneRow(p) == nRow && (ITEMS::Items::GetContainingInventoryPage(p) == INVPAGE_INVENTORY || Counts(p)) &&
            Order(p) < Order(pItem)) {
            return true;
        }
    }
    return false;
}

int ForNeeds(D2UnitStrc* pPlayer, int nStat) { return pPlayer && pPlayer->pStatsEx ? WithoutCharms(*pPlayer->pStatsEx).Get(nStat) : 0; }

}  // namespace D2Common::INVENTORY::CharmPage

#endif  // D2_BACKEND_POSIX
