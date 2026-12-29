// SPDX-License-Identifier: AGPL-3.0-or-later
// The game without a player for end-to-end play: signs in at a test realm on this machine, joins a game and leaves the rest to RealmE2ePlayCommands.cpp.
// With D2_E2E_PLAY_SELFTEST only the measuring parts and their test are built.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace RealmE2ePlay {

int64_t NowUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int64_t NowMs() {
    return NowUs() / 1000;
}

std::string Quoted(const char* szText) {
    std::string s = "\"";
    for (const uint8_t* p = (const uint8_t*)szText; *p; ++p) {
        char szEscape[8];
        if (*p < 0x20 || *p >= 0x7f || *p == '"' || *p == '\\') {
            std::snprintf(szEscape, sizeof(szEscape), "\\u%04x", *p);
            s += szEscape;
        } else {
            s += (char)*p;
        }
    }
    return s + "\"";
}

std::string Hex(const uint8_t* pBytes, size_t nBytes) {
    static const char kDigits[] = "0123456789abcdef";
    std::string s;
    s.reserve(nBytes * 2);
    for (size_t i = 0; i < nBytes; ++i) {
        s += kDigits[pBytes[i] >> 4];
        s += kDigits[pBytes[i] & 15];
    }
    return s;
}

// Every library log line, the newest kCapacity of them; Take hands out what has come since the last call.
class LogRing {
public:
    static constexpr size_t kCapacity = 4096;
    static constexpr size_t kMostTaken = 500;

    void Add(const std::string& sLine) {
        std::lock_guard<std::mutex> tLock(m_tLock);
        m_aLines.push_back(sLine);
        ++m_nCount;
        if (m_aLines.size() > kCapacity) {
            m_aLines.pop_front();
        }
    }

    std::string Take() {
        std::lock_guard<std::mutex> tLock(m_tLock);
        const uint64_t nFirstKept = m_nCount - m_aLines.size();
        const uint64_t nFrom = std::max(m_nTaken, nFirstKept), nTo = std::min<uint64_t>(m_nCount, nFrom + kMostTaken);
        const uint64_t nLost = nFrom - m_nTaken;
        std::string sLines;
        for (uint64_t i = nFrom; i < nTo; ++i) {
            sLines += (sLines.empty() ? "" : ",") + Quoted(m_aLines[(size_t)(i - nFirstKept)].c_str());
        }
        m_nTaken = nTo;
        return "{\"count\":" + std::to_string(m_nCount) + ",\"lost\":" + std::to_string(nLost) + ",\"unread\":" + std::to_string(m_nCount - nTo) +
               ",\"lines\":[" + sLines + "]}";
    }

private:
    std::mutex m_tLock;
    std::deque<std::string> m_aLines;
    uint64_t m_nCount = 0, m_nTaken = 0;
};

// Round trips of 0x6D to 0x8F, paired in order: both travel on one reliable stream.
class Latency {
public:
    static constexpr size_t kCapacity = 4096;

    void Sent(int64_t nUs) {
        std::lock_guard<std::mutex> tLock(m_tLock);
        m_aOpen.push_back(nUs);
        ++m_nSent;
    }

    void CancelLast() {
        std::lock_guard<std::mutex> tLock(m_tLock);
        if (!m_aOpen.empty()) {
            m_aOpen.pop_back();
            if (m_nSent) {
                --m_nSent;
            }
        }
    }

    void Answered(int64_t nUs) {
        std::lock_guard<std::mutex> tLock(m_tLock);
        if (m_aOpen.empty()) {
            ++m_nUnasked;
            return;
        }
        m_nLast = nUs - m_aOpen.front();
        m_aOpen.pop_front();
        ++m_nAnswered;
        if (m_aSamples.size() < kCapacity) {
            m_aSamples.push_back(m_nLast);
        } else {
            m_aSamples[(size_t)((m_nAnswered - 1) % kCapacity)] = m_nLast;
        }
    }

    uint64_t SentCount() {
        std::lock_guard<std::mutex> tLock(m_tLock);
        return m_nSent;
    }

    uint64_t AnsweredCount() {
        std::lock_guard<std::mutex> tLock(m_tLock);
        return m_nAnswered;
    }

    int64_t Last() {
        std::lock_guard<std::mutex> tLock(m_tLock);
        return m_nLast;
    }

    // Nearest rank; -1 without a sample.
    static int64_t Percentile(const std::vector<int64_t>& aSorted, int nPercent) {
        if (aSorted.empty()) {
            return -1;
        }
        const size_t nRank = (aSorted.size() * (size_t)nPercent + 99) / 100;
        return aSorted[nRank ? nRank - 1 : 0];
    }

    std::string Json() {
        std::lock_guard<std::mutex> tLock(m_tLock);
        std::vector<int64_t> a = m_aSamples;
        std::sort(a.begin(), a.end());
        return "{\"sent\":" + std::to_string(m_nSent) + ",\"answered\":" + std::to_string(m_nAnswered) + ",\"open\":" + std::to_string(m_aOpen.size()) +
               ",\"unasked\":" + std::to_string(m_nUnasked) + ",\"samples\":" + std::to_string(a.size()) + ",\"min\":" + std::to_string(Percentile(a, 0)) +
               ",\"p50\":" + std::to_string(Percentile(a, 50)) + ",\"p95\":" + std::to_string(Percentile(a, 95)) +
               ",\"max\":" + std::to_string(Percentile(a, 100)) + ",\"last\":" + std::to_string(m_nLast) + "}";
    }

private:
    std::mutex m_tLock;
    std::deque<int64_t> m_aOpen;
    std::vector<int64_t> m_aSamples;
    uint64_t m_nSent = 0, m_nAnswered = 0, m_nUnasked = 0;
    int64_t m_nLast = -1;
};

