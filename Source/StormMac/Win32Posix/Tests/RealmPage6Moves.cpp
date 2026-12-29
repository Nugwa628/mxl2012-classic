// The moves of the charm page (D2Client/UI/ExtraPages.cpp) against a made-up server that is slow, says no, or says nothing.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/StormMac/Win32Posix/Tests/RealmPage6World.h"

#include <deque>
#include <set>

#include "Source/D2Client/UI/ExtraPages.h"
#include "Source/D2Client/UI/ExtraPages.Rules.h"
#include "Source/D2Client/UI/QuickMove.h"
#include "Source/D2Client/UI/ui.h"
#include "Source/D2Client/Unit/Item.h"

namespace {

namespace Pages = D2Client::UI::ExtraPages;
using Bytes = std::vector<uint8_t>;
using D2Client::UNIT::PlayerIsUnInterruptable;

int g_nTick = 1000, g_nCannot;
int32_t g_nHasPages = 1;  // what the realm library says

uint32_t U32(const uint8_t* p) {
    uint32_t n;
    memcpy(&n, p, 4);
    return n;
}

Bytes Mod(Bytes a) {
    a.insert(a.begin(), {0xec, 6, 0, (uint8_t)a.size(), 0});
    return a;
}

// The server's half. Its answers go out in order, each after some ticks.
struct Server {
    int nRefusePercent = 0, nSilentPercent = 0, nMostDelay = 1;
    bool bYesFirst = false;  // the answer before the item's own message
    bool bBusy = false;  // a trade or a box of its own holds the inventory
    std::mt19937 tRandom{1};
    std::deque<std::pair<int, Bytes>> aComing;
    std::vector<Bytes> aGot;
    std::set<uint32_t> aSeqs;
    double fBucket = 8;
    int nBucketTick = 0;

    bool Chance(int nPercent) { return (int)(tRandom() % 100) < nPercent; }
    void Answer(const std::function<void()>& fn) {
        std::vector<Bytes> a;
        g_pOnTheirWay = &a;
        fn();
        g_pOnTheirWay = nullptr;
        const int nAt = std::max(aComing.empty() ? 0 : aComing.back().first, g_nTick + 1 + (int)(tRandom() % (unsigned)nMostDelay));
        if (bYesFirst) {
            std::reverse(a.begin(), a.end());
        }
        for (Bytes& t : a) {
            aComing.emplace_back(nAt + (bYesFirst && &t != &a[0] ? 5 : 0), std::move(t));
        }
    }
    uint32_t Held() const {
        for (const auto& [n, t] : g_aThings) {
            if (t.nPage < 0) {
                return n;
            }
        }
        return 0;
    }
    // Such an item stays where it is: no command may name it.
    static bool IsOutside(uint32_t nGuid) {
        const auto it = g_aThings.find(nGuid);
        return it != g_aThings.end() && it->second.nPage == 6 && (it->second.nX + it->second.Width() > 10 || it->second.nY + it->second.Height() > 6);
    }
    static bool IsGood(const Thing& t, int nPage, int nX, int nY) {
        const bool bCharm = t.nClass != kArmour, bIn = nX + t.Width() <= 10 && nY + t.Height() <= 6, bOut = nX >= 10 || nY >= 6;
        return nPage == 0 || (nPage == 6 && (bIn ? bCharm : bOut));
    }
    int Move(uint32_t nGuid, int nPage, int nX, int nY) {
        const auto it = g_aThings.find(nGuid);
        if (it == g_aThings.end() || it->second.nPage < 0) {
            return 4;
        }
        if (Held() || bBusy || !IsGood(it->second, nPage, nX, nY) || !IsFree(nGuid, it->second, nPage, nX, nY)) {
            return 6;
        }
        Put(nGuid, nPage, nX, nY);
        return 0;
    }
    void Got(const uint8_t* p, int n) {
        aGot.emplace_back(p, p + n);
        Check(!IsOutside(U32(p + (p[0] == 0xec ? 11 : 1))) && (p[0] != 0x1f || !IsOutside(U32(p + 5))), "a command names an item outside the gold part");
        const bool bNo = Chance(nRefusePercent), bSilent = Chance(nSilentPercent);
        if (p[0] == 0xec) {
            Check(n == 18 && p[1] == 6 && !p[2] && p[3] == 13 && !p[4] && p[5] == 2 && !p[6], "not a Move");
            Check(aSeqs.insert(U32(p + 7)).second, "a number twice");
            fBucket = std::min(8.0, fBucket + (g_nTick - nBucketTick) * 0.32);
            nBucketTick = g_nTick;
            Check(fBucket >= 1, "too fast for the server");
            fBucket -= 1;
            const uint32_t nGuid = U32(p + 11);
            const int nPage = p[15], nX = p[16], nY = p[17];
            const auto it = g_aThings.find(nGuid);
            Check(nPage == 0 || nPage == 6, "to another page");
            Check(it != g_aThings.end() && (nPage == 0 || IsGood(it->second, 6, nX, nY)) && (nPage == 0 || (nX < 10 && nY < 6)), "past the gold part, or no charm");
            Answer([&] {
                const int nResult = bNo ? 6 : bSilent ? 6 : Move(nGuid, nPage, nX, nY);
                if (!bSilent) {
                    Bytes a = {102, 0, p[7], p[8], p[9], p[10], p[11], p[12], p[13], p[14], (uint8_t)nResult, p[15], p[16], p[17]};
                    Give(Mod(a));
                }
            });
            return;
        }
        if (bNo || bSilent) {
            return;
        }
        const uint32_t nGuid = U32(p + 1);
        const auto it = g_aThings.find(nGuid);
        Check(it != g_aThings.end(), "an item nobody has");
        Answer([&] {
            if (p[0] == 0x18) {
                Check(n == 17 && U32(p + 13) == 0, "0x18 takes the bag alone");
                if (it->second.nPage < 0 && IsFree(nGuid, it->second, 0, (int)U32(p + 5), (int)U32(p + 9))) {
                    Put(nGuid, 0, (int)U32(p + 5), (int)U32(p + 9));
                }
            } else if (p[0] == 0x19) {
                Check(n == 5, "0x19 has another size");
                if (it->second.nPage == 0 && !Held()) {
                    Lift(nGuid);
                }
            } else if (p[0] == 0x1f) {
                const uint32_t nUnder = U32(p + 5);
                const int nX = (int)U32(p + 9), nY = (int)U32(p + 13);
                const auto itUnder = g_aThings.find(nUnder);
                if (n != 17 || it->second.nPage >= 0 || itUnder == g_aThings.end() || itUnder->second.nPage != 6 || !IsGood(it->second, 6, nX, nY)) {
                    return;
                }
                const Thing tOld = itUnder->second;
                itUnder->second.nPage = -2;
                const bool bFree = IsFree(nGuid, it->second, 6, nX, nY);
                itUnder->second = tOld;
                if (bFree) {
                    itUnder->second.nX = nX, itUnder->second.nY = nY;
                    Swap(nGuid, nUnder);
                }
            } else {
                Check(false, "another command");
            }
        });
    }
    void Deliver() {
        while (!aComing.empty() && aComing.front().first <= g_nTick) {
            const Bytes a = std::move(aComing.front().second);
            aComing.pop_front();
            Give(a);
        }
    }
};
Server* g_pServer;

}  // namespace

