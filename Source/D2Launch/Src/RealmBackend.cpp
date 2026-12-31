// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/D2Net/Src/RealmLog.h"
#include "Source/D2Launch/Src/RealmBackend.h"
#include "Source/D2Launch/Src/WarlockUnlock.h"
#include "xplay/include/d2_xplay_client.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#if D2_BACKEND_POSIX
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#endif

#if defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD
#if defined(D2_XPLAY_STUB_TEST) && D2_XPLAY_STUB_TEST
#error "D2_RELEASE_BUILD must not link the stub realm library"
#endif
#if !defined(D2_REALM_HOST) || !defined(D2_REALM_TRUST) || !defined(D2_APP_VERSION)
#error "D2_RELEASE_BUILD requires D2_REALM_HOST, D2_REALM_TRUST, and D2_APP_VERSION"
#endif
static_assert(sizeof(D2_REALM_HOST) > 1, "D2_REALM_HOST must be non-empty for release builds");
static_assert(sizeof(D2_REALM_TRUST) == 65, "D2_REALM_TRUST must be a 64-hex SHA-256 fingerprint");
static_assert(sizeof(D2_APP_VERSION) > 1, "D2_APP_VERSION must be non-empty for release builds");
static const char kReleaseBuildMarker[]
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((used))
#endif
    = "D2_RELEASE_BUILD=1;host=" D2_REALM_HOST ";version=" D2_APP_VERSION ";";
#endif

namespace Win32Posix {
std::string AppSupportDir();
}

namespace D2Launch::Src::RealmBackend {

namespace {

constexpr const char kLastUsernameFile[] = "last_username.txt";

#if D2_BACKEND_POSIX && defined(_WIN32)
constexpr DWORD kWinShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

bool Utf8ToWidePath(const std::string& sUtf8, std::wstring* psOut) {
    if (sUtf8.empty() || sUtf8.find('\0') != std::string::npos) {
        return false;
    }
    const int nChars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, sUtf8.data(), static_cast<int>(sUtf8.size()),
                                           static_cast<wchar_t*>(nullptr), 0);
    if (nChars <= 0) {
        return false;
    }
    std::wstring sWide(static_cast<size_t>(nChars), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, sUtf8.data(), static_cast<int>(sUtf8.size()), &sWide[0], nChars) != nChars) {
        return false;
    }
    std::replace(sWide.begin(), sWide.end(), L'/', L'\\');
    if (sWide.size() >= 248 && sWide.compare(0, 4, L"\\\\?\\") != 0) {
        if (sWide.size() >= 2 && sWide[1] == L':') {
            sWide = L"\\\\?\\" + sWide;
        } else if (sWide.compare(0, 2, L"\\\\") == 0) {
            sWide = L"\\\\?\\UNC\\" + sWide.substr(2);
        }
    }
    *psOut = std::move(sWide);
    return true;
}

struct WinPathKind {
    bool bDir = false;
    bool bLink = false;
    bool bReparse = false;
    uint64_t nSize = 0;
};

