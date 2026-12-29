// The charm page's rules (D2Client/UI/ExtraPages.Rules.h): the server's bytes, how often a Move goes out, and that every move ends.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Client/UI/ExtraPages.Rules.h"
#include "Source/StormMac/Win32Posix/Tests/PadTest.h"

#include <algorithm>
#include <random>

using namespace D2Client::UI::ExtraPages::Rules;

int g_nPadChecks;
int g_nPadFailures;

namespace {

using Bytes = std::vector<uint8_t>;

Bytes Welcome(int nProtocol, int nVerdict, int nFrames) {
    Bytes a = {101, 0, (uint8_t)nProtocol, 0, (uint8_t)nVerdict, (uint8_t)nFrames, '1', '.', '0', '.', '0'};
    a.resize(22);
    return a;
}
struct PageEntry {
    uint8_t nPage, nColumns, nRows;
    Bytes aRects;
};
const PageEntry kCharms = {6, 16, 16, {0, 0, 10, 6}};
Bytes Layout(int nIndex, int nTotal, const std::vector<PageEntry>& aPages) {
    Bytes a = {103, 0, (uint8_t)nIndex, (uint8_t)nTotal, (uint8_t)aPages.size()};
    for (const PageEntry& t : aPages) {
        a.insert(a.end(), {t.nPage, t.nColumns, t.nRows, 2, 'a', 'b', (uint8_t)(t.aRects.size() / 4)});
        a.insert(a.end(), t.aRects.begin(), t.aRects.end());
    }
    return a;
}
// On the heap and no byte longer, so that the sanitizers see a read past its end.
const char* Take(Session& t, const Bytes& a) {
    const std::vector<uint8_t> tCopy(a);
    return t.Take(tCopy.data(), (int)tCopy.size());
}

void TestBytes() {
    const uint8_t aMove[] = {0xec, 6, 0, 13, 0, 2, 0, 7, 0, 0, 0, 0x01, 0xef, 0xcd, 0xab, 5, 2, 3};
    const auto a = WriteMove({7, 0xabcdef01, 5, 2, 3});
    PAD_CHECK(a.size() == sizeof(aMove) && !memcmp(a.data(), aMove, sizeof(aMove)));

    for (int n = 0; n < 256; n++) {
        PAD_CHECK(IsResult(n) == (n < 8 || n == 9));
        PAD_CHECK(IsDone((uint8_t)n) == (n < 2));
    }
    const uint8_t aFive[] = {1, 2, 3, 4, 5};
    Reader t(aFive, 5);
    PAD_CHECK(t.Read(4) == 0x04030201 && !t.IsWhole() && !t.IsCut());
    PAD_CHECK(t.Read(2) == 0 && t.IsCut() && !t.IsWhole());
    PAD_CHECK(t.Read(1) == 0 && t.IsCut());
}

void TestSession() {
    Session t;
    PAD_CHECK(!t.IsReady() && t.WhyNot());
    PAD_CHECK(Take(t, Layout(0, 1, {kCharms})) && !t.IsReady());  // before the Welcome

    // Page 5 and an empty layout as the server's own tests have them.
    const Bytes aGolden = {103, 0, 0, 2, 1, 5, 10, 4, 6, 'P', 'a', 'g', 'e', ' ', '5', 1, 0, 0, 4, 2};
    PAD_CHECK(!Take(t, Welcome(1, 0, 2)) && !t.IsReady() && !t.IsSettled());
    PAD_CHECK(!Take(t, aGolden) && !t.IsReady());
    PAD_CHECK(!Take(t, Layout(1, 2, {kCharms})) && t.IsReady() && t.IsSettled());
    PAD_CHECK(Take(t, Layout(1, 2, {kCharms})) && !t.IsReady());  // one too many: nothing is believed any more
    PAD_CHECK(!Take(t, Welcome(1, 0, 1)) && !Take(t, {103, 0, 0, 1, 0}) && !t.IsReady() && t.IsSettled());
    PAD_CHECK(!Take(t, Welcome(1, 0, 0)) && !t.IsReady());

    PAD_CHECK(!Take(t, Welcome(1, 0, 2)) && !Take(t, Layout(0, 2, {kCharms})) && !t.IsReady());  // half a layout is none
    // Every session starts from nothing.
    PAD_CHECK(!Take(t, Welcome(1, 0, 1)) && !Take(t, Layout(0, 1, {kCharms})) && t.IsReady());
    PAD_CHECK(!Take(t, Welcome(1, 0, 1)) && !t.IsReady());
    PAD_CHECK(!Take(t, Layout(0, 1, {kCharms})) && t.IsReady());

    for (const Bytes& a : {Welcome(2, 0, 1), Welcome(1, 1, 1), Welcome(0, 0, 1)}) {
        PAD_CHECK(Take(t, a) && !t.IsReady());
        PAD_CHECK(Take(t, Layout(0, 1, {kCharms})) && !t.IsReady());
    }
    // Out of order, twice, another total.
    for (const Bytes& a : {Layout(1, 2, {kCharms}), Layout(0, 1, {kCharms}), Layout(0, 3, {kCharms})}) {
        PAD_CHECK(!Take(t, Welcome(1, 0, 2)) && Take(t, a) && !t.IsReady());
        PAD_CHECK(Take(t, Layout(0, 2, {kCharms})) && !t.IsReady());
    }
    PAD_CHECK(!Take(t, Welcome(1, 0, 2)) && !Take(t, Layout(0, 2, {kCharms})) && Take(t, Layout(1, 2, {kCharms})) && !t.IsReady());

    // Another size, another gold part.
    for (const PageEntry& tPage : {PageEntry{6, 10, 16, {0, 0, 10, 6}}, PageEntry{6, 16, 10, {0, 0, 10, 6}}, PageEntry{6, 16, 16, {}}, PageEntry{6, 16, 16, {0, 0, 10, 8}},
                                   PageEntry{6, 16, 16, {1, 0, 10, 6}}, PageEntry{6, 16, 16, {0, 1, 10, 6}}, PageEntry{6, 16, 16, {0, 0, 9, 6}},
                                   PageEntry{6, 16, 16, {0, 0, 10, 6, 0, 0, 10, 6}}, PageEntry{7, 16, 16, {0, 0, 10, 6}}}) {
        PAD_CHECK(!Take(t, Welcome(1, 0, 1)) && !Take(t, Layout(0, 1, {tPage})) && !t.IsReady() && t.WhyNot());
    }

    // Cut anywhere, or one byte too long.
    for (const Bytes& aGood : {Welcome(1, 0, 1), Layout(0, 1, {kCharms})}) {
        for (size_t n = 0; n <= aGood.size() + 1; n++) {
            Bytes a = aGood;
            a.resize(n);
            Session tCut;
            Take(tCut, Welcome(1, 0, 1));
            PAD_CHECK(!Take(tCut, a) == (n == aGood.size()));
            PAD_CHECK(tCut.IsReady() == (n == aGood.size() && aGood[0] == 103));
        }
    }
    Bytes aVersion = Welcome(1, 0, 1);
    std::fill(aVersion.begin() + 6, aVersion.end(), 'x');  // no end
    PAD_CHECK(Take(t, aVersion) && !t.IsReady());
    aVersion.back() = 0, aVersion[8] = 7;
    PAD_CHECK(Take(t, aVersion) && !t.IsReady());

    // Whatever comes: no read past the end, and never ready without the page.
    std::mt19937 tRandom(6);
    int nReady = 0;
    for (int i = 0; i < 200000; i++) {
        Session tAny;
        Take(tAny, Welcome(1, 0, 1));
        Bytes a = Layout(0, 1, {kCharms, {5, 10, 4, {0, 0, 4, 2}}});
        const Bytes aGood = a;
        for (int k = (int)(tRandom() % 3); k >= 0; k--) {
            a[tRandom() % a.size()] = (uint8_t)tRandom();
        }
        a.resize(tRandom() % 4 ? a.size() : tRandom() % (a.size() + 1));
        Take(tAny, a);
        nReady += tAny.IsReady();
        if (tAny.IsReady() && (a.size() < 16 || !std::equal(a.begin() + 5, a.begin() + 8, aGood.begin() + 5))) {
            PAD_CHECK(!"ready with another page");
        }
    }
    PAD_CHECK(nReady > 0 && nReady < 200000);
}

void TestBoard() {
    Board t(10, 6);
    Square tAt;
    PAD_CHECK(t.FindRoom(1, 1, &tAt) && !tAt.nX && !tAt.nY);
    t.Take(0, 0, 9, 1);
    PAD_CHECK(t.FindRoom(1, 1, &tAt) && tAt.nX == 9 && tAt.nY == 0);
    PAD_CHECK(t.FindRoom(2, 1, &tAt) && tAt.nX == 0 && tAt.nY == 1);
    PAD_CHECK(!t.IsFree(9, 0, 2, 1) && !t.IsFree(-1, 1, 1, 1) && !t.IsFree(0, 6, 1, 1) && !t.IsFree(0, 5, 1, 2) && t.IsFree(9, 5, 1, 1));
    t.Take(-3, 4, 40, 40);  // what lies past the edge takes nothing else
    PAD_CHECK(t.FindRoom(1, 3, &tAt) && tAt.nX == 9 && tAt.nY == 0);
    PAD_CHECK(!t.FindRoom(1, 5, &tAt) && !t.FindRoom(10, 4, &tAt) && !t.FindRoom(11, 1, &tAt));
}

// The server's bucket: 8 at once, 8 a second. The messages come late and bunched, by up to nJitter ms.
void TestPace() {
    for (const int nJitter : {0, 100}) {
        Pace t;
        std::mt19937 tRandom(3);
        double fBucket = 8;
        uint32_t nLast = 0;
        int nSent = 0, nRefused = 0;
        for (uint32_t nTick = 100; nTick < 100 + 25 * 60; nTick++) {
            while (t.May(nTick)) {
                t.Sent();
                nSent++;
                const uint32_t nMs = std::max<uint32_t>(nLast, nTick * 40 + (nJitter ? (uint32_t)tRandom() % (uint32_t)nJitter : 0));
                fBucket = std::min(8.0, fBucket + (nLast ? (nMs - nLast) * 0.008 : 0));
                nLast = nMs;
                nRefused += fBucket < 1;
                fBucket -= fBucket < 1 ? 0 : 1;
            }
        }
        PAD_CHECK(!nRefused);
        PAD_CHECK(nSent >= 7 * 60 - 7 && nSent <= 7 * 61);
    }
    Pace t;
    for (int i = 0; i < 7; i++) {
        PAD_CHECK(t.May(5));
        t.Sent();
    }
    PAD_CHECK(!t.May(5) && !t.May(8) && t.May(9));
    t.Sent();
    PAD_CHECK(!t.May(2) && t.May(2000000000u));  // a clock that goes back gives nothing
}

void TestOpenMoves() {
    OpenMoves t;
    const uint32_t nFirst = t.Add(9, 6, {2, 3}, 1, 3, 100);
    PAD_CHECK(nFirst == 1 && t.Has(9) && !t.Has(8) && t.Count() == 1);
    Board tPage(10, 6), tBag(10, 6);
    t.TakeSquares(6, &tPage);
    t.TakeSquares(0, &tBag);
    PAD_CHECK(!tPage.IsFree(2, 5, 1, 1) && tPage.IsFree(3, 3, 1, 3) && tBag.IsFree(2, 3, 1, 3));
    PAD_CHECK(!t.Answered(2, 9) && !t.Answered(1, 8) && t.Has(9));
    PAD_CHECK(t.Answered(1, 9) && !t.Has(9) && !t.Answered(1, 9));

    PAD_CHECK(t.Add(9, 0, {0, 0}, 1, 1, 100) == 2);
    t.Step(100 + kLimitTicks + 4, 5);
    PAD_CHECK(t.Has(9));
    t.Step(100 + kLimitTicks + 5, 5);
    PAD_CHECK(!t.Has(9) && !t.Answered(2, 9));  // an answer that comes too late is nobody's
    for (int i = 0; i < OpenMoves::kMost; i++) {
        PAD_CHECK(t.HasRoom());
        t.Add(20 + i, 6, {0, 0}, 1, 1, 200);
    }
    PAD_CHECK(!t.HasRoom() && t.Count() == 64);
    t.Step(10, 0);  // the clock of another game
    PAD_CHECK(t.HasRoom() && !t.Count());

    // A yes before the item's own message: blocked until the item has left its place, or for the time limit.
    const Spot tFrom{0, 1, 1}, tThere{6, 0, 0};
    uint32_t nSeq = t.Add(9, 6, {0, 0}, 1, 1, 100, tFrom);
    PAD_CHECK(!t.Done(nSeq, 8, tFrom) && !t.Done(nSeq + 1, 9, tFrom) && t.Done(nSeq, 9, tFrom) && t.Has(9));
    t.Arrived([&](uint32_t) { return tFrom; });
    PAD_CHECK(t.Has(9));
    t.Arrived([&](uint32_t n) { return n == 9 ? tThere : tFrom; });
    PAD_CHECK(!t.Has(9));
    nSeq = t.Add(9, 6, {0, 0}, 1, 1, 100, tFrom);
    t.Arrived([&](uint32_t) { return tThere; });
    PAD_CHECK(t.Has(9) && t.Done(nSeq, 9, tThere) && !t.Has(9));  // in the right order it ends with the yes
    nSeq = t.Add(9, 6, {0, 0}, 1, 1, 100, tFrom);
    PAD_CHECK(t.Done(nSeq, 9, tFrom));
    t.Step(100 + kLimitTicks, 0);
    PAD_CHECK(!t.Has(9));
}

// One item between a server that answers when and how it likes, and a Hop that sees only what has arrived.
enum Way { kToPage, kToPointer, kSwap };
struct World {
    std::mt19937 tRandom;
    int nLosePercent, nRefusePercent, nMostDelay;
    Lies eServer, eClient;
    struct Coming {
        uint32_t nAt;
        bool bAnswer;
        Lies eLies;
    };
    std::vector<Coming> aComing;
    uint32_t nLastAt = 0;
    int nCommands = 0;

