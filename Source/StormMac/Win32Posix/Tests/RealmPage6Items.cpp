// Page 6 in the client's inventory: its squares, and the bonuses of the charms on it for every message that moves one.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/StormMac/Win32Posix/Tests/RealmPage6World.h"

namespace {

// Whatever order the messages come in, bonuses, squares and pointer stay the server's.
void AnyOrder(unsigned nSeed) {
    std::mt19937 tRandom(nSeed);
    const auto R = [&](int n) { return (int)(tRandom() % (unsigned)n); };
    uint32_t nNext = 100, nHeld = 0;
    for (int i = 0; i < 1500 && !g_nFailures; i++) {
        const uint32_t nFlags = R(4) ? 0 : ITEMFLAG_RELOAD;
        const int nPage = R(3) ? 6 : 0, nX = R(16), nY = R(R(2) ? 8 : 16);
        std::string s = "seed " + std::to_string(nSeed) + ", step " + std::to_string(i) + ", ";
        if (g_aThings.size() < 40 && !R(3)) {
            Thing t;
            t.nClass = R(5) ? R(3) ? kSmall : R(2) ? kTall : kWide : kArmour;
            t.nUnique = t.nClass == kArmour || R(4) ? 0 : 1 + R(3);
            t.nValue = 1 + R(3);
            if (IsFree(0, t, nPage, nX, nY)) {
                g_aThings[nNext] = t;
                Put(nNext++, nPage, nX, nY);
            }
            s += "a new one";
        } else if (g_aThings.empty()) {
            continue;
        } else {
            const auto it = std::next(g_aThings.begin(), R((int)g_aThings.size()));
            const uint32_t nGuid = it->first;
            if (nHeld && nGuid != nHeld && it->second.nClass == g_aThings[nHeld].nClass && R(2)) {
                Swap(nHeld, nGuid, nFlags);
                nHeld = nGuid;
                s += "a swap";
            } else if (IsFree(nGuid, it->second, nPage, nX, nY) && R(3)) {
                nHeld = nHeld == nGuid ? 0 : nHeld;
                Put(nGuid, nPage, nX, nY, nFlags);
                s += "a move";
            } else if (nGuid != nHeld && !R(6)) {
                Lift(nGuid, ITEMFLAG_REMOVED);
                if (nHeld) {
                    // The original empties the pointer with any item that goes away; the server sends none away while it is full.
                    D2Client::Cursor::ItemSetItemOnHand(Inv::INVENTORYGetHandItem(g_pPlayer->pInventory));
                }
                s += "gone";
            } else if (!nHeld) {
                Lift(nGuid, nFlags, R(4) ? -1 : 0);
                nHeld = nGuid;
                s += "a lift";
            }
        }
        Agrees(s.c_str());
    }
}

int ItemCasesOfThePage() {
    Realm("the page has 16x16 squares of 29, for each size of screen", [] {
        const int nRecord = D2Common::Units::GetInventoryRecordId(g_pPlayer, 6, 1);
        for (int nMode : {0, 1, 2}) {
            D2GridScreenCoordinates t;
            TokTbls::GetGridDimensions(nRecord, nMode, &t);
            Check(t.nGridCols == 16 && t.nGridRows == 16 && t.nCellWidth == 29 && t.nCellHeight == 29 && t.nRight == 464 && t.nBottom == 464, "another grid");
            D2InventoryScreenCoordinates tAll;
            TokTbls::GetInvDimensions(nRecord, nMode, &tAll);
            Check(tAll.nLeft == 0 && tAll.nRight == 464 && tAll.nTop == 0 && tAll.nBottom == 464, "another size");
            D2InventoryEntryStrc tBody;
            memset(&tBody, 0x55, sizeof(tBody));
            TokTbls::GetBodyDimensions(nRecord, nMode, &tBody, BODY_gloves);
            Check(std::all_of((char*)&tBody, (char*)(&tBody + 1), [](char c) { return !c; }), "a place on the body");
        }
        Check(D2Common::Units::GetInventoryRecordId(g_pPlayer, 5, 1) == INVPAGE_Monster, "page 5 has another row");
    });
    Case("no page 6 outside the realm", Role::None, [] {
        MakeWorld(true);
        MakeWorld(false);
        Check(!CharmPage::IsOn() && D2Common::Units::GetInventoryRecordId(g_pPlayer, 6, 1) == D2Common::Units::GetInventoryRecordId(g_pPlayer, 0, 1), "it is there");
        g_aThings[100] = {};
        Put(100, 0, 9, 7);
        Agrees("the bag");
    });
    Realm("all 256 squares hold an item, and all are freed", [] {
        uint32_t nGuid = 100;
        for (int i = 0; i < 256; i++) {
            g_aThings[nGuid] = {};
            Put(nGuid++, 6, i % 16, i / 16);
        }
        Agrees("full");
        Check(g_pPlayer->pInventory->nGridCount == 9 && StatsEx::StatsGetCurrentStat(g_pPlayer, kStat, 0) == 60, "not 60 charms count");
        Inv::FreeInventory(g_pPlayer->pInventory);
        Check(!g_pPlayer->pInventory && StatsEx::StatsGetCurrentStat(g_pPlayer, kStat, 0) == 0, "bonuses are left");
    });
    Realm("a charm counts only wholly in the gold part", [] {
        g_aThings[100] = {kTall, 0, 7};
        const struct { int nX, nY; } aIn[] = {{0, 0}, {9, 4}}, aOut[] = {{9, 5}, {10, 4}, {10, 0}, {0, 6}, {15, 14}};
        for (auto t : aIn) {
            Put(100, 6, t.nX, t.nY);
            Agrees("inside");
            Check(StatsEx::StatsGetCurrentStat(g_pPlayer, kStat, 0) == 7, "it doesn't count");
        }
        for (auto t : aOut) {
            Put(100, 6, t.nX, t.nY);
            Agrees("outside");
            Check(StatsEx::StatsGetCurrentStat(g_pPlayer, kStat, 0) == 0, "it counts");
        }
        g_aThings[101] = {kWide, 0, 9};
        Put(101, 6, 9, 0);
        Agrees("half outside");
        Put(101, 6, 8, 0);
        Agrees("at its edge");
    });
    Realm("what is no charm gives nothing on the page", [] {
        g_aThings[100] = {kArmour, 0, 7};
        Put(100, 6, 0, 0);
        Agrees("mail");
    });
    Realm("a charm the server has switched off gives nothing", [] {
        g_aThings[100] = {kSmall, 0, 5};
        Put(100, 6, 0, 0, ITEMFLAG_DISABLED);
        Check(StatsEx::StatsGetCurrentStat(g_pPlayer, kStat, 0) == 0, "it gives something");
    });
    for (uint32_t nFlags : {0u, (uint32_t)ITEMFLAG_RELOAD}) {
        Realm(nFlags ? "every way in and out, each item anew" : "every way in and out", [&] {
            g_aThings[100] = {kSmall, 0, 5};
            Put(100, 0, 0, 0);
            Agrees("into the bag");
            Put(100, 6, 1, 1, nFlags);
            Agrees("bag to gold");
            Put(100, 6, 2, 1, nFlags);
            Agrees("gold to gold");
            Put(100, 6, 12, 12, nFlags);
            Agrees("gold to grey");
            Put(100, 6, 3, 3, nFlags);
            Agrees("grey to gold");
            Lift(100, nFlags);
            Agrees("lifted from gold");
            g_aThings[101] = {kSmall, 0, 9};
            Put(101, 6, 0, 0);
            Agrees("another comes while one is on the pointer");
            Swap(100, 101, nFlags);
            Agrees("a swap in gold");
            Put(101, 6, 15, 15, nFlags);
            Agrees("pointer to grey");
            Lift(100, nFlags);
            Swap(100, 101, nFlags);
            Agrees("a swap in grey");
            Put(101, 0, 5, 5, nFlags);
            Agrees("pointer to bag");
            Put(101, 6, 4, 4, nFlags);
            Lift(101, nFlags, 0);
            Agrees("moved and lifted in one frame");
            Put(101, 3, 1, 1, nFlags);
            Agrees("into the cube");
            Put(101, 6, 4, 4, nFlags);
            Lift(101, ITEMFLAG_REMOVED);
            Agrees("gone from gold");
            Lift(100, ITEMFLAG_REMOVED);
            Agrees("gone from grey");
        });
    }
    Realm("of two copies the server's one counts", [] {
        g_aThings[100] = {kSmall, kOnce, 5};
        g_aThings[101] = {kSmall, kOnce, 9};
        g_aThings[102] = {kSmall, kOnceToo, 20};
        g_aThings[103] = {kSmall, 3, 40};
        g_aThings[104] = {kSmall, 3, 40};
        for (uint32_t n = 100; n < 105; n++) {
            Put(n, 0, (int)n - 100, 0);
        }
        Agrees("in the bag");
        Put(101, 6, 9, 5);
        Agrees("the page's before the bag's");
        Put(101, 6, 9, 6);
        Agrees("a copy in grey is none");
        Put(100, 6, 5, 2);
        Put(101, 6, 0, 1);
        Agrees("the top one");
        Lift(101);
        Agrees("the other comes back");
    });
    Realm("what a charm needs is asked anew", [] {
        ItemTbls::ItemsGetSize()->pItems[kSmall].nReqStr = 60;
        g_aThings[100] = {kSmall, 0, 5};
        Put(100, 6, 0, 0);
        Check(StatsEx::StatsGetCurrentStat(g_pPlayer, kStat, 0) == 0, "a weak player has the bonus");
        StatsEx::SetUnitStat(g_pPlayer, UNITSTAT_strength, 60, 0);
        g_aThings[101] = {kTall, 0, 1};
        Put(101, 6, 1, 0);
        Agrees("strong");
        StatsEx::SetUnitStat(g_pPlayer, UNITSTAT_strength, 59, 0);
        Put(101, 6, 2, 0);
        Check(StatsEx::StatsGetCurrentStat(g_pPlayer, kStat, 0) == 1, "a weak player keeps the bonus");
    });
    for (unsigned n = 1; n <= 12; n++) {
        Realm("any order of messages", [n] { AnyOrder(n); });
    }
    return g_nFailures;
}

}  // namespace

int main() {
    MakeStart();
    const int nFailures = ItemCasesOfThePage();
    printf("%d failed\n", nFailures);
    fflush(nullptr);
    _exit(nFailures ? 1 : 0);
}
