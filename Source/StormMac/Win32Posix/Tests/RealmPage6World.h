// The made-up world of the page 6 tests: what the server has, its item messages, and the client's inventory held against them.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#define main ServerMessagesMain
#include "Source/StormMac/Win32Posix/Tests/ServerMessagesTest.cpp"
#undef main

#include <algorithm>
#include <array>
#include <map>
#include <random>

#include "Source/D2Client/Engine/Cursor.h"
#include "Source/D2Common/DataTbls/TokTbls.h"
#include "Source/D2Common/Inventory/CharmPage.h"
#include "Source/D2Net/Src/RealmLink.h"

#ifndef D2_REALM_TEST_NO_WIFI
#define D2_REALM_TEST_NO_WIFI 0
#endif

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
    int nStrength = 0;                             // what it gives
    int Width() const { return nClass == kArmour || nClass == kWide ? 2 : 1; }
    int Height() const { return nClass == kSmall || nClass == kWide ? 1 : 2; }
};
std::map<uint32_t, Thing> g_aThings;  // what the server has
D2UnitStrc* g_pPlayer;

std::vector<std::vector<uint8_t>>* g_pOnTheirWay;  // the messages of a server that is slow

void Give(std::vector<uint8_t> a) {
    if (g_pOnTheirWay) {
        g_pOnTheirWay->push_back(std::move(a));
        return;
    }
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
    if (t.nStrength) {
        b.Put(UNITSTAT_strength, 9).Put((uint32_t)t.nStrength, 8);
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

// Once, before the first case.
void MakeStart() {
    Fog::Memory::InitMemoryManagers(nullptr);
    Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);
    MakeTables();
    g_pMonster = MakeMonster(kGuid);
}

void MakeHero() {
    g_pPlayer = MakeMonster(kPlayer);
    g_pPlayer->eUnitType = UNIT_PLAYER;
    g_pPlayer->pSkillsList = Zeroed<D2SkillListStrc>();
    g_pPlayer->pInventory = Inv::CreatePlayerInventory(nullptr, g_pPlayer);
    CUnit::ServerSideUnitHashTables[UNIT_MONSTER][kPlayer & 0x7f] = nullptr;
    CUnit::ServerSideUnitHashTables[UNIT_PLAYER][kPlayer & 0x7f] = g_pPlayer;
    CUnit::pPlayerUnit = g_pPlayer;
    for (eD2UnitStat e : {UNITSTAT_strength, UNITSTAT_dexterity, UNITSTAT_level}) {
        StatsEx::SetUnitStat(g_pPlayer, e, 50, 0);
    }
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
    MakeHero();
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

}  // namespace
