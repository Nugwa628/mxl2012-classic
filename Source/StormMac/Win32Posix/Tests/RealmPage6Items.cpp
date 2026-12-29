// Page 6 in the client's inventory: its squares, and the bonuses of the charms on it for every message that moves one.
// SPDX-License-Identifier: AGPL-3.0-or-later
#define main ServerMessagesMain
#include "Source/StormMac/Win32Posix/Tests/ServerMessagesTest.cpp"
#undef main

#include <map>
#include <random>

#include "Source/D2Client/Engine/Cursor.h"
#include "Source/D2Common/DataTbls/TokTbls.h"
#include "Source/D2Common/Inventory/CharmPage.h"
#include "Source/D2Net/Src/RealmLink.h"

#if D2_REALM_TEST_NO_WIFI
namespace Win32Posix::Wifi {
Role Now() { return Role::None; }
void ClientFault(const char*) {}
}  // namespace Win32Posix::Wifi
#endif

namespace {

namespace CharmPage = D2Common::INVENTORY::CharmPage;
namespace Inv = D2Common::INVENTORY::Inventory;
namespace TokTbls = D2Common::DATATBLS::TokTbls;

constexpr int kSmall = 3, kTall = 2, kWide = 4, kArmour = 1;  // classes: charms of 1x1, 1x2 and 2x1, and 2x2 squares that are no charm
constexpr int kOnce = 1, kOnceToo = 2;             // uniques with carry1
constexpr int kBagColumns = 10, kBagRows = 8;
constexpr uint32_t kPlayer = 77;

struct Thing {
    int nClass = kSmall, nUnique = 0, nValue = 1;  // nUnique: a row, or 0
    int nPage = 0, nX = 0, nY = 0;                 // nPage: -1 on the pointer
    int Width() const { return nClass == kArmour || nClass == kWide ? 2 : 1; }
    int Height() const { return nClass == kSmall || nClass == kWide ? 1 : 2; }
};
std::map<uint32_t, Thing> g_aThings;  // what the server has
D2UnitStrc* g_pPlayer;

void Give(std::vector<uint8_t> a) {
    SCmd::D2GSPacketHandleTo0xAF((char*)a.data(), (uint32_t)a.size());
    const char* sz = HostMessages::StoppedBy();
    Check(!sz, std::string("the connection ends: ") + (sz ? sz : ""));
}

// One item message: 0x9C, or 0x9D with the player as its owner. nPage and the place are those in the message.
std::vector<uint8_t> Message(int nHead, int nAction, uint32_t nGuid, const Thing& t, int nMode, int nPage, uint32_t nFlags = 0) {
    std::vector<uint8_t> a = {(uint8_t)nHead, (uint8_t)nAction, 0, 0, (uint8_t)nGuid, (uint8_t)(nGuid >> 8), 0, 0};
    if (nHead == 0x9d) {
        a.insert(a.end(), {UNIT_PLAYER, (uint8_t)kPlayer, 0, 0, 0});
    }
    Bits b(a);
    uint32_t nCode;
    memcpy(&nCode, kItems[t.nClass].szCode, 4);
    b.Put(ITEMFLAG_IDENTIFIED | nFlags, 32).Put(100, 10).Put((uint32_t)nMode, 3).Put(0, 4).Put((uint32_t)t.nX, 4).Put((uint32_t)t.nY, 4).Put((uint32_t)nPage + 1, 3).Put(nCode, 32);
    b.Put(0, 3).Put(5, 7);
    if (t.nUnique) {
        b.Put(QUALITY_UNIQUE, 4).Put(0, 2).Put((uint32_t)t.nUnique, 12);
    } else {
        b.Put(QUALITY_MAGIC, 4).Put(0, 2).Put(0, 11).Put(0, 11);
    }
    if (t.nClass == kArmour) {
        b.Put(20, 8).Put(20, 8).Put(20, 8);
    }
    b.Put(kStat, 9).Put((uint32_t)t.nValue, 8).Put(0x1ff, 9);
    return b.Done(2);
}

constexpr int kContainer = 0, kCursor = 4;

void Put(uint32_t nGuid, int nPage, int nX, int nY, uint32_t nFlags = 0) {
    Thing& t = g_aThings[nGuid];
    t.nPage = nPage, t.nX = nX, t.nY = nY;
    Give(Message(0x9c, 4, nGuid, t, kContainer, nPage, nFlags));
}
// nSaid: the page in the message, which is not the client's when the item was moved and lifted in one frame.
void Lift(uint32_t nGuid, uint32_t nFlags = 0, int nSaid = -1) {
    Thing& t = g_aThings[nGuid];
    Give(Message(0x9d, 5, nGuid, t, kCursor, nSaid < 0 ? t.nPage : nSaid, nFlags));
    if (nFlags & ITEMFLAG_REMOVED) {
        g_aThings.erase(nGuid);
    } else {
        t.nPage = -1;
    }
}
void Swap(uint32_t nHeld, uint32_t nLying, uint32_t nFlags = 0) {
    Thing &tHeld = g_aThings[nHeld], &tLying = g_aThings[nLying];
    const Thing tOld = tLying;
    tLying.nPage = -1;
    Give(Message(0x9c, 0x0d, nLying, tLying, kCursor, -1, nFlags));
    tHeld.nPage = tOld.nPage, tHeld.nX = tOld.nX, tHeld.nY = tOld.nY;
    Give(Message(0x9c, 0x0d, nHeld, tHeld, kContainer, tHeld.nPage, nFlags));
}

bool Counts(const Thing& t) {
    return t.nClass != kArmour && (t.nPage == 0 || (t.nPage == 6 && t.nX + t.Width() <= 10 && t.nY + t.Height() <= 6));
}

int Wanted() {
    int nSum = 0;
    for (const auto& [nGuid, t] : g_aThings) {
        bool bSpare = false;
        for (const auto& [nOther, o] : g_aThings) {
            bSpare |= (t.nUnique == kOnce || t.nUnique == kOnceToo) && nOther != nGuid && o.nUnique == t.nUnique && Counts(o) &&
                      std::make_tuple(o.nPage != 6, o.nY, o.nX, nOther) < std::make_tuple(t.nPage != 6, t.nY, t.nX, nGuid);
        }
        nSum += Counts(t) && !bSpare ? t.nValue : 0;
    }
    return nSum;
}

// The whole inventory against the server's: each square, the pointer, and the sum of the bonuses.
void Agrees(const char* szAfter) {
    const int nHas = StatsEx::StatsGetCurrentStat(g_pPlayer, kStat, 0);
    Check(nHas == Wanted(), std::string(szAfter) + ": the bonuses are " + std::to_string(nHas) + ", not " + std::to_string(Wanted()));
    const D2InventoryStrc* p = g_pPlayer->pInventory;
    uint32_t nHeld = 0;
    std::map<std::tuple<int, int, int>, uint32_t> aSquares;
    for (const auto& [nGuid, t] : g_aThings) {
        nHeld = t.nPage < 0 ? nGuid : nHeld;
        for (int i = 0; t.nPage >= 0 && i < t.Width() * t.Height(); i++) {
            aSquares[{t.nPage, t.nX + i % t.Width(), t.nY + i / t.Width()}] = nGuid;
        }
    }
    int nBad = 0;
    for (int nGrid = 2; nGrid < p->nGridCount; nGrid++) {
        const auto& tGrid = p->pGrids[nGrid];
        for (int i = 0; tGrid.pGridCells && i < tGrid.bWidth * tGrid.bHeight; i++) {
            const auto it = aSquares.find({nGrid - 2, i % tGrid.bWidth, i / tGrid.bWidth});
            const D2UnitStrc* pIn = tGrid.pGridCells[i];
            nBad += (it == aSquares.end() ? 0 : it->second) != (pIn ? pIn->nUnitGUID : 0);
            if (it != aSquares.end()) {
                aSquares.erase(it);
            }
        }
    }
    Check(!nBad && aSquares.empty(), std::string(szAfter) + ": squares are wrong");
    const D2UnitStrc* pHeld = Inv::INVENTORYGetHandItem(g_pPlayer->pInventory);
    Check((pHeld ? pHeld->nUnitGUID : 0) == nHeld && D2Client::Cursor::GetCursorItem() == pHeld, std::string(szAfter) + ": the pointer is wrong");
}

void MakeWorld(bool bRealm) {
    D2Net::SRC::RealmLink::SetActive(bRealm);
    HostMessages::Reset();
    auto& t = D2Common::DATATBLS::MonsterTbls::sgtDataTable;
    D2ItemsTxt* pItems = ItemTbls::ItemsGetSize()->pItems;
    pItems[kSmall].wType = ITEMTYPE_Charm;
    pItems[kTall].bInvHeight = 2;
    pItems[kWide].wType = ITEMTYPE_Charm;
    pItems[kWide].bInvWidth = 2;
    pItems[kWide].bStackable = 0;
    pItems[kArmour].bInvWidth = pItems[kArmour].bInvHeight = 2;
    t.nTxtUniqueItemsSize = kFew;
    t.pTxtUniqueItems = Zeroed<D2UniqueItemsTxt>(kFew);
    t.pTxtUniqueItems[kOnce].carry1 = t.pTxtUniqueItems[kOnceToo].carry1 = 1;
    g_pPlayer = MakeMonster(kPlayer);
    g_pPlayer->eUnitType = UNIT_PLAYER;
    g_pPlayer->pInventory = Inv::CreatePlayerInventory(nullptr, g_pPlayer);
    CUnit::ServerSideUnitHashTables[UNIT_MONSTER][kPlayer & 0x7f] = nullptr;
    CUnit::ServerSideUnitHashTables[UNIT_PLAYER][kPlayer & 0x7f] = g_pPlayer;
    CUnit::pPlayerUnit = g_pPlayer;
    for (eD2UnitStat e : {UNITSTAT_strength, UNITSTAT_dexterity, UNITSTAT_level}) {
        StatsEx::SetUnitStat(g_pPlayer, e, 50, 0);
    }
}

extern "C" void __real__ZN8D2Common8DATATBLS7TokTbls17GetGridDimensionsEiiP23D2GridScreenCoordinates(int32_t, int32_t, D2GridScreenCoordinates*);
}  // namespace

