// Page 6 in the client's inventory: its squares, and the bonuses of the charms on it for every message that moves one.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/StormMac/Win32Posix/Tests/RealmPage6World.h"

#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/UI/ExtraPages.h"
#include "Source/D2Client/Unit/Item.h"

namespace {
std::function<void()> g_fnLoads;  // in the place of the local server, which loads the hero here
}

// There is no window, and pictures need the game's files.
extern "C" void __wrap__ZN8D2Client8_Message25RegisterEventHandlerBatchEPvP16D2UIFlagInitStrci(HWND, D2UIFlagInitStrc*, int32_t) {}
extern "C" void __wrap__ZN8D2Client6Engine3Gfx17ClearAllModeFlagsEP10D2UnitStrci(D2UnitStrc*, int32_t) {}
extern "C" void __wrap__ZN8D2Client6Engine3Gfx15LoadUnitModeCofEP10D2UnitStrci(D2UnitStrc*, int32_t) {}
extern "C" int __wrap__ZN8D2Client6Cursor12UIInitCursorEi(int32_t) { return 1; }
extern "C" void __wrap__ZN8D2Client4GAME3Msg14SendCreateGameEPcj(char*, uint32_t) { g_fnLoads(); }

namespace {

D2UnitStrc* Unit(uint32_t n) { return CUnit::UnitGetFromId((int)n, UNIT_ITEM); }
bool IsOnPlayer(uint32_t n) { return StatsEx::SeverItemGetOwner(Unit(n), nullptr) == g_pPlayer; }
void Need(int nClass, int nStrength) { ItemTbls::ItemsGetSize()->pItems[nClass].nReqStr = (short)nStrength; }
void Recalc() { D2Client::UNIT::RecalcAllEquippedItemsECX(g_pPlayer); }

// An item on the body, by no message: it gives nothing until the next look at all worn items, as one whose needs were not met.
D2UnitStrc* Wear(uint32_t nGuid, int nStrength, int nBody = BODYLOC_TORSO, int nClass = kArmour) {
    g_aThings[nGuid] = {nClass, 0, 0, 0, 8, 6, nStrength};
    Put(nGuid, 0, 8, 6);
    D2UnitStrc* p = Unit(nGuid);
    Inv::RemoveItem(g_pPlayer->pInventory, p);
    g_aThings.erase(nGuid);
    Inv::GetItemByGridOffset(g_pPlayer->pInventory, nBody);
    g_pPlayer->pInventory->pGrids[0].pGridCells[nBody] = p;
    p->eAnimMode.eItemMode = (decltype(p->eAnimMode.eItemMode))1;
    Items::EditItemDataItemFlag(p, ITEMFLAG_DISABLED, 1);
    return p;
}
void Charm(uint32_t nGuid, int nClass, int nStrength, int nX) {
    g_aThings[nGuid] = {nClass, 0, 1, 0, 0, 0, nStrength};
    Put(nGuid, 6, nX, 0);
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
    Realm("a swap lifts one of two copies: the other counts at once", [] {
        g_aThings[100] = {kSmall, kOnce, 5};
        g_aThings[101] = {kSmall, kOnce, 9};
        g_aThings[102] = {kSmall, 0, 1};
        Put(100, 6, 0, 0);
        Put(101, 6, 5, 0);
        Put(102, 0, 0, 0);
        Lift(102);
        Agrees("before");
        Thing tLying = g_aThings[100];
        tLying.nPage = -1;
        Give(Message(0x9c, 0x0d, 100, tLying, kCursor, -1));
        Check(!IsOnPlayer(100) && IsOnPlayer(101), "the copy waits for the next message");
    });
    for (const bool bFirst : {true, false}) {
        Realm(bFirst ? "no charm helps another, the helper first" : "no charm helps another, the helper last", [&] {
            Need(kSmall, 60);
            Need(kWide, 60);
            if (bFirst) {
                Charm(100, kTall, 20, 0);
            }
            Charm(101, kSmall, 30, 1);
            Charm(102, kWide, 30, 2);
            if (!bFirst) {
                Charm(100, kTall, 20, 0);
            }
            for (int i = 0; i < 3; i++) {
                Check(IsOnPlayer(100) && !IsOnPlayer(101) && !IsOnPlayer(102), "another one counts");
                Check(StatsEx::StatsGetCurrentStat(g_pPlayer, UNITSTAT_strength, 0) == 70, "another strength");
                i ? Recalc() : Put(101, 6, 5, 0);
            }
            StatsEx::SetUnitStat(g_pPlayer, UNITSTAT_strength, 60, 0);
            Recalc();
            Check(IsOnPlayer(100) && IsOnPlayer(101) && IsOnPlayer(102), "not all count");
            StatsEx::SetUnitStat(g_pPlayer, UNITSTAT_strength, 59, 0);
            Recalc();
            Check(IsOnPlayer(100) && !IsOnPlayer(101) && !IsOnPlayer(102), "they hold each other");
        });
    }
    Realm("a worn item helps a charm in the same look", [] {
        Need(kSmall, 65);
        Charm(101, kSmall, 0, 1);
        D2UnitStrc* pWorn = Wear(200, 15);
        Check(!IsOnPlayer(101), "it counts too soon");
        Recalc();
        Check(IsOnPlayer(200) && IsOnPlayer(101), "the charm waits for the next look");
        // Now what is worn is too heavy: it goes, and the charm with it.
        Need(kArmour, 90);
        Recalc();
        Check(!IsOnPlayer(200) && Items::CheckItemFlag(pWorn, ITEMFLAG_DISABLED, 0, "") && !IsOnPlayer(101), "the charm counts without it");
    });
    Realm("a charm helps a worn item, and that another charm", [] {
        Need(kArmour, 60);
        Need(kSmall, 65);
        Charm(100, kTall, 10, 0);
        Charm(101, kSmall, 0, 1);
        Wear(200, 15);
        Recalc();
        Check(IsOnPlayer(100) && IsOnPlayer(200) && IsOnPlayer(101), "one waits");
        Check(CharmPage::ForNeeds(g_pPlayer, UNITSTAT_strength) == 65 && StatsEx::StatsGetCurrentStat(g_pPlayer, UNITSTAT_strength, 0) == 75, "another strength");
        Need(kSmall, 66);
        Recalc();
        Check(IsOnPlayer(200) && !IsOnPlayer(101), "a charm's strength counts for a charm");
    });
    Realm("a charm that goes with one worn item takes the one before it along", [] {
        Need(kTall, 60);
        Charm(100, kTall, 20, 0);
        Wear(200, 0, BODYLOC_HEAD, kWide);
        auto* pItems = ItemTbls::ItemsGetSize()->pItems;
        pItems[kWide].wType = pItems[kArmour].wType;  // from here on a second thing to wear, with a need of its own
        Wear(201, 15);
        Recalc();
        Check(IsOnPlayer(100) && IsOnPlayer(200) && IsOnPlayer(201), "not all count");
        // The second one is too heavy now, its strength held the charm, and the charm's the first one.
        Need(kWide, 80);
        Need(kArmour, 90);
        Recalc();
        Check(!IsOnPlayer(201) && !IsOnPlayer(100), "the second one or the charm stays");
        Check(!IsOnPlayer(200), "the first one stays without its strength");
    });
    Realm("a charm that comes with one worn item and takes strength away takes the one before it along", [] {
        Need(kTall, 60);
        Charm(100, kTall, 0, 0);
        StatsEx::SetStatValue(StatsEx::GetStatList(Unit(100), STATE_none, 0x40), UNITSTAT_strength, -20, 0);
        Wear(200, 0, BODYLOC_HEAD, kWide);
        ItemTbls::ItemsGetSize()->pItems[kWide].wType = ItemTbls::ItemsGetSize()->pItems[kArmour].wType;
        Need(kWide, 48);
        Wear(201, 15);
        Check(!IsOnPlayer(100), "the charm counts too soon");
        Recalc();
        Check(IsOnPlayer(201) && IsOnPlayer(100), "the second one or the charm doesn't count");
        Check(StatsEx::StatsGetCurrentStat(g_pPlayer, UNITSTAT_strength, 0) == 45, "another strength");
        Check(!IsOnPlayer(200), "the first one stays without its strength");
    });
    Realm("sets help a charm, skills don't, and formulas take only what counts", [] {
        const auto Bonus = [](eD2UnitType eOwner, int nStat, int nValue) {
            auto* p = (D2StatListExStrc*)StatsEx::AllocStatList(nullptr, 0, 0, eOwner, 1);
            StatsEx::SetStatValue(p, (eD2UnitStat)nStat, nValue, 0);
            StatsEx::AttachStatListToUnit(g_pPlayer, p, 1);
        };
        const auto Is = [](int nNeeds, int nShown, const char* sz) {
            const int n = CharmPage::ForNeeds(g_pPlayer, UNITSTAT_strength), nAll = StatsEx::StatsGetCurrentStat(g_pPlayer, UNITSTAT_strength, 0);
            Check(n == nNeeds && nAll == nShown, std::string(sz) + ": " + std::to_string(n) + " of " + std::to_string(nAll));
        };
        Is(50, 50, "alone");
        Bonus(UNIT_ITEM, UNITSTAT_strength, 7);
        Is(57, 57, "a set");
        Bonus(UNIT_PLAYER, UNITSTAT_strength, 100);
        Is(57, 157, "a skill");
        // Per level (op 2, by 1/8), per another stat (op 2), and percent (op 11), as the tables have them.
        constexpr int kPerLevel = 220, kPercent = 359, kPerOther = 304, kOther = 306;
        auto& tLine = D2Common::DATATBLS::MonsterTbls::sgtDataTable.pTxtItemStatCost[UNITSTAT_strength];
        tLine.bReferencedByOpStat = 1;
        tLine.aOpRelations[0] = {UNITSTAT_level, kPerLevel, 2, 3};
        tLine.aOpRelations[1] = {kOther, kPerOther, 2, 0};
        tLine.aOpRelations[2] = {-1, kPercent, 11, 0};
        g_pPlayer->pStatsEx->sStatList.eOwnerType = UNIT_PLAYER;
        const auto Refresh = [] {
            StatsEx::SetUnitStat(g_pPlayer, UNITSTAT_strength, 51, 0);
            StatsEx::SetUnitStat(g_pPlayer, UNITSTAT_strength, 50, 0);
        };
        Bonus(UNIT_ITEM, kPerLevel, 8);
        Refresh();
        Is(107, 207, "per level");
        Bonus(UNIT_ITEM, kPerOther, 2);
        Refresh();
        Is(107, 207, "per nothing");
        Bonus(UNIT_PLAYER, kOther, 10);  // a skill's: what an item multiplies it with counts for no charm
        Refresh();
        Is(107, 227, "per a skill's");
        Bonus(UNIT_ITEM, kPercent, 100);
        Refresh();
        Is(164, 384, "percent");
        Need(kSmall, 164);
        Charm(100, kSmall, 0, 0);
        Check(IsOnPlayer(100), "a charm that needs just that");
        Need(kSmall, 165);
        Recalc();
        Check(!IsOnPlayer(100), "a charm that needs one more");
    });
    for (const bool bTest : {false, true}) {
        Case(bTest ? "a game with a test server, then an offline game" : "a realm game, then an offline game", Role::None, [&] {
            // What the save of an offline hero makes of a new inventory.
            const auto Load = [] {
                D2UnitStrc* pHero = MakeMonster(kPlayer + 1);
                pHero->eUnitType = UNIT_PLAYER;
                pHero->pInventory = Inv::CreatePlayerInventory(nullptr, pHero);
                std::vector<int> a;
                for (int nPage : {0, 3, 4, 6}) {
                    a.push_back(D2Common::Units::GetInventoryRecordId(pHero, (uint8_t)nPage, 1));
                    D2UnitStrc* p = MakeItem();
                    p->nUnitGUID = 500 + (uint32_t)nPage;
                    p->nClassId = kSmall;
                    if (nPage != 6) {
                        Inv::PlaceItemAtCoords(pHero->pInventory, p, 0, 0, a.back(), 1, (uint8_t)nPage);
                    }
                }
                a.push_back(pHero->pInventory->nGridCount);
                return a;
            };
            MakeWorld(false);
            const std::vector<int> aNever = Load();
            Check(aNever.back() == 7, "an offline hero has " + std::to_string(aNever.back()) + " grids");
            if (bTest) {
                Check(D2Client::UI::ExtraPages::SetTestServer([](const uint8_t*, int) {}), "no test server");
            } else {
                MakeWorld(true);
            }
            g_aThings[100] = {};
            Put(100, 6, 0, 0);
            Check(CharmPage::IsOn() && g_pPlayer->pInventory->nGridCount == 9, "no page in the first game");
            D2Net::SRC::RealmLink::SetActive(false);
            g_fnLoads = [&] {
                Check(!CharmPage::IsOn(), "the save is loaded with the page on");
                Check(Load() == aNever, "the hero has another inventory");
                fflush(nullptr);
                _exit(g_nFailures ? 1 : 0);
            };
            D2Client::GAME::Game::PfModesEnterGame();
            Check(false, "no game was made");
        });
    }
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