extern "C" int32_t __wrap__ZN8D2Client4GAME4Game13GetEntryIndexEv() { return g_nTick; }
extern "C" void __wrap__ZN8D2Client4GAME3Msg27NET_D2GS_CLIENT_Send_ExternEPhi(uint8_t* p, int32_t n) { g_pServer->Got(p, n); }
extern "C" void __wrap__ZN8D2Client4GAME3Msg11D2GSSendIntEhi(uint8_t nId, int32_t n) {
    uint8_t a[5] = {nId};
    memcpy(a + 1, &n, 4);
    g_pServer->Got(a, 5);
}
extern "C" void __wrap__ZN8D2Client4GAME3Msg20D2GSSendIntIntIntIntEhiiii(uint8_t nId, int32_t n1, int32_t n2, int32_t n3, int32_t n4) {
    uint8_t a[17] = {nId};
    const int32_t an[] = {n1, n2, n3, n4};
    memcpy(a + 1, an, 16);
    g_pServer->Got(a, 17);
}
extern "C" int32_t __wrap_xp_has_player_pages() { return g_nHasPages; }
extern "C" void __wrap__ZN8D2Client4UNIT7UnitSnd15PlayPlayerSoundEP10D2UnitStrct(D2UnitStrc*, uint16_t) { g_nCannot++; }
extern "C" int32_t __wrap__ZN8D2Client4UNIT18SoundGetIdFromUnitEP10D2UnitStrc(D2UnitStrc*) { return 0; }

