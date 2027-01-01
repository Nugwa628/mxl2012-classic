// The realm library's own lines, in the game's log (RealmLog.h).
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Net/Src/RealmLog.h"

#if D2_HOST_CHECKS

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>

#include "Source/D2Net/Src/ClassicSp.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "xplay/include/d2_xplay_client.h"

namespace D2Net::SRC::RealmLog {

namespace {

constexpr int64_t kPauseMs = 1000;
constexpr int kMostLines = 256;  // the library keeps no more
constexpr uint32_t kUsualLine = 512, kLongestLine = 64 * 1024;

std::atomic<int64_t> s_nNextMs{0};
std::mutex s_tWriting;

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void Write() {
    std::string sLine(kUsualLine, '\0');
    for (int i = 0; i < kMostLines; i++) {
        uint32_t nSize = 0;
        int32_t nResult = xp_next_log(sLine.data(), (uint32_t)sLine.size(), &nSize);
        if (nResult == XP_E_SPACE && nSize >= sLine.size() && nSize < kLongestLine) {
            sLine.resize(nSize + 1);
            nResult = xp_next_log(sLine.data(), (uint32_t)sLine.size(), &nSize);
        }
        if (nResult != XP_OK || nSize >= sLine.size()) {
            return;
        }
        for (uint32_t n = 0; n < nSize; n++) {
            if ((uint8_t)sLine[n] < 0x20 || sLine[n] == 0x7f) {
                sLine[n] = ' ';
            }
        }
        fprintf(stderr, "Realm: %.*s\n", (int)nSize, sLine.data());
    }
}

}  // namespace

void Step() {
    if (!RealmLink::IsActive() && !ClassicSp::IsActive()) {
        return;
    }
    const int64_t nNowMs = NowMs();
    int64_t nNextMs = s_nNextMs.load(std::memory_order_relaxed);
    if (nNowMs < nNextMs || !s_nNextMs.compare_exchange_strong(nNextMs, nNowMs + kPauseMs, std::memory_order_relaxed)) {
        return;
    }
    Flush();
}

void Flush() {
    std::lock_guard<std::mutex> tLock(s_tWriting);
    Write();
}

}  // namespace D2Net::SRC::RealmLog

#endif  // D2_HOST_CHECKS
