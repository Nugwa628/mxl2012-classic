// D2Net on a realm game: the real Client.cpp, Server.cpp and RealmGame.cpp on a realm library that does what the test says.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Headers/d2_platform.h"

#if D2_HOST_CHECKS

#include "Source/D2Net/D2Net.globals.h"
#include "Source/D2Net/Src/Client.data.h"
#include "Source/D2Net/Src/Client.h"
#include "Source/D2Net/Src/RealmGame.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/D2Net/Src/Server.h"
#include "Source/Fog/Fog.globals.h"
#include "Source/Fog/Fog.h"
#if D2_WIFI_PLAY
#include "Source/StormMac/Win32Posix/WifiPlay.h"
#endif

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace Client = D2Net::SRC::Client;
namespace Server = D2Net::Game::Server;
namespace RealmGame = D2Net::SRC::RealmGame;
namespace RealmLink = D2Net::SRC::RealmLink;
using Bytes = std::vector<uint8_t>;
using namespace std::chrono_literals;

extern int NET_D2GS_CLIENT_INCOMING_SIZE[181];

namespace {

int s_nChecks = 0, s_nFailures = 0;
std::atomic<int> s_nLive{0};
#if D2_WIFI_PLAY
std::atomic<bool> s_bWifi{false};
#endif

void Check(bool bOk, const std::string& sWhat) {
    s_nChecks++;
    if (!bOk && ++s_nFailures <= 40) {
        fprintf(stderr, "FAIL: %s\n", sWhat.c_str());
    }
}

// ---- the library: one game channel, as contracts/ABI.md has it ----

struct Library {
    std::mutex tLock;
    std::condition_variable tWake;
    int32_t nState = XP_STATE_CLOSED, nReason = 0;
    uint32_t nDetail = 0, nOpened = 0;
    std::deque<Bytes> aIn;
    std::vector<Bytes> aOut;
    int32_t nOpenResult = XP_OK, nSendResult = XP_OK, nRecvResult = XP_OK;
    int32_t nStateAfterOpen = XP_STATE_OPEN;
    int32_t nReasonAfterOpen = 0;
    int nCalls = 0, nCloses = 0, nInRecv = 0;
    std::atomic<int> nOpenTakesMs{0};

    void Set(int32_t nNewState, int32_t nNewReason = 0, uint32_t nNewDetail = 0) {
        std::lock_guard<std::mutex> t(tLock);
        nState = nNewState, nReason = nNewReason, nDetail = nNewDetail;
        tWake.notify_all();
    }
    void Give(const std::vector<Bytes>& aFrames) {
        std::lock_guard<std::mutex> t(tLock);
        aIn.insert(aIn.end(), aFrames.begin(), aFrames.end());
        tWake.notify_all();
    }
    void Clear() {
        std::lock_guard<std::mutex> t(tLock);
        nState = XP_STATE_CLOSED, nReason = 0, nDetail = 0;
        aIn.clear(), aOut.clear();
        nOpenResult = nSendResult = nRecvResult = XP_OK;
        nStateAfterOpen = XP_STATE_OPEN, nReasonAfterOpen = 0;
        nCalls = nCloses = 0;
    }
    int Calls() {
        std::lock_guard<std::mutex> t(tLock);
        return nCalls;
    }
} s_tLib;

int32_t s_nSharedStash = 0;

}  // namespace

