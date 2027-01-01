// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/Bnclient/BnRealm.h"

#if D2_BACKEND_POSIX

#include <algorithm>
#include <atomic>
#include <cstring>
#include <initializer_list>
#include <mutex>

#include "Source/Bnclient/BnDownload.h"
#include "Source/Bnclient/BnMessQueue.h"
#include "Source/Bnclient/BnSend.h"
#include "Source/Bnclient/BnSend.data.h"
#include "Source/Bnclient/net_sid.h"
#include "Source/Fog/Fog.h"
#include "xplay/include/d2_xplay_client.h"

namespace Bnclient::BnRealm {
namespace {

constexpr uint32_t kHead = 4, kReadWaitMs = 100;
constexpr uint32_t kEventRoom = 0x120, kEventHead = 24;                 // BnMessQueue's buffer; the numbers of 0x0F
constexpr uint32_t kUserName = 49, kChannelName = 31, kListedChannel = 255;  // D2ChannelUserStrc, D2IniConfigStrc
constexpr uint32_t kNewsText = 0x3ff, kNewsEntries = 0xff, kNewsCount = 127;  // D2BnNewsEntryStrc, whose table halts when full; the handler's count is a signed char
constexpr uint32_t kEventText = 255, kWhisperSent = 4;                 // the buffer of Ignorelist::CheckAccountNameIgnored
constexpr uint32_t kRealmName = 23;                                    // D2IniConfigStrc; without a name the engine leaves the realm
constexpr uint32_t kRealms = 0x1ff, kProfileTexts = 64;
constexpr uint32_t kRealmHead = 0x48, kRealmRoom = 0x148;               // D2MCPClient's gMCPConnectionState

HANDLE g_hReader;
std::atomic<bool> g_bRunning{false}, g_bStop{false};
std::atomic<int32_t> g_nReason{XP_REASON_NONE};
std::atomic<uint32_t> g_nDetail{0};
std::atomic<uint32_t> g_nOpened{0};
std::recursive_mutex g_tHold;

class Body {
public:
    Body(uint8_t* p, uint32_t n) : m_p(p), m_pEnd(p + n) {}

    bool Good() const { return m_bGood; }
    uint32_t Left() const { return (uint32_t)(m_pEnd - m_p); }
    uint8_t* At() const { return m_p; }

    uint32_t Number(uint32_t nBytes) {
        uint32_t n = 0;
        if (!Take(nBytes)) return 0;
        for (uint32_t i = 0; i < nBytes; ++i) n |= (uint32_t)m_p[(int32_t)i - (int32_t)nBytes] << (8 * i);
        return n;
    }
    bool Skip(uint32_t nBytes) { return Take(nBytes); }
    // Its length; not good without an end.
    uint32_t Text() {
        const void* pZero = m_bGood ? memchr(m_p, 0, Left()) : nullptr;
        if (!pZero) {
            m_bGood = false;
            return 0;
        }
        const uint32_t n = (uint32_t)((uint8_t*)pZero - m_p);
        m_p += n + 1;
        return n;
    }

private:
    bool Take(uint32_t nBytes) {
        if (!m_bGood || Left() < nBytes) return m_bGood = false;
        m_p += nBytes;
        return true;
    }

