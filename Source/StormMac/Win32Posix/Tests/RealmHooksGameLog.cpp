// The realm library's lines come into the log once a second, whole and in order, from any thread (D2Net/Src/RealmLog.h).
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/D2Net/Src/RealmLog.h"
#include "xplay/include/d2_xplay_client.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

int g_nFailed = 0, g_nChecks = 0;
#define CHECK(x) Check((x), #x, __LINE__)

void Check(bool b, const char* sz, int nLine) {
    ++g_nChecks;
    if (!b) {
        ++g_nFailed;
        printf("line %d: %s\n", nLine, sz);
    }
}

std::mutex g_tLock;
std::deque<std::string> g_aLines;
std::atomic<int> g_nCalls{0};
bool g_bEndless, g_bLies;

void Put(const std::string& s) {
    std::lock_guard<std::mutex> t(g_tLock);
    g_aLines.push_back(s);
}

int g_nPipe = -1, g_nStderr = -1;

void Catch() {
    char szName[] = "/tmp/realm-log-XXXXXX";
    fflush(stderr);
    g_nStderr = dup(2);
    g_nPipe = mkstemp(szName);
    unlink(szName);
    dup2(g_nPipe, 2);
}

std::string Caught() {
    fflush(stderr);
    std::string s;
    char a[4096];
    lseek(g_nPipe, 0, SEEK_SET);
    for (ssize_t n; (n = read(g_nPipe, a, sizeof(a))) > 0;) s.append(a, (size_t)n);
    dup2(g_nStderr, 2);
    close(g_nStderr);
    close(g_nPipe);
    return s;
}

void Pause(int nMs) { std::this_thread::sleep_for(std::chrono::milliseconds(nMs)); }

}  // namespace

extern "C" int32_t XP_CALL xp_next_log(char* pBuffer, uint32_t nRoom, uint32_t* pnSize) noexcept {
    ++g_nCalls;
    std::lock_guard<std::mutex> t(g_tLock);
    *pnSize = 0;
    if (g_bLies) {
        *pnSize = 0x7fffffff;
        return XP_OK;
    }
    if (g_bEndless) {
        memcpy(pBuffer, "x", 2);
        *pnSize = 1;
        return XP_OK;
    }
    if (g_aLines.empty()) return XP_E_EMPTY;
    const std::string& s = g_aLines.front();
    *pnSize = (uint32_t)s.size();
    if (s.size() + 1 > nRoom) return XP_E_SPACE;
    memcpy(pBuffer, s.c_str(), s.size() + 1);
    g_aLines.pop_front();
    return XP_OK;
}

int main() {
    using namespace D2Net::SRC;

    Catch();
    Put("offline");
    RealmLog::Step();
    CHECK(Caught().empty() && g_nCalls == 0);

    RealmLink::SetActive(true);
    Catch();
    const std::string sLong(5000, 'l');
    Put(sLong);
    Put("a\nb\x1b[2J%s%n");
    RealmLog::Step();
    CHECK(Caught() == "Realm: offline\nRealm: " + sLong + "\nRealm: a b [2J%s%n\n");

    Catch();
    Put("later");
    const int nBefore = g_nCalls;
    for (int i = 0; i < 1000; i++) RealmLog::Step();
    CHECK(g_nCalls == nBefore);
    CHECK(Caught().empty());
    Pause(1050);
    Catch();
    RealmLog::Step();
    CHECK(Caught() == "Realm: later\n");

    Catch();
    Put("last");
    RealmLink::SetActive(false);
    RealmLog::Flush();
    CHECK(Caught() == "Realm: last\n");

    g_bEndless = true;
    Catch();
    RealmLog::Flush();
    CHECK(Caught().size() == 256 * strlen("Realm: x\n"));
    g_bEndless = false;

    g_bLies = true;
    Catch();
    RealmLog::Flush();
    CHECK(Caught().empty());
    g_bLies = false;

    Put(std::string(70000, 'h'));
    Catch();
    RealmLog::Flush();
    CHECK(Caught().empty());
    g_aLines.clear();

    // Many threads: every line once, and in order.
    for (int i = 0; i < 200; i++) Put(std::to_string(i));
    Catch();
    std::vector<std::thread> aThreads;
    for (int i = 0; i < 8; i++) aThreads.emplace_back([] { RealmLog::Flush(); });
    for (std::thread& t : aThreads) t.join();
    std::string sWant;
    for (int i = 0; i < 200; i++) sWant += "Realm: " + std::to_string(i) + "\n";
    CHECK(Caught() == sWant);

    printf("%d checks, %d failed\n", g_nChecks, g_nFailed);
    return g_nFailed != 0;
}