extern "C" {
int32_t XP_CALL xp_open_channel(int32_t nChannel) noexcept {
    std::this_thread::sleep_for(std::chrono::milliseconds(s_tLib.nOpenTakesMs));
    std::lock_guard<std::mutex> t(s_tLib.tLock);
    s_tLib.nCalls++;
    if (nChannel != XP_CHANNEL_GAME) return XP_E_ARGUMENT;
    if (s_tLib.nOpenResult != XP_OK) return s_tLib.nOpenResult;
    if (s_tLib.nState == XP_STATE_OPEN || s_tLib.nState == XP_STATE_OPENING) return XP_E_STATE;
    s_tLib.nOpened++;
    s_tLib.nState = s_tLib.nStateAfterOpen;
    s_tLib.nReason = s_tLib.nReasonAfterOpen;
    return XP_OK;
}
int32_t XP_CALL xp_close_channel(int32_t) noexcept {
    std::lock_guard<std::mutex> t(s_tLib.tLock);
    s_tLib.nCalls++, s_tLib.nCloses++;
    s_tLib.nState = XP_STATE_CLOSED, s_tLib.nReason = 0;
    s_tLib.aIn.clear();
    s_tLib.tWake.notify_all();
    return XP_OK;
}
int32_t XP_CALL xp_get_channel(int32_t, xp_channel_info* pOut) noexcept {
    std::lock_guard<std::mutex> t(s_tLib.tLock);
    s_tLib.nCalls++;
    if (pOut->struct_size != sizeof(*pOut)) return XP_E_ARGUMENT;
    pOut->state = s_tLib.nState, pOut->reason = s_tLib.nState == XP_STATE_ENDED ? s_tLib.nReason : 0;
    pOut->detail = s_tLib.nDetail, pOut->opened = s_tLib.nOpened, pOut->waiting = (uint32_t)s_tLib.aIn.size();
    return XP_OK;
}
int32_t XP_CALL xp_send(int32_t, const uint8_t* p, uint32_t n) noexcept {
    std::lock_guard<std::mutex> t(s_tLib.tLock);
    s_tLib.nCalls++;
    if (s_tLib.nState == XP_STATE_ENDED) return XP_E_ENDED;
    if (s_tLib.nState != XP_STATE_OPEN) return XP_E_STATE;
    if (s_tLib.nSendResult == XP_OK) s_tLib.aOut.emplace_back(p, p + n);
    return s_tLib.nSendResult;
}
int32_t XP_CALL xp_recv(int32_t, uint8_t* p, uint32_t nCapacity, uint32_t* pn, uint32_t nMs) noexcept {
    std::unique_lock<std::mutex> t(s_tLib.tLock);
    s_tLib.nCalls++, s_tLib.nInRecv += nMs != 0;
    *pn = 0;
    const auto Ready = [] { return !s_tLib.aIn.empty() || s_tLib.nState != XP_STATE_OPEN || s_tLib.nRecvResult != XP_OK; };
    s_tLib.tWake.wait_for(t, std::chrono::milliseconds(nMs), Ready);
    s_tLib.nInRecv -= nMs != 0;
    if (!s_tLib.aIn.empty()) {
        *pn = (uint32_t)s_tLib.aIn.front().size();
        if (*pn > nCapacity) return XP_E_SPACE;
        if (*pn) memcpy(p, s_tLib.aIn.front().data(), *pn);
        s_tLib.aIn.pop_front();
        return XP_OK;
    }
    if (s_tLib.nState == XP_STATE_ENDED) return XP_E_ENDED;
    if (s_tLib.nState != XP_STATE_OPEN) return XP_E_STATE;
    return s_tLib.nRecvResult != XP_OK ? s_tLib.nRecvResult : XP_E_EMPTY;
}
int32_t XP_CALL xp_next_log(char*, uint32_t, uint32_t* pn) noexcept {
    *pn = 0;
    return XP_E_EMPTY;
}
int32_t XP_CALL xp_has_shared_stash(void) noexcept { return s_nSharedStash; }
}

