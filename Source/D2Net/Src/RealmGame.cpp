// A game on the realm (RealmGame.h). Nothing from the library is believed: each frame is checked before the engine sees it.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Net/Src/RealmGame.h"

#if D2_HOST_CHECKS

#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

#include "Source/D2Net/Src/Client.h"
#include "Source/D2Net/Src/ClassicSp.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/D2Net/Src/RealmLog.h"
#include "Source/D2Net/Src/Server.h"
#if D2_WIFI_PLAY
#include "Source/StormMac/Win32Posix/WifiPlay.h"
#endif

namespace D2Net::SRC::RealmGame {

namespace {

constexpr int kMostAtOnce = 64;
constexpr uint32_t kWaitMs = 100;
constexpr auto kLookAgain = std::chrono::milliseconds(10);
constexpr uint8_t kStart = 0xaf, kModMessage = 0xec, kFirstUnknown = 0xb5, kOwnStash = 0x2b, kSaveFile = 0xb3, kLeave = 0x69;
constexpr uint32_t kMostItem = 252;  // of 0x9C and 0x9D
constexpr uint32_t kChatTexts = 10, kRosterTexts = 34;  // where the two texts of 0x26 and 0x5B begin

std::mutex s_tLock;
End s_tEnd;             // under the lock, as the next one
bool s_bGoodbye;        // its reason is only what the goodbye says
std::atomic<bool> s_bLeft{false};  // the player has sent the message that leaves: what comes after it is no end to tell of
std::atomic<bool> s_bClosing{false};
std::atomic<bool> s_bNoTables{false};  // see NoteTables
std::atomic<uint32_t> s_nOpened{0};
bool s_abRefused[256];  // the main thread's

uint32_t U16(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8; }

bool HasTwoTexts(const uint8_t* pBytes, uint32_t nBytes, uint32_t nAt) {
    for (int i = 0; i < 2; i++) {
        const void* pEnd = nAt < nBytes ? memchr(pBytes + nAt, 0, nBytes - nAt) : nullptr;
        if (!pEnd) {
            return false;
        }
        nAt = (uint32_t)((const uint8_t*)pEnd - pBytes) + 1;
    }
    return true;
}

xp_channel_info Channel() {
    xp_channel_info t = {};
    t.struct_size = sizeof(t);
    if (xp_get_channel(XP_CHANNEL_GAME, &t) != XP_OK) {
        t = {};
        t.state = XP_STATE_ENDED;
        t.reason = XP_REASON_INTERNAL;
        t.opened = s_nOpened;
    }
    return t;
}

int32_t ReasonOf(const xp_channel_info& t) { return t.state == XP_STATE_ENDED && t.reason != XP_REASON_NONE ? t.reason : XP_REASON_CLOSED; }

// The reason first, then the news that the connection is gone.
void Note(int32_t nReason, uint32_t nDetail, bool bGoodbye) {
    std::lock_guard<std::mutex> tLock(s_tLock);
    if (s_bLeft || s_bClosing || (s_tEnd.nReason != XP_REASON_NONE && !s_bGoodbye)) {
        return;
    }
    s_tEnd.nReason = nReason;
    s_tEnd.nDetail = nDetail;
    s_bGoodbye = bGoodbye;
    fprintf(stderr, "Realm: the game ends, reason %d, detail %u\n", nReason, nDetail);
}

struct Ending {
    int32_t nReason = XP_REASON_NONE;
    uint32_t nDetail = 0;
    const char* szRule = nullptr;
};

// The next frame. False: there is none, and with tEnding.nReason set none will come.
bool Take(Frame* pFrame, uint32_t nWaitMs, bool* pbStarted, Ending* ptEnding) {
    if (s_bClosing) {
        return false;
    }
    if (Channel().opened != s_nOpened) {
        ptEnding->nReason = XP_REASON_CLOSED;
        return false;
    }
    pFrame->nSize = 0;
    const int32_t nResult = xp_recv(XP_CHANNEL_GAME, pFrame->aBytes, sizeof(pFrame->aBytes), &pFrame->nSize, nWaitMs);
    switch (nResult) {
        case XP_OK:
        case XP_E_SPACE:
            ptEnding->szRule = nResult == XP_OK ? WrongFrame(pFrame->aBytes, pFrame->nSize, *pbStarted) : "realm.size";
            if (ptEnding->szRule) {
                ptEnding->nReason = XP_REASON_PROTOCOL;
                return false;
            }
            *pbStarted |= pFrame->aBytes[0] == kStart;
            return true;
        case XP_E_EMPTY:
            return false;
        case XP_E_ENDED:
        case XP_E_STATE: {
            const xp_channel_info t = Channel();
            ptEnding->nReason = ReasonOf(t);
            ptEnding->nDetail = t.detail;
            return false;
        }
        default:
            ptEnding->nReason = XP_REASON_INTERNAL;
            return false;
    }
}

}  // namespace

End GetEnd() {
    std::lock_guard<std::mutex> tLock(s_tLock);
    return s_tEnd;
}

void Finish(int32_t nReason, uint32_t nDetail) {
    Note(nReason, nDetail, false);
    Client::SetConnected(0);
    xp_close_channel(XP_CHANNEL_GAME);
}

void Fault(const char* szRule) {
    fprintf(stderr, "Realm: the connection ends: %s\n", szRule);
    Finish(XP_REASON_PROTOCOL);
}

void NoteGoodbye() { Note(XP_REASON_CLOSED, 0, true); }

const char* WrongFrame(const uint8_t* pBytes, uint32_t nBytes, bool bStarted) {
    if (nBytes < 1 || nBytes > XP_MAX_GAME_FRAME) {
        return "realm.size";
    }
    const uint8_t nId = pBytes[0];
    if (!bStarted && nId != kStart) {
        return "realm.no_start";
    }
    if (nId == kModMessage) {
        if (nBytes < XP_PAGES_HEADER) {
            return "realm.mod";
        }
        const uint16_t nChannel = (uint16_t)U16(pBytes + 1);
        const uint32_t nPayload = U16(pBytes + 3);
        const uint32_t nMaxPayload = nChannel == XP_WARLOCK_CHANNEL ? XP_WARLOCK_MAX_PAYLOAD : XP_PAGES_MAX_PAYLOAD;
        if (nPayload > nMaxPayload || nBytes != XP_PAGES_HEADER + nPayload) {
            return "realm.mod";
        }
        const bool bOptional = nChannel == XP_DEVMENU_CHANNEL || nChannel == XP_VENDOR_REFRESH_CHANNEL || nChannel == XP_BELT_REFILL_CHANNEL ||
                               nChannel == XP_STASHSEND_CHANNEL || nChannel == XP_WARLOCK_CHANNEL;
        return nChannel == XP_PAGES_CHANNEL || (bOptional && nBytes > XP_PAGES_HEADER) ? nullptr : "realm.mod";
    }
    if (nId == kStart) {
        return nBytes != 2 || pBytes[1] ? "realm.start" : bStarted ? "realm.second_start" : nullptr;
    }
    if (nId >= kFirstUnknown || (nId == kOwnStash && xp_has_shared_stash() != 1) || nId == kSaveFile) {
        return "realm.id";
    }
    if ((nId == 0x9c || nId == 0x9d) && nBytes > kMostItem) {
        return "realm.length";
    }
    if ((nId == 0x26 && !HasTwoTexts(pBytes, nBytes, kChatTexts)) || (nId == 0x5b && !HasTwoTexts(pBytes, nBytes, kRosterTexts))) {
        return "realm.text";
    }
    int nSize = 0;
    return Game::Server::GetIncomingPacketSizeFromTableAndVariableSize((char*)pBytes, nBytes, &nSize) && nSize == (int)nBytes ? nullptr : "realm.length";
}

void NoteTables(bool bSent) { s_bNoTables = !bSent; }

void Begin() {
    bool bOurs = (RealmLink::IsActive() || ClassicSp::IsActive()) && !Game::Server::CheckIfConnectionTypeIsSinglePlayer();
#if D2_WIFI_PLAY
    bOurs = bOurs && Win32Posix::Wifi::Now() == Win32Posix::Wifi::Role::None;
#endif
    {
        std::lock_guard<std::mutex> tLock(s_tLock);
        s_tEnd = {XP_REASON_NONE, 0, s_tEnd.nGame + 1};
        s_bGoodbye = false;
    }
    s_bLeft = s_bClosing = false;
    memset(s_abRefused, 0, sizeof(s_abRefused));
    gbOpen.store(false, std::memory_order_release);
    gbOurs.store(bOurs, std::memory_order_release);
    if (bOurs) {
        Client::SetConnected(0);  // the last game's may still stand
    }
}

void Open() {
    if (s_bClosing) {
        return;
    }
    if (s_bNoTables) {
        fprintf(stderr, "Realm: the game channel does not open: a table is missing\n");
        Finish(XP_REASON_INTERNAL);
        return;
    }
    const int32_t nResult = xp_open_channel(XP_CHANNEL_GAME);
    if (nResult != XP_OK) {
        fprintf(stderr, "Realm: the game channel does not open: %d\n", nResult);
        Finish(XP_REASON_INTERNAL);
        return;
    }
    s_nOpened = Channel().opened;
    for (; !s_bClosing; std::this_thread::sleep_for(kLookAgain)) {
        const xp_channel_info t = Channel();
        if (t.opened == s_nOpened && t.state == XP_STATE_OPEN) {
            gbOpen.store(true, std::memory_order_release);
            return;
        }
        if (t.opened != s_nOpened || t.state != XP_STATE_OPENING) {
            Note(ReasonOf(t), t.detail, false);
            return;
        }
    }
}

void Read(bool (*pfnQueue)(const Frame* pFrames, int nFrames)) {
    Frame aFrames[kMostAtOnce];
    bool bStarted = false;
    while (!s_bClosing) {
        Ending tEnding;
        int nFrames = 0;
        while (nFrames < kMostAtOnce && Take(&aFrames[nFrames], nFrames ? 0 : kWaitMs, &bStarted, &tEnding)) {
            nFrames++;
        }
        // What came before the end is the game's, whatever ended it.
        if (nFrames && !pfnQueue(aFrames, nFrames)) {
            fprintf(stderr, "Realm: the connection ends: net.client.too_many\n");
            Finish(XP_REASON_TOO_SLOW);
            return;
        }
        if (tEnding.szRule) {
            Fault(tEnding.szRule);
            return;
        }
        if (tEnding.nReason != XP_REASON_NONE) {
            Note(tEnding.nReason, tEnding.nDetail, false);
            Client::SetConnected(0);
            return;
        }
    }
}

uint32_t Send(const uint8_t* pBytes, uint32_t nBytes) {
    if (!nBytes) {
        return 0;
    }
    if (pBytes[0] == kLeave) {  // before it is sent: the answer to it can be read at once
        std::lock_guard<std::mutex> tLock(s_tLock);
        s_bLeft = s_bLeft || s_tEnd.nReason == XP_REASON_NONE;
    }
    const int32_t nResult = nBytes <= XP_MAX_GAME_FRAME ? xp_send(XP_CHANNEL_GAME, pBytes, nBytes) : XP_E_ARGUMENT;
    switch (nResult) {
        case XP_OK:
            return nBytes;
        case XP_E_ENDED:
        case XP_E_STATE:
            return 0;  // the reading thread tells of the end, once the last frames are out
        case XP_E_REFUSED:
        case XP_E_ARGUMENT:
            if (!s_abRefused[pBytes[0]]) {
                s_abRefused[pBytes[0]] = true;
                fprintf(stderr, "Realm: message 0x%02x of %u bytes is not sent: %d\n", pBytes[0], nBytes, nResult);
            }
            return 0;
        case XP_E_FULL:
            fprintf(stderr, "Realm: the connection ends: net.client.send_full\n");
            Finish(XP_REASON_LOST);
            return 0;
        default:
            Finish(XP_REASON_INTERNAL);
            return 0;
    }
}

void Close() {
    {
        std::lock_guard<std::mutex> tLock(s_tLock);
        s_bClosing = true;
    }
    xp_close_channel(XP_CHANNEL_GAME);
}

void Closed() {
    xp_close_channel(XP_CHANNEL_GAME);  // the connecting thread may have opened it after Close
    gbOpen.store(false, std::memory_order_release);
    gbOurs.store(false, std::memory_order_release);
    RealmLog::Flush();
}

}  // namespace D2Net::SRC::RealmGame

#endif  // D2_HOST_CHECKS
