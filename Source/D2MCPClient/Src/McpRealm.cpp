// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2MCPClient/Src/McpRealm.h"

#include "Source/D2Client/D2IniConfigStrc.h"

#if D2_BACKEND_POSIX

#include <atomic>
#include <cstring>

#include "Source/D2MCPClient/Src/McpConnect.data.h"
#include "Source/D2MCPClient/Src/McpConnect.h"
#include "Source/D2MCPClient/Src/RealmLogon.h"
#include "Source/D2Win/Src/D2WinMain.h"
#include "Source/StormMac/Win32Posix/Win32PosixUser.h"
#include "xplay/include/d2_xplay_client.h"

namespace D2MCPClient::McpRealm {
namespace {

constexpr uint32_t kReadWaitMs = 100, kPollMs = 10, kAnswerWaitMs = 15000;
constexpr uint32_t kFailed = 2;                                        // D2GSJoinResult: no connection
constexpr uint32_t kGameName = 31, kGameText = 32, kInfoText = 31;     // D2McpGameInfoStrc
constexpr uint32_t kPlayers = 16, kPlayerName = 15, kHeadWord = 0xff, kLeastLooks = 33;
constexpr uint32_t kLooksClass = 13, kClasses = 8;                     // from 1, the Warlock is the last; a 0 ends the looks before kLeastLooks
constexpr uint32_t kLadderRoom = 28672;                                // gMCPGameListBuffer, whose last 8 bytes hold the client's module handle
constexpr uint32_t kLadderHead = 8, kGroupHead = 12, kEntryHead = 12, kLadderClasses = 8;
constexpr uint32_t kLastRank = 2000, kGroupEntries = 0x100, kLadderName = 0x10;  // ReceiveLadderData's own
constexpr uint32_t kListDone = 0xfffffffe, kNoGame = 0xffffffff;

std::atomic<bool> g_bBegun{false}, g_bStop{false}, g_bReady{false}, g_bLastPoll{false}, g_bUnsent{false};
std::atomic<int32_t> g_nReason{XP_REASON_NONE};
std::atomic<uint32_t> g_nDetail{0};
std::atomic<uint32_t> g_nOpened{0};
uint8_t g_aLadder[kLadderHead + kLadderRoom];  // main thread: the ladder's parts, behind the head of its first one
uint32_t g_nLadder;

int32_t State(xp_channel_info* pInfo) {
    *pInfo = {};
    pInfo->struct_size = sizeof(*pInfo);
    return xp_get_channel(XP_CHANNEL_REALM, pInfo) == XP_OK ? pInfo->state : XP_STATE_CLOSED;
}

bool IsOurs() {
    xp_channel_info tInfo;
    State(&tInfo);
    return tInfo.opened == g_nOpened;
}

void CloseOurs() {
    if (IsOurs()) xp_close_channel(XP_CHANNEL_REALM);
}

void NoteEnd() {
    xp_channel_info tInfo;
    if (State(&tInfo) == XP_STATE_ENDED && tInfo.opened == g_nOpened) {
        g_nReason = tInfo.reason;
        g_nDetail = tInfo.detail;
    }
}

void EndBroken(uint8_t nId) {
    g_nReason = XP_REASON_PROTOCOL;
    g_nDetail = nId;
    CloseOurs();
}

// What a connection ended by, when nothing was found broken. nResult: XP_E_* of the call that failed.
void NoteFailure(int32_t nResult) {
    if (g_nReason == XP_REASON_NONE) NoteEnd();
    if (g_nReason == XP_REASON_NONE && !g_bStop) {
        g_nReason = nResult == XP_E_STATE || nResult == XP_E_ENDED ? XP_REASON_CLOSED : XP_REASON_INTERNAL;
    }
}

// The next frame of our own opening, not one of another.
int32_t Receive(uint8_t (&aFrame)[XP_MAX_REALM_FRAME], uint32_t* pnSize, uint32_t nWaitMs) {
    if (!IsOurs()) return XP_E_STATE;
    const int32_t nResult = xp_recv(XP_CHANNEL_REALM, aFrame, sizeof(aFrame), pnSize, nWaitMs);
    return nResult == XP_OK && !IsOurs() ? XP_E_STATE : nResult;
}

class Frame {
public:
    Frame(uint8_t* p, uint32_t n) : m_p(p), m_pEnd(p + n) {}

    bool Good() const { return m_bGood; }
    uint32_t Left() const { return (uint32_t)(m_pEnd - m_p); }
    uint8_t* At() const { return m_p; }

