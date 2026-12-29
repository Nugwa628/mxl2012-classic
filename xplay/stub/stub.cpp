// The scripted library: d2_xplay_client.h without a network. What it can be told to do is in d2_xplay_stub.h.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// One lock for everything, never held while a call waits. One thread, from xp_open to xp_close, plays the network: it opens
// and ends channels, takes what was sent and steps the world.
#include "xplay/stub/d2_xplay_stub.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "xplay/stub/realm.h"
#include "xplay/stub/script.h"
#include "xplay/stub/world.h"

namespace xpstub {
namespace {

using Bytes = std::vector<uint8_t>;
using Lock = std::unique_lock<std::mutex>;

constexpr uint32_t kMaxFrame[XP_CHANNEL_COUNT] = {XP_MAX_BNET_FRAME, XP_MAX_REALM_FRAME, XP_MAX_GAME_FRAME};
constexpr uint32_t kPatienceMs[XP_CHANNEL_COUNT] = {30000, 15000, 30000};
constexpr const char* kNames[XP_CHANNEL_COUNT] = {"bnet", "realm", "game"};
constexpr size_t kSendRoom = 256 * 1024, kReceiveRoom = 4 * 1024 * 1024, kLogLines = 256;
constexpr uint32_t kRowSizes[] = {XP_ROW_STATS, XP_ROW_SKILLS, XP_ROW_MONSTERS, XP_ROW_LOOKS, XP_ROW_OBJECTS,
                                 XP_ROW_STATES, XP_ROW_CLASSES, XP_ROW_ITEMS, XP_ROW_RUNES, XP_ROW_COUNTS};
constexpr uint32_t kAllTables = (2u << XP_TABLE_COUNTS) - 2;
constexpr uint32_t kLongestWaitMs = 1000, kStepMs = 20, kRefusedPagesMs = 500;

// Lengths of the client's game messages: 0 may not be sent, 255 has its own length.
constexpr uint8_t kGameSizes[] = {
    0, 5, 9, 5, 9, 5, 9, 9, 5, 9, 9, 1, 5, 9, 9, 5,  // 00
    9, 9, 1, 9, 255, 255, 13, 5, 17, 5, 9, 9, 3, 9, 9, 17,  // 10
    13, 9, 5, 9, 5, 9, 13, 9, 9, 9, 9, 0, 0, 1, 3, 9,  // 20
    9, 9, 17, 17, 5, 17, 9, 5, 13, 5, 3, 3, 9, 5, 5, 3,  // 30
    1, 1, 1, 1, 17, 9, 13, 13, 1, 9, 0, 9, 5, 3, 0, 7,  // 40
    9, 9, 5, 1, 1, 0, 0, 0, 3, 17, 0, 0, 0, 7, 6, 5,  // 50
    1, 3, 5, 5, 0, 0, 255, 0, 37, 1, 1, 1, 0, 13, 1, 0, 0,  // 60
};

struct Login {
    uint32_t nPrincipal = XP_PRINCIPAL_NONE;
    uint32_t nMethod = 0;
    std::string sAccount;
};

struct Channel {
    int32_t nState = XP_STATE_CLOSED;
    End tEnd;
    uint32_t nOpened = 0;
    End tOutcome;  // of the opening
    uint64_t nOpenAt = 0, nLimitAt = 0;
    std::optional<uint64_t> nDropAt;
    std::deque<Bytes> aReceived, aSent;
    size_t nReceived = 0, nSent = 0;
    bool bReader = false;
};

struct Client {
    std::mutex tLife;  // held by xp_open and xp_close for all they do
    std::mutex tLock;  // everything below
    std::condition_variable tWork, tNews;
    std::thread tThread;
    bool bOpen = false, bStop = false;
    std::filesystem::path tLoginFile;
    std::optional<Script> tGiven;
    Script tScript;
    Channel aChannels[XP_CHANNEL_COUNT];
    std::optional<Login> tLogin, tPending;
    Realm tRealm;
    std::optional<World> tWorld;
    uint64_t nGameOpen = 0;
    uint32_t nTables = 0;  // bit n: kind n came
    Bytes tLastTable;
    std::deque<std::string> aLog;
};

// Never destroyed: a program may end without xp_close while the thread runs.
Client& C = *new Client;

uint64_t Now() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void Log(std::string s) {
    if (C.aLog.size() >= kLogLines) C.aLog.pop_front();
    C.aLog.push_back("stub: " + std::move(s));
}

bool IsChannel(int32_t n) {
    return n >= 0 && n < XP_CHANNEL_COUNT;
}

void Empty(Channel& t) {
    t.aReceived.clear();
    t.aSent.clear();
    t.nReceived = t.nSent = 0;
}

// False as soon as xp_close has begun: what starts while it waits for the thread would outlive the client.
bool IsOpen() {
    return C.bOpen && !C.bStop;
}

void EndChannel(int32_t n, End tEnd) {
    Channel& t = C.aChannels[n];
    if (t.nState != XP_STATE_OPENING && t.nState != XP_STATE_OPEN) return;
    t.nState = XP_STATE_ENDED;
    t.tEnd = tEnd;
    t.aSent.clear();
    t.nSent = 0;
    Log(std::string(kNames[n]) + " ended, reason " + std::to_string(tEnd.nReason));
    C.tNews.notify_all();
    // The world stays: it may be the one that calls.
    if (n == XP_CHANNEL_BNET) {
        C.tLogin.reset();
        C.tPending.reset();
        EndChannel(XP_CHANNEL_REALM, tEnd);
    }
}

void CloseChannel(int32_t n) {
    Channel& t = C.aChannels[n];
    if (t.nState != XP_STATE_CLOSED) Log(std::string(kNames[n]) + " closed");
    t.nState = XP_STATE_CLOSED;
    t.tEnd = {};
    Empty(t);
    C.tNews.notify_all();
    if (n == XP_CHANNEL_GAME) C.tWorld.reset();
    if (n == XP_CHANNEL_BNET) {
        C.tLogin.reset();
        C.tPending.reset();
        CloseChannel(XP_CHANNEL_REALM);
    }
}

void OpenChannel(int32_t n, End tOutcome) {
    Channel& t = C.aChannels[n];
    if (tOutcome.nReason == XP_REASON_NONE) tOutcome = C.tScript.atEnd[n];
    Empty(t);
    t.nState = XP_STATE_OPENING;
    t.tEnd = {};
    t.tOutcome = tOutcome;
    ++t.nOpened;
    t.nOpenAt = Now() + C.tScript.nDelayMs;
    t.nLimitAt = Now() + C.tScript.nLimitMs.value_or(kPatienceMs[n]);
    t.nDropAt.reset();
    C.tWork.notify_all();
}

void Receive(int32_t n, const uint8_t* pBytes, uint32_t nBytes) {
    Channel& t = C.aChannels[n];
    if (t.nState != XP_STATE_OPEN) return;
    if (!nBytes || nBytes > kMaxFrame[n]) throw std::length_error("a frame of the script");
    if (t.nReceived + nBytes > kReceiveRoom) return EndChannel(n, {XP_REASON_TOO_SLOW, 0});
    t.aReceived.emplace_back(pBytes, pBytes + nBytes);
    t.nReceived += nBytes;
    C.tNews.notify_all();
}

// ---- the saved login: principal, method and account, one line each ----

std::optional<Login> SavedLogin() {
    if (C.tScript.nSaved) {
        if (*C.tScript.nSaved == XP_PRINCIPAL_NONE) return std::nullopt;
        bool bOwner = *C.tScript.nSaved == XP_PRINCIPAL_OWNER;
        return Login{*C.tScript.nSaved, bOwner ? XP_SIGN_IN_LINK_CODE : XP_SIGN_IN_INVITE, bOwner ? "Owner" : "Guest"};
    }
    std::ifstream tFile(C.tLoginFile);
    Login t;
    if (!(tFile >> t.nPrincipal >> t.nMethod >> t.sAccount) || t.sAccount.size() > 31) return std::nullopt;
    return t;
}

bool SaveLogin(const Login& t) {
    if (!C.tScript.bStorage) return false;
    std::ofstream tFile(C.tLoginFile, std::ios::trunc);
    tFile << t.nPrincipal << '\n' << t.nMethod << '\n' << t.sAccount << '\n';
    return (bool)tFile.flush();
}

// ---- the thread ----

void Opened(int32_t n) {
    Channel& t = C.aChannels[n];
    if (n == XP_CHANNEL_BNET) {
        if (C.tPending->nMethod == XP_SIGN_IN_INVITE || C.tPending->nMethod == XP_SIGN_IN_LINK_CODE) {
            if (!C.tScript.nSaved && !SaveLogin(*C.tPending)) return EndChannel(n, {XP_REASON_STORAGE, 0});
        }
        C.tLogin.swap(C.tPending);
        C.tRealm.SignIn(C.tLogin->sAccount);
    }
    if (n == XP_CHANNEL_REALM) C.tRealm.Begin();
    t.nState = XP_STATE_OPEN;
    if (C.tScript.anDrop[n]) t.nDropAt = Now() + *C.tScript.anDrop[n];
    Log(std::string(kNames[n]) + " open");
    C.tNews.notify_all();
    if (n == XP_CHANNEL_GAME) {
        C.nGameOpen = Now();
        C.tWorld->Begin((uint32_t)(C.nGameOpen));
    }
}

void Take(int32_t n) {
    Channel& t = C.aChannels[n];
    while (t.nState == XP_STATE_OPEN && !t.aSent.empty()) {
        Bytes a = std::move(t.aSent.front());
        t.aSent.pop_front();
        t.nSent -= a.size();
        auto Emit = [n](const uint8_t* p, uint32_t nBytes) { Receive(n, p, nBytes); };
        if (n == XP_CHANNEL_BNET) C.tRealm.OnBnet(a.data(), (uint32_t)a.size(), Emit);
        if (n == XP_CHANNEL_REALM) C.tRealm.OnRealm(a.data(), (uint32_t)a.size(), C.tScript, Emit);
        if (n == XP_CHANNEL_GAME) C.tWorld->OnClient(a.data(), (uint32_t)a.size(), (uint32_t)Now());
    }
}

// True if there is something to do soon.
bool Step() {
    bool bBusy = false;
    for (int32_t n = 0; n < XP_CHANNEL_COUNT; ++n) {
        Channel& t = C.aChannels[n];
        if (t.nState == XP_STATE_OPENING) {
            if (C.tScript.abHang[n] || t.nOpenAt >= t.nLimitAt) {
                if (Now() >= t.nLimitAt) EndChannel(n, {XP_REASON_NO_ANSWER, 0});
            } else if (Now() >= t.nOpenAt) {
                // The code did its work, so the login is there for the next time.
                if (t.tOutcome.nReason == XP_REASON_LINKED && n == XP_CHANNEL_BNET && C.tPending &&
                    C.tPending->nMethod == XP_SIGN_IN_LINK_CODE && !C.tScript.nSaved && !SaveLogin(*C.tPending))
                    EndChannel(n, {XP_REASON_STORAGE, 0});
                else if (t.tOutcome.nReason != XP_REASON_NONE) EndChannel(n, t.tOutcome);
                else Opened(n);
            }
        }
        if (t.nState == XP_STATE_OPEN && t.nDropAt && Now() >= *t.nDropAt) EndChannel(n, C.tScript.atDrop[n]);
        if (!C.tScript.bStall) Take(n);
        if (n == XP_CHANNEL_GAME && t.nState == XP_STATE_OPEN && !C.tWorld->Step((uint32_t)Now())) EndChannel(n, {XP_REASON_GAME_OVER, 0});
        bBusy |= t.nState == XP_STATE_OPENING || t.nState == XP_STATE_OPEN;
    }
    return bBusy;
}

void EndAll(int32_t nReason) {
    for (int32_t n = 0; n < XP_CHANNEL_COUNT; ++n) EndChannel(n, {nReason, 0});
}

void Run() {
    Lock tLock(C.tLock);
    while (!C.bStop) {
        bool bBusy = false;
        try {
            bBusy = Step();
        } catch (...) {
            EndAll(XP_REASON_INTERNAL);
        }
        if (bBusy) C.tWork.wait_for(tLock, std::chrono::milliseconds(kStepMs));
        else C.tWork.wait(tLock);
    }
}

// ---- the border ----

// Nothing thrown gets out. f runs under the lock.
template <class F>
int32_t Call(F f) noexcept {
    try {
        Lock tLock(C.tLock);
        try {
            if (C.tScript.bFault) {
                C.tScript.bFault = false;
                throw 0;
            }
            return f(tLock);
        } catch (...) {
            if (!tLock.owns_lock()) tLock.lock();
            EndAll(XP_REASON_INTERNAL);
            return XP_E_INTERNAL;
        }
    } catch (...) {
        return XP_E_INTERNAL;
    }
}

bool IsText(const char* sz, size_t nLeast, size_t nMost) {
    if (!sz) return false;
    size_t n = 0;
    while (n <= nMost && sz[n]) ++n;
    if (n < nLeast || n > nMost) return false;
    for (size_t i = 0; i < n;) {
        uint8_t c = (uint8_t)sz[i];
        size_t nMore = c < 0x80 ? 0 : c >= 0xc2 && c < 0xe0 ? 1 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xf0 && c < 0xf5 ? 3 : 4;
        if (nMore == 4 || i + nMore >= n) return false;
        uint32_t nCode = nMore ? c & (0x3f >> nMore) : c;
        for (size_t k = 1; k <= nMore; ++k) {
            uint8_t d = (uint8_t)sz[i + k];
            if ((d & 0xc0) != 0x80) return false;
            nCode = nCode << 6 | (d & 0x3f);
        }
        if ((nMore == 2 && (nCode < 0x800 || (nCode >= 0xd800 && nCode < 0xe000))) || (nMore == 3 && (nCode < 0x10000 || nCode > 0x10ffff)))
            return false;
        i += nMore + 1;
    }
    return true;
}

int32_t CheckFrame(int32_t nChannel, const uint8_t* p, uint32_t n) {
    if (!p || !n || n > kMaxFrame[nChannel]) return XP_E_ARGUMENT;
    if (nChannel == XP_CHANNEL_BNET) {
        if (n < 4 || p[0] != 0xff || (uint32_t)(p[2] | p[3] << 8) != n) return XP_E_ARGUMENT;
        const uint8_t c = p[1];
        const bool bSignIn = c == 0x02 || c == 0x1a || c == 0x25 || c == 0x29 || c == 0x2a || c == 0x31 || c == 0x3a || c == 0x3d;
        return bSignIn || (c >= 0x50 && c <= 0x5b) || c >= 0xe0 ? XP_E_REFUSED : XP_OK;
    }
    if (nChannel == XP_CHANNEL_REALM) return p[0] >= 0xe0 ? XP_E_REFUSED : XP_OK;
    if (p[0] == 0xec) {
        if (n < XP_PAGES_HEADER || n > XP_PAGES_HEADER + XP_PAGES_MAX_PAYLOAD || (uint32_t)(p[3] | p[4] << 8) != n - XP_PAGES_HEADER)
            return XP_E_ARGUMENT;
        const bool bMove = n == XP_PAGES_HEADER + 13 && p[5] == 2 && p[6] == 0;
        return (p[1] | p[2] << 8) == XP_PAGES_CHANNEL && bMove ? XP_OK : XP_E_REFUSED;
    }
    if (p[0] >= sizeof(kGameSizes) || !kGameSizes[p[0]]) return XP_E_REFUSED;
    if (kGameSizes[p[0]] != 255) return n == kGameSizes[p[0]] ? XP_OK : XP_E_ARGUMENT;
    return n >= 3 ? XP_OK : XP_E_ARGUMENT;
}

int32_t PutLogin(const std::optional<Login>& t, xp_login_info* pOut, int32_t nWithout) {
    if (!pOut || pOut->struct_size != sizeof(*pOut)) return XP_E_ARGUMENT;
    if (!t) return nWithout;
    xp_login_info tInfo = {sizeof(tInfo), t->nPrincipal, t->nMethod, 0, {}};
    memcpy(tInfo.account, t->sAccount.data(), std::min(t->sAccount.size(), sizeof(tInfo.account) - 1));
    *pOut = tInfo;
    return XP_OK;
}

}  // namespace
}  // namespace xpstub

