// The realm's own page of the player's inventory: 16x16 squares, and a charm counts in its gold part. Ours, not reconstructed.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The client switches it on with a realm connection and off with any other. Off, nothing knows a page 6.
// UI/ExtraPages.h has the same numbers for the moves and the panel.
#pragma once

#include "Source/D2Headers/d2_platform.h"

#if D2_BACKEND_POSIX

#include <atomic>

struct D2UnitStrc;

namespace D2Common::INVENTORY::CharmPage {

constexpr int kPage = 6;       // eInventoryPage; pGrids[8]
constexpr int kRecord = 0x10;  // no row of inventory.txt: those of one screen size end before it
constexpr int kColumns = 16;
constexpr int kRows = 16;
constexpr int kSquare = 29;  // pixels
constexpr int kCharmColumns = 10;  // the gold part, from the first square
constexpr int kCharmRows = 6;

inline std::atomic<bool> gbOn{false};

inline bool IsOn() { return gbOn.load(std::memory_order_relaxed); }
inline void SetOn(bool bOn) { gbOn.store(bOn, std::memory_order_relaxed); }

// Whether a charm on the page gives its bonuses there: it lies wholly in the gold part.
constexpr bool IsInCharmPart(int nX, int nY, int nWidth, int nHeight) {
    return nX >= 0 && nY >= 0 && nX + nWidth <= kCharmColumns && nY + nHeight <= kCharmRows;
}
// The same for an item, by the page and the place it has now.
bool Counts(D2UnitStrc* pItem);
// Of several copies of a unique with carry1 one alone gives its bonuses: whether pItem, where it counts, is another.
bool IsSpareCopy(D2UnitStrc* pPlayer, D2UnitStrc* pItem);
// Strength or dexterity for what a charm needs: the player's own with the bonuses of the worn items and sets, without those of any charm or skill.
int ForNeeds(D2UnitStrc* pPlayer, int nStat);

}  // namespace D2Common::INVENTORY::CharmPage

#endif  // D2_BACKEND_POSIX