// How many frames the engine reads in one go, and per drawn frame: the health of its queue.
class Queue {
public:
    void Read(uint32_t nBytes) {
        std::lock_guard<std::mutex> tLock(m_tLock);
        ++m_nRun;
        ++m_nInFrame;
        ++m_nReads;
        m_nBytes += nBytes;
    }

    void Empty() {
        std::lock_guard<std::mutex> tLock(m_tLock);
        if (!m_nRun) {
            return;
        }
        static const uint32_t kUpTo[] = {1, 2, 4, 8, 16, 32};
        size_t i = 0;
        while (i < sizeof(kUpTo) / sizeof(kUpTo[0]) && m_nRun > kUpTo[i]) {
            ++i;
        }
        ++m_anBursts[i];
        m_nMostRun = std::max(m_nMostRun, m_nRun);
        m_nRun = 0;
    }

    void Frame(int64_t nUs, uint32_t nWaiting) {
        std::lock_guard<std::mutex> tLock(m_tLock);
        if (m_nFrameAt) {
            m_nLongestFrame = std::max(m_nLongestFrame, nUs - m_nFrameAt);
        }
        m_nFrameAt = nUs;
        ++m_nFrames;
        m_nMostInFrame = std::max(m_nMostInFrame, m_nInFrame);
        m_nInFrame = 0;
        m_nWaiting = nWaiting;
        m_nMostWaiting = std::max(m_nMostWaiting, nWaiting);
    }

    std::string Json() {
        std::lock_guard<std::mutex> tLock(m_tLock);
        std::string sBursts;
        for (uint64_t n : m_anBursts) {
            sBursts += (sBursts.empty() ? "" : ",") + std::to_string(n);
        }
        return "{\"reads\":" + std::to_string(m_nReads) + ",\"bytes\":" + std::to_string(m_nBytes) + ",\"most_burst\":" + std::to_string(m_nMostRun) +
               ",\"bursts_1_2_4_8_16_32_more\":[" + sBursts + "],\"frames\":" + std::to_string(m_nFrames) +
               ",\"most_reads_in_frame\":" + std::to_string(m_nMostInFrame) + ",\"longest_frame_us\":" + std::to_string(m_nLongestFrame) +
               ",\"waiting\":" + std::to_string(m_nWaiting) + ",\"most_waiting\":" + std::to_string(m_nMostWaiting) + "}";
    }

private:
    std::mutex m_tLock;
    uint64_t m_nReads = 0, m_nBytes = 0, m_nFrames = 0, m_anBursts[7] = {};
    uint32_t m_nRun = 0, m_nMostRun = 0, m_nInFrame = 0, m_nMostInFrame = 0, m_nWaiting = 0, m_nMostWaiting = 0;
    int64_t m_nFrameAt = 0, m_nLongestFrame = 0;
};

// The game's action throttle refuses a click just after a lift, so it waits and then tries again.
constexpr int kLiftSettleMs = 600, kPutWithinMs = 3000;

// Nothing while it goes on, true once the click is taken, false once it has been refused too long.
std::optional<bool> PutAfterLift(int nInHandMs, const std::function<bool()>& fnClick) {
    if (nInHandMs < kLiftSettleMs) {
        return std::nullopt;
    }
    if (fnClick()) {
        return true;
    }
    return nInHandMs > kPutWithinMs ? std::optional<bool>(false) : std::nullopt;
}

// The hero's own corpse on a shared realm: a dead player unit near with the hero's name; each id once.
void AddOwnCorpse(std::vector<int>& aCorpses, int nId, const char* szName, bool bDead, int nMyId, const char* szMyName) {
    if (bDead && nId != nMyId && !std::strcmp(szName, szMyName) && std::find(aCorpses.begin(), aCorpses.end(), nId) == aCorpses.end()) {
        aCorpses.push_back(nId);
    }
}

extern const int kShopWait = 0, kShopOpened = 1, kShopAgain = 2, kShopFailed = 3;

// One try at the shop of an NPC who has answered: talk text first, and a failed try closes the NPC.
int OpenShopStep(int& nRetries, bool bScrolling, bool bTalking, const std::function<void()>& fnDismiss, const std::function<bool()>& fnOpen,
                 const std::function<void()>& fnClose) {
    if (bScrolling) {
        fnDismiss();
        return kShopWait;
    }
    if (bTalking && fnOpen()) {
        return kShopOpened;
    }
    fnClose();
    return nRetries++ ? kShopFailed : kShopAgain;
}

}  // namespace RealmE2ePlay

#ifdef D2_E2E_PLAY_SELFTEST