    uint32_t Number(uint32_t nBytes) {
        uint32_t n = 0;
        if (!Skip(nBytes)) return 0;
        for (uint32_t i = 0; i < nBytes; ++i) n |= (uint32_t)m_p[(int32_t)i - (int32_t)nBytes] << (8 * i);
        return n;
    }
    bool Skip(uint32_t nBytes) {
        if (!m_bGood || Left() < nBytes) return m_bGood = false;
        m_p += nBytes;
        return true;
    }
    // Its length; not good without an end or outside the limits.
    uint32_t Text(uint32_t nLeast, uint32_t nMost) {
        const void* pZero = m_bGood ? memchr(m_p, 0, Left()) : nullptr;
        const uint32_t n = pZero ? (uint32_t)((uint8_t*)pZero - m_p) : 0;
        if (!pZero || n < nLeast || n > nMost) {
            m_bGood = false;
            return 0;
        }
        m_p += n + 1;
        return n;
    }

private:
    uint8_t *m_p, *m_pEnd;
    bool m_bGood = true;
};

bool CheckHeroes(uint8_t nId, Frame& t) {
    uint32_t nEntries = 0;
    for (int i = 0; i < 4; ++i) {
        nEntries = t.Number(2);
        if (nEntries > kHeadWord) return false;
    }
    for (uint32_t i = 0; i < nEntries && t.Good(); ++i) {
        if (nId == 0x19) t.Skip(4);
        t.Text(1, kPlayerName);
        const uint8_t* pLooks = t.At();
        t.Text(kLeastLooks, XP_MAX_REALM_FRAME);
        if (t.Good() && pLooks[kLooksClass] > kClasses) return false;
    }
    return t.Good();
}

bool CheckGameInfo(uint8_t* pFrame, uint32_t* pnSize, Frame& t) {
    t.Skip(2);
    const uint32_t nToken = t.Number(4);
    t.Skip(7);
    const uint32_t nPlayers = t.Number(1);
    if (!t.Good() || nToken == kListDone || nToken == kNoGame) return t.Good();
    t.Skip(2 * kPlayers);
    uint8_t* szText = t.At();
    const uint32_t nText = t.Text(0, XP_MAX_REALM_FRAME);
    if (!t.Good() || nPlayers > kPlayers) return false;
    if (nText > kInfoText) {
        uint32_t nKept = kInfoText;
        while (nKept && (szText[nKept] & 0xc0) == 0x80) --nKept;
        const uint32_t nRest = t.Left();
        memmove(szText + nKept + 1, t.At(), nRest);
        szText[nKept] = 0;
        *pnSize = (uint32_t)(szText - pFrame) + nKept + 1 + nRest;
        t = Frame(szText + nKept + 1, nRest);
    }
    for (uint32_t i = 0; i < nPlayers; ++i) t.Text(0, kPlayerName);
    return t.Good();
}

bool CheckLadder(Frame& t) {
    t.Skip(1);
    const uint32_t nTotal = t.Number(2), nPart = t.Number(2), nOffset = t.Number(2);
    return t.Good() && (!nTotal || nTotal >= kGroupHead) && nTotal <= kLadderRoom && nPart <= t.Left() && nOffset + nPart <= nTotal;
}

// Whether ChatDlg's HandleChatListClick can show the whole list. "Not on the ladder" opens a box, so it stands alone.
bool LadderReadable(uint8_t* pList, uint32_t nSize) {
    Frame t(pList, nSize);
    while (t.Left() >= kGroupHead) {
        const bool bFirst = t.At() == pList;
        const uint32_t nRank = t.Number(4), nEntries = t.Number(4), nName = t.Number(4);
        if (nRank > kLastRank || nEntries > kGroupEntries || nName > kLadderName) return false;
        if (!nEntries) return bFirst && t.Left() < kGroupHead;
        for (uint32_t i = 0; i < nEntries; ++i) {
            const uint8_t* pEntry = t.At();
            if (!t.Skip(kEntryHead + nName) || (pEntry[8] & 0xf) >= kLadderClasses || !memchr(pEntry + kEntryHead, 0, nName)) return false;
        }
    }
    return true;
}

// The engine gets a ladder in one piece, after its last part. False: the parts do not follow each other or the list is broken.
bool TakeLadder(uint8_t* pFrame, uint32_t nSize) {
    Frame t(pFrame + 2, nSize - 2);
    const uint32_t nTotal = t.Number(2), nPart = t.Number(2), nOffset = t.Number(2);
    if (!nTotal) {
        g_nLadder = 0;
        McpConnect::HandleIncomingPacket((char*)pFrame, nSize);
        return true;
    }
    if (!nOffset) {
        memcpy(g_aLadder, pFrame, kLadderHead);
        g_nLadder = 0;
    }
    if (nOffset != g_nLadder || memcmp(g_aLadder, pFrame, 4)) return false;
    memcpy(g_aLadder + kLadderHead + nOffset, t.At(), nPart);
    g_nLadder += nPart;
    if (g_nLadder < nTotal) return true;
    g_nLadder = 0;
    if (!LadderReadable(g_aLadder + kLadderHead, nTotal)) return false;
    memcpy(g_aLadder + 4, g_aLadder + 2, 2);
    McpConnect::HandleIncomingPacket((char*)g_aLadder, kLadderHead + nTotal);
    return true;
}

// A lost connection answers what the lobby still waits for, so its windows close with the engine's own message.
void FailWhatWaits() {
    McpConnect::SetD2GSJoinResult(kFailed);
    McpConnect::D2GSRequestId = nMcpPacketSequence;
}

// The pause between two logons, main thread.
D2BNetClientCallbacksStrc* g_pPauseBnet;
pfnLogonCancelled g_pfnPauseCancelled;
DWORD g_nPauseStart, g_nPauseMs;
bool g_bPauseOver;

bool StillWanted() {
    return g_pPauseBnet->pfnIsSocketConnected() && !(g_pfnPauseCancelled && g_pfnPauseCancelled()) && !Win32Posix_QuitPending();
}

int __stdcall PausePump(int) {
    g_bPauseOver = GetTickCount() - g_nPauseStart >= g_nPauseMs;
    if (g_bPauseOver || !StillWanted()) D2Win::Src::D2WinMain::ClearMessageLoopFlag();
    return 1;
}

// Without a window the caller is a frame of the menu's own loop, where no other loop may run. A loop left before its time: the program ends.
bool Pause(uint32_t nMs) {
    if (!StillWanted()) return false;
    if (g_pfnPauseCancelled) {
        g_nPauseStart = GetTickCount();
        g_nPauseMs = nMs;
        g_bPauseOver = false;
        D2Win::Src::D2WinMain::MessagePump(PausePump);
        if (!g_bPauseOver) return false;
    } else {
        Sleep(nMs);
    }
    return StillWanted();
}

}  // namespace

uint32_t* LogonRealm(D2BNetClientCallbacksStrc* pBnet, char* szRealm, pfnLogonCancelled pfnCancelled) {
    auto Ask = [&] { return (uint32_t*)pBnet->pfnSendLogonRealmEx(szRealm, (char*)"password"); };
    if (!D2Net::SRC::RealmLink::IsActive()) return Ask();
    g_pPauseBnet = pBnet;
    g_pfnPauseCancelled = pfnCancelled;
    return RetryLogon(Ask, Pause, [] { return (uint32_t)GetTickCount(); });
}

int32_t EndReason(uint32_t* pnDetail) {
    if (pnDetail) *pnDetail = g_nDetail;
    return g_nReason;
}

void Forget() {
    g_nReason = XP_REASON_NONE;
    g_nDetail = 0;
}

Verdict CheckFrame(uint8_t* pFrame, uint32_t* pnSize) {
    if (!*pnSize || *pnSize > XP_MAX_REALM_FRAME) return Verdict::Broken;
    Frame t(pFrame + 1, *pnSize - 1);
    switch (pFrame[0]) {
    case 0x01: case 0x02: case 0x07: case 0x0b: case 0x0c: case 0x0d: case 0x0f: case 0x14: case 0x18:
        t.Skip(4);
        break;
    case 0x03:
        t.Skip(10);
        break;
    case 0x04:
        t.Skip(18);
        break;
    case 0x05: {
        t.Skip(7);
        const uint32_t nToken = t.Number(4);
        if (nToken != kListDone && nToken != kNoGame) t.Text(0, kGameName), t.Text(0, kGameText);
        break;
    }
    case 0x06:
        return CheckGameInfo(pFrame, pnSize, t) ? Verdict::Use : Verdict::Broken;
    case 0x0a:
        t.Skip(6);
        break;
    case 0x0e:  // its name overflows g_szMCPGameName
        return Verdict::Broken;
    case 0x10:
        t.Skip(16);
        break;
    case 0x11:
        return CheckLadder(t) ? Verdict::Use : Verdict::Broken;
    case 0x12:
        t.Skip(1);
        t.Text(0, XP_MAX_REALM_FRAME);
        break;
    case 0x17: case 0x19:
        return CheckHeroes(pFrame[0], t) ? Verdict::Use : Verdict::Broken;
    default:  // 0x08 and 0x09: nothing asks for them; the rest has no handler
        return Verdict::Drop;
    }
    return t.Good() ? Verdict::Use : Verdict::Broken;
}

void Begin() {
    Forget();
    g_bLastPoll = false;
    g_bReady = false;
    g_bUnsent = false;
    g_nLadder = 0;
    g_nOpened = 0;
    g_bStop = false;
    g_bBegun = true;
}

void Close() {
    if (!g_bBegun && !D2Net::SRC::RealmLink::IsActive()) return;
    if (g_bReady && g_nReason == XP_REASON_NONE) NoteEnd();
    g_bStop = true;
    CloseOurs();  // what Connect is just opening it closes itself
}

void Closed() {
    g_bBegun = false;
    g_bReady = false;
    g_bLastPoll = false;
}

uint32_t Connect(uint32_t* pState) {
    auto Fail = [](int32_t nResult) {
        NoteFailure(nResult);
        CloseOurs();
        McpConnect::SetD2GSJoinResult(kFailed);
        return 0u;
    };
    McpConnect::SetD2GSJoinResult(0);
    const int32_t nOpen = xp_open_channel(XP_CHANNEL_REALM);
    if (nOpen != XP_OK) return Fail(XP_E_INTERNAL);
    xp_channel_info tInfo;
    State(&tInfo);
    g_nOpened = tInfo.opened;
    while (!g_bStop && IsOurs() && State(&tInfo) == XP_STATE_OPENING) Sleep(kPollMs);
    if (g_bStop || !IsOurs() || State(&tInfo) != XP_STATE_OPEN) return Fail(XP_E_STATE);
    if (McpConnect::SendStartUp((int*)pState) < 0) return Fail(XP_E_INTERNAL);

    const DWORD nStart = GetTickCount();
    while (!g_bStop && GetTickCount() - nStart < kAnswerWaitMs) {
        uint8_t aFrame[XP_MAX_REALM_FRAME];
        uint32_t nSize = 0;
        const int32_t nResult = Receive(aFrame, &nSize, kReadWaitMs);
        if (nResult == XP_E_EMPTY || nResult == XP_E_BUSY) continue;
        if (nResult == XP_E_SPACE) EndBroken(0);
        if (nResult != XP_OK) return Fail(nResult);
        const Verdict eVerdict = CheckFrame(aFrame, &nSize);
        if (eVerdict == Verdict::Broken) {
            EndBroken(aFrame[0]);
            return Fail(nResult);
        }
        if (eVerdict == Verdict::Use && aFrame[0] == 0x01) {
            McpConnect::SocketCallbackDispatch(aFrame, (int)nSize, nullptr);
            g_bReady = true;
            return (uint32_t)!McpConnect::GetD2GSJoinResult();
        }
    }
    if (!g_bStop) g_nReason = XP_REASON_NO_ANSWER;
    return Fail(XP_E_EMPTY);
}

bool IsConnected() {
    xp_channel_info tInfo;
    return (State(&tInfo) == XP_STATE_OPEN && tInfo.opened == g_nOpened) || g_bLastPoll;
}

bool ReadOne() {
    g_bLastPoll = false;
    if (g_bUnsent.exchange(false)) {
        FailWhatWaits();
        return g_bLastPoll = true;
    }
    if (!g_bReady) return false;
    uint8_t aFrame[XP_MAX_REALM_FRAME];
    uint32_t nSize = 0;
    const int32_t nResult = Receive(aFrame, &nSize, 0);
    if (nResult == XP_E_EMPTY || nResult == XP_E_BUSY) return true;
    if (nResult == XP_OK) {
        switch (CheckFrame(aFrame, &nSize)) {
        case Verdict::Use:
            if (aFrame[0] != 0x11) {
                McpConnect::HandleIncomingPacket((char*)aFrame, nSize);
            } else if (!TakeLadder(aFrame, nSize)) {
                EndBroken(aFrame[0]);
                break;
            }
            return true;
        case Verdict::Drop:
            return true;
        case Verdict::Broken:
            EndBroken(aFrame[0]);
            break;
        }
    } else if (nResult == XP_E_SPACE) {
        EndBroken(0);
    } else {
        NoteFailure(nResult);
    }
    g_bReady = false;
    FailWhatWaits();
    g_bLastPoll = true;
    return true;
}

int32_t Send(const char* pFrame, uint32_t nSize) {
    const int32_t nResult = IsOurs() ? xp_send(XP_CHANNEL_REALM, (const uint8_t*)pFrame, nSize) : XP_E_STATE;
    if (g_bReady && (nResult == XP_E_STATE || nResult == XP_E_ENDED)) NoteFailure(nResult);
    // Create and join: their windows wait for an answer.
    if (nResult != XP_OK && pFrame && nSize > 0 && (pFrame[0] == 0x03 || pFrame[0] == 0x04)) g_bUnsent = true;
    return nResult == XP_OK ? (int32_t)nSize : nResult;
}

}  // namespace D2MCPClient::McpRealm

#else

namespace D2MCPClient::McpRealm {

uint32_t* LogonRealm(D2BNetClientCallbacksStrc* pBnet, char* szRealm, pfnLogonCancelled) {
    return (uint32_t*)pBnet->pfnSendLogonRealmEx(szRealm, (char*)"password");
}

}  // namespace D2MCPClient::McpRealm

#endif  // D2_BACKEND_POSIX