namespace {

template <typename F>
bool Wait(const F& fnDone, int nMs = 3000) {
    for (const auto tEnd = std::chrono::steady_clock::now() + std::chrono::milliseconds(nMs); !fnDone();) {
        if (std::chrono::steady_clock::now() > tEnd) return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

// As QServerStartServer: 2 is good, 0 a failure, 1 still waiting.
int Connect(int nTries = 30) {
    char szNowhere[] = "";
    Client::ConnectToServer(CONNECTIONTYPE_SERVER, szNowhere);
    int nResult = 1;
    for (int i = 0; i < nTries && nResult == 1; i++) {
        nResult = Server::CreateThreadClientSocketOrSingleplayer();
    }
    return nResult;
}

Bytes Next(uint32_t (__stdcall *pfnExtract)(char*, uint32_t)) {
    char aBuffer[0x204];
    const uint32_t n = pfnExtract(aBuffer, sizeof(aBuffer));
    return n == (uint32_t)-1 ? Bytes{} : Bytes(aBuffer, aBuffer + n);
}
Bytes NextGame() { return Next(Client::ExtractPacketSizeTo0xAE); }
Bytes NextSystem() { return Next(Client::ExtractPacketSizeFrom0xAE); }

bool AllRead() {
    std::lock_guard<std::mutex> t(s_tLib.tLock);
    return s_tLib.aIn.empty() && s_tLib.nInRecv;  // the reader waits for the next lot, so what it took is queued
}

double Shutdown() {
    const auto tStart = std::chrono::steady_clock::now();
    Client::ShutdownConnection();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - tStart).count();
}

// ---- frames ----

Bytes Texts(size_t nHead, const std::string& a, const std::string& b) {
    Bytes t(nHead, 1);
    t.insert(t.end(), a.begin(), a.end()), t.push_back(0);
    t.insert(t.end(), b.begin(), b.end()), t.push_back(0);
    return t;
}
Bytes Chat(const std::string& a, const std::string& b) {
    Bytes t = Texts(10, a, b);
    t[0] = 0x26;
    return t;
}
Bytes Roster(const std::string& a, const std::string& b) {
    Bytes t = Texts(34, a, b);
    t[0] = 0x5b, t[1] = (uint8_t)t.size(), t[2] = (uint8_t)(t.size() >> 8);
    return t;
}
Bytes Mod(uint16_t nChannel, size_t nPayload) {
    Bytes t(5 + nPayload, 7);
    t[0] = 0xec, t[1] = (uint8_t)nChannel, t[2] = (uint8_t)(nChannel >> 8), t[3] = (uint8_t)nPayload, t[4] = (uint8_t)(nPayload >> 8);
    return t;
}
// A message with its size where 1.14d looks for it.
Bytes Sized(uint8_t nId, size_t nAt, size_t nWide, size_t nSize) {
    Bytes t(nSize, 0);
    t[0] = nId, t[nAt] = (uint8_t)nSize;
    if (nWide == 2) t[nAt + 1] = (uint8_t)(nSize >> 8);
    return t;
}

std::string Rule(const Bytes& tFrame, bool bStarted = true) {
    // Exactly its size on the heap: the address checker sees one byte too far.
    std::unique_ptr<uint8_t[]> p(new uint8_t[tFrame.size()]);
    if (!tFrame.empty()) memcpy(p.get(), tFrame.data(), tFrame.size());
    const char* sz = RealmGame::WrongFrame(p.get(), (uint32_t)tFrame.size(), bStarted);
    return sz ? sz : "";
}

struct Variable {
    uint8_t nId;
    size_t nAt, nWide, nLeast;
};
constexpr Variable kVariable[] = {{0x16, 1, 2, 13}, {0x3e, 1, 1, 2}, {0x9c, 2, 1, 3}, {0x9d, 2, 1, 3}, {0xa6, 2, 2, 4}, {0xa8, 6, 1, 7}, {0xaa, 6, 1, 7}, {0xac, 12, 1, 13}};

void TestRules() {
    int nFixed = 0;
    for (int nId = 0; nId < 256; nId++) {
        const std::string sId = "id " + std::to_string(nId);
        const int nSize = nId < 181 ? NET_D2GS_CLIENT_INCOMING_SIZE[nId] : 0;
        if (nId == 0x2b || nId == 0xb3 || (nId >= 0xb5 && nId != 0xec)) {
            for (size_t n = 1; n <= 512; n++) {
                Bytes t(n, 0);
                t[0] = (uint8_t)nId;
                Check(Rule(t) == "realm.id", sId + " is refused at any size");
            }
        } else if (nSize > 0) {
            nFixed++;
            for (int n = 1; n <= 512; n++) {
                Bytes t((size_t)n, 0);
                t[0] = (uint8_t)nId;
                Check(Rule(t) == (n == nSize ? "" : "realm.length"), sId + " only with its own size, " + std::to_string(n));
            }
        } else if (nId < 0xb5 && !nSize) {
            Check(Rule({(uint8_t)nId}) == "realm.length", sId + " that 1.14d doesn't know");
        }
    }
    Check(nFixed > 100, "the table has its fixed sizes");
    for (const Variable& t : kVariable) {
        const std::string sId = "variable " + std::to_string(t.nId);
        const bool bItem = t.nId == 0x9c || t.nId == 0x9d;
        const size_t nMost = bItem ? 252 : t.nWide == 1 ? 255 : 512;
        for (size_t n = t.nLeast; n <= nMost; n++) {
            Bytes tFrame = Sized(t.nId, t.nAt, t.nWide, n);
            Check(Rule(tFrame).empty(), sId + " with its size");
            tFrame.push_back(0);
            Check(Rule(tFrame) == (n == 512 ? "realm.size" : "realm.length"), sId + " with a byte more");
            tFrame.resize(n - 1);
            Check(!Rule(tFrame).empty(), sId + " with a byte less");
        }
        for (size_t n = 253; bItem && n <= 255; n++) {
            Check(Rule(Sized(t.nId, t.nAt, t.nWide, n)) == "realm.length", sId + " beyond 252 bytes");
        }
        for (size_t n = 1; n < t.nLeast; n++) {
            Bytes tFrame(n, 0);
            tFrame[0] = t.nId;
            if (t.nAt < n) tFrame[t.nAt] = (uint8_t)n;
            Check(Rule(tFrame) == "realm.length", sId + " cut in its head");
        }
    }
    Check(Rule({}) == "realm.size", "nothing");
    Bytes tLong = Sized(0x16, 1, 2, 513);
    Check(Rule(tLong) == "realm.size", "513 bytes");

    for (size_t nPayload = 0; nPayload <= 507; nPayload++) {
        Check(Rule(Mod(6, nPayload)) == (nPayload <= 224 ? "" : "realm.mod"), "mod message with payload " + std::to_string(nPayload));
    }
    for (int n : {0, 5, 7, 13, 0x106, 0x108, 0x600, 0xffff}) {
        Check(Rule(Mod((uint16_t)n, 10)) == "realm.mod", "mod message on channel " + std::to_string(n));
    }
    for (uint16_t nChannel : {8, 9, 10, 11}) {
        for (size_t nPayload = 0; nPayload <= 507; nPayload++) {
            Check(Rule(Mod(nChannel, nPayload)) == (nPayload >= 1 && nPayload <= 224 ? "" : "realm.mod"),
                  "channel " + std::to_string(nChannel) + " with payload " + std::to_string(nPayload));
        }
    }
    for (size_t nPayload = 0; nPayload <= 507; nPayload++) {
        Check(Rule(Mod(12, nPayload)) == (nPayload >= 1 && nPayload <= 255 ? "" : "realm.mod"),
              "channel 12 with payload " + std::to_string(nPayload));
    }
    s_nSharedStash = 1;
    for (size_t n = 1; n <= 512; n++) {
        Bytes t(n, 0);
        t[0] = 0x2b;
        Check(Rule(t) == (n == 16 ? "" : "realm.length"), "shared stash 2B only with its own size, " + std::to_string(n));
    }
    s_nSharedStash = 0;
    for (int nOff : {-1, 1}) {
        Bytes t = Mod(6, 10);
        t.resize(t.size() + (size_t)nOff);
        Check(Rule(t) == "realm.mod", "mod message whose size is wrong");
    }
    for (size_t n = 1; n < 5; n++) {
        Bytes t = Mod(6, 0);
        t.resize(n);
        Check(Rule(t) == "realm.mod", "mod message cut in its head");
    }

    Check(Rule({0xaf, 0}, false).empty(), "the start");
    for (int nId = 0; nId < 256; nId++) {
        const int nSize = nId < 181 ? NET_D2GS_CLIENT_INCOMING_SIZE[nId] : 1;
        Bytes t(nSize > 0 ? (size_t)nSize : 1, 0);
        t[0] = (uint8_t)nId;
        if (nId != 0xaf) Check(Rule(t, false) == "realm.no_start", "id " + std::to_string(nId) + " before the start");
    }
    Check(Rule(Mod(6, 3), false) == "realm.no_start" && Rule({}, false) == "realm.size", "a mod message before the start");
    Check(Rule({0xaf, 0}, true) == "realm.second_start", "a second start");
    for (int n = 1; n < 256; n++) {
        Check(Rule({0xaf, (uint8_t)n}, false) == "realm.start", "a start with compression");
    }
    Check(Rule({0xaf}, false) == "realm.start" && Rule({0xaf, 0, 0}, false) == "realm.start", "a start of another size");

    Check(Rule(Chat("a", "bc")).empty() && Rule(Chat("", "")).empty(), "chat");
    Check(Rule(Chat(std::string(200, 'a'), std::string(300, 'b'))).empty(), "chat of 512 bytes");
    Check(Rule(Roster("a", "bc")).empty() && Rule(Roster("", "")).empty(), "roster");
    for (const Bytes& tWhole : {Chat("abc", "defg"), Roster("abc", "defg")}) {
        for (size_t n = 1; n < tWhole.size(); n++) {
            Bytes t(tWhole.begin(), tWhole.begin() + (ptrdiff_t)n);
            if (t[0] == 0x5b && n > 2) t[1] = (uint8_t)n;
            Check(Rule(t) == "realm.text", "two texts, cut at " + std::to_string(n));
        }
        Bytes t = tWhole;
        t.push_back(0);
        Check(Rule(t) == "realm.length", "two texts and a byte");
    }
}

// Frames of any kind: what passes the check has 1.14d's own size, and everything arrives unchanged.
Bytes RandomFrame(std::mt19937& tRandom) {
    const auto R = [&](size_t n) { return (size_t)(tRandom() % n); };
    Bytes t;
    switch (R(6)) {
        case 0: {
            t.resize(R(514));
            for (uint8_t& b : t) b = (uint8_t)tRandom();
            return t;
        }
        case 1: t = Mod((uint16_t)(R(2) ? 6 : 8 + R(3)), R(226)); break;
        case 2: t = R(2) ? Chat(std::string(R(240), 'x'), std::string(R(240), 'y')) : Roster(std::string(R(240), 'x'), std::string(R(240), 'y')); break;
        case 3: {
            const Variable& v = kVariable[R(std::size(kVariable))];
            t = Sized(v.nId, v.nAt, v.nWide, v.nLeast + R((v.nWide == 1 ? 256 : 513) - v.nLeast));
            break;
        }
        default: {
            const size_t nId = R(181);
            const int n = NET_D2GS_CLIENT_INCOMING_SIZE[nId];
            t.resize(n > 0 ? (size_t)n : 1 + R(20));
            for (uint8_t& b : t) b = (uint8_t)tRandom();
            t[0] = (uint8_t)nId;
        }
    }
    if (!R(4)) t[R(t.size())] = (uint8_t)tRandom();
    if (!R(8)) t.resize(R(t.size() + 3));
    return t;
}

void TestRandom(int nSeconds) {
    std::mt19937 tRandom(20121114);
    const auto tEnd = std::chrono::steady_clock::now() + std::chrono::seconds(nSeconds);
    long nFrames = 0, nGood = 0, nGames = 0;
    while (std::chrono::steady_clock::now() < tEnd) {
        // The checks alone.
        std::vector<Bytes> aGood;
        for (int i = 0; i < 20000; i++, nFrames++) {
            const Bytes t = RandomFrame(tRandom);
            if (!Rule(t).empty()) continue;
            nGood++;
            int nSize = 0;
            const bool bMod = t[0] == 0xec;
            if (t.size() > 512 || t[0] == 0xaf || (!bMod && (!Server::GetIncomingPacketSizeFromTableAndVariableSize((char*)t.data(), t.size(), &nSize) || (size_t)nSize != t.size()))) {
                Check(false, "a frame passes that 1.14d would read otherwise");
            }
            if (aGood.size() < 500) aGood.push_back(t);
        }
        // A whole game of good ones, then one that is not.
        s_tLib.Clear();
        Check(Connect() == 2, "random: connects");
        s_tLib.Give({{0xaf, 0}});
        s_tLib.Give(aGood);
        Bytes tBad;
        do tBad = RandomFrame(tRandom);
        while (Rule(tBad).empty());
        s_tLib.Give({tBad});
        Check(Wait([] { return !Client::IsConnected(); }), "random: the bad frame ends it");
        Check(NextSystem() == Bytes({0xaf, 0}), "random: the start");
        size_t nSame = 0;
        for (const Bytes& t : aGood) {
            Bytes tGot = t[0] < 0xaf || t[0] == 0xec ? NextGame() : NextSystem();
            if (t[0] == 0x8f) tGot.resize(t.size()), memcpy(tGot.data() + 13, t.data() + 13, 4);
            nSame += tGot == t;
        }
        Check(nSame == aGood.size() && NextGame().empty() && NextSystem().empty(), "random: every good frame arrives as it was, and nothing else");
        Check(RealmGame::GetEnd().nReason == XP_REASON_PROTOCOL, "random: its reason");
        Shutdown();
        nGames++;
    }
    Check(nGood > nFrames / 4 && nGood < nFrames, "random: both kinds come");
    fprintf(stderr, "random: %ld frames, %ld good, %ld games\n", nFrames, nGood, nGames);
}

void TestOrder() {
    s_tLib.Clear();
    Check(Connect() == 2, "order: connects");
    Check(Client::IsConnected() && RealmGame::IsOurs(), "order: connected");
    const std::vector<Bytes> aFrames = {{0xaf, 0}, Sized(0x9c, 2, 1, 20), Mod(6, 224), Sized(0x9d, 2, 1, 30), Mod(6, 1), Sized(0x9c, 2, 1, 21), {0xb0}, Mod(6, 0)};
    s_tLib.Give(aFrames);
    Check(Wait(AllRead), "order: all read");
    Check(NextSystem() == aFrames[0] && NextSystem() == aFrames[6] && NextSystem().empty(), "order: AF and B0 in the system queue");
    for (int i : {1, 2, 3, 4, 5, 7}) {
        Check(NextGame() == aFrames[(size_t)i], "order: game message " + std::to_string(i));
    }
    Check(NextGame().empty(), "order: no more");

    Bytes tPong((size_t)NET_D2GS_CLIENT_INCOMING_SIZE[0x8f], 0);
    tPong[0] = 0x8f;
    const uint32_t nBefore = GetTickCount();
    s_tLib.Give({tPong});
    Check(Wait(AllRead), "order: pong read");
    const Bytes tGot = NextGame();
    uint32_t nTick = 0;
    if (tGot.size() >= 17) memcpy(&nTick, tGot.data() + 13, 4);
    Check(tGot.size() == tPong.size() && nTick - nBefore < 3000 && nTick, "order: the time in 0x8F");
    Check(Shutdown() < 2, "order: quick end");
    Check(RealmGame::GetEnd().nReason == XP_REASON_NONE, "order: closing it ourselves is no reason");
    Check(s_nLive == 0, "order: all freed");
}

void TestLimit() {
    for (const bool bOver : {false, true}) {
        s_tLib.Clear();
        Check(Connect() == 2, "limit: connects");
        // The count is made before each lot of at most 64.
        std::vector<Bytes> aFrames(0x10000 + (bOver ? 200 : 0), Bytes{0x00});
        aFrames[0] = {0xaf, 0};
        s_tLib.Give(aFrames);
        Check(Wait([&] { return AllRead() || !Client::IsConnected(); }, 60000), "limit: read");
        Check(!!Client::IsConnected() == !bOver, bOver ? "limit: too many end the game" : "limit: as many as that may wait");
        Check(RealmGame::GetEnd().nReason == (bOver ? XP_REASON_TOO_SLOW : XP_REASON_NONE), "limit: its reason");
        Check(s_nLive <= 0x10000 + 65 + 1, "limit: nothing more is kept");
        Shutdown();
        Check(s_nLive == 0, "limit: all freed");
    }
}

void TestEnds() {
    const uint32_t nFirst = RealmGame::GetEnd().nGame;
    // Refused while it opens.
    for (int nReason : {XP_REASON_NO_ANSWER, XP_REASON_TICKET, XP_REASON_GAME_FULL, XP_REASON_NO_ENDPOINT, XP_REASON_REVOKED, 9999}) {
        s_tLib.Clear();
        s_tLib.nStateAfterOpen = XP_STATE_ENDED, s_tLib.nReasonAfterOpen = nReason;
        Check(Connect() == 0, "ends: opening fails");
        Check(RealmGame::GetEnd().nReason == nReason && !Client::IsConnected(), "ends: the reason of a failed opening");
        Shutdown();
        Check(RealmGame::GetEnd().nReason == nReason && !RealmGame::IsOurs(), "ends: it outlives the connection");
    }
    // A little later.
    s_tLib.Clear();
    s_tLib.nStateAfterOpen = XP_STATE_OPENING;
    Check(Connect(1) == 1 && !Client::IsConnected(), "ends: opening takes its time");
    s_tLib.Set(XP_STATE_ENDED, XP_REASON_LOST, 7);
    Check(Server::CreateThreadClientSocketOrSingleplayer() == 0 && RealmGame::GetEnd().nReason == XP_REASON_LOST && RealmGame::GetEnd().nDetail == 7, "ends: lost while opening");
    Shutdown();
    for (int nResult : {XP_E_STATE, XP_E_INTERNAL}) {
        s_tLib.Clear();
        s_tLib.nOpenResult = nResult;
        Check(Connect() == 0 && RealmGame::GetEnd().nReason == XP_REASON_INTERNAL, "ends: the library won't open");
        Shutdown();
    }
    // In the game; what came before the end is still read.
    for (int nReason : {XP_REASON_GAME_OVER, XP_REASON_LOST, XP_REASON_CLOSED, XP_REASON_TOO_SLOW, XP_REASON_INTERNAL, 9999}) {
        s_tLib.Clear();
        Check(Connect() == 2 && RealmGame::GetEnd().nReason == XP_REASON_NONE, "ends: the next game begins without a reason");
        s_tLib.Give({{0xaf, 0}, {0x05}, {0x06}, {0xb0}});
        s_tLib.Set(XP_STATE_ENDED, nReason, 3);
        Check(Wait([] { return !Client::IsConnected(); }), "ends: the game hears of it");
        Check(RealmGame::GetEnd().nReason == nReason && RealmGame::GetEnd().nDetail == 3, "ends: its reason");
        Check(NextSystem() == Bytes({0xaf, 0}) && NextSystem() == Bytes{0xb0} && NextGame() == Bytes{0x05} && NextGame() == Bytes{0x06}, "ends: the last messages");
        RealmGame::Fault("test.later");
        Check(RealmGame::GetEnd().nReason == nReason, "ends: the first reason stays");
        Check(Shutdown() < 2, "ends: quick");
        Check(RealmGame::GetEnd().nReason == nReason, "ends: it outlives the game");
    }
    // Our own faults.
    const std::vector<Bytes> aBad[] = {{{0xaf, 0}}, {{0xaf, 0x81}}, {{0xb5}}, {{0xb3, 0, 0, 0, 0, 0, 0}}, {Mod(7, 3)}, {Bytes(513, 0)}, {Bytes{}}, {{0x05, 0}}};
    for (const std::vector<Bytes>& aFrames : aBad) {
        s_tLib.Clear();
        Check(Connect() == 2, "faults: connects");
        s_tLib.Give({{0xaf, 0}, {0x05}});
        s_tLib.Give(aFrames);
        s_tLib.Give({{0x06}});
        Check(Wait([] { return !Client::IsConnected(); }), "faults: ends");
        Check(RealmGame::GetEnd().nReason == XP_REASON_PROTOCOL, "faults: its reason");
        Check(WaitForSingleObject(hClientConnectionThread, 2000) == WAIT_OBJECT_0 && s_tLib.nState == XP_STATE_CLOSED, "faults: the server is let go");
        Check(NextGame() == Bytes{0x05} && NextGame().empty(), "faults: nothing after it is read");
        Shutdown();
    }
    // Whatever comes before the start.
    for (const Bytes& tFirst : {Bytes{0x05}, Bytes{0xb0}, Mod(6, 3), Bytes{0x00}}) {
        s_tLib.Clear();
        Check(Connect() == 2, "no start: connects");
        s_tLib.Give({tFirst, {0xaf, 0}});
        Check(Wait([] { return !Client::IsConnected(); }) && RealmGame::GetEnd().nReason == XP_REASON_PROTOCOL, "no start: ends the game");
        Check(NextGame().empty() && NextSystem().empty(), "no start: the game sees nothing");
        Shutdown();
    }
    // The library itself.
    s_tLib.Clear();
    Check(Connect() == 2, "ends: connects");
    s_tLib.nRecvResult = XP_E_INTERNAL;
    Check(Wait([] { return !Client::IsConnected(); }) && RealmGame::GetEnd().nReason == XP_REASON_INTERNAL, "ends: a fault in the library");
    Shutdown();
    // Another opening behind our back.
    s_tLib.Clear();
    Check(Connect() == 2, "ends: connects");
    {
        std::lock_guard<std::mutex> t(s_tLib.tLock);
        s_tLib.nOpened++;
    }
    Check(Wait([] { return !Client::IsConnected(); }) && RealmGame::GetEnd().nReason == XP_REASON_CLOSED, "ends: the channel is no longer ours");
    Shutdown();
    // The game's own goodbye, then the channel's word.
    s_tLib.Clear();
    Check(Connect() == 2, "ends: connects");
    RealmGame::NoteGoodbye();
    Check(RealmGame::GetEnd().nReason == XP_REASON_CLOSED && Client::IsConnected(), "ends: goodbye");
    s_tLib.Set(XP_STATE_ENDED, XP_REASON_REVOKED);
    Check(Wait([] { return !Client::IsConnected(); }) && RealmGame::GetEnd().nReason == XP_REASON_REVOKED, "ends: the channel knows better");
    RealmGame::NoteGoodbye();
    Check(RealmGame::GetEnd().nReason == XP_REASON_REVOKED, "ends: a late goodbye");
    Shutdown();
    // Left by the player.
    s_tLib.Clear();
    Check(Connect() == 2, "ends: connects");
    char aLeave[] = {0x69};
    Check(Client::SendPacketAfterChecks(1, 0, aLeave) == 1, "ends: leaves");
    s_tLib.Set(XP_STATE_ENDED, XP_REASON_GAME_OVER);
    Check(Wait([] { return !Client::IsConnected(); }) && RealmGame::GetEnd().nReason == XP_REASON_NONE, "ends: leaving is no reason");
    Shutdown();
    Check(RealmGame::GetEnd().nGame - nFirst > 20, "ends: each game has its number");
    Check(s_nLive == 0, "ends: all freed");
}

void TestSend() {
    s_tLib.Clear();
    Check(Connect() == 2, "send: connects");
    std::vector<char> aLong(513, 0x15);
    Check(Client::SendPacketAfterChecks(512, 0, aLong.data()) == 512 && s_tLib.aOut.size() == 1 && s_tLib.aOut[0].size() == 512, "send: 512 bytes");
    Check(Client::SendPacketAfterChecks(513, 0, aLong.data()) == 0 && s_tLib.aOut.size() == 1 && Client::IsConnected(), "send: 513 are dropped");
    Check(Client::SendPacketAfterChecks(0, 0, aLong.data()) == 0 && Client::IsConnected(), "send: nothing");
    s_tLib.nSendResult = XP_E_REFUSED;
    Check(Client::SendPacketAfterChecks(5, 0, aLong.data()) == 0 && Client::IsConnected(), "send: a refused one is dropped");
    s_tLib.nSendResult = XP_OK;
    Check(Client::SendPacketAfterChecks(5, 0, aLong.data()) == 5 && Client::IsConnected(), "send: the game goes on");
    s_tLib.nSendResult = XP_E_FULL;
    Check(Client::SendPacketAfterChecks(5, 0, aLong.data()) == 0 && !Client::IsConnected(), "send: a full queue ends the game");
    Check(RealmGame::GetEnd().nReason == XP_REASON_LOST, "send: its reason");
    Check(Client::SendPacketAfterChecks(5, 0, aLong.data()) == 0, "send: after the end");
    Shutdown();
    Check(Client::SendPacketAfterChecks(5, 0, aLong.data()) == 0, "send: without a connection");
}

void TestShutdown() {
    // While it opens.
    s_tLib.Clear();
    s_tLib.nStateAfterOpen = XP_STATE_OPENING;
    Check(Connect(1) == 1, "shutdown: opening");
    Check(Shutdown() < 1 && s_tLib.nCloses >= 1 && s_tLib.nState == XP_STATE_CLOSED, "shutdown: while it opens");
    Check(!SERVER_THREAD && !hClientConnectionThread, "shutdown: no thread is left");
    Check(RealmGame::GetEnd().nReason == XP_REASON_NONE, "shutdown: no reason");
    // The channel is opened just after it was closed.
    s_tLib.Clear();
    s_tLib.nStateAfterOpen = XP_STATE_OPENING;
    s_tLib.nOpenTakesMs = 250;
    Check(Connect(1) == 1, "shutdown: about to open");
    Check(Shutdown() < 1 && s_tLib.nState == XP_STATE_CLOSED, "shutdown: a late opening is closed too");
    s_tLib.nOpenTakesMs = 0;
    // At every moment of the start: nothing stays open, and nobody touches the library afterwards.
    for (int i = 0; i < 300; i++) {
        s_tLib.Clear();
        s_tLib.nStateAfterOpen = i % 2 ? XP_STATE_OPENING : XP_STATE_OPEN;
        char szNowhere[] = "";
        Client::ConnectToServer(CONNECTIONTYPE_SERVER, szNowhere);
        std::this_thread::sleep_for(std::chrono::microseconds(i % 30 * 10));
        Shutdown();
        const int nCalls = s_tLib.Calls();
        Check(s_tLib.nState == XP_STATE_CLOSED && !SERVER_THREAD, "shutdown: right after the start");
        if (i % 30 == 0) {
            std::this_thread::sleep_for(20ms);
            Check(s_tLib.Calls() == nCalls, "shutdown: the library is left alone");
        }
    }
    // With frames still coming.
    for (int i = 0; i < 30; i++) {
        s_tLib.Clear();
        Check(Connect() == 2, "shutdown: connects");
        std::atomic<bool> bStop{false};
        s_tLib.Give({{0xaf, 0}});
        std::thread tServer([&] {
            while (!bStop) s_tLib.Give(std::vector<Bytes>(20, Bytes{0x05}));
        });
        std::this_thread::sleep_for(2ms);
        Check(Shutdown() < 2 && !hClientConnectionThread, "shutdown: under fire");
        bStop = true;
        tServer.join();
    }
    Check(s_nLive == 0, "shutdown: all freed");
}

void TestFlag() {
    // Off: nothing of the library, whatever happens. The gate's socket is refused, so it ends at once.
    RealmLink::SetActive(false);
    s_tLib.Clear();
    Client::ConnectToServer(CONNECTIONTYPE_SINGLEPLAYER, nullptr);
    Check(!RealmGame::IsOurs() && Client::IsConnected() && NextSystem() == Bytes({0xaf, 0}), "flag: single player");
    Shutdown();
    // On: single player is still its own.
    RealmLink::SetActive(true);
    Client::ConnectToServer(CONNECTIONTYPE_SINGLEPLAYER, nullptr);
    Check(!RealmGame::IsOurs() && Client::IsConnected() && NextSystem() == Bytes({0xaf, 0}), "flag: single player with the realm on");
    Shutdown();
    Check(s_tLib.Calls() == 0, "flag: the library is not asked");
#if D2_WIFI_PLAY
    // A Wi-Fi game is never the realm's. Its gate has no socket here.
    s_bWifi = true;
    Check(Connect() == 0 && !RealmGame::IsOurs(), "flag: a Wi-Fi game with the realm on");
    Shutdown();
    s_bWifi = false;
    Check(s_tLib.Calls() == 0, "flag: the library is not asked for Wi-Fi either");
#endif
    // Read once: a change in the middle changes nothing.
    Check(Connect() == 2, "flag: connects");
    RealmLink::SetActive(false);
    char aPing[] = {0x6d};
    Check(RealmGame::IsOurs() && Client::SendPacketAfterChecks(1, 0, aPing) == 1 && s_tLib.aOut.size() == 1, "flag: the connection stays the realm's");
    Shutdown();
    Check(!RealmGame::IsOurs() && !RealmGame::IsOpen(), "flag: until its end");
    RealmLink::SetActive(true);
    Check(Client::CLIENT_SocketToServer == (SOCKET)-1, "flag: no socket was made");
}

}  // namespace

namespace Fog::Memory {
void* __fastcall AllocClientMemory(size_t nAllocSize, char*, int32_t, int32_t) {
    ++s_nLive;
    return malloc(nAllocSize ? nAllocSize : 1);
}
BOOL __fastcall FreeClientMemory(void* pMemoryToFree, char*, int32_t, int32_t) {
    s_nLive -= pMemoryToFree != nullptr;
    free(pMemoryToFree);
    return TRUE;
}
}  // namespace Fog::Memory

namespace Fog::Src::ErrorManager {
void* __stdcall GetInstructionPointer() { return nullptr; }
void UnrecoverableInternalErrorHalt(char*, void*, int32_t nLine) {
    fprintf(stderr, "FAIL: halt at line %d\n", nLine);
    _exit(99);
}
}  // namespace Fog::Src::ErrorManager

namespace Fog::Src::Safesock {
int __fastcall CloseSocket(SOCKET hSocket) { return closesocket(hSocket); }
char* __fastcall InetNameToIp(char*) {
    fprintf(stderr, "FAIL: a name is looked up\n");
    _exit(98);
}
}  // namespace Fog::Src::Safesock

namespace Fog::Src {
int32_t __fastcall SendPacketByClientId(D2QServerStrc*, int32_t, char*, uint32_t) { return 1; }
int __fastcall EnqueueClientPacket(D2QServerStrc*, char*, int, int) { return 1; }
}  // namespace Fog::Src

namespace Storm::Source::SSTR {
uint32_t __stdcall SStrLen(char* szText) { return (uint32_t)strlen(szText); }
uint32_t __stdcall SStrCopy(char* szDst, char* szSrc, int32_t nMax) { return (uint32_t)snprintf(szDst, (size_t)nMax, "%s", szSrc); }
}  // namespace Storm::Source::SSTR

#if D2_WIFI_PLAY
namespace Win32Posix::Wifi {
Role Now() { return s_bWifi ? Role::Guest : Role::None; }
int TakeClientSocket() { return -1; }
void ClientFault(const char*) {}
}  // namespace Win32Posix::Wifi
#endif

int main(int nArgs, char** apszArgs) {
    Client::CLIENT_SocketToServer = (SOCKET)-1;
    RealmLink::SetActive(true);
    TestFlag();
    TestRules();
    TestOrder();
    TestLimit();
    TestEnds();
    TestSend();
    TestShutdown();
    TestRandom(nArgs > 1 ? atoi(apszArgs[1]) : 5);
    Check(s_nLive == 0, "all freed");
    fprintf(stderr, "realm_hooks_game_net: %d checks, %d failed\n", s_nChecks, s_nFailures);
    return s_nFailures ? 1 : 0;
}

#endif  // D2_HOST_CHECKS