bool InspectWinHandle(HANDLE h, WinPathKind* pt) {
    BY_HANDLE_FILE_INFORMATION tInfo{};
    if (!GetFileInformationByHandle(h, &tInfo)) {
        return false;
    }
    FILE_ATTRIBUTE_TAG_INFO tTag{};
    if (GetFileInformationByHandleEx(h, FileAttributeTagInfo, &tTag, sizeof(tTag))) {
        pt->bDir = (tTag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        pt->bReparse = (tTag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        pt->bLink = pt->bReparse && IsReparseTagNameSurrogate(tTag.ReparseTag);
    } else {
        pt->bDir = (tInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        pt->bReparse = (tInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        pt->bLink = pt->bReparse;
    }
    pt->nSize = (static_cast<uint64_t>(tInfo.nFileSizeHigh) << 32) | tInfo.nFileSizeLow;
    return true;
}
#endif

FakeBackend& DefaultFake() {
    static FakeBackend s_tDefault;
    return s_tDefault;
}

IBackend* gpActiveBackend = nullptr;
EngineLink gtEngineLink;

}  // namespace

void SetEngineLink(const EngineLink& tLink) {
    gtEngineLink = tLink;
}

// Stop engine readers before closing channels so an old reader never consumes the next opening's frames.
static void LetEngineGo() {
    if (gtEngineLink.pfnLetGo) {
        gtEngineLink.pfnLetGo();
    }
}

FakeBackend::FakeBackend() {
    m_aChars = {
        {"Aurelia", 0, 94, false, true, false},
        {"Malakor", RealmWords::kWarlockClassId, 85, false, true, false},
        {"Vaelen", 3, 78, false, true, false},
        {"Lyra", 1, 62, false, true, false},
    };
}

void FakeBackend::SetInRealmGame(bool bInGame, std::string sAccount, std::string sRealm) {
    m_bInGame = bInGame;
    m_sAccount = std::move(sAccount);
    m_sRealmName = std::move(sRealm);
    if (!bInGame) {
        m_eInGameError = RealmWords::RealmError::None;
        m_nInGameXpReason = XP_REASON_NONE;
    }
}

bool FakeBackend::OpenSession() {
    if (m_nLastOpenError != XP_OK) {
        return false;
    }
    m_bSessionOpen = true;
#if D2_BACKEND_POSIX
    D2Net::SRC::RealmLink::SetActive(true);
#endif
    return true;
}

void FakeBackend::CloseSession() {
    WarlockUnlocked() = false;
    m_bSessionOpen = false;
    m_bPending = false;
    m_bInGame = false;
#if D2_BACKEND_POSIX
    D2Net::SRC::RealmLink::SetActive(false);
#endif
}

void FakeBackend::StartSignIn(const std::string& sAccount, const std::string& sPassword) {
    WarlockUnlocked() = false;
    m_nSignInCalls++;
    m_sLastAccount = sAccount;
    m_bPending = true;
    m_nPollsLeft = m_nDelayPolls;
    m_aAuditLog.push_back("sign_in account=" + sAccount + " secret=" + RealmWords::RedactForLog(sPassword));
}

void FakeBackend::StartCreateAccount(const std::string& sAccount, const std::string& sPassword) {
    WarlockUnlocked() = false;
    m_nCreateCalls++;
    m_sLastAccount = sAccount;
    m_bPending = true;
    m_nPollsLeft = m_nDelayPolls;
    m_aAuditLog.push_back("create_account account=" + sAccount + " secret=" + RealmWords::RedactForLog(sPassword));
}

void FakeBackend::SignOut() {
    WarlockUnlocked() = false;
    m_bPending = false;
    m_bInGame = false;
    m_sAccount.clear();
}

void FakeBackend::Cancel() {
    m_nCancelCalls++;
    m_bPending = false;
    m_nPollsLeft = 0;
}

AuthResult FakeBackend::Poll() {
    AuthResult tRes;
    if (!m_bPending) {
        return tRes;
    }
    if (m_nPollsLeft > 0) {
        m_nPollsLeft--;
        return tRes;
    }
    m_bPending = false;
    tRes.bDone = true;
    tRes.eError = m_eNextError;
    tRes.nXpReason = m_nNextXpReason;
    tRes.nXpDetail = m_nNextXpDetail;
    if (tRes.eError == RealmWords::RealmError::None && tRes.nXpReason == XP_REASON_NONE) {
        tRes.sAccount = m_sLastAccount.empty() ? "Wanderer" : m_sLastAccount;
        tRes.aCharacters = m_aChars;
        m_sAccount = tRes.sAccount;
        m_sLastUsername = tRes.sAccount;
    }
    return tRes;
}

RealmWords::RealmError FakeBackend::SelectCharacter(const RealmCharacter& tChar) {
    if (RealmWords::IsLockedWarlock(tChar.nClassId) || tChar.bDead) {
        return RealmWords::RealmError::NotAllowed;
    }
    m_bInGame = true;
    return RealmWords::RealmError::None;
}

RealmWords::RealmError FakeBackend::PollInGameError() {
    const RealmWords::RealmError e = m_eInGameError;
    m_eInGameError = RealmWords::RealmError::None;
    m_nInGameXpReason = XP_REASON_NONE;
    return e;
}

int32_t FakeBackend::PollInGameXpReason() {
    const int32_t n = m_nInGameXpReason;
    m_nInGameXpReason = XP_REASON_NONE;
    m_eInGameError = RealmWords::RealmError::None;
    return n;
}

void FakeBackend::LeaveRealmGame() {
    m_bInGame = false;
    m_eInGameError = RealmWords::RealmError::None;
    m_nInGameXpReason = XP_REASON_NONE;
}

XpApi XpApi::DefaultLinked() {
    XpApi t{};
#if D2_BACKEND_POSIX || (defined(D2_XPLAY_LINKED) && D2_XPLAY_LINKED)
    t.abi_version = xp_abi_version;
    t.build_info = xp_build_info;
    t.open = xp_open;
    t.close = xp_close;
    t.sign_in = xp_sign_in;
    t.create_account = xp_create_account;
    t.signed_in = xp_signed_in;
    t.sign_out = xp_sign_out;
    t.get_channel = xp_get_channel;
    t.close_channel = xp_close_channel;
#endif
    return t;
}

XplayBackend::XplayBackend(XpApi tApi, XplayConfig tConfig)
    : m_tApi(tApi), m_tConfig(std::move(tConfig)) {}

XplayBackend::~XplayBackend() {
    if (m_bOpen && m_tApi.close) {
        // Keep RealmLink active across process exit so waiting readers see XP_E_STATE rather than falling back to sockets.
        m_tApi.close();
    }
}

bool XplayBackend::EnsureOpen() {
    if (m_bOpen) {
        m_nLastOpenError = XP_OK;
        return true;
    }
    if (!m_tApi.abi_version || !m_tApi.open || m_tApi.abi_version() != XP_ABI_VERSION) {
        m_nLastOpenError = XP_E_ABI;
        return false;
    }
#if D2_BACKEND_POSIX
    D2Net::SRC::RealmLink::SetActive(true);
#endif
    xp_config tCfg{};
    tCfg.struct_size = sizeof(tCfg);
    tCfg.abi_version = XP_ABI_VERSION;
    tCfg.host = m_tConfig.sHost.c_str();
    tCfg.server_name = m_tConfig.sServerName.empty() ? nullptr : m_tConfig.sServerName.c_str();
    tCfg.trust = m_tConfig.aTrust.empty() ? nullptr : m_tConfig.aTrust.data();
    tCfg.trust_size = static_cast<uint32_t>(m_tConfig.aTrust.size());
    tCfg.trust_kind = m_tConfig.nTrustKind;
    tCfg.data_dir = m_tConfig.sDataDir.empty() ? nullptr : m_tConfig.sDataDir.c_str();
    tCfg.client_version = m_tConfig.sClientVersion.c_str();
    const int32_t rc = m_tApi.open(&tCfg);
    if (rc == XP_OK || rc == XP_E_STATE) {
        m_bOpen = true;
        m_nLastOpenError = XP_OK;
        return true;
    }
    m_nLastOpenError = rc;
#if D2_BACKEND_POSIX
    D2Net::SRC::RealmLink::SetActive(false);
#endif
    return false;
}

bool XplayBackend::OpenSession() {
    return EnsureOpen();
}

void XplayBackend::CloseSession() {
    WarlockUnlocked() = false;
    m_eStage = AuthStage::Idle;
    m_nImmediateReason = XP_REASON_NONE;
    m_eImmediateError = RealmWords::RealmError::None;
    m_nLastOpenError = XP_OK;
    if (m_bOpen) {
        LetEngineGo();
    }
    if (m_bOpen && m_tApi.close) {
        m_tApi.close();
        D2Net::SRC::RealmLog::Flush();
    }
    m_bOpen = false;
#if D2_BACKEND_POSIX
    D2Net::SRC::RealmLink::SetActive(false);
#endif
}

std::string XplayBackend::LastUsername() const {
    return LoadLastUsername(m_tConfig.sDataDir);
}

void XplayBackend::PrepareSignInChannel() {
    if (!m_bOpen || !m_tApi.get_channel || !m_tApi.close_channel) {
        return;
    }
    LetEngineGo();
    xp_channel_info tCh{};
    tCh.struct_size = sizeof(tCh);
    if (m_tApi.get_channel(XP_CHANNEL_BNET, &tCh) == XP_OK &&
        (tCh.state == XP_STATE_OPEN || tCh.state == XP_STATE_OPENING)) {
        m_tApi.close_channel(XP_CHANNEL_BNET);
    }
}

void XplayBackend::FailImmediately(int32_t nXpReason, RealmWords::RealmError eError) {
    m_eStage = AuthStage::ImmediateError;
    m_nImmediateReason = nXpReason;
    m_eImmediateError = eError;
}

std::string XplayBackend::BuildInfo() const {
    if (m_tApi.build_info) {
        const char* sz = m_tApi.build_info();
        return sz ? std::string(sz) : "";
    }
    return "";
}

void XplayBackend::StartCredentials(const std::string& sAccount, const std::string& sPassword, bool bCreate) {
    WarlockUnlocked() = false;
    const auto pfn = bCreate ? m_tApi.create_account : m_tApi.sign_in;
    if (!EnsureOpen() || !pfn) {
        if (m_nLastOpenError == XP_E_NO_REALM) {
            FailImmediately(XP_REASON_NONE, RealmWords::RealmError::NoRealm);
        } else {
            FailImmediately(XP_REASON_INTERNAL);
        }
        return;
    }
    PrepareSignInChannel();
    xp_credentials tCred{};
    tCred.struct_size = sizeof(tCred);
    tCred.reserved = 0;
    tCred.account = sAccount.c_str();
    tCred.password = sPassword.c_str();
    const int32_t rc = pfn(&tCred);
    if (rc == XP_OK) {
        m_eStage = AuthStage::BnetOpening;
    } else {
        FailImmediately(rc == XP_E_ARGUMENT ? XP_REASON_INVALID_NAME : XP_REASON_INTERNAL);
    }
}

void XplayBackend::StartSignIn(const std::string& sAccount, const std::string& sPassword) {
    StartCredentials(sAccount, sPassword, false);
}

void XplayBackend::StartCreateAccount(const std::string& sAccount, const std::string& sPassword) {
    StartCredentials(sAccount, sPassword, true);
}

void XplayBackend::SignOut() {
    WarlockUnlocked() = false;
    m_eStage = AuthStage::Idle;
    m_nImmediateReason = XP_REASON_NONE;
    m_sAccount.clear();
    if (m_bOpen && m_tApi.sign_out) {
        LetEngineGo();
        m_tApi.sign_out();
    }
}

void XplayBackend::Cancel() {
    WarlockUnlocked() = false;
    m_eStage = AuthStage::Idle;
    m_nImmediateReason = XP_REASON_NONE;
    if (m_bOpen && m_tApi.close_channel) {
        LetEngineGo();
        m_tApi.close_channel(XP_CHANNEL_BNET);
    }
}

AuthResult XplayBackend::Poll() {
    AuthResult tRes;
    if (m_eStage == AuthStage::Idle) {
        return tRes;
    }
    if (m_eStage == AuthStage::ImmediateError) {
        m_eStage = AuthStage::Idle;
        tRes.bDone = true;
        tRes.nXpReason = m_nImmediateReason;
        tRes.eError = m_eImmediateError != RealmWords::RealmError::None
                          ? m_eImmediateError
                          : RealmWords::RealmErrorFromXpReason(m_nImmediateReason);
        m_nImmediateReason = XP_REASON_NONE;
        m_eImmediateError = RealmWords::RealmError::None;
        return tRes;
    }
    if (!m_bOpen || !m_tApi.get_channel) {
        m_eStage = AuthStage::Idle;
        tRes.bDone = true;
        tRes.nXpReason = XP_REASON_INTERNAL;
        tRes.eError = RealmWords::RealmError::RealmDown;
        return tRes;
    }

    if (m_eStage == AuthStage::BnetOpening) {
        xp_channel_info tCh{};
        tCh.struct_size = sizeof(tCh);
        if (m_tApi.get_channel(XP_CHANNEL_BNET, &tCh) != XP_OK) {
            m_eStage = AuthStage::Idle;
            tRes.bDone = true;
            tRes.nXpReason = XP_REASON_INTERNAL;
            tRes.eError = RealmWords::RealmError::RealmDown;
            return tRes;
        }
        if (tCh.state == XP_STATE_OPENING) {
            return tRes;
        }
        if (tCh.state != XP_STATE_OPEN) {
            m_eStage = AuthStage::Idle;
            tRes.bDone = true;
            tRes.nXpReason = tCh.reason != XP_REASON_NONE ? tCh.reason : XP_REASON_CLOSED;
            tRes.nXpDetail = tCh.detail;
            tRes.eError = RealmWords::RealmErrorFromXpReason(tRes.nXpReason);
            return tRes;
        }
        if (m_tApi.signed_in) {
            xp_login_info tInfo{};
            tInfo.struct_size = sizeof(tInfo);
            if (m_tApi.signed_in(&tInfo) == XP_OK) {
                tInfo.account[sizeof(tInfo.account) - 1] = '\0';
                m_sAccount = tInfo.account;
                WarlockUnlocked() = (tInfo.reserved & XP_LOGIN_CLASS7) != 0;
            }
        }
        m_eStage = AuthStage::Idle;
        tRes.bDone = true;
        if (!gtEngineLink.pfnTakeOver || !gtEngineLink.pfnTakeOver(m_sAccount.c_str())) {
            Cancel();
            tRes.nXpReason = XP_REASON_INTERNAL;
            tRes.eError = RealmWords::RealmErrorFromXpReason(tRes.nXpReason);
            return tRes;
        }
        if (!m_sAccount.empty() && !m_tConfig.sDataDir.empty()) {
            SaveLastUsername(m_tConfig.sDataDir, m_sAccount);
        }
        tRes.sAccount = m_sAccount;
        tRes.bEngineTookOver = true;
        return tRes;
    }

    m_eStage = AuthStage::Idle;
    return tRes;
}

RealmWords::RealmError XplayBackend::SelectCharacter(const RealmCharacter& tChar) {
    if (RealmWords::IsLockedWarlock(tChar.nClassId) || tChar.bDead) {
        return RealmWords::RealmError::NotAllowed;
    }
    return RealmWords::RealmError::None;
}

bool XplayBackend::IsInRealmGame() const {
    if (!m_bOpen || !m_tApi.get_channel) {
        return false;
    }
    xp_channel_info tCh{};
    tCh.struct_size = sizeof(tCh);
    if (m_tApi.get_channel(XP_CHANNEL_GAME, &tCh) != XP_OK) {
        return false;
    }
    return tCh.state == XP_STATE_OPEN || tCh.state == XP_STATE_OPENING;
}

RealmWords::RealmError XplayBackend::PollInGameError() {
    const int32_t nReason = PollInGameXpReason();
    return nReason == XP_REASON_NONE ? RealmWords::RealmError::None : RealmWords::RealmErrorFromXpReason(nReason);
}

int32_t XplayBackend::PollInGameXpReason() {
    if (!m_bOpen || !m_tApi.get_channel) {
        return XP_REASON_NONE;
    }
    xp_channel_info tCh{};
    tCh.struct_size = sizeof(tCh);
    if (m_tApi.get_channel(XP_CHANNEL_GAME, &tCh) != XP_OK) {
        return XP_REASON_NONE;
    }
    if (tCh.state == XP_STATE_ENDED && tCh.opened != m_nLastGameOpened) {
        m_nLastGameOpened = tCh.opened;
        m_nLastGameError = tCh.reason != XP_REASON_NONE ? tCh.reason : XP_REASON_CLOSED;
        return m_nLastGameError;
    }
    return XP_REASON_NONE;
}

void XplayBackend::LeaveRealmGame() {
    if (m_bOpen && m_tApi.close_channel) {
        m_tApi.close_channel(XP_CHANNEL_GAME);
    }
}

bool ParseFingerprintHex(const std::string& sHex, std::vector<uint8_t>* pOut) {
    if (!pOut || sHex.size() != 64) {
        return false;
    }
    std::vector<uint8_t> aBytes(32);
    auto fnHex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    for (size_t i = 0; i < 32; ++i) {
        const int nHi = fnHex(sHex[2 * i]);
        const int nLo = fnHex(sHex[2 * i + 1]);
        if (nHi < 0 || nLo < 0) {
            return false;
        }
        aBytes[i] = static_cast<uint8_t>((nHi << 4) | nLo);
    }
    *pOut = std::move(aBytes);
    return true;
}

bool IsAllZeroTrust(const std::vector<uint8_t>& aTrust) {
    return aTrust.empty() || std::all_of(aTrust.begin(), aTrust.end(), [](uint8_t b) { return b == 0; });
}

bool IsPlaceholderHost(const std::string& sHost) {
    if (sHost.empty() || sHost.size() > 255) {
        return true;
    }
    std::string sLow;
    sLow.reserve(sHost.size());
    for (unsigned char c : sHost) {
        if (c <= 0x20 || c > 0x7E || c == ';') {
            return true;
        }
        sLow.push_back(static_cast<char>(std::tolower(c)));
    }
    if (sLow.find("unconfigured") != std::string::npos || sLow.find("placeholder") != std::string::npos ||
        sLow.find("todo") != std::string::npos) {
        return true;
    }
    std::string sName = sLow;
    if (!sName.empty() && sName.front() == '[') {
        const size_t nClose = sName.find(']');
        if (nClose != std::string::npos) {
            sName = sName.substr(1, nClose - 1);
        }
    } else {
        const size_t nFirstColon = sName.find(':');
        if (nFirstColon != std::string::npos && sName.find(':', nFirstColon + 1) == std::string::npos) {
            sName = sName.substr(0, nFirstColon);
        }
    }
    return sName.empty() || sName == "localhost" || sName == "127.0.0.1" || sName == "::1" || sName == "0.0.0.0";
}

bool IsPlaceholderVersion(const std::string& sVersion) {
    return sVersion.empty() || sVersion.size() > 32 || !RealmWords::IsRenderableAscii(sVersion) || sVersion == "1.14d";
}

const char* ReleaseBuildMarker() {
#if defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD
    return kReleaseBuildMarker;
#else
    return "";
#endif
}

std::string DefaultLoginSubdir(const std::string& sAppDir) {
    if (sAppDir.empty()) {
        return "realm";
    }
    return (sAppDir.back() == '/' || sAppDir.back() == '\\') ? (sAppDir + "realm") : (sAppDir + "/realm");
}

bool EnsurePrivateLoginDir(const std::string& sDir) {
    if (sDir.empty()) {
        return false;
    }
#if D2_BACKEND_POSIX
#if defined(_WIN32)
    for (size_t i = 1; i < sDir.size(); ++i) {
        if (sDir[i] == '/' || sDir[i] == '\\') {
            if ((i == 2 && sDir[1] == ':') || (i == 1 && (sDir[0] == '/' || sDir[0] == '\\'))) {
                continue;
            }
            std::wstring sPart;
            if (Utf8ToWidePath(sDir.substr(0, i), &sPart)) {
                CreateDirectoryW(sPart.c_str(), nullptr);
            }
        }
    }
    std::wstring sWideDir;
    if (!Utf8ToWidePath(sDir, &sWideDir)) {
        return false;
    }
    CreateDirectoryW(sWideDir.c_str(), nullptr);
    HANDLE hDir = CreateFileW(sWideDir.c_str(), FILE_READ_ATTRIBUTES, kWinShareAll, nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (hDir == INVALID_HANDLE_VALUE) {
        return false;
    }
    WinPathKind tKind{};
    const bool bOk = InspectWinHandle(hDir, &tKind);
    CloseHandle(hDir);
    return bOk && tKind.bDir && !tKind.bLink;
#else
    for (size_t i = 1; i < sDir.size(); ++i) {
        if (sDir[i] == '/') {
            ::mkdir(sDir.substr(0, i).c_str(), 0755);
        }
    }
    ::mkdir(sDir.c_str(), 0700);
    struct stat st{};
    if (::lstat(sDir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != ::geteuid()) {
        return false;
    }
    if ((st.st_mode & 0077) != 0) {
        if (::chmod(sDir.c_str(), 0700) != 0 || ::lstat(sDir.c_str(), &st) != 0) {
            return false;
        }
    }
    return S_ISDIR(st.st_mode) && st.st_uid == ::geteuid() && (st.st_mode & 0077) == 0;
#endif
#else
    (void)sDir;
    return false;
#endif
}

std::string LoadLastUsername(const std::string& sDataDir) {
    if (sDataDir.empty()) {
        return "";
    }
#if D2_BACKEND_POSIX
    const std::string sPath =
        (sDataDir.back() == '/' || sDataDir.back() == '\\') ? (sDataDir + kLastUsernameFile) : (sDataDir + "/" + kLastUsernameFile);
#if defined(_WIN32)
    std::wstring sWidePath;
    if (!Utf8ToWidePath(sPath, &sWidePath)) {
        return "";
    }
    HANDLE hFile = CreateFileW(sWidePath.c_str(), GENERIC_READ, kWinShareAll, nullptr, OPEN_EXISTING,
                               FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return "";
    }
    WinPathKind tKind{};
    if (!InspectWinHandle(hFile, &tKind) || tKind.bDir || tKind.bLink) {
        CloseHandle(hFile);
        return "";
    }
    if (tKind.bReparse) {
        CloseHandle(hFile);
        hFile = CreateFileW(sWidePath.c_str(), GENERIC_READ, kWinShareAll, nullptr, OPEN_EXISTING, 0, nullptr);
        if (hFile == INVALID_HANDLE_VALUE || !InspectWinHandle(hFile, &tKind) || tKind.bDir || tKind.bLink) {
            if (hFile != INVALID_HANDLE_VALUE) {
                CloseHandle(hFile);
            }
            return "";
        }
    }
    if (tKind.nSize == 0 || tKind.nSize > 64) {
        CloseHandle(hFile);
        return "";
    }
    char aBuf[65] = {};
    size_t nTotal = 0;
    while (nTotal < static_cast<size_t>(tKind.nSize)) {
        DWORD nRead = 0;
        if (!ReadFile(hFile, aBuf + nTotal, static_cast<DWORD>(tKind.nSize - nTotal), &nRead, nullptr)) {
            CloseHandle(hFile);
            return "";
        }
        if (nRead == 0) {
            break;
        }
        nTotal += static_cast<size_t>(nRead);
    }
    CloseHandle(hFile);
    std::string sName(aBuf, nTotal);
#else
    const int fd = ::open(sPath.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return "";
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 64) {
        ::close(fd);
        return "";
    }
    char aBuf[65] = {};
    size_t nTotal = 0;
    while (nTotal < static_cast<size_t>(st.st_size)) {
        const ssize_t nRead = ::read(fd, aBuf + nTotal, static_cast<size_t>(st.st_size) - nTotal);
        if (nRead < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return "";
        }
        if (nRead == 0) break;
        nTotal += static_cast<size_t>(nRead);
    }
    ::close(fd);
    std::string sName(aBuf, nTotal);
#endif
    while (!sName.empty() && (sName.back() == '\n' || sName.back() == '\r')) {
        sName.pop_back();
    }
    return RealmWords::IsValidSignInAccountName(sName) ? sName : "";
#else
    return "";
#endif
}

bool SaveLastUsername(const std::string& sDataDir, const std::string& sUsername) {
    if (sDataDir.empty() || !RealmWords::IsValidSignInAccountName(sUsername) || !EnsurePrivateLoginDir(sDataDir)) {
        return false;
    }
#if D2_BACKEND_POSIX
    const std::string sPrefix =
        (sDataDir.back() == '/' || sDataDir.back() == '\\') ? sDataDir : (sDataDir + "/");
    const std::string sFinal = sPrefix + kLastUsernameFile;
    const std::string sPayload = sUsername + "\n";
#if defined(_WIN32)
    std::wstring sWideFinal;
    if (!Utf8ToWidePath(sFinal, &sWideFinal)) {
        return false;
    }
    HANDLE hExisting = CreateFileW(sWideFinal.c_str(), FILE_READ_ATTRIBUTES, kWinShareAll, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (hExisting != INVALID_HANDLE_VALUE) {
        WinPathKind tKind{};
        const bool bOk = InspectWinHandle(hExisting, &tKind);
        CloseHandle(hExisting);
        if (!bOk || tKind.bDir || tKind.bLink) {
            return false;
        }
    }
    static std::atomic<uint32_t> s_nSeq{0};
    const std::string sTmp = sPrefix + ".last_username." + std::to_string(static_cast<unsigned long>(GetCurrentProcessId())) +
                             "." + std::to_string(++s_nSeq);
    std::wstring sWideTmp;
    if (!Utf8ToWidePath(sTmp, &sWideTmp)) {
        return false;
    }
    HANDLE hTmp = CreateFileW(sWideTmp.c_str(), GENERIC_WRITE, kWinShareAll, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (hTmp == INVALID_HANDLE_VALUE) {
        return false;
    }
    size_t nWritten = 0;
    while (nWritten < sPayload.size()) {
        DWORD nChunk = 0;
        if (!WriteFile(hTmp, sPayload.data() + nWritten, static_cast<DWORD>(sPayload.size() - nWritten), &nChunk, nullptr) ||
            nChunk == 0) {
            CloseHandle(hTmp);
            DeleteFileW(sWideTmp.c_str());
            return false;
        }
        nWritten += static_cast<size_t>(nChunk);
    }
    const bool bFlushed = FlushFileBuffers(hTmp) != FALSE;
    CloseHandle(hTmp);
    if (!bFlushed || !MoveFileExW(sWideTmp.c_str(), sWideFinal.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(sWideTmp.c_str());
        return false;
    }
    return true;
#else
    struct stat st{};
    if (::lstat(sFinal.c_str(), &st) == 0 && !S_ISREG(st.st_mode)) {
        return false;
    }
    static std::atomic<uint32_t> s_nSeq{0};
    const std::string sTmp = sPrefix + ".last_username." + std::to_string(static_cast<unsigned long>(::getpid())) +
                             "." + std::to_string(++s_nSeq);
    const int fd = ::open(sTmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        return false;
    }
    size_t nWritten = 0;
    while (nWritten < sPayload.size()) {
        const ssize_t n = ::write(fd, sPayload.data() + nWritten, sPayload.size() - nWritten);
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            ::unlink(sTmp.c_str());
            return false;
        }
        nWritten += static_cast<size_t>(n);
    }
    ::close(fd);
    if ((::rename)(sTmp.c_str(), sFinal.c_str()) != 0) {
        ::unlink(sTmp.c_str());
        return false;
    }
    return true;
#endif
#else
    (void)sUsername;
    return false;
#endif
}

XplayConfig BuildXplayConfig(const std::string& sBuildHost, const std::string& sBuildTrustHex,
                             const std::string& sBuildVersion, const char* szEnvHost, bool bReleaseBuild,
                             const std::string& sDataDir, const std::string& sSourceUrl, const char* szEnvTrust) {
    XplayConfig tCfg;
    tCfg.nTrustKind = XP_TRUST_FINGERPRINT;
    tCfg.sDataDir = sDataDir;
    tCfg.sSourceOfferUrl = sSourceUrl;
    if (bReleaseBuild) {
        tCfg.sHost = IsPlaceholderHost(sBuildHost) ? "" : sBuildHost;
        std::vector<uint8_t> aParsed;
        if (ParseFingerprintHex(sBuildTrustHex, &aParsed) && !IsAllZeroTrust(aParsed)) {
            tCfg.aTrust = std::move(aParsed);
        } else {
            tCfg.aTrust.assign(32, 0);
        }
        tCfg.sClientVersion = IsPlaceholderVersion(sBuildVersion) ? "" : sBuildVersion;
    } else {
        tCfg.sHost = (szEnvHost && szEnvHost[0] != '\0') ? std::string(szEnvHost) : sBuildHost;
        std::vector<uint8_t> aParsed;
        if (ParseFingerprintHex(sBuildTrustHex, &aParsed)) {
            tCfg.aTrust = std::move(aParsed);
        } else {
            tCfg.aTrust.assign(32, 0);
        }
        if (szEnvTrust && ParseFingerprintHex(szEnvTrust, &aParsed)) {
            tCfg.aTrust = std::move(aParsed);
        }
        tCfg.sClientVersion = IsPlaceholderVersion(sBuildVersion) ? "0.0.0-dev" : sBuildVersion;
    }
    return tCfg;
}

#if D2_BACKEND_POSIX || (defined(D2_XPLAY_LINKED) && D2_XPLAY_LINKED)
static std::string DefaultXplayDataDir() {
    std::string sDir;
    if (const char* szDir = std::getenv("D2_XPLAY_DATA_DIR"); szDir && szDir[0] != '\0') {
        sDir = szDir;
    } else {
        sDir = DefaultLoginSubdir(Win32Posix::AppSupportDir() + "/" D2_APP_NAME);
    }
    EnsurePrivateLoginDir(sDir);
    return sDir;
}

static XplayConfig DefaultXplayConfig() {
#if defined(D2_REALM_HOST)
    const std::string sHost = D2_REALM_HOST;
#else
    const std::string sHost;
#endif
#if defined(D2_REALM_TRUST)
    const std::string sTrust = D2_REALM_TRUST;
#else
    const std::string sTrust;
#endif
#if defined(D2_APP_VERSION)
    const std::string sVersion = D2_APP_VERSION;
#else
    const std::string sVersion;
#endif
#if defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD
    static volatile const char* const s_pReleaseMarker = ReleaseBuildMarker();
    (void)s_pReleaseMarker;
    const char* szEnvHost = nullptr;
    const char* szEnvTrust = nullptr;
    const bool bRelease = true;
#else
    const char* szEnvHost = std::getenv("D2_XPLAY_HOST");
    const char* szEnvTrust = std::getenv("D2_XPLAY_TRUST");
    const bool bRelease = false;
#endif
    return BuildXplayConfig(sHost, sTrust, sVersion, szEnvHost, bRelease, DefaultXplayDataDir(),
                            RealmWords::ConfiguredSourceUrl(), szEnvTrust);
}

static XplayBackend& DefaultXplay() {
    static XplayBackend s_tDefault(XpApi::DefaultLinked(), DefaultXplayConfig());
    return s_tDefault;
}
#endif

IBackend& ActiveBackend() {
    if (gpActiveBackend) {
        return *gpActiveBackend;
    }
#if D2_BACKEND_POSIX || (defined(D2_XPLAY_LINKED) && D2_XPLAY_LINKED)
    return DefaultXplay();
#else
    return DefaultFake();
#endif
}

void SetBackend(IBackend* pBackend) {
    gpActiveBackend = pBackend;
}

}  // namespace D2Launch::Src::RealmBackend