// The bag's row comes from the game's files; every other asks the original, which halts here without its table.
extern "C" void __wrap__ZN8D2Common8DATATBLS7TokTbls17GetGridDimensionsEiiP23D2GridScreenCoordinates(int32_t nRow, int32_t nMode, D2GridScreenCoordinates* p) {
    if (nRow < 0x10) {
        *p = {};
        p->nGridCols = kBagColumns;
        p->nGridRows = kBagRows;
        return;
    }
    __real__ZN8D2Common8DATATBLS7TokTbls17GetGridDimensionsEiiP23D2GridScreenCoordinates(nRow, nMode, p);
}

namespace {

void Realm(const char* szName, const std::function<void()>& fn) {
    Case(szName, Role::None, [&] {
        MakeWorld(true);
        fn();
    });
}

bool IsFree(uint32_t nGuid, const Thing& tItem, int nPage, int nX, int nY) {
    if (nX + tItem.Width() > (nPage ? 16 : kBagColumns) || nY + tItem.Height() > (nPage ? 16 : kBagRows)) {
        return false;
    }
    for (const auto& [n, t] : g_aThings) {
        if (n != nGuid && t.nPage == nPage && nX < t.nX + t.Width() && t.nX < nX + tItem.Width() && nY < t.nY + t.Height() && t.nY < nY + tItem.Height()) {
            return false;
        }
    }
    return true;
}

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
    Fog::Memory::InitMemoryManagers(nullptr);
    Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);
    MakeTables();
    g_pMonster = MakeMonster(kGuid);
    const int nFailures = ItemCasesOfThePage();
    printf("%d failed\n", nFailures);
    fflush(nullptr);
    _exit(nFailures ? 1 : 0);
}