using namespace xpstub;

extern "C" {

int32_t XP_CALL xp_stub_script(const char* words) noexcept {
    try {
        std::optional<Script> t;
        if (words && !(t = ParseScript(words))) return XP_E_ARGUMENT;
        Lock tLock(C.tLock);
        C.tGiven = t;
        C.tScript = t.value_or(Script());
        C.tWork.notify_all();
        return XP_OK;
    } catch (...) {
        return XP_E_INTERNAL;
    }
}

int32_t XP_CALL xp_stub_receive(int32_t channel, const uint8_t* frame, uint32_t size) noexcept {
    return Call([&](Lock&) -> int32_t {
        if (!IsChannel(channel) || !frame || !size || size > kMaxFrame[channel]) return XP_E_ARGUMENT;
        if (C.aChannels[channel].nState != XP_STATE_OPEN) return XP_E_STATE;
        Receive(channel, frame, size);
        return XP_OK;
    });
}

uint32_t XP_CALL xp_abi_version(void) noexcept {
    return XP_ABI_VERSION;
}

const char* XP_CALL xp_build_info(void) noexcept {
    return "stub: a scripted realm for tests, never for players";
}

int32_t XP_CALL xp_open(const xp_config* config) noexcept {
    std::unique_lock<std::mutex> tLife(C.tLife, std::try_to_lock);
    if (!tLife) return XP_E_BUSY;
    return Call([&](Lock&) -> int32_t {
        if (!config) return XP_E_ARGUMENT;
        if (config->abi_version != XP_ABI_VERSION) return XP_E_ABI;
        const xp_config& t = *config;
        const bool bTrust = t.trust && ((t.trust_kind == XP_TRUST_FINGERPRINT && t.trust_size == 32) ||
                                        (t.trust_kind == XP_TRUST_CA && t.trust_size && t.trust_size <= 65536));
        if (t.struct_size != sizeof(t) || !IsText(t.host, 0, 255) || (t.server_name && !IsText(t.server_name, 1, 255)) || !bTrust ||
            !IsText(t.data_dir, 1, 4096) || !IsText(t.client_version, 1, 32))
            return XP_E_ARGUMENT;
        if (C.bOpen) return XP_E_STATE;
        if (!*t.host) return XP_E_NO_REALM;
        if (!C.tGiven) {
            const char* sz = getenv("D2_XPLAY_STUB");
            std::optional<Script> tScript = ParseScript(sz ? sz : "");
            if (!tScript) Log("D2_XPLAY_STUB can't be read and is left out");
            C.tScript = tScript.value_or(Script());
        }
        if (t.trust_kind == XP_TRUST_FINGERPRINT && std::count(t.trust, t.trust + 32, 0) == 32) {
            Log("a fingerprint of zeros: the real library refuses it");
            if (C.tScript.bStrict) return XP_E_NO_REALM;
        }
        C.tLoginFile = std::filesystem::u8path(t.data_dir) / "xplay-stub-login";
        C.bStop = false;
        C.tThread = std::thread(Run);
        C.bOpen = true;
        Log("open");
        return XP_OK;
    });
}

int32_t XP_CALL xp_close(void) noexcept {
    std::unique_lock<std::mutex> tLife(C.tLife, std::try_to_lock);
    if (!tLife) return XP_E_BUSY;
    return Call([&](Lock& tLock) -> int32_t {
        if (!C.bOpen) return XP_OK;
        C.bStop = true;
        C.tWork.notify_all();
        for (int32_t n = 0; n < XP_CHANNEL_COUNT; ++n) CloseChannel(n);
        tLock.unlock();
        C.tThread.join();
        tLock.lock();
        C.bOpen = false;
        C.nTables = 0;
        C.tLastTable.clear();
        Log("closed");
        return XP_OK;
    });
}

uint32_t XP_CALL xp_sign_in_methods(void) noexcept {
    uint32_t nMethods = 1u << XP_SIGN_IN_SAVED | 1u << XP_SIGN_IN_INVITE | 1u << XP_SIGN_IN_LINK_CODE;
    try {
        Lock tLock(C.tLock);
        if (C.tScript.bOwnerFile) nMethods |= 1u << XP_SIGN_IN_OWNER_FILE;
    } catch (...) {
    }
    return nMethods;
}

int32_t XP_CALL xp_sign_in(const xp_sign_in_request* request) noexcept {
    return Call([&](Lock&) -> int32_t {
        if (!request || request->struct_size != sizeof(*request)) return XP_E_ARGUMENT;
        const xp_sign_in_request& t = *request;
        if (t.reserved || (t.device_label && !IsText(t.device_label, 0, 32))) return XP_E_ARGUMENT;
        End tOutcome;
        std::optional<Login> tLogin;
        switch (t.method) {
        case XP_SIGN_IN_SAVED:
            break;
        case XP_SIGN_IN_INVITE:
            if (!IsText(t.code, 1, 40) || !IsText(t.account, 1, 15)) return XP_E_ARGUMENT;
            tLogin = Login{XP_PRINCIPAL_INVITED, t.method, t.account};
            break;
        case XP_SIGN_IN_LINK_CODE:
            if (!IsText(t.code, 1, 40)) return XP_E_ARGUMENT;
            tLogin = Login{XP_PRINCIPAL_OWNER, t.method, "Owner"};
            break;
        case XP_SIGN_IN_OWNER_FILE:
            if (!IsText(t.account, 1, 31) || !IsText(t.password, 1, 64) || !t.owner_file || !t.owner_file_size || t.owner_file_size > 65536 ||
                (t.owner_machine && !IsText(t.owner_machine, 1, 255)) || (t.owner_volume && !IsText(t.owner_volume, 1, 255)))
                return XP_E_ARGUMENT;
            tLogin = Login{XP_PRINCIPAL_OWNER, t.method, t.account};
            break;
        default:
            return XP_E_ARGUMENT;
        }
        const int32_t nState = C.aChannels[XP_CHANNEL_BNET].nState;
        if (!IsOpen() || nState == XP_STATE_OPENING || nState == XP_STATE_OPEN) return XP_E_STATE;
        if (t.method == XP_SIGN_IN_SAVED) {
            tLogin = SavedLogin();
            if (!tLogin) tOutcome.nReason = XP_REASON_NO_SAVED_LOGIN;
        }
        if (t.method == XP_SIGN_IN_INVITE || t.method == XP_SIGN_IN_LINK_CODE) tOutcome.nReason = ReasonNamed(t.code);
        if (t.account && t.method != XP_SIGN_IN_SAVED && !tOutcome.nReason) tOutcome.nReason = ReasonNamed(t.account);
        if (t.method == XP_SIGN_IN_OWNER_FILE && !C.tScript.bOwnerFile) tOutcome.nReason = XP_REASON_NOT_ALLOWED;
        OpenChannel(XP_CHANNEL_BNET, tOutcome);
        C.tLogin.reset();
        C.tPending = tLogin;
        return XP_OK;
    });
}

int32_t XP_CALL xp_signed_in(xp_login_info* out) noexcept {
    return Call([&](Lock&) { return PutLogin(C.tLogin, out, XP_E_STATE); });
}

int32_t XP_CALL xp_saved_login(xp_login_info* out) noexcept {
    return Call([&](Lock&) -> int32_t {
        if (!C.bOpen) return XP_E_STATE;
        return PutLogin(SavedLogin(), out, XP_E_EMPTY);
    });
}

int32_t XP_CALL xp_sign_out(void) noexcept {
    std::unique_lock<std::mutex> tLife(C.tLife, std::try_to_lock);
    if (!tLife) return XP_E_BUSY;
    return Call([&](Lock&) -> int32_t {
        if (!C.bOpen) return XP_E_STATE;
        for (int32_t n = 0; n < XP_CHANNEL_COUNT; ++n) CloseChannel(n);
        if (C.tScript.nSaved) C.tScript.nSaved = XP_PRINCIPAL_NONE;
        std::error_code tError;
        std::filesystem::remove(C.tLoginFile, tError);
        return XP_OK;
    });
}

int32_t XP_CALL xp_set_tables(uint32_t kind, uint32_t row_size, uint32_t row_count, const void* rows) noexcept {
    return Call([&](Lock&) -> int32_t {
        if (!kind || kind > XP_TABLE_COUNTS || row_size != kRowSizes[kind - 1] || !row_count || row_count > XP_MAX_TABLE_ROWS || !rows)
            return XP_E_ARGUMENT;
        const int32_t nState = C.aChannels[XP_CHANNEL_GAME].nState;
        if (!IsOpen() || nState == XP_STATE_OPENING || nState == XP_STATE_OPEN) return XP_E_STATE;
        // Reads every byte, so that a sanitizer sees rows shorter than the numbers say.
        const uint8_t* p = static_cast<const uint8_t*>(rows);
        Bytes(p, p + row_size * row_count).swap(C.tLastTable);
        C.nTables |= 1u << kind;
        return XP_OK;
    });
}

int32_t XP_CALL xp_open_channel(int32_t channel) noexcept {
    return Call([&](Lock&) -> int32_t {
        if (channel != XP_CHANNEL_REALM && channel != XP_CHANNEL_GAME) return XP_E_ARGUMENT;
        const int32_t nState = C.aChannels[channel].nState;
        if (!IsOpen() || nState == XP_STATE_OPENING || nState == XP_STATE_OPEN) return XP_E_STATE;
        if (channel == XP_CHANNEL_REALM) {
            if (C.aChannels[XP_CHANNEL_BNET].nState != XP_STATE_OPEN) return XP_E_STATE;
            OpenChannel(channel, {});
            return XP_OK;
        }
        std::optional<Hero> tHero = C.tRealm.TakeJoined();
        if (tHero) {
            WorldPlan tPlan;
            tPlan.nClass = tHero->nClass;
            memcpy(tPlan.szName, tHero->sName.data(), std::min(tHero->sName.size(), sizeof(tPlan.szName) - 1));
            tPlan.nSeconds = C.tScript.nSeconds;
            tPlan.bCharmPage = C.tScript.ePages == Script::kPages;
            C.tWorld.emplace(tPlan, [](const uint8_t* p, uint32_t n) { Receive(XP_CHANNEL_GAME, p, n); });
        }
        End tOutcome{tHero ? XP_REASON_NONE : XP_REASON_NO_ENDPOINT, 0};
        if (tHero && C.nTables != kAllTables) {
            Log("a game without all of the engine's tables");
            if (C.tScript.bStrict) tOutcome.nReason = XP_REASON_INTERNAL;
        }
        OpenChannel(channel, tOutcome);
        return XP_OK;
    });
}

int32_t XP_CALL xp_close_channel(int32_t channel) noexcept {
    return Call([&](Lock&) -> int32_t {
        if (!IsChannel(channel)) return XP_E_ARGUMENT;
        CloseChannel(channel);
        return XP_OK;
    });
}

int32_t XP_CALL xp_get_channel(int32_t channel, xp_channel_info* out) noexcept {
    return Call([&](Lock&) -> int32_t {
        if (!IsChannel(channel) || !out || out->struct_size != sizeof(*out)) return XP_E_ARGUMENT;
        const Channel& t = C.aChannels[channel];
        *out = {sizeof(*out), t.nState, t.tEnd.nReason, t.tEnd.nDetail, t.nOpened, (uint32_t)t.aReceived.size()};
        return XP_OK;
    });
}

int32_t XP_CALL xp_send(int32_t channel, const uint8_t* frame, uint32_t size) noexcept {
    return Call([&](Lock&) -> int32_t {
        if (!IsChannel(channel)) return XP_E_ARGUMENT;
        if (int32_t n = CheckFrame(channel, frame, size); n != XP_OK) return n;
        Channel& t = C.aChannels[channel];
        if (t.nState == XP_STATE_ENDED) return XP_E_ENDED;
        if (t.nState != XP_STATE_OPEN) return XP_E_STATE;
        if (t.nSent + size > kSendRoom) return XP_E_FULL;
        t.aSent.emplace_back(frame, frame + size);
        t.nSent += size;
        C.tWork.notify_all();
        return XP_OK;
    });
}

int32_t XP_CALL xp_recv(int32_t channel, uint8_t* buffer, uint32_t capacity, uint32_t* size, uint32_t timeout_ms) noexcept {
    if (size) *size = 0;
    return Call([&](Lock& tLock) -> int32_t {
        if (!IsChannel(channel) || !size || (!buffer && capacity)) return XP_E_ARGUMENT;
        Channel& t = C.aChannels[channel];
        if (t.bReader) return XP_E_BUSY;
        const uint32_t nOpened = t.nOpened;
        if (t.nState == XP_STATE_OPEN && t.aReceived.empty() && timeout_ms) {
            t.bReader = true;
            C.tNews.wait_for(tLock, std::chrono::milliseconds(std::min(timeout_ms, kLongestWaitMs)),
                             [&] { return t.nOpened != nOpened || t.nState != XP_STATE_OPEN || !t.aReceived.empty(); });
            t.bReader = false;
        }
        if (t.nOpened != nOpened || t.nState == XP_STATE_CLOSED || t.nState == XP_STATE_OPENING) return XP_E_STATE;
        if (t.aReceived.empty()) return t.nState == XP_STATE_ENDED ? XP_E_ENDED : XP_E_EMPTY;
        const Bytes& a = t.aReceived.front();
        *size = (uint32_t)a.size();
        if (a.size() > capacity) return XP_E_SPACE;
        memcpy(buffer, a.data(), a.size());
        t.nReceived -= a.size();
        t.aReceived.pop_front();
        return XP_OK;
    });
}

int32_t XP_CALL xp_has_player_pages(void) noexcept {
    try {
        Lock tLock(C.tLock);
        if (C.aChannels[XP_CHANNEL_GAME].nState != XP_STATE_OPEN) return 0;
        return C.tScript.ePages == Script::kPages || (C.tScript.ePages == Script::kRefusedPages && Now() - C.nGameOpen < kRefusedPagesMs);
    } catch (...) {
        return 0;
    }
}

int32_t XP_CALL xp_notify(int32_t event) noexcept {
    return Call([&](Lock&) -> int32_t {
        if (event < XP_EVENT_BACKGROUND || event > XP_EVENT_NETWORK_CHANGED) return XP_E_ARGUMENT;
        if (!C.bOpen) return XP_E_STATE;
        Log("event " + std::to_string(event));
        return XP_OK;
    });
}

int32_t XP_CALL xp_next_log(char* buffer, uint32_t capacity, uint32_t* size) noexcept {
    if (size) *size = 0;
    return Call([&](Lock&) -> int32_t {
        if (!size || (!buffer && capacity)) return XP_E_ARGUMENT;
        if (C.aLog.empty()) return XP_E_EMPTY;
        const std::string& s = C.aLog.front();
        *size = (uint32_t)s.size();
        if (s.size() + 1 > capacity) return XP_E_SPACE;
        memcpy(buffer, s.c_str(), s.size() + 1);
        C.aLog.pop_front();
        return XP_OK;
    });
}

}  // extern "C"