    void Command(uint32_t nTick, Lies eFrom, Lies eTo, bool bMove) {
        nCommands++;
        const bool bLost = (int)(tRandom() % 100) < nLosePercent;
        const bool bRefused = eServer != eFrom || (int)(tRandom() % 100) < nRefusePercent;
        if (bLost) {
            return;
        }
        nLastAt = std::max<uint32_t>(nLastAt, nTick + 1 + (uint32_t) tRandom() % (uint32_t)nMostDelay);  // in order, as on the wire
        if (!bRefused) {
            eServer = eTo;
            aComing.push_back({nLastAt, false, eTo});
        } else if (bMove) {
            aComing.push_back({nLastAt, true, eTo});
        }
    }
};

void TestHopInWorld(Way eWay, int nLose, int nRefuse, int nDelay, int nTrouble, int nShut = 0) {
    int nLeft = 0, nLiftedShut = 0, nDone = 0, nTooMany = 0, nNoEnd = 0, nWrong = 0, nBlind = 0;
    for (uint32_t nSeed = 0; nSeed < 3000; nSeed++) {
        World w{std::mt19937(nSeed), nLose, nRefuse, nDelay, eWay == kToPointer ? kOnPage : kOnPointer, eWay == kToPointer ? kOnPage : kOnPointer, {}};
        const uint32_t nLag = 5, nStart = 1000;
        Hop t;
        eWay == kToPointer ? t.ToPointer(nStart) : eWay == kToPage ? t.ToPage(nStart) : t.ToSwap(nStart);
        w.Command(nStart, w.eServer, eWay == kSwap ? kOnPage : kInBag, eWay == kToPointer);
        HopStep eEnd = kHopIdle;
        bool bShown = true;
        uint32_t nTick = nStart;
        for (; nTick < nStart + 1000 && !t.IsIdle(); nTick++) {
            while (!w.aComing.empty() && w.aComing[0].nAt <= nTick) {
                w.aComing[0].bAnswer ? t.Refused() : (void)(w.eClient = w.aComing[0].eLies);
                w.aComing.erase(w.aComing.begin());
            }
            const bool bStop = nTrouble && (int)(w.tRandom() % 1000) < nTrouble;
            bShown = bShown && !(nShut && (int)(w.tRandom() % 1000) < nShut);
            nLeft += !bShown && eWay == kToPointer && w.nCommands == 1;
            eEnd = t.Step(!bStop, bShown, w.eClient, eWay == kSwap && w.tRandom() % 2, nTick, nLag);
            if (eEnd == kHopSendMove || eEnd == kHopSendLift) {
                nBlind += w.eClient != kInBag || !w.aComing.empty();
                nWrong += (eEnd == kHopSendMove) != (eWay == kToPage);
                nLiftedShut += eEnd == kHopSendLift && !bShown;
                eEnd == kHopSendMove ? t.Moved(nTick) : t.Lifted(nTick);
                w.Command(nTick, kInBag, eWay == kToPage ? kOnPage : kOnPointer, eWay == kToPage);
            }
        }
        const Lies eGoal = eWay == kToPointer ? kOnPointer : kOnPage;
        nNoEnd += !t.IsIdle() || nTick > nStart + 2 * (kLimitTicks + nLag) + 2;
        nTooMany += w.nCommands > (eWay == kSwap ? 1 : 2);
        nWrong += t.IsIdle() && ((eEnd == kHopDone) != (w.eClient == eGoal) || (eEnd != kHopDone && eEnd != kHopOver && !(eEnd == kHopLeft && eWay == kToPointer && !bShown)));
        nWrong += eEnd == kHopDone && w.eServer != eGoal;
        nDone += eEnd == kHopDone;
    }
    PAD_CHECK(!nNoEnd);
    PAD_CHECK(!nTooMany);
    PAD_CHECK(!nBlind);
    PAD_CHECK(!nWrong);
    PAD_CHECK(!nLiftedShut && (nLeft > 0) == (nShut && eWay == kToPointer));
    if (nShut && eWay != kToPointer && !nLose && !nRefuse && !nTrouble) {
        PAD_CHECK(nDone == 3000);  // what is put down gets there
        return;
    }
    PAD_CHECK(nShut || nLose || nRefuse || nTrouble || nDelay > 50 ? nDone < 3000 : nDone == 3000);
    PAD_CHECK(nLose == 100 || nRefuse == 100 ? !nDone : nDone > 0);
}

void TestHop() {
    Hop t;
    PAD_CHECK(t.IsIdle() && t.Step(true, true, kInBag, false, 1, 0) == kHopIdle);

    t.ToPage(10);
    PAD_CHECK(t.Step(true, true, kOnPointer, false, 11, 0) == kHopWait);
    PAD_CHECK(t.Step(true, true, kInBag, false, 12, 0) == kHopSendMove && t.Step(true, true, kInBag, false, 13, 0) == kHopSendMove);  // until it is sent
    t.Moved(13);
    PAD_CHECK(t.Step(true, true, kInBag, false, 14, 0) == kHopWait && t.Step(true, true, kOnPage, false, 15, 0) == kHopDone && t.IsIdle());

    // Trouble at any time ends it, but not when the item has already come.
    for (int i = 0; i < 5; i++) {
        t.ToPointer(10);
        PAD_CHECK(t.Step(i != 0, true, i == 1 ? kElsewhere : kOnPage, i == 2, i == 3 ? 10 + kLimitTicks : i == 4 ? 9 : 11, 0) == kHopOver && t.IsIdle());
        t.ToPointer(10);
        t.Lifted(20);
        PAD_CHECK(t.Step(i != 0, true, kOnPointer, i == 2, i == 3 ? 20 + kLimitTicks : 21, 0) == kHopDone);
    }
    t.ToPointer(10);
    PAD_CHECK(t.Step(true, true, kOnPage, false, 10 + kLimitTicks + 6, 7) == kHopWait && t.Step(true, true, kOnPage, false, 10 + kLimitTicks + 7, 7) == kHopOver);

    // A no counts for the Move alone: 0x18 and 0x19 have none.
    t.ToPage(10);
    t.Refused();
    PAD_CHECK(t.Step(true, true, kOnPointer, false, 11, 0) == kHopWait);
    t.Moved(12);
    t.Refused();
    PAD_CHECK(t.Step(true, true, kInBag, false, 13, 0) == kHopOver);

    t.ToSwap(10);
    PAD_CHECK(t.Step(true, true, kOnPointer, true, 11, 0) == kHopWait && t.Step(true, true, kOnPage, true, 12, 0) == kHopDone);
    t.ToSwap(10);
    PAD_CHECK(t.Step(true, true, kInBag, false, 11, 0) == kHopOver);

    // The inventory closed in between: no lift any more, but one that has gone out, and whatever is put down, comes to its end.
    t.ToPointer(10);
    PAD_CHECK(t.Step(true, false, kOnPage, false, 11, 0) == kHopLeft && t.IsIdle());
    t.ToPointer(10);
    PAD_CHECK(t.Step(true, false, kInBag, false, 11, 0) == kHopLeft && t.IsIdle());
    t.ToPointer(10);
    t.Lifted(11);
    PAD_CHECK(t.Step(true, false, kInBag, false, 12, 0) == kHopWait && t.Step(true, false, kOnPointer, false, 13, 0) == kHopDone);
    t.ToPage(10);
    PAD_CHECK(t.Step(true, false, kOnPointer, false, 11, 0) == kHopWait && t.Step(true, false, kInBag, false, 12, 0) == kHopSendMove);
    t.Moved(12);
    PAD_CHECK(t.Step(true, false, kInBag, false, 13, 0) == kHopWait && t.Step(true, false, kOnPage, false, 14, 0) == kHopDone);

    for (const Way eWay : {kToPage, kToPointer, kSwap}) {
        TestHopInWorld(eWay, 0, 0, 20, 0);
        TestHopInWorld(eWay, 0, 0, 90, 0);
        TestHopInWorld(eWay, 20, 20, 30, 0);
        TestHopInWorld(eWay, 10, 10, 90, 10);
        TestHopInWorld(eWay, 100, 0, 5, 0);
        TestHopInWorld(eWay, 0, 100, 5, 0);
        TestHopInWorld(eWay, 0, 0, 20, 0, 100);
        TestHopInWorld(eWay, 10, 10, 60, 5, 50);
    }
}

}  // namespace

int main() {
    TestBytes();
    TestSession();
    TestBoard();
    TestPace();
    TestOpenMoves();
    TestHop();
    printf("%d checks, %d failures\n", g_nPadChecks, g_nPadFailures);
    return g_nPadFailures ? 1 : 0;
}