    uint8_t *m_p, *m_pEnd;
    bool m_bGood = true;
};

// The longest part of a text that fits and does not end inside a UTF-8 character.
uint32_t Fitting(const uint8_t* sz, uint32_t nLength, uint32_t nMost) {
    if (nLength <= nMost) return nLength;
    while (nMost && (sz[nMost] & 0xc0) == 0x80) --nMost;
    return nMost;
}

// Whether ComCallback's sCreateChannelUser can read what a user shows of its hero.
bool StatsReadable(const uint8_t* sz, uint32_t nLength) {
    static constexpr char kProducts[][5] = {"VD2D", "PX2D", "TS2D"};
    bool bHero = false;
    for (const char* szProduct : kProducts) bHero |= nLength >= 4 && !memcmp(sz, szProduct, 4);
    if (!bHero || nLength == 4) return true;
    const uint8_t *p = sz + 4, *pEnd = sz + nLength;
    for (const uint32_t nMost : {31u, 15u}) {
        const uint8_t* pComma = (const uint8_t*)memchr(p, ',', pEnd - p);
        if (!pComma || pComma - p > nMost) return false;
        p = pComma + 1;
    }
    constexpr ptrdiff_t kLooks = 33, kClass = 13;
    return pEnd - p >= kLooks && p[kClass] >= 1 && p[kClass] <= 7;
}

Verdict CheckEvent(uint8_t* pBody, uint32_t* pnBody) {
    Body t(pBody, *pnBody);
    const uint32_t nEvent = t.Number(4);
    t.Skip(kEventHead - 4);
    const uint32_t nName = t.Text();
    uint8_t* szText = t.At();
    uint32_t nText = t.Text();
    if (!t.Good()) return Verdict::Broken;
    if (nName > kUserName || (nEvent == kWhisperSent && !nName)) return Verdict::Drop;  // without a name ComCallback reads a null pointer
    if ((nEvent == 1 || nEvent == 2 || nEvent == 9) && !StatsReadable(szText, nText)) nText = 4;
    nText = Fitting(szText, nText, nEvent == 7 ? kChannelName : (std::min)(kEventText, kEventRoom - kEventHead - (nName + 1) - 1));
    szText[nText] = 0;
    *pnBody = kEventHead + nName + 1 + nText + 1;
    return Verdict::Use;
}

Verdict CheckNews(uint8_t* pBody, uint32_t* pnBody) {
    Body t(pBody, *pnBody);
    const uint32_t nCount = t.Number(1);
    t.Skip(12);
    uint8_t* pOut = t.At();
    for (uint32_t i = 0; i < nCount; ++i) {
        const uint8_t* pEntry = t.At();
        t.Skip(4);
        const uint8_t* szText = t.At();
        const uint32_t nText = t.Text();
        if (!t.Good()) return Verdict::Broken;
        const uint32_t nKept = Fitting(szText, nText, kNewsText);
        memmove(pOut, pEntry, 4 + nKept);
        pOut[4 + nKept] = 0;
        pOut += 4 + nKept + 1;
    }
    if (!t.Good()) return Verdict::Broken;
    *pnBody = (uint32_t)(pOut - pBody);
    return nCount <= kNewsCount && g_nNewsMaxCacheSize.nCount + nCount <= kNewsEntries ? Verdict::Use : Verdict::Drop;
}

// Not the open Battle.net's game list, advertisements and files: a realm has none of them.
bool IsAsked(uint8_t nId) {
    return nId != 0x09 && nId != 0x15 && nId != 0x16 && nId != 0x21 && nId != 0x33 && nId != 0x41;
}

// What the main thread walks after its wait is replaced only while it waits.
bool IsAwaited(uint8_t nId) {
    return !_net_sid::GetRequiredAnswer(nId);
}

Verdict CheckBody(uint8_t nId, uint8_t* pBody, uint32_t* pnBody) {
    Body t(pBody, *pnBody);
    switch (nId) {
    case 0x0a:  // in the chat: name, stats, account
        if (t.Text() > kUserName) return Verdict::Broken;
        t.Text(), t.Text();
        break;
    case 0x0b:  // channels, ended by an empty one
        for (uint32_t n; (n = t.Text()) != 0;) {
            if (n > kListedChannel) return Verdict::Broken;
        }
        break;
    case 0x0f:
        return CheckEvent(pBody, pnBody);
    case 0x1c:
        t.Skip(4);
        break;
    case 0x26: {
        const uint64_t nAccounts = t.Number(4), nKeys = t.Number(4);
        t.Skip(4);
        if (nAccounts * nKeys > kProfileTexts) return Verdict::Broken;
        for (uint64_t i = nAccounts * nKeys; i && t.Good(); --i) t.Text();
        break;
    }
    case 0x3e:  // 8 bytes: refused
        if (*pnBody == 8) break;
        t.Skip(kRealmHead);
        t.Text();
        if (*pnBody > kRealmRoom) return Verdict::Broken;
        break;
    case 0x40: {
        t.Skip(4);
        const uint32_t nCount = t.Number(4);
        if (nCount > kRealms) return Verdict::Broken;
        for (uint32_t i = 0; i < nCount && t.Good(); ++i) {
            t.Skip(4);
            const uint8_t* szName = t.At();
            const uint32_t nName = t.Text();
            if (!nName || nName > kRealmName || std::any_of(szName, szName + nName, [](uint8_t c) { return c < 0x20 || c == 0x7f; })) {
                return Verdict::Broken;
            }
            t.Text();
        }
        break;
    }
    case 0x46:
        return CheckNews(pBody, pnBody);
    default:  // of the sign-in and of downloads, or without a handler
        return Verdict::Drop;
    }
    return t.Good() ? Verdict::Use : Verdict::Broken;
}

// False: the frame is broken.
bool Take(uint8_t* pFrame, uint32_t nSize) {
    const uint8_t nId = pFrame[1];
    Hold tHold;
    const Verdict eVerdict = CheckFrame(pFrame, &nSize);
    if (eVerdict == Verdict::Use && !((nId == 0x0b || nId == 0x26 || nId == 0x3e || nId == 0x40) && !IsAwaited(nId))) {
        _net_sid::IncomingPacketHandler(nId, (char*)pFrame + kHead, nSize - kHead);
    }
    return eVerdict != Verdict::Broken;
}

xp_channel_info Channel() {
    xp_channel_info tInfo{};
    tInfo.struct_size = sizeof(tInfo);
    if (xp_get_channel(XP_CHANNEL_BNET, &tInfo) != XP_OK) tInfo = {};
    return tInfo;
}

bool IsOurs() { return Channel().opened == g_nOpened; }

void CloseOurs() {
    if (IsOurs()) xp_close_channel(XP_CHANNEL_BNET);
}

void EndBroken(uint32_t nDetail) {
    g_nReason = XP_REASON_PROTOCOL;
    g_nDetail = nDetail;
    CloseOurs();
}

void NoteEnd() {
    const xp_channel_info tInfo = Channel();
    if (tInfo.opened == g_nOpened && tInfo.state == XP_STATE_ENDED) {
        g_nReason = tInfo.reason;
        g_nDetail = tInfo.detail;
    }
}

DWORD __stdcall Read(LPVOID) {
    static uint8_t aFrame[XP_MAX_BNET_FRAME];
    while (!g_bStop) {
        uint32_t nSize = 0;
        int32_t nResult = IsOurs() ? xp_recv(XP_CHANNEL_BNET, aFrame, sizeof(aFrame), &nSize, kReadWaitMs) : XP_E_STATE;
        if (nResult == XP_OK && !IsOurs()) nResult = XP_E_STATE;  // opened anew while this one waited
        if (nResult == XP_OK) {
            if (Take(aFrame, nSize)) continue;
            EndBroken(aFrame[1]);
            break;
        }
        if (nResult == XP_E_BUSY) {
            Sleep(10);
        } else if (nResult == XP_E_SPACE) {
            EndBroken(0);
            break;
        } else if (nResult != XP_E_EMPTY) {
            NoteEnd();
            if (g_nReason == XP_REASON_NONE && !g_bStop) {
                g_nReason = nResult == XP_E_STATE || nResult == XP_E_ENDED ? XP_REASON_CLOSED : XP_REASON_INTERNAL;
            }
            break;
        }
    }
    g_bRunning = false;
    _net_sid::SetReadyFlag();
    return 0;
}

void Join() {
    g_bStop = true;
    if (!g_hReader) return;
    WaitForSingleObject(g_hReader, INFINITE);
    CloseHandle(g_hReader);
    g_hReader = nullptr;
}

}  // namespace

Hold::Hold() { g_tHold.lock(); }
Hold::~Hold() { g_tHold.unlock(); }

bool IsRunning() { return g_bRunning; }

int32_t EndReason(uint32_t* pnDetail) {
    if (pnDetail) *pnDetail = g_nDetail;
    return g_nReason;
}

Verdict CheckFrame(uint8_t* pFrame, uint32_t* pnSize) {
    if (*pnSize < kHead || *pnSize > XP_MAX_BNET_FRAME || pFrame[0] != 0xff || (pFrame[2] | pFrame[3] << 8) != (int)*pnSize) {
        return Verdict::Broken;
    }
    uint32_t nBody = *pnSize - kHead;
    const Verdict eVerdict = CheckBody(pFrame[1], pFrame + kHead, &nBody);
    *pnSize = nBody + kHead;
    pFrame[2] = (uint8_t)*pnSize;
    pFrame[3] = (uint8_t)(*pnSize >> 8);
    return eVerdict;
}

bool SignedIn() {
    xp_channel_info tInfo{};
    tInfo.struct_size = sizeof(tInfo);
    if (!D2Net::SRC::RealmLink::IsActive() || xp_get_channel(XP_CHANNEL_BNET, &tInfo) != XP_OK || tInfo.state != XP_STATE_OPEN) {
        return false;
    }
    if (!IsQueueReady()) {
        Fog::Src::LogManager::LogFileWriteStringToFile("Realm: the lobby's queue is not set up");
        return false;
    }
    if (g_bRunning && !g_bStop && g_nOpened == tInfo.opened) return true;
    Join();
    BnSend::BeginRealmSession();
    BnDownload::ResetState(0x66);
    g_nOpened = tInfo.opened;
    g_nReason = XP_REASON_NONE;
    g_nDetail = 0;
    g_bStop = false;
    g_bRunning = true;
    DWORD nThread;
    g_hReader = CreateThread(nullptr, 0, (LPTHREAD_START_ROUTINE)Read, nullptr, 0, &nThread);
    if (!g_hReader) {
        g_bRunning = false;
        g_nReason = XP_REASON_INTERNAL;
    }
    return g_hReader != nullptr;
}

void GiveUp() {
    if (g_bRunning) NoteEnd();
    if (g_nReason == XP_REASON_NONE) g_nReason = XP_REASON_NO_ANSWER;
    Stop();
}

void Stop() {
    if (!g_hReader && !D2Net::SRC::RealmLink::IsActive()) return;
    if (g_bRunning) NoteEnd();
    g_bStop = true;
    CloseOurs();  // one that the engine never took over is the menus' to close
    Join();
}

int32_t Send(uint8_t nId, const char* pBody, uint32_t nBody) {
    uint8_t aFrame[XP_MAX_BNET_FRAME];
    if (!pBody) nBody = 0;
    int32_t nResult = IsAsked(nId) ? XP_E_ARGUMENT : XP_E_REFUSED;
    if (nResult == XP_E_ARGUMENT && nBody <= sizeof(aFrame) - kHead) {
        const uint32_t nSize = nBody + kHead;
        aFrame[0] = 0xff;
        aFrame[1] = nId;
        aFrame[2] = (uint8_t)nSize;
        aFrame[3] = (uint8_t)(nSize >> 8);
        if (nBody) memcpy(aFrame + kHead, pBody, nBody);
        nResult = IsOurs() ? xp_send(XP_CHANNEL_BNET, aFrame, nSize) : XP_E_STATE;
        if (nResult == XP_OK) return (int32_t)nSize;
    }
    // The reader still hands out what came before an end, and says so itself.
    if (!g_bRunning) _net_sid::SetReadyFlag();
    _net_sid::SetAnswered(nId);
    return nResult;
}

}  // namespace Bnclient::BnRealm

#endif  // D2_BACKEND_POSIX