int main() {
    using namespace RealmE2ePlay;
    int nFailed = 0;
    const auto fnCheck = [&nFailed](bool bGood, const char* szWhat) {
        if (!bGood) {
            std::fprintf(stderr, "FAIL: %s\n", szWhat);
            ++nFailed;
        }
    };
    const auto fnHas = [](const std::string& s, const char* szPart) { return s.find(szPart) != std::string::npos; };

    fnCheck(Quoted("a\"b\\c\n\x80") == "\"a\\u0022b\\u005cc\\u000a\\u0080\"", "Quoted escapes");
    const uint8_t aBytes[] = {0x00, 0x8f, 0xff};
    fnCheck(Hex(aBytes, 3) == "008fff", "Hex");

    std::vector<int64_t> a;
    fnCheck(Latency::Percentile(a, 50) == -1, "no sample");
    for (int i = 1; i <= 100; ++i) {
        a.push_back(i);
    }
    fnCheck(Latency::Percentile(a, 0) == 1 && Latency::Percentile(a, 50) == 50 && Latency::Percentile(a, 95) == 95 && Latency::Percentile(a, 100) == 100,
            "nearest rank");
    fnCheck(Latency::Percentile({1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, 95) == 10, "nearest rank rounds up");

    Latency tPing;
    tPing.Answered(5);
    tPing.Sent(100);
    tPing.Sent(200);
    tPing.Sent(300);
    tPing.CancelLast();
    tPing.Answered(400);
    tPing.Answered(450);
    const std::string sPing = tPing.Json();
    fnCheck(fnHas(sPing, "\"sent\":2") && fnHas(sPing, "\"open\":0") && fnHas(sPing, "\"unasked\":1") &&
                fnHas(sPing, "\"min\":250") && fnHas(sPing, "\"max\":300") && fnHas(sPing, "\"last\":250"),
            "ping pairs and cancel");

    Latency tWrap;
    for (size_t i = 0; i < Latency::kCapacity; ++i) {
        tWrap.Sent(0);
        tWrap.Answered(i == 0 ? 10 : 500);
    }
    tWrap.Sent(0);
    tWrap.Answered(600);
    fnCheck(fnHas(tWrap.Json(), "\"min\":500") && fnHas(tWrap.Json(), "\"max\":600"), "ring wrap overwrites index 0 first");

    LogRing tLog;
    tLog.Add("one");
    tLog.Add("two");
    fnCheck(tLog.Take() == "{\"count\":2,\"lost\":0,\"unread\":0,\"lines\":[\"one\",\"two\"]}", "first take");
    fnCheck(tLog.Take() == "{\"count\":2,\"lost\":0,\"unread\":0,\"lines\":[]}", "nothing new");
    for (size_t i = 0; i < LogRing::kCapacity + 3; ++i) {
        tLog.Add("x");
    }
    const std::string sFull = tLog.Take();
    fnCheck(fnHas(sFull, "\"lost\":3,") && fnHas(sFull, "\"unread\":3596,"), "overflow is counted");

    Queue tQueue;
    for (int i = 0; i < 5; ++i) {
        tQueue.Read(10);
    }
    tQueue.Empty();
    tQueue.Empty();
    tQueue.Read(1);
    tQueue.Frame(1000, 7);
    tQueue.Frame(4000, 2);
    const std::string sQueue = tQueue.Json();
    fnCheck(fnHas(sQueue, "\"reads\":6") && fnHas(sQueue, "\"most_burst\":5") && fnHas(sQueue, "[0,0,0,1,0,0,0]") &&
                fnHas(sQueue, "\"most_reads_in_frame\":6") && fnHas(sQueue, "\"longest_frame_us\":3000") && fnHas(sQueue, "\"most_waiting\":7"),
            "queue");

    int nClicks = 0, nTaken = 0;
    const std::function<bool()> fnClick = [&] { return ++nClicks > nTaken; };
    fnCheck(!PutAfterLift(0, fnClick) && !PutAfterLift(kLiftSettleMs - 1, fnClick) && nClicks == 0, "no click before the lift has settled");
    nTaken = 1;
    fnCheck(!PutAfterLift(kLiftSettleMs, fnClick) && nClicks == 1, "a refused click is tried again");
    fnCheck(PutAfterLift(kLiftSettleMs + 16, fnClick) == std::optional<bool>(true), "the click is taken");
    nTaken = 1000;
    fnCheck(PutAfterLift(kPutWithinMs + 1, fnClick) == std::optional<bool>(false), "refused for too long");

    std::vector<int> aCorpses = {7};
    AddOwnCorpse(aCorpses, 9, "Hero", true, 1, "Hero");
    fnCheck(aCorpses == std::vector<int>({7, 9}), "a dead unit with the hero's name is a corpse");
    AddOwnCorpse(aCorpses, 7, "Hero", true, 1, "Hero");
    AddOwnCorpse(aCorpses, 9, "Hero", true, 1, "Hero");
    fnCheck(aCorpses == std::vector<int>({7, 9}), "each corpse once");
    AddOwnCorpse(aCorpses, 1, "Hero", true, 1, "Hero");
    AddOwnCorpse(aCorpses, 11, "Other", true, 1, "Hero");
    AddOwnCorpse(aCorpses, 12, "Hero", false, 1, "Hero");
    fnCheck(aCorpses == std::vector<int>({7, 9}), "not the hero, another's corpse or a living unit");

    int nRetries = 0, nDismissed = 0, nOpened = 0, nClosed = 0;
    bool bHasShop = true;
    const std::function<void()> fnDismiss = [&] { ++nDismissed; }, fnClose = [&] { ++nClosed; };
    const std::function<bool()> fnOpen = [&] { return ++nOpened, bHasShop; };
    fnCheck(OpenShopStep(nRetries, true, true, fnDismiss, fnOpen, fnClose) == kShopWait && nDismissed == 1 && nOpened == 0 && nClosed == 0,
            "talk text is dismissed before the shop is asked for");
    fnCheck(OpenShopStep(nRetries, false, true, fnDismiss, fnOpen, fnClose) == kShopOpened && nOpened == 1 && nClosed == 0, "the shop opens");
    fnCheck(OpenShopStep(nRetries, false, false, fnDismiss, fnOpen, fnClose) == kShopAgain && nOpened == 1 && nClosed == 1,
            "a talk that ended is closed and begun once more");
    bHasShop = false;
    fnCheck(OpenShopStep(nRetries, false, true, fnDismiss, fnOpen, fnClose) == kShopFailed && nClosed == 2, "the second failure closes the NPC");

    std::fprintf(stderr, "%d failed\n", nFailed);
    return nFailed ? 1 : 0;
}

#else

#include "Source/Bnclient/BnRealm.h"
#include "Source/Bnclient/BnSend.h"
#include "Source/D2Client/D2IniConfigStrc.h"
#include "Source/D2Client/mcp0x03data.h"
#include "Source/D2Launch/D2Launch.globals.h"
#include "Source/D2Launch/Launcher.h"
#include "Source/D2MCPClient/Src/McpConnect.h"
#include "Source/D2MCPClient/Src/McpRealm.h"
#include "Source/D2Net/Src/RealmGame.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/D2Net/Src/RealmLog.h"
#include "xplay/include/d2_xplay_client.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <condition_variable>
#include <fstream>
#include <iterator>
#include <map>
#include <thread>

namespace RealmE2ePlay {

namespace RealmGame = D2Net::SRC::RealmGame;
namespace RealmLog = D2Net::SRC::RealmLog;
namespace Mcp = D2MCPClient::McpConnect;

enum ExitCode { kExitSetup = 1, kExitEnded = 3, kExitStuck = 4 };

constexpr int kOpenWaitMs = 60000, kAnswerWaitMs = 60000, kLoadWaitMs = 120000, kLeaveWaitMs = 30000, kEndWaitMs = 5000, kStepMs = 10;
constexpr uint32_t kExpansion = 0x20, kLooksClass = 13, kLooksFlags = 26;
constexpr int kTestPortFirst = 24000, kTestPortLast = 24999;

std::atomic<uint32_t> g_anGameSent[256];
std::atomic<uint32_t> g_anGameRecv[256];
std::atomic<bool> g_bPartnerOk{false}, g_bSelfOk{false};
std::atomic<uint32_t> g_nTradeOpened{0};
// Also a 0x6C the library refused: the engine must not try to send one.
std::atomic<bool> g_bTried0x6c{false};

namespace {

std::map<std::string, std::string> g_tConfig;
std::string g_sOut;
std::mutex g_tSaying;
std::atomic<int64_t> g_nLoadBy{0}, g_nLeaveBy{0};
std::atomic<bool> g_bDone{false}, g_bEndSaid{false}, g_bStarted{false};
std::mutex g_tWatching, g_tQuitting;
std::condition_variable g_tWatchWake;
std::thread g_tWatcher;

LogRing g_tLog;
Latency g_tPing;
Queue g_tQueue;
std::mutex g_tKeeping;
std::map<uint8_t, std::string> g_tLastFrames;

}  // namespace

std::string LogsJson() {
    return g_tLog.Take();
}

std::string PingJson() {
    return g_tPing.Json();
}

std::string QueueJson() {
    return g_tQueue.Json();
}

uint64_t PingsSent() {
    return g_tPing.SentCount();
}

uint64_t PingsAnswered() {
    return g_tPing.AnsweredCount();
}

int64_t LastPingUs() {
    return g_tPing.Last();
}

// The newest whole S2C frame of one of the opcodes that are kept, in hex.
std::string LastFrame(uint8_t nOpcode) {
    std::lock_guard<std::mutex> tLock(g_tKeeping);
    const auto it = g_tLastFrames.find(nOpcode);
    return it == g_tLastFrames.end() ? "" : it->second;
}

// Main thread, once a frame.
void NoteFrame() {
    xp_channel_info tInfo{};
    tInfo.struct_size = sizeof(tInfo);
    const bool bOpen = xp_get_channel(XP_CHANNEL_GAME, &tInfo) == XP_OK;
    g_tQueue.Frame(NowUs(), bOpen ? tInfo.waiting : 0);
}

void Say(const std::string& sLine) {
    std::lock_guard<std::mutex> tLock(g_tSaying);
    if (FILE* pOut = g_sOut.empty() ? nullptr : fopen(g_sOut.c_str(), "a")) {
        std::fprintf(pOut, "%s\n", sLine.c_str());
        fclose(pOut);
    }
    std::fprintf(stderr, "E2ePlay: %s\n", sLine.c_str());
}

std::string CommandFile() {
    return g_tConfig["ctl_prefix"] + ".in";
}

void NoteReady() {
    g_nLoadBy = 0;
    Say("{\"event\":\"ready\"}");
}

void NoteLeaving() {
    g_nLeaveBy = NowMs() + kLeaveWaitMs;
}

bool IsLeaving() {
    return g_nLeaveBy != 0;
}

namespace {

// For any thread. The library's last lines come when it closes the game, so sLast follows them.
[[noreturn]] void Quit(ExitCode eCode, const std::string& sLast = {}) {
    g_tQuitting.lock();  // never unlocked: a second thread waits here for _exit
    xp_close();
    RealmLog::Flush();
    if (!sLast.empty()) {
        Say(sLast);
    }
    std::fflush(nullptr);
    _exit(eCode);
}

[[noreturn]] void Fail(const std::string& sWhat) {
    Say("{\"event\":\"error\",\"what\":" + Quoted(sWhat.c_str()) + "}");
    Quit(kExitSetup);
}

}  // namespace

void QuitIfEnded() {
    const RealmGame::End tEnd = RealmGame::GetEnd();
    if (!tEnd.nReason || g_bEndSaid.exchange(true)) {
        return;
    }
    Quit(kExitEnded, "{\"event\":\"ended\",\"reason\":" + std::to_string(tEnd.nReason) + ",\"detail\":" + std::to_string(tEnd.nDetail) + "}");
}

namespace {

// The main thread can stand in the engine's own end screen, which waits for a player.
void Watch() {
    int64_t nEndSince = 0;
    std::unique_lock<std::mutex> tLock(g_tWatching);
    while (!g_tWatchWake.wait_for(tLock, std::chrono::milliseconds(100), [] { return g_bDone.load(); })) {
        const int64_t nNow = NowMs(), nLoadBy = g_nLoadBy, nLeaveBy = g_nLeaveBy;
        nEndSince = !RealmGame::GetEnd().nReason ? 0 : nEndSince ? nEndSince : nNow;
        if (nEndSince && nNow - nEndSince > kEndWaitMs) {
            QuitIfEnded();
        }
        if ((nLoadBy && nNow > nLoadBy) || (nLeaveBy && nNow > nLeaveBy)) {
            Say(nLeaveBy ? "{\"event\":\"error\",\"what\":\"the game was not left in time\"}" : "{\"event\":\"error\",\"what\":\"the world was not loaded in time\"}");
            Quit(kExitStuck);
        }
    }
}

void StopWatch() {
    {
        std::lock_guard<std::mutex> tLock(g_tWatching);
        g_bDone = true;
        g_nLeaveBy = 0;
    }
    g_tWatchWake.notify_all();
    if (g_tWatcher.joinable()) {
        g_tWatcher.join();
    }
}

void StartWatch() {
    g_tWatcher = std::thread(Watch);
    std::atexit(StopWatch);  // an exit() elsewhere must not destroy a joinable thread
}

std::string Text(const char* szKey, size_t nMost) {
    const auto it = g_tConfig.find(szKey);
    if (it == g_tConfig.end() || it->second.empty()) {
        Fail(std::string("the config has no ") + szKey);
    }
    if (it->second.size() > nMost) {
        Fail(std::string("too long in the config: ") + szKey);
    }
    return it->second;
}

int Number(const char* szKey, int nMost) {
    const std::string s = Text(szKey, 4);
    char* pEnd;
    const long n = std::strtol(s.c_str(), &pEnd, 10);
    if (*pEnd || n < 0 || n > nMost) {
        Fail(std::string("wrong in the config: ") + szKey);
    }
    return (int)n;
}

void ReadConfig() {
    const char* szFile = std::getenv("D2_E2E_PLAY_CFG");
    std::ifstream tFile(szFile ? szFile : "");
    if (!tFile) {
        Fail("D2_E2E_PLAY_CFG names no file that can be read");
    }
    for (std::string sLine; std::getline(tFile, sLine);) {
        const size_t nEquals = sLine.find('=');
        if (nEquals != std::string::npos && sLine[0] != '#') {
            g_tConfig[sLine.substr(0, nEquals)] = sLine.substr(nEquals + 1);
        }
    }
    g_sOut = Text("ctl_prefix", 4000) + ".out";
}

// Tests play on this machine alone, and never at the port of a realm with players.
std::string TestHost() {
    const std::string sHost = Text("host", 64);
    const size_t nColon = sHost.rfind(':');
    const std::string sName = sHost.substr(0, nColon);
    char* pEnd = nullptr;
    const long nPort = nColon == std::string::npos ? 0 : std::strtol(sHost.c_str() + nColon + 1, &pEnd, 10);
    if (sName != "127.0.0.1" || !pEnd || *pEnd || nPort < kTestPortFirst || nPort > kTestPortLast) {
        Fail("host has to be 127.0.0.1 with a port from 24000 to 24999");
    }
    return sHost;
}

std::vector<uint8_t> Fingerprint() {
    const std::string s = Text("fingerprint", 64);
    if (s.size() != 64 || s.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
        Fail("fingerprint has to be 64 hexadecimal digits");
    }
    std::vector<uint8_t> a;
    for (size_t i = 0; i < s.size(); i += 2) {
        a.push_back((uint8_t)std::stoul(s.substr(i, 2), nullptr, 16));
    }
    return a;
}

void Open() {
    const std::string sHost = TestHost(), sDataDir = Text("data_dir", 4000);
    const std::vector<uint8_t> aTrust = Fingerprint();
    if ((mkdir(sDataDir.c_str(), 0700) != 0 && errno != EEXIST) || chmod(sDataDir.c_str(), 0700) != 0) {
        Fail("data_dir can't be made");
    }
    xp_config tConfig{};
    tConfig.struct_size = sizeof(tConfig);
    tConfig.abi_version = XP_ABI_VERSION;
    tConfig.host = sHost.c_str();
    tConfig.trust = aTrust.data();
    tConfig.trust_size = (uint32_t)aTrust.size();
    tConfig.trust_kind = XP_TRUST_FINGERPRINT;
    tConfig.data_dir = sDataDir.c_str();
    tConfig.client_version = "0.0.0-dev";
    D2Net::SRC::RealmLink::SetActive(true);
    const int32_t nResult = xp_open(&tConfig);
    if (nResult != XP_OK) {
        Fail("xp_open: " + std::to_string(nResult));
    }
}

void StartSignIn() {
    const std::string sMethod = Text("method", 16);
    std::string sCode, sAccount, sPassword, sMachine, sVolume;
    std::vector<uint8_t> aFile;
    xp_sign_in_request tRequest{};
    tRequest.struct_size = sizeof(tRequest);
    if (sMethod == "saved") {
        tRequest.method = XP_SIGN_IN_SAVED;
    } else if (sMethod == "invite") {
        tRequest.method = XP_SIGN_IN_INVITE;
        sCode = Text("code", 64);
        sAccount = Text("account", 31);
        tRequest.code = sCode.c_str();
        tRequest.account = sAccount.c_str();
    } else if (sMethod == "link_code") {
        tRequest.method = XP_SIGN_IN_LINK_CODE;
        sCode = Text("code", 64);
        tRequest.code = sCode.c_str();
    } else if (sMethod == "owner_file") {
        tRequest.method = XP_SIGN_IN_OWNER_FILE;
        sAccount = Text("account", 31);
        sPassword = Text("password", 255);
        // Without them the library would take this computer's own.
        sMachine = Text("owner_machine", 255);
        sVolume = Text("owner_volume", 255);
        std::ifstream tFile(Text("owner_file_path", 4000), std::ios::binary);
        aFile.assign(std::istreambuf_iterator<char>(tFile), {});
        if (aFile.empty()) {
            Fail("owner_file_path can't be read");
        }
        tRequest.account = sAccount.c_str();
        tRequest.password = sPassword.c_str();
        tRequest.owner_file = aFile.data();
        tRequest.owner_file_size = (uint32_t)aFile.size();
        tRequest.owner_machine = sMachine.c_str();
        tRequest.owner_volume = sVolume.c_str();
    } else {
        Fail("method has to be invite, link_code, saved or owner_file");
    }
    const int32_t nResult = xp_sign_in(&tRequest);
    if (nResult != XP_OK) {
        Fail("xp_sign_in: " + std::to_string(nResult));
    }
}

std::string SignIn() {
    StartSignIn();
    const int64_t nBy = NowMs() + kOpenWaitMs;
    xp_channel_info tInfo{};
    do {
        Sleep(kStepMs);
        tInfo = {};
        tInfo.struct_size = sizeof(tInfo);
        xp_get_channel(XP_CHANNEL_BNET, &tInfo);
    } while (tInfo.state == XP_STATE_OPENING && NowMs() < nBy);
    if (tInfo.state != XP_STATE_OPEN) {
        Fail("not signed in: state " + std::to_string(tInfo.state) + ", reason " + std::to_string(tInfo.reason) + ", detail " + std::to_string(tInfo.detail));
    }
    xp_login_info tLogin{};
    tLogin.struct_size = sizeof(tLogin);
    if (xp_signed_in(&tLogin) != XP_OK) {
        Fail("nobody is signed in");
    }
    return tLogin.account;
}

template <size_t N>
void Copy(char (&szTo)[N], const std::string& sFrom, const char* szWhat) {
    if (sFrom.size() >= N) {
        Fail(std::string("too long for the engine: ") + szWhat);
    }
    std::memset(szTo, 0, N);
    std::memcpy(szTo, sFrom.data(), sFrom.size());
}

// Reads the realm's answers, as the menus do each frame, until one has set what fnDone asks for.
template <typename Done>
void AwaitRealm(const char* szWhat, Done fnDone) {
    const int64_t nBy = NowMs() + kAnswerWaitMs;
    while (!fnDone()) {
        if (!Mcp::HasPeerName() || NowMs() > nBy) {
            uint32_t nDetail = 0;
            const int32_t nReason = D2MCPClient::McpRealm::EndReason(&nDetail);
            Fail(std::string(Mcp::HasPeerName() ? "no answer in time to " : "the realm was lost before the answer to ") + szWhat + ": reason " + std::to_string(nReason) + ", detail " + std::to_string(nDetail));
        }
        Mcp::ReadAndParsePacket();
        Sleep(kStepMs);
    }
}

void NeedGood(const char* szWhat) {
    if (const int32_t nResult = Mcp::GetD2GSJoinResult()) {
        Fail(std::string(szWhat) + " was refused: " + std::to_string(nResult));
    }
}

void EnterRealm(D2IniConfigStrc* pIni) {
    const uint8_t* pRealms = (const uint8_t*)Bnclient::BnSend::SendQueryRealms2();
    uint32_t nRealms = 0;
    if (pRealms) {
        std::memcpy(&nRealms, pRealms + 4, sizeof(nRealms));
    }
    if (!nRealms) {
        Fail("the chat server names no realm");
    }
    const std::string sRealm = (const char*)pRealms + 12;
    Mcp::FreeMCP();
    D2MCPClient::McpRealm::Forget();
    Mcp::SetD2GSJoinResult(0);
    char szPassword[] = "password";
    uint32_t* pLogon = (uint32_t*)D2Launch::Launcher::gpBNetCallbacks->pfnSendLogonRealmEx(const_cast<char*>(sRealm.c_str()), szPassword);
    if (!pLogon || *pLogon == 8) {
        Fail("the realm did not let us in");
    }
    Copy(pIni->szCharacterRealm, sRealm, "the realm name");
    Copy(pIni->szREALM, sRealm, "the realm name");
    Mcp::MCPConnectCreateThread(pLogon + 1);
    if (!Mcp::GetMCPThread() || WaitForSingleObject(Mcp::GetMCPThread(), kAnswerWaitMs) != WAIT_OBJECT_0) {
        Fail("the realm did not answer");
    }
    NeedGood("the start at the realm");
}

struct Hero {
    bool bFound = false;
    int nClass = 0;
    uint32_t nFlags = 0;
};

Hero FindHero(const std::string& sName) {
    Mcp::CopyCharListToGlobal(nullptr, 0);
    Mcp::SendCharList2();
    AwaitRealm("the list of heroes", [] { return Mcp::GetCharListPacket() != nullptr; });
    const uint8_t* p = (const uint8_t*)Mcp::GetCharListPacket();  // checked by McpRealm::CheckFrame
    const uint32_t nHeroes = p[7] | p[8] << 8;
    p += 9;
    for (uint32_t i = 0; i < nHeroes; ++i) {
        const char* szName = (const char*)p + 4;
        const uint8_t* pLooks = (const uint8_t*)szName + std::strlen(szName) + 1;
        if (!strcasecmp(szName, sName.c_str())) {
            return {true, pLooks[kLooksClass] - 1, pLooks[kLooksFlags] & 0x7fu};
        }
        p = pLooks + std::strlen((const char*)pLooks) + 1;
    }
    return {};
}

void EnterHero(D2IniConfigStrc* pIni) {
    std::string sName = Text("char_name", 15);
    Hero tHero = FindHero(sName);
    if (!tHero.bFound) {
        Mcp::SendCharCreate(sName.data(), (uint32_t)Number("char_class", 6), kExpansion);
        AwaitRealm("a new hero", [] { return Mcp::GetConnectionEstablished() != 0; });
        NeedGood("a new hero");
        tHero = FindHero(sName);
        if (!tHero.bFound) {
            Fail("the new hero is not in the list");
        }
        Say("{\"event\":\"hero_made\",\"name\":" + Quoted(sName.c_str()) + "}");
    }
    if (tHero.nClass < 0 || tHero.nClass > 6) {
        Fail("the hero has a class that 1.14d does not have");
    }
    Mcp::SetCharLogonSuccess(0);
    Mcp::SendCharLogonThunk(sName.data());
    AwaitRealm("the hero's logon", [] { return Mcp::GetCharLogonSuccess() != 0; });
    NeedGood("the hero's logon");
    Copy(pIni->szNAME, sName, "char_name");
    pIni->eCTEMP_eD2PlayerClassID = (eD2PlayerClassID)tHero.nClass;
    pIni->eCTEMP_eD2PlayerStatus = (eD2PlayerStatus)(tHero.nFlags | kExpansion);
}

void EnterGame(D2IniConfigStrc* pIni) {
    Copy(pIni->szGAMENAME, Text("game_name", 15), "game_name");
    Copy(pIni->szGamePassword, g_tConfig["game_password"], "game_password");
    uint16_t nRequest = 1;
    const auto fnAnswered = [&nRequest] { return (uint16_t)Mcp::GetD2GSRequestId() == nRequest; };
    if (Number("create_game", 1)) {
        mcp0x03data tGame{};
        Copy(tGame.szGameName, pIni->szGAMENAME, "game_name");
        Copy(tGame.szGamePassword, pIni->szGamePassword, "game_password");
        tGame.nGameFlags = Number("difficulty", 2) << 12;
        tGame.nAlways1 = 1;
        tGame.nDifference = (char)0xff;
        tGame.nMaxPlayers = 8;
        Mcp::SetIsMPCJoinSuccesfull(0);
        Mcp::SendCreateGame(&tGame, (int16_t)nRequest);
        AwaitRealm("a new game", fnAnswered);
        NeedGood("a new game");
        ++nRequest;
    }
    Mcp::SendJoinGame(pIni->szGAMENAME, pIni->szGamePassword, nRequest);
    AwaitRealm("the way into the game", fnAnswered);
    NeedGood("the way into the game");
    pIni->nGAMETYPE = GAMETYPE_BNET;
    pIni->nJOINID = (short)Mcp::GetD2GSGameToken();
    pIni->nCOMINT = (int)Mcp::GetD2GSGameHash();
    Copy(pIni->szSERVERIP, Mcp::GetD2GSConnectIp(), "the game server's address");
    D2Launch::Launcher::gpBNetCallbacks->pfnSendNotifyJoin(pIni->szGAMENAME, pIni->szGamePassword);
    Mcp::FreeMCP();
}

void GoIn(D2IniConfigStrc* pIni) {
    ReadConfig();
    Open();
    StartWatch();
    const std::string sAccount = SignIn();
    D2Launch::MainMenus::D2IniData_launcher = pIni;
    D2Launch::Launcher::InitNetworkLobbyQueue(pIni);
    std::snprintf(pIni->szLastBnetAccount, sizeof(pIni->szLastBnetAccount), "%s", sAccount.c_str());  // cut as the menus cut it
    D2MCPClient::McpRealm::Forget();
    if (!Bnclient::BnRealm::SignedIn()) {
        Fail("the chat server's reader did not start");
    }
    Say("{\"event\":\"signed_in\"}");
    EnterRealm(pIni);
    EnterHero(pIni);
    EnterGame(pIni);
    g_nLoadBy = NowMs() + kLoadWaitMs;
    Say("{\"event\":\"joining\"}");
}

// After a game: back to the main loop, which ends the program in its own way.
int32_t GoOut() {
    QuitIfEnded();
    const bool bLeft = IsLeaving();
    StopWatch();
    Bnclient::BnRealm::Stop();
    Mcp::FreeMCP();
    xp_close();
    RealmLog::Flush();
    D2Net::SRC::RealmLink::SetActive(false);
    Say(bLeft ? "{\"event\":\"left\"}" : "{\"event\":\"ended\",\"reason\":0,\"detail\":0}");
    if (!bLeft) {
        Quit(kExitEnded);
    }
    return APPMODE_mode0;
}

std::mutex g_tTradeLock;
uint64_t g_nTradeSeq = 0;

void NoteTradeAnswer(uint8_t nCode) {
    std::lock_guard<std::mutex> tLock(g_tTradeLock);
    ++g_nTradeSeq;
    switch (nCode) {
        case 5:
            g_bPartnerOk = true;
            break;
        case 6:
            ++g_nTradeOpened;
            [[fallthrough]];
        case 2: case 0xc: case 0xd:
            g_bPartnerOk = false;
            g_bSelfOk = false;
            break;
    }
}

void KeepFrame(const uint8_t* pBytes, uint32_t nBytes) {
    switch (pBytes[0]) {
        case 0x28: case 0x29: case 0x2a: case 0x52: case 0x63: {
            std::lock_guard<std::mutex> tLock(g_tKeeping);
            g_tLastFrames[pBytes[0]] = Hex(pBytes, nBytes);
            break;
        }
    }
}

}  // namespace

}  // namespace RealmE2ePlay

using namespace RealmE2ePlay;

extern "C" {

int32_t XP_CALL __real_xp_send(int32_t channel, const uint8_t* frame, uint32_t size) noexcept;
int32_t XP_CALL __real_xp_recv(int32_t channel, uint8_t* buffer, uint32_t capacity, uint32_t* size, uint32_t timeout_ms) noexcept;
int32_t XP_CALL __real_xp_next_log(char* buffer, uint32_t capacity, uint32_t* size) noexcept;

int32_t XP_CALL __wrap_xp_send(int32_t channel, const uint8_t* frame, uint32_t size) noexcept {
    const bool bGame = channel == XP_CHANNEL_GAME && frame && size > 0;
    const bool bPing = bGame && frame[0] == 0x6d;
    const bool bTradeSelf = bGame && frame[0] == 0x4f && size >= 3 && !frame[2] && (frame[1] == 2 || frame[1] == 4 || frame[1] == 7);
    if (bPing) {
        g_tPing.Sent(NowUs());
    }
    bool bPrevSelfOk = false;
    uint64_t nTradeSeq = 0;
    if (bTradeSelf) {
        std::lock_guard<std::mutex> tLock(g_tTradeLock);
        bPrevSelfOk = g_bSelfOk.load();
        nTradeSeq = ++g_nTradeSeq;
        g_bSelfOk = frame[1] == 4;
    }
    const int32_t nResult = __real_xp_send(channel, frame, size);
    if (bGame) {
        if (frame[0] == 0x6c) {
            g_bTried0x6c = true;
        }
        if (nResult == XP_OK) {
            ++g_anGameSent[frame[0]];
        } else {
            if (bPing) {
                g_tPing.CancelLast();
            }
            if (bTradeSelf) {
                std::lock_guard<std::mutex> tLock(g_tTradeLock);
                if (g_nTradeSeq == nTradeSeq) {
                    g_bSelfOk = bPrevSelfOk;
                }
            }
        }
    }
    return nResult;
}

int32_t XP_CALL __wrap_xp_recv(int32_t channel, uint8_t* buffer, uint32_t capacity, uint32_t* size, uint32_t timeout_ms) noexcept {
    const int32_t nResult = __real_xp_recv(channel, buffer, capacity, size, timeout_ms);
    if (channel != XP_CHANNEL_GAME) {
        return nResult;
    }
    if (nResult != XP_OK || !*size) {
        g_tQueue.Empty();
        return nResult;
    }
    g_tQueue.Read(*size);
    ++g_anGameRecv[buffer[0]];
    if (buffer[0] == 0x8f) {
        g_tPing.Answered(NowUs());
    }
    if (buffer[0] == 0x77 && *size >= 2) {
        NoteTradeAnswer(buffer[1]);
    }
    KeepFrame(buffer, *size);
    return nResult;
}

int32_t XP_CALL __wrap_xp_next_log(char* buffer, uint32_t capacity, uint32_t* size) noexcept {
    const int32_t nResult = __real_xp_next_log(buffer, capacity, size);
    if (nResult == XP_OK) {
        g_tLog.Add(buffer);
        std::fprintf(stderr, "E2ePlayLog: %s\n", buffer);
        Say("{\"event\":\"log\",\"line\":" + Quoted(buffer) + "}");
    }
    return nResult;
}

// In place of the menus: once before the game.
int32_t __wrap__ZN8D2Launch9MainMenus34AppModeLauncherReturnAppModeCallerEP15D2IniConfigStrc(D2IniConfigStrc* pIni) {
    if (g_bStarted.exchange(true)) {
        return GoOut();
    }
    GoIn(pIni);
    return APPMODE_client;
}

// In place of the lobby, where the engine goes after a realm game.
int32_t __wrap__ZN7D2Multi12OOGUtilities37AppModeMultiplayerReturnAppModeCallerEP15D2IniConfigStrc(D2IniConfigStrc*) {
    return GoOut();
}

}  // extern "C"

#endif  // D2_E2E_PLAY_SELFTEST
