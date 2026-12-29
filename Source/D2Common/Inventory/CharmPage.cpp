// Which charms count with the realm's own page (CharmPage.h). The rules are the server's.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Common/Inventory/CharmPage.h"

#if D2_BACKEND_POSIX

#include <tuple>

#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2InventoryStrc.h"
#include "Source/D2Common/D2UnitDataItemStrc.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/Inventory/Inventory.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Common/Units/Units.inline.h"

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

}  // namespace D2Common::INVENTORY::CharmPage

#endif  // D2_BACKEND_POSIX