namespace {

void Accept() {
    Bytes a = {101, 0, 1, 0, 0, 1, '1', '.', '0', '.', '0'};
    a.resize(22);
    Give(Mod(a));
    Give(Mod({103, 0, 0, 1, 1, 6, 16, 16, 0, 1, 0, 0, 10, 6}));
}

auto& Flag(eD2UIvars e) { return (&D2Client::UI::Draw::GFX_bShowUIFlag.Game)[e]; }

void Play(const char* szName, bool bRealm, const std::function<void(Server&)>& fn) {
    Case(szName, Role::None, [&] {
        MakeWorld(bRealm);
        Flag(UI_INVENTORY) = 1;
        Pages::Reset();
        Server t;
        g_pServer = &t;
        t.nBucketTick = g_nTick;
        fn(t);
    });
}

void Pass(Server& t, int nTicks) {
    for (int i = 0; i < nTicks; i++) {
        g_nTick++;
        t.Deliver();
        Pages::Step(true);
    }
}

D2UnitStrc* Unit(uint32_t n) { return CUnit::UnitGetFromId((int)n, UNIT_ITEM); }

void Has(uint32_t nGuid, int nClass, int nPage, int nX, int nY) {
    g_aThings[nGuid] = {nClass};
    Put(nGuid, nPage, nX, nY);
}
void Holds(uint32_t nGuid, int nClass) {
    Has(nGuid, nClass, 0, kBagColumns - 2, kBagRows - 2);
    Lift(nGuid);
}
bool IsAt(uint32_t nGuid, int nPage, int nX, int nY) {
    const Thing& t = g_aThings[nGuid];
    return t.nPage == nPage && (nPage < 0 || (t.nX == nX && t.nY == nY));
}

// Whatever went wrong before: the client has what the server has, and everything can be used again.
void AtRest(const char* szAfter) {
    Agrees(szAfter);
    Check(!Pages::IsUnderWay(), std::string(szAfter) + ": a move never ends");
    for (const auto& [n, t] : g_aThings) {
        Check(!Pages::IsWaiting(Unit(n)) && !PlayerIsUnInterruptable(Unit(n)), std::string(szAfter) + ": an item is blocked");
    }
}

void FillBag(uint32_t nFrom, int nLeave = 0) {
    for (int i = 0; i < kBagColumns * kBagRows - nLeave; i++) {
        Thing t;
        if (IsFree(0, t, 0, i % kBagColumns, i / kBagColumns)) {
            Has(nFrom + (uint32_t)i, kSmall, 0, i % kBagColumns, i / kBagColumns);
        }
    }
}

// Random play. nTrouble: panels that open and boxes the server knows of.
void AnyPlay(Server& t, unsigned nSeed, int nTrouble) {
    t.tRandom.seed(nSeed);
    std::mt19937 tRandom(nSeed + 1000);
    const auto R = [&](int n) { return (int)(tRandom() % (unsigned)n); };
    uint32_t nNext = 100;
    for (int i = 0; i < 30; i++) {
        Thing tNew;
        tNew.nClass = R(6) ? R(2) ? kSmall : R(2) ? kTall : kWide : kArmour;
        const int nPage = R(2) ? 6 : 0, nX = R(R(4) ? 10 : 16), nY = R(R(4) ? 6 : 16);
        if (IsFree(0, tNew, nPage, nX, nY) && (!nPage || Server::IsGood(tNew, 6, nX, nY))) {
            Has(nNext++, tNew.nClass, nPage, nX, nY);
        }
    }
    int nSent = 0;
    for (int nRound = 0; nRound < 12 && !g_nFailures; nRound++) {
        for (int i = 0; i < 400; i++) {
            Pass(t, 1);
            if (R(1000) < nTrouble) {
                (&D2Client::UI::Draw::GFX_bShowUIFlag.Game)[UI_STASH] = R(3) == 0;
                t.bBusy = R(4) == 0;
                Flag(UI_INVENTORY) = R(2);
            }
            const auto it = std::next(g_aThings.begin(), R((int)g_aThings.size()));
            const size_t nWas = t.aGot.size();
            bool bSent = false;
            switch (R(11)) {
                case 0: bSent = Pages::ClickSquare(R(12) - 1, R(8) - 1); break;
                case 1: bSent = Pages::QuickMove(Unit(it->first)); break;
                case 2: {
                    // The player's own click in the bag, as the original sends it.
                    D2UnitStrc* pHand = Inv::INVENTORYGetHandItem(g_pPlayer->pInventory);
                    const uint32_t nHand = pHand ? pHand->nUnitGUID : 0;
                    if (D2Client::UI::QuickMove::IsUnderWay()) {
                        break;
                    }
                    if (pHand && !PlayerIsUnInterruptable(pHand)) {
                        const int32_t nX = R(kBagColumns), nY = R(kBagRows);
                        if (IsFree(nHand, g_aThings[nHand], 0, nX, nY)) {
                            t.Answer([&] { Put(nHand, 0, nX, nY); });
                        }
                    } else if (!pHand && it->second.nPage == 0 && !t.Held() && !PlayerIsUnInterruptable(Unit(it->first))) {
                        t.Answer([&] { Lift(it->first); });
                    }
                    continue;
                }
                default: break;
            }
            Check(bSent == (t.aGot.size() == nWas + 1), "what it says and what it sent differ");
        }
        (&D2Client::UI::Draw::GFX_bShowUIFlag.Game)[UI_STASH] = 0;
        t.bBusy = false;
        Pass(t, 200);
        AtRest(("seed " + std::to_string(nSeed) + ", round " + std::to_string(nRound)).c_str());
        nSent = (int)t.aGot.size();
    }
    Check(nSent > 100, "hardly anything was sent: " + std::to_string(nSent));
}

int CasesOfTheMoves() {
    Play("not ready without the page, and outside the realm", true, [](Server& t) {
        Has(100, kSmall, 0, 0, 0);
        Check(!Pages::IsReady() && !Pages::QuickMove(Unit(100)) && !Pages::ClickSquare(0, 0) && Pages::WhatFits(Unit(100), 0, 0) == Pages::kPlaceNo, "ready too soon");
        Accept();
        Check(Pages::IsReady() && Pages::WhatFits(Unit(100), 0, 0) == Pages::kPlaceFree, "not ready");
        g_nHasPages = 0;
        Check(!Pages::IsReady() && !Pages::QuickMove(Unit(100)), "ready without the server's page");
        Check(t.aGot.empty(), "something was sent");
        g_nHasPages = 1;
        Pages::Reset();
        Check(!Pages::IsReady(), "ready in the next game");
    });
    Play("messages that are broken or another's are left out", true, [](Server&) {
        Accept();
        Has(100, kSmall, 0, 0, 0);
        for (Bytes a : {Bytes{0xec, 5, 0, 2, 0, 101, 0}, Mod({9, 0}), Mod({}), Mod({102, 0, 1}), Mod({1, 0, 1, 0})}) {
            Pages::HandleMessage(a.data(), (int)a.size());
            Check(Pages::IsReady(), "one of them counts");
        }
        for (Bytes a : {Bytes{}, Bytes{0xec}, Bytes{0xec, 6, 0, 9, 0, 101, 0}}) {
            Pages::HandleMessage(a.data(), (int)a.size());
            Check(Pages::IsReady(), "a cut one counts");
        }
        Bytes a = Mod({103, 0, 0, 9, 0});
        Pages::HandleMessage(a.data(), (int)a.size());
        Check(!Pages::IsReady(), "a layout nobody has announced is believed");
    });
    Play("one press each way", true, [](Server& t) {
        Accept();
        Has(100, kTall, 0, 5, 5);
        Has(101, kSmall, 6, 0, 0);
        Check(Pages::QuickMove(Unit(100)) && Pages::IsWaiting(Unit(100)) && !Pages::QuickMove(Unit(100)), "not sent, or sent twice");
        Check(PlayerIsUnInterruptable(Unit(100)), "another command could go out");
        Pass(t, 3);
        Check(IsAt(100, 6, 1, 0), "not on the first free squares");
        AtRest("to the page");
        Check(Pages::QuickMove(Unit(100)), "not sent back");
        Pass(t, 3);
        Check(IsAt(100, 0, 0, 0), "not in the bag");
        AtRest("to the bag");
        Has(102, kArmour, 0, 5, 5);
        const int nWas = g_nCannot;
        Check(!Pages::QuickMove(Unit(102)) && g_nCannot == nWas + 1, "mail goes to the page");
    });
    Play("two moves at once take different squares", true, [](Server& t) {
        Accept();
        t.nMostDelay = 10;
        for (uint32_t n = 100; n < 105; n++) {
            Has(n, kSmall, 0, (int)n - 100, 0);
        }
        for (uint32_t n = 100; n < 105; n++) {
            Check(Pages::QuickMove(Unit(n)), "not sent");
        }
        Pass(t, 60);
        for (uint32_t n = 100; n < 105; n++) {
            Check(IsAt(n, 6, (int)n - 100, 0), "in another place");
        }
        AtRest("five");
    });
    Play("no more at once than the server takes", true, [](Server& t) {
        Accept();
        for (int i = 0; i < 20; i++) {
            Has(100 + (uint32_t)i, kSmall, 0, i % 10, i / 10);
        }
        int nSent = 0;
        for (int i = 0; i < 20; i++) {
            nSent += Pages::QuickMove(Unit(100 + (uint32_t)i));
        }
        Check(nSent == 7 && t.aGot.size() == 7, "not seven");
        Pass(t, 25);
        for (int i = 7; i < 20; i++) {
            nSent += Pages::QuickMove(Unit(100 + (uint32_t)i));
        }
        Check(nSent == 14, "not seven a second");
        Pass(t, 5);
        AtRest("fourteen");
    });
    Play("the place is taken in the meantime", true, [](Server& t) {
        Accept();
        t.nMostDelay = 1;
        Holds(100, kSmall);
        Has(101, kSmall, 0, 0, 0);
        Check(Pages::ClickSquare(0, 0), "not put down");
        t.Answer([] { Put(101, 6, 0, 0); });
        Pass(t, 5);
        Check(t.aGot.size() == 1 && g_aThings[100].nPage == 0, "sent onto another item");
        AtRest("taken");
        Check(Pages::QuickMove(Unit(100)) && Pages::WhatFits(Unit(101), 1, 0) == Pages::kPlaceNo, "where another is going");
        Pass(t, 5);
        Check(IsAt(100, 6, 1, 0), "not beside it");
        AtRest("both");
    });
    Play("the pointer: down, up, and one for another", true, [](Server& t) {
        Accept();
        Holds(100, kSmall);
        Check(Pages::WhatFits(Unit(100), 9, 5) == Pages::kPlaceFree && Pages::ClickSquare(9, 5) && Pages::IsUnderWay(), "not put down");
        Check(D2Client::UI::QuickMove::IsPending() && D2Client::UI::QuickMove::IsWaiting(Unit(100)), "the other moves don't wait for it");
        Pass(t, 6);
        Check(IsAt(100, 6, 9, 5) && t.aGot.size() == 2, "not there");
        AtRest("down");
        Check(Pages::ClickSquare(9, 5), "not lifted");
        Pass(t, 6);
        Check(IsAt(100, -1, 0, 0) && t.aGot.size() == 4, "not on the pointer");
        AtRest("up");
        Has(101, kSmall, 6, 3, 3);
        Check(Pages::WhatFits(Unit(100), 3, 3) == Pages::kPlaceSwap && Pages::ClickSquare(3, 3), "no swap");
        Pass(t, 6);
        Check(IsAt(100, 6, 3, 3) && IsAt(101, -1, 0, 0) && t.aGot.size() == 5, "not swapped by one command");
        AtRest("swapped");
    });
    Play("what fits where", true, [](Server& t) {
        Accept();
        Has(100, kSmall, 6, 0, 0);
        Has(101, kSmall, 6, 1, 0);
        Has(102, kSmall, 6, 12, 2);
        Holds(103, kWide);
        const struct { int nX, nY; Pages::Place e; } a[] = {{0, 0, Pages::kPlaceNo}, {1, 0, Pages::kPlaceSwap}, {2, 0, Pages::kPlaceFree}, {8, 5, Pages::kPlaceFree}, {9, 0, Pages::kPlaceNo},
                                                            {10, 0, Pages::kPlaceNo}, {0, 6, Pages::kPlaceNo}, {-1, 0, Pages::kPlaceNo}, {0, -1, Pages::kPlaceNo}, {12, 2, Pages::kPlaceNo},
                                                            {15, 15, Pages::kPlaceNo}, {16, 16, Pages::kPlaceNo}, {300, 1, Pages::kPlaceNo}};
        for (const auto& i : a) {
            Check(Pages::WhatFits(Unit(103), i.nX, i.nY) == i.e, "wrong at " + std::to_string(i.nX) + "," + std::to_string(i.nY));
            if (i.e == Pages::kPlaceNo) {
                Check(!Pages::ClickSquare(i.nX, i.nY), "sent");
            }
        }
        Check(Pages::WhatFits(nullptr, 0, 0) == Pages::kPlaceNo && t.aGot.empty(), "something was sent");
        Put(103, 0, 0, 0);
        Holds(104, kArmour);
        Check(Pages::WhatFits(Unit(104), 5, 3) == Pages::kPlaceNo && !Pages::ClickSquare(5, 3) && t.aGot.empty(), "mail fits");
    });
    for (const char* szHow : {"moves and swaps", "a full bag", "a refused move", "a silent server", "another act", "a new connection"}) {
        Play((std::string("items outside the gold part stay where they are: ") + szHow).c_str(), true, [&](Server& t) {
            const std::string sHow = szHow;
            Accept();
            // Beside it, below it, over its edges, and in the last corner.
            const struct { uint32_t n; int nClass, nX, nY; } aOut[] = {{100, kSmall, 12, 2}, {101, kArmour, 10, 0}, {102, kTall, 0, 7}, {103, kWide, 9, 3}, {104, kTall, 4, 5}, {105, kSmall, 15, 15}};
            for (const auto& i : aOut) {
                Has(i.n, i.nClass, 6, i.nX, i.nY);
            }
            const auto Stay = [&](const char* szAfter) {
                for (const auto& i : aOut) {
                    Check(IsAt(i.n, 6, i.nX, i.nY) && !Pages::IsCounting(Unit(i.n)), std::string(szAfter) + ": one has moved, or counts");
                }
                AtRest(szAfter);  // the client's squares, and the bonuses without theirs
            };
            const auto Reach = [&](const char* szAfter) {
                const size_t nWas = t.aGot.size();
                for (const auto& i : aOut) {
                    Check(!Pages::QuickMove(Unit(i.n)), std::string(szAfter) + ": a quick move takes one");
                    const Thing& tIt = g_aThings[i.n];
                    for (int k = 0; k < tIt.Width() * tIt.Height(); k++) {
                        Check(!Pages::ClickSquare(i.nX + k % tIt.Width(), i.nY + k / tIt.Width()), std::string(szAfter) + ": a click takes one");
                    }
                }
                Check(t.aGot.size() == nWas, std::string(szAfter) + ": something was sent");
                Stay(szAfter);
            };
            Reach("at first");
            Has(110, kSmall, 6, 0, 0);
            Has(111, kSmall, 0, 0, 0);
            if (sHow == "moves and swaps") {
                Check(Pages::QuickMove(Unit(111)) && Pages::QuickMove(Unit(110)), "not sent");
                Pass(t, 5);
                Check(IsAt(111, 6, 1, 0) && g_aThings[110].nPage == 0, "not moved");
                Stay("two moves");
                Lift(110);
                Reach("with one on the pointer");  // nor does it swap with those over the edges
                Check(Pages::ClickSquare(1, 0), "no swap");
                Pass(t, 5);
                Check(IsAt(110, 6, 1, 0) && IsAt(111, -1, 0, 0), "not swapped");
                Stay("a swap");
                // Every square of the gold part: what is given out never lies on them.
                Put(111, 0, 0, 0);
                int nOn = 0;
                for (uint32_t n = 200; n < 260; n++) {
                    Has(n, kSmall, 0, 5, 5);
                    Pages::QuickMove(Unit(n));
                    Pass(t, 5);
                    nOn += g_aThings[n].nPage == 6;
                    if (g_aThings[n].nPage == 0) {
                        Lift(n, ITEMFLAG_REMOVED);
                    }
                }
                Check(nOn == 57, "not every free square is used: " + std::to_string(nOn));  // 60 without 110 and the two over the edges
                Stay("a full page");
            } else if (sHow == "a full bag") {
                FillBag(200);
                Reach("a full bag");
                Check(!Pages::QuickMove(Unit(110)) && t.aGot.empty(), "something was sent");
                Stay("a full bag");
            } else if (sHow == "a refused move" || sHow == "a silent server") {
                (sHow == "a refused move" ? t.nRefusePercent : t.nSilentPercent) = 100;
                Check(Pages::QuickMove(Unit(111)) && Pages::ClickSquare(0, 0), "not sent");
                Pass(t, 60);
                Check(IsAt(111, 0, 0, 0) && IsAt(110, 6, 0, 0), "moved after all");
                Reach("after it");
            } else if (sHow == "another act") {
                // The game leaves the player for a while, in the middle of a move.
                Check(Pages::ClickSquare(0, 0), "not lifted");
                for (int i = 0; i < 5; i++) {
                    g_nTick++;
                    Pages::Step(false);
                }
                Pass(t, 60);
                Reach("in the other act");
            } else {
                // Everything goes and is told anew: a new player, the page, and the items in another order.
                const auto aThings = g_aThings;
                D2Client::UI::QuickMove::NewGame();
                g_aThings.clear();
                std::fill_n(CUnit::ServerSideUnitHashTables[UNIT_ITEM], 128, nullptr);
                MakeWorld(true);
                Check(!Pages::IsReady(), "ready before the welcome");
                Accept();
                g_aThings = aThings;
                for (auto it = aThings.rbegin(); it != aThings.rend(); ++it) {
                    Put(it->first, it->second.nPage, it->second.nX, it->second.nY);
                }
                Reach("after the welcome");
                Check(Pages::QuickMove(Unit(111)), "not sent");
                Pass(t, 5);
                Check(IsAt(111, 6, 1, 0), "not moved");
                Stay("a move after it");
            }
        });
    }
    Play("a full bag: only what needs no place in it", true, [](Server& t) {
        Accept();
        Has(100, kSmall, 6, 0, 0);
        Has(101, kSmall, 6, 12, 2);
        Holds(102, kSmall);
        FillBag(200);
        const int nWas = g_nCannot;
        Check(!Pages::ClickSquare(5, 5) && !Pages::QuickMove(Unit(100)) && !Pages::QuickMove(Unit(101)) && t.aGot.empty() && g_nCannot == nWas + 3, "something was sent, or no sound");
        AtRest("full");
        Check(Pages::ClickSquare(0, 0), "no swap");
        Pass(t, 5);
        Check(IsAt(102, 6, 0, 0) && IsAt(100, -1, 0, 0), "not swapped");
        AtRest("swapped");
    });
    Play("nothing is sent while a panel holds the inventory, or by the dead", true, [](Server& t) {
        Accept();
        Has(100, kSmall, 0, 0, 0);
        Has(101, kSmall, 6, 0, 0);
        auto* const pFlags = &D2Client::UI::Draw::GFX_bShowUIFlag.Game;
        for (const auto e : {UI_NPCMENU, UI_NPCSHOP, UI_MPTRADE, UI_STASH, UI_CUBE, UI_ANVIL, UI_WAYPOINT, UI_MERCINV}) {
            pFlags[e] = 1;
            Check(!Pages::QuickMove(Unit(100)) && !Pages::ClickSquare(0, 0), "sent with a panel open");
            pFlags[e] = 0;
        }
        const auto nMode = g_pPlayer->eAnimMode;
        memset(&g_pPlayer->eAnimMode, 0, sizeof(nMode));
        *(uint8_t*)&g_pPlayer->eAnimMode = 17;
        Check(!Pages::QuickMove(Unit(100)) && !Pages::ClickSquare(0, 0), "sent by the dead");
        g_pPlayer->eAnimMode = nMode;
        Check(t.aGot.empty(), "something was sent");
        // Opened between the two steps: the item stays in the bag.
        Check(Pages::ClickSquare(0, 0), "not lifted");
        pFlags[UI_MPTRADE] = 1;
        Pass(t, 5);
        Check(t.aGot.size() == 1 && g_aThings[101].nPage == 0, "the second step went out");
        pFlags[UI_MPTRADE] = 0;
        AtRest("a trade");
    });
    for (const bool bSilent : {false, true}) {
        Play(bSilent ? "a server that says nothing" : "a server that says no", true, [&](Server& t) {
            Accept();
            Has(100, kSmall, 0, 0, 0);
            Has(101, kSmall, 6, 0, 0);
            (bSilent ? t.nSilentPercent : t.nRefusePercent) = 100;
            for (int i = 0; i < 3; i++) {
                Check(Pages::QuickMove(Unit(100)) && Pages::ClickSquare(0, 0), "not sent");
                Pass(t, 60);
                Check(IsAt(100, 0, 0, 0) && IsAt(101, 6, 0, 0), "something has moved");
                AtRest("two moves");
            }
            if (!bSilent) {
                Check(Pages::ClickSquare(0, 0), "not sent");
                Pass(t, 3);
                Check(!Pages::IsUnderWay(), "a no is not heard");
                AtRest("a no");
            }
            Lift(100);
            Check(Pages::ClickSquare(3, 3), "not put down");
            Pass(t, 60);
            AtRest("down");
            Check(Pages::ClickSquare(0, 0), "no swap");
            Pass(t, 60);
            AtRest("a swap");
            Check(t.aGot.size() == (bSilent ? 8 : 9), "something was sent again");
            t.nSilentPercent = t.nRefusePercent = 0;
            Check(Pages::ClickSquare(0, 0), "no swap after all that");
            Pass(t, 5);
            Check(IsAt(100, 6, 0, 0) && IsAt(101, -1, 0, 0), "not swapped");
            AtRest("in the end");
        });
    }
    Play("an answer after the time limit", true, [](Server& t) {
        Accept();
        t.nMostDelay = 1;
        Has(100, kSmall, 6, 0, 0);
        Check(Pages::ClickSquare(0, 0), "not lifted");
        t.aComing[0].first = t.aComing[1].first = g_nTick + 90;
        Pass(t, 60);
        Check(!Pages::IsUnderWay() && !Pages::IsWaiting(Unit(100)), "it still waits");
        Pass(t, 40);
        Check(t.aGot.size() == 1 && g_aThings[100].nPage == 0, "the lift went out after all");
        AtRest("late");
    });
    Play("the game leaves the player in the middle", true, [](Server& t) {
        Accept();
        Has(100, kSmall, 6, 0, 0);
        Check(Pages::ClickSquare(0, 0) && PlayerIsUnInterruptable(Unit(100)), "not lifted, or free for others");
        Pages::Step(false);
        Check(!Pages::IsUnderWay(), "it goes on");
        Pass(t, 10);
        Check(t.aGot.size() == 1, "the lift went out");
        AtRest("stopped");
        Check(Pages::QuickMove(Unit(100)), "not sent");
        Pass(t, 4);
        Check(Pages::ClickSquare(0, 0), "not lifted again");
        Pass(t, 1);
        Check(t.aGot.size() == 4 && PlayerIsUnInterruptable(Unit(100)), "free for others between the steps");
        Pass(t, 5);
        AtRest("lifted");
    });
    Play("a new game in the middle", true, [](Server& t) {
        Accept();
        Has(100, kSmall, 6, 0, 0);
        Check(Pages::ClickSquare(0, 0) && Pages::IsUnderWay(), "not lifted");
        D2Client::UI::QuickMove::NewGame();
        Check(!Pages::IsUnderWay() && !Pages::IsReady() && !Pages::IsWaiting(Unit(100)), "it goes on");
        t.aComing.clear();
        Accept();
        Pass(t, 10);
        Check(t.aGot.size() == 1, "the lift went out");
    });
    Play("the inventory closes in the middle of a lift: the charm stays in the bag", true, [](Server& t) {
        Accept();
        Has(100, kSmall, 6, 0, 0);
        for (const int nTicks : {0, 1}) {  // before the bag has it, and after the second step has gone out
            const size_t nWas = t.aGot.size();
            const int nSounds = g_nCannot;
            Flag(UI_INVENTORY) = 1;
            Check(Pages::ClickSquare(0, 0), "not lifted");
            Pass(t, nTicks);
            Flag(UI_INVENTORY) = 0;
            Pass(t, 10);
            Check(g_nCannot == nSounds, "a sound of something that can't be done");
            if (nTicks == 0) {
                Check(t.aGot.size() == nWas + 1 && g_aThings[100].nPage == 0, "it comes to the pointer");
                AtRest("closed at once");
                Check(Pages::QuickMove(Unit(100)), "not sent back");
                Pass(t, 5);
            } else {
                Check(t.aGot.size() == nWas + 2 && g_aThings[100].nPage == -1, "a lift that was sent is not waited for");
                AtRest("closed later");
            }
        }
    });
    Play("another panel takes the left side in the middle of a lift: the charm stays in the bag", true, [](Server& t) {
        Accept();
        Has(100, kSmall, 6, 0, 0);
        const int nSounds = g_nCannot;
        Check(Pages::IsShown() && Pages::ClickSquare(0, 0), "not lifted");
        Flag(UI_STATSCREEN) = 1;  // which holds nothing: moves may go on
        Check(!Pages::IsShown(), "still shown");
        Pass(t, 10);
        Check(t.aGot.size() == 1 && g_aThings[100].nPage == 0 && g_nCannot == nSounds, "it comes to the pointer");
        AtRest("another panel");
        Flag(UI_STATSCREEN) = 0;
    });
    Play("the inventory closes while a charm is put down: it gets there", true, [](Server& t) {
        Accept();
        Holds(100, kSmall);
        Check(Pages::ClickSquare(4, 4), "not put down");
        Flag(UI_INVENTORY) = 0;
        Pass(t, 10);
        Check(IsAt(100, 6, 4, 4), "it stays on the way");
        AtRest("down");
    });
    Play("the page goes away in the middle: nothing stays blocked", true, [](Server& t) {
        Accept();
        Has(100, kSmall, 6, 0, 0);
        Has(101, kSmall, 0, 5, 5);
        Check(Pages::QuickMove(Unit(101)) && Pages::ClickSquare(0, 0), "not sent");
        g_nHasPages = 0;
        Pages::Step(true);
        Check(!Pages::IsUnderWay() && !D2Client::UI::QuickMove::IsPending(), "the pointer is blocked");
        Check(!Pages::IsWaiting(Unit(100)) && !Pages::IsWaiting(Unit(101)) && !PlayerIsUnInterruptable(Unit(100)), "an item is blocked");
        Pass(t, 5);
        Check(t.aGot.size() == 2, "something else was sent");
    });
    Play("the yes comes before the item's own message: nothing is sent twice", true, [](Server& t) {
        Accept();
        t.bYesFirst = true;
        Has(100, kSmall, 0, 0, 0);
        Check(Pages::QuickMove(Unit(100)), "not sent");
        Pass(t, 2);
        Check(Pages::IsWaiting(Unit(100)) && !Pages::QuickMove(Unit(100)) && t.aGot.size() == 1, "sent again");
        Pass(t, 10);
        Check(IsAt(100, 6, 0, 0), "not there");
        AtRest("to the page");
        // The item's message never comes.
        Check(Pages::QuickMove(Unit(100)), "not sent back");
        t.aComing.pop_back();
        Put(100, 6, 0, 0);
        Pass(t, 60);
        AtRest("no message");
    });
    Play("which charms count", true, [](Server&) {
        Accept();
        Has(100, kSmall, 6, 0, 0);
        Has(101, kSmall, 6, 12, 2);
        Has(102, kArmour, 0, 0, 0);
        Has(103, kSmall, 0, 5, 0);
        Has(106, kSmall, 3, 0, 0);
        Check(Pages::IsCounting(Unit(100)) && Pages::IsCounting(Unit(103)), "one that counts");
        Check(!Pages::IsCounting(Unit(101)) && !Pages::IsCounting(Unit(102)) && !Pages::IsCounting(Unit(106)) && !Pages::IsCounting(nullptr) && !Pages::IsCounting(g_pPlayer),
              "one that doesn't");
        g_aThings[104] = {kSmall, kOnce}, g_aThings[105] = {kSmall, kOnce};
        Put(104, 6, 2, 0);
        Put(105, 6, 1, 0);
        Check(Pages::IsCounting(Unit(105)) && !Pages::IsCounting(Unit(104)), "not the one copy that counts");
        ItemTbls::ItemsGetSize()->pItems[kTall].nReqStr = 60;
        Has(107, kTall, 6, 5, 0);
        Check(!Pages::IsCounting(Unit(107)), "one whose needs are not met");
        Lift(100);
        Check(!Pages::IsCounting(Unit(100)), "one on the pointer");
        CharmPage::SetOn(false);
        Check(!Pages::IsCounting(Unit(103)), "outside the realm");
    });
    Play("no test server on the realm", true, [](Server&) {
        const auto Nothing = [](const uint8_t*, int) {};
        Check(!Pages::SetTestServer(Nothing) && CharmPage::IsOn(), "it is taken");
        Check(!Pages::SetTestServer(nullptr) && CharmPage::IsOn(), "the realm's page is gone");
        g_nHasPages = 0;
        Accept();
        Check(!Pages::IsReady(), "it is there");
    });
    Play("a test server goes with its game", false, [](Server&) {
        const auto Nothing = [](const uint8_t*, int) {};
        g_nHasPages = 0;
        const auto AcceptHere = [] {  // 0xEC itself is the realm's alone
            Bytes a = {101, 0, 1, 0, 0, 1, '1', '.', '0', '.', '0'};
            a.resize(22);
            for (const Bytes& t : {Mod(a), Mod({103, 0, 0, 1, 1, 6, 16, 16, 0, 1, 0, 0, 10, 6})}) {
                Pages::HandleMessage(t.data(), (int)t.size());
            }
        };
        for (const auto fnNew : {+[] { D2Client::UI::QuickMove::NewGame(); }, +[] { HostMessages::Reset(); }, +[] { Pages::SwitchOff(); }}) {
            Check(Pages::SetTestServer(Nothing) && CharmPage::IsOn(), "not taken");
            AcceptHere();
            Check(Pages::IsReady(), "not ready");
            fnNew();
            Check(!CharmPage::IsOn(), "the page is still on");
            AcceptHere();
            Check(!Pages::IsReady(), "the test server is still there");
        }
        Check(Pages::SetTestServer(Nothing), "not taken");
        D2Net::SRC::RealmLink::SetActive(true);
        HostMessages::Reset();
        AcceptHere();
        Check(CharmPage::IsOn() && !Pages::IsReady(), "it plays on the realm");
    });
    if (!D2_REALM_TEST_NO_WIFI) {
        Case("no test server with a Wi-Fi host", Role::Guest, [] {
            MakeWorld(false);
            Check(!Pages::SetTestServer([](const uint8_t*, int) {}) && !CharmPage::IsOn(), "it is taken");
        });
    }
    const struct { const char* szName; int nRefuse, nSilent, nDelay, nTrouble; } aPlay[] = {
        {"any play", 0, 0, 3, 0}, {"any play, far away", 0, 0, 25, 0}, {"any play, with a bad server", 15, 15, 80, 0}, {"any play, with all of it", 10, 10, 60, 40}};
    for (const auto& p : aPlay) {
        for (unsigned n = 1; n <= 5; n++) {
            Play(p.szName, true, [&](Server& t) {
                Accept();
                t.nRefusePercent = p.nRefuse, t.nSilentPercent = p.nSilent, t.nMostDelay = p.nDelay;
                AnyPlay(t, n, p.nTrouble);
            });
        }
    }
    return g_nFailures;
}

}  // namespace

int main() {
    setenv("D2_INSTALL_DIR", "/dev/null/none", 1);  // the panel's settings: none, not those of whoever runs this
    MakeStart();
    const int nFailures = CasesOfTheMoves();
    printf("%d failed\n", nFailures);
    fflush(nullptr);
    _exit(nFailures ? 1 : 0);
}
