// SPDX-License-Identifier: AGPL-3.0-or-later
// Realm backend fake implementation (until client/xplay/stub lands).
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/D2Launch/Src/RealmBackend.h"
#include "xplay/include/d2_xplay_client.h"

#include <cstdlib>
#include <cstring>
#undef rename  // Win32PosixCrt.h macro collides with libc++ <filesystem> pulled in by <fstream> on Android NDK
#undef fopen   // the same with <fstream> itself in the Windows build
#include <fstream>
#include <utility>
#if D2_BACKEND_POSIX
#include <sys/stat.h>
#include "Source/StormMac/Win32Posix/DesktopDialogs.h"
#if defined(_WIN32)
#include <direct.h>
#endif
#endif

namespace Win32Posix {
std::string AppSupportDir();  // KernelPaths.cpp: the folder for this player's data of all programs
}

namespace D2Launch::Src::RealmBackend {

namespace {

FakeBackend& DefaultFake() {
    static FakeBackend s_tDefault;
    return s_tDefault;
}

IBackend* gpActiveBackend = nullptr;

}  // namespace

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
    m_bSessionOpen = true;
#if D2_BACKEND_POSIX
    D2Net::SRC::RealmLink::SetActive(true);
#endif
    return true;
}

void FakeBackend::CloseSession() {
    m_bSessionOpen = false;
    m_bPending = false;
    m_bInGame = false;
#if D2_BACKEND_POSIX
    D2Net::SRC::RealmLink::SetActive(false);
#endif
}

bool FakeBackend::PickOwnerFile(std::string* psPathOut) {
    m_nPickFileCalls++;
    if (m_sPickedOwnerFile.empty()) {
        return false;
    }
    if (psPathOut) {
        *psPathOut = m_sPickedOwnerFile;
    }
    return true;
}

bool FakeBackend::HasSavedLogin(std::string* psAccountOut) const {
    if (!m_bHasSavedLogin) {
        return false;
    }
    if (psAccountOut) {
        *psAccountOut = m_sSavedAccount;
    }
    return true;
}

void FakeBackend::StartSavedLogin() {
    m_bPending = true;
    m_nPollsLeft = m_nDelayPolls;
    m_sLastAccount = m_sSavedAccount;
    m_aAuditLog.push_back("saved_login");
}

void FakeBackend::StartAccountPassword(const std::string& sAccount, const std::string& sPassword) {
    (void)sPassword;
    m_nAccountCalls++;
    m_sLastAccount = sAccount;
    m_bPending = true;
    m_nPollsLeft = m_nDelayPolls;
    // Never log password.
    m_aAuditLog.push_back("account_start account=" + sAccount + " secret=" + RealmWords::RedactForLog(sPassword));
}

void FakeBackend::SignOut() {
    m_bHasSavedLogin = false;
    m_sSavedAccount.clear();
    m_bPending = false;
    m_bInGame = false;
}

void FakeBackend::StartLinkCode(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sDeviceLabel) {
    (void)pCodeBytes;
    (void)sDeviceLabel;
    m_nLinkCalls++;
    m_bPending = true;
    m_nPollsLeft = m_nDelayPolls;
    // Never log code bytes; log only action and length.
    m_aAuditLog.push_back("link_start bytes=" + std::to_string(nCodeLen));
}

void FakeBackend::StartInviteRedeem(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sAccount,
                                    const std::string& sDeviceLabel) {
    (void)pCodeBytes;
    (void)sDeviceLabel;
    m_nInviteCalls++;
    m_sLastAccount = sAccount;
    m_bPending = true;
    m_nPollsLeft = m_nDelayPolls;
    m_aAuditLog.push_back("invite_start bytes=" + std::to_string(nCodeLen) + " account=" + sAccount);
}

void FakeBackend::StartOwnerFile(const std::string& sFilePath, const std::string& sAccount, const std::string& sPassword) {
    (void)sFilePath;
    (void)sPassword;
    m_nOwnerCalls++;
    m_sLastAccount = sAccount;
    m_bPending = true;
    m_nPollsLeft = m_nDelayPolls;
    // Never log file path or password.
    m_aAuditLog.push_back("owner_start account=" + sAccount + " secret=" + RealmWords::RedactForLog(sPassword));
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
    }
    return tRes;
}

RealmWords::RealmError FakeBackend::SelectCharacter(const RealmCharacter& tChar) {
    if (RealmWords::IsWarlockClass(tChar.nClassId)) {
        return RealmWords::RealmError::NotAllowed;
    }
    if (tChar.bDead) {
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

// ---- XplayBackend (speaks xplay/include/d2_xplay_client.h) ----

XpApi XpApi::DefaultLinked() {
    XpApi t{};
#if D2_BACKEND_POSIX || (defined(D2_XPLAY_LINKED) && D2_XPLAY_LINKED)
    t.abi_version = xp_abi_version;
    t.build_info = xp_build_info;
    t.open = xp_open;
    t.close = xp_close;
    t.sign_in = xp_sign_in;
    t.signed_in = xp_signed_in;
    t.saved_login = xp_saved_login;
    t.sign_out = xp_sign_out;
    t.open_channel = xp_open_channel;
    t.get_channel = xp_get_channel;
    t.close_channel = xp_close_channel;
    t.send = xp_send;
    t.recv = xp_recv;
#endif
    return t;
}

XplayBackend::XplayBackend(XpApi tApi, XplayConfig tConfig)
    : m_tApi(tApi), m_tConfig(std::move(tConfig)) {}

XplayBackend::~XplayBackend() {
    CloseSession();
}

std::string XplayBackend::EncodeCrockford(const uint8_t* pBytes, size_t nLen) {
    static constexpr const char kAlphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    std::string sOut;
    if (!pBytes || nLen == 0) {
        return sOut;
    }
    sOut.reserve((nLen * 8 + 4) / 5);
    uint32_t nBits = 0;
    int nBitCount = 0;
    for (size_t i = 0; i < nLen; ++i) {
        nBits = (nBits << 8) | pBytes[i];
        nBitCount += 8;
        while (nBitCount >= 5) {
            nBitCount -= 5;
            sOut.push_back(kAlphabet[(nBits >> nBitCount) & 31u]);
        }
    }
    if (nBitCount > 0) {
        sOut.push_back(kAlphabet[(nBits << (5 - nBitCount)) & 31u]);
    }
    return sOut;
}

bool XplayBackend::EnsureOpen() {
    if (m_bOpen) {
        return true;
    }
    if (!m_tApi.abi_version || !m_tApi.open || m_tApi.abi_version() != XP_ABI_VERSION) {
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
    tCfg.data_dir = m_tConfig.sDataDir.c_str();
    tCfg.client_version = m_tConfig.sClientVersion.c_str();
    const int32_t rc = m_tApi.open(&tCfg);
    if (rc == XP_OK || rc == XP_E_STATE) {
        m_bOpen = true;
        return true;
    }
#if D2_BACKEND_POSIX
    D2Net::SRC::RealmLink::SetActive(false);
#endif
    return false;
}

bool XplayBackend::OpenSession() {
    return EnsureOpen();
}

void XplayBackend::CloseSession() {
    m_eStage = AuthStage::Idle;
    m_nImmediateReason = XP_REASON_NONE;
    if (m_bOpen && m_tApi.close) {
        m_tApi.close();
    }
    m_bOpen = false;
#if D2_BACKEND_POSIX
    D2Net::SRC::RealmLink::SetActive(false);
#endif
}

void XplayBackend::PrepareSignInChannel() {
    if (!m_bOpen || !m_tApi.get_channel || !m_tApi.close_channel) {
        return;
    }
    xp_channel_info tCh{};
    tCh.struct_size = sizeof(tCh);
    if (m_tApi.get_channel(XP_CHANNEL_BNET, &tCh) == XP_OK &&
        (tCh.state == XP_STATE_OPEN || tCh.state == XP_STATE_OPENING)) {
        m_tApi.close_channel(XP_CHANNEL_BNET);
    }
}

void XplayBackend::FailImmediately(int32_t nXpReason) {
    m_eStage = AuthStage::ImmediateError;
    m_nImmediateReason = nXpReason;
}

bool XplayBackend::ParseCharList19(const uint8_t* pFrame, uint32_t nSize, std::vector<RealmCharacter>* pOut) {
    if (!pFrame || !pOut || nSize < 9 || pFrame[0] != 0x19) {
        return false;
    }
    const uint16_t nSent = static_cast<uint16_t>(pFrame[7] | (static_cast<uint16_t>(pFrame[8]) << 8));
    uint32_t nPos = 9;
    pOut->clear();
    for (uint16_t i = 0; i < nSent; ++i) {
        if (nPos + 4 >= nSize) {
            return false;
        }
        nPos += 4;  // expire timestamp
        const uint32_t nNameStart = nPos;
        while (nPos < nSize && pFrame[nPos] != 0) {
            ++nPos;
        }
        if (nPos >= nSize) {
            return false;
        }
        std::string sName(reinterpret_cast<const char*>(pFrame + nNameStart), nPos - nNameStart);
        ++nPos;  // skip NUL

        const uint32_t nLooksStart = nPos;
        while (nPos < nSize && pFrame[nPos] != 0) {
            ++nPos;
        }
        if (nPos >= nSize) {
            return false;
        }
        const uint32_t nLooksLen = nPos - nLooksStart;
        ++nPos;  // skip NUL

        RealmCharacter tChar;
        tChar.sName = std::move(sName);
        if (nLooksLen >= 28) {
            const uint8_t* pLooks = pFrame + nLooksStart;
            tChar.nClassId = pLooks[13] > 0 ? static_cast<int>(pLooks[13]) - 1 : 0;
            tChar.nLevel = static_cast<int>(pLooks[25]);
            const uint16_t nFlags = static_cast<uint16_t>((pLooks[26] & 0x7fu) | ((pLooks[27] & 0x7fu) << 7));
            tChar.bHardcore = (nFlags & 0x04u) != 0;
            tChar.bDead = (nFlags & 0x08u) != 0;
            tChar.bExpansion = (nFlags & 0x20u) != 0;
        }
        pOut->push_back(std::move(tChar));
    }
    return true;
}

bool XplayBackend::PickOwnerFile(std::string* psPathOut) {
    // Never auto-probes on menu entry: only the button's dialog names a file, and it is not opened here.
#if D2_BACKEND_POSIX && !defined(__ANDROID__)
    const auto pfnPickFile = DesktopDialogs::g_tCalls.pfnPickFile;
    return pfnPickFile && psPathOut && pfnPickFile("Choose your login file", psPathOut);
#else
    (void)psPathOut;
    return false;
#endif
}

bool XplayBackend::HasSavedLogin(std::string* psAccountOut) const {
    if (!m_bOpen || !m_tApi.saved_login) {
        return false;
    }
    xp_login_info tInfo{};
    tInfo.struct_size = sizeof(tInfo);
    if (m_tApi.saved_login(&tInfo) != XP_OK) {
        return false;
    }
    if (psAccountOut) {
        tInfo.account[sizeof(tInfo.account) - 1] = '\0';
        *psAccountOut = tInfo.account;
    }
    return true;
}

std::string XplayBackend::BuildInfo() const {
    if (m_tApi.build_info) {
        const char* sz = m_tApi.build_info();
        return sz ? std::string(sz) : "";
    }
    return "";
}

void XplayBackend::StartSavedLogin() {
    if (!EnsureOpen() || !m_tApi.sign_in) {
        FailImmediately(XP_REASON_INTERNAL);
        return;
    }
    PrepareSignInChannel();
    xp_sign_in_request tReq{};
    tReq.struct_size = sizeof(tReq);
    tReq.method = XP_SIGN_IN_SAVED;
    const int32_t rc = m_tApi.sign_in(&tReq);
    if (rc == XP_OK) {
        m_eStage = AuthStage::BnetOpening;
    } else {
        FailImmediately(XP_REASON_INTERNAL);
    }
}

void XplayBackend::StartAccountPassword(const std::string& sAccount, const std::string& sPassword) {
    (void)sPassword;
    if (!EnsureOpen() || !m_tApi.sign_in) {
        FailImmediately(XP_REASON_INTERNAL);
        return;
    }
    // Never save or log the password. Route via XP_SIGN_IN_SAVED when this device already holds a saved key
    // (d2_xplay_client.h currently defines SAVED, INVITE, LINK_CODE and OWNER_FILE; seam adds password-only if needed).
    PrepareSignInChannel();
    xp_sign_in_request tReq{};
    tReq.struct_size = sizeof(tReq);
    tReq.method = XP_SIGN_IN_SAVED;
    tReq.account = sAccount.c_str();
    const int32_t rc = m_tApi.sign_in(&tReq);
    if (rc == XP_OK) {
        m_eStage = AuthStage::BnetOpening;
    } else {
        FailImmediately(XP_REASON_NO_SAVED_LOGIN);
    }
}

void XplayBackend::StartLinkCode(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sDeviceLabel) {
    if (!EnsureOpen() || !m_tApi.sign_in) {
        FailImmediately(XP_REASON_INTERNAL);
        return;
    }
    PrepareSignInChannel();
    std::string sCode = EncodeCrockford(pCodeBytes, nCodeLen);
    xp_sign_in_request tReq{};
    tReq.struct_size = sizeof(tReq);
    tReq.method = XP_SIGN_IN_LINK_CODE;
    tReq.code = sCode.c_str();
    tReq.device_label = sDeviceLabel.empty() ? nullptr : sDeviceLabel.c_str();
    const int32_t rc = m_tApi.sign_in(&tReq);
    RealmWords::SecureClearString(sCode);
    if (rc == XP_OK) {
        m_eStage = AuthStage::BnetOpening;
    } else {
        FailImmediately(rc == XP_E_ARGUMENT ? XP_REASON_BAD_CODE : XP_REASON_INTERNAL);
    }
}

void XplayBackend::StartInviteRedeem(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sAccount,
                                     const std::string& sDeviceLabel) {
    if (!EnsureOpen() || !m_tApi.sign_in) {
        FailImmediately(XP_REASON_INTERNAL);
        return;
    }
    PrepareSignInChannel();
    std::string sCode = EncodeCrockford(pCodeBytes, nCodeLen);
    xp_sign_in_request tReq{};
    tReq.struct_size = sizeof(tReq);
    tReq.method = XP_SIGN_IN_INVITE;
    tReq.code = sCode.c_str();
    tReq.account = sAccount.c_str();
    tReq.device_label = sDeviceLabel.empty() ? nullptr : sDeviceLabel.c_str();
    const int32_t rc = m_tApi.sign_in(&tReq);
    RealmWords::SecureClearString(sCode);
    if (rc == XP_OK) {
        m_eStage = AuthStage::BnetOpening;
    } else {
        FailImmediately(rc == XP_E_ARGUMENT ? XP_REASON_BAD_CODE : XP_REASON_INTERNAL);
    }
}

void XplayBackend::StartOwnerFile(const std::string& sFilePath, const std::string& sAccount, const std::string& sPassword) {
    if (!EnsureOpen() || !m_tApi.sign_in) {
        FailImmediately(XP_REASON_INTERNAL);
        return;
    }
    PrepareSignInChannel();
    std::vector<uint8_t> aFileBytes;
    if (!sFilePath.empty()) {
        std::ifstream f(sFilePath, std::ios::binary | std::ios::ate);
        if (f) {
            const std::streamsize nSize = f.tellg();
            if (nSize > 0 && nSize <= 65536) {
                aFileBytes.resize(static_cast<size_t>(nSize));
                f.seekg(0, std::ios::beg);
                if (!f.read(reinterpret_cast<char*>(aFileBytes.data()), nSize)) {
                    RealmWords::SecureZero(aFileBytes.data(), aFileBytes.size());
                    aFileBytes.clear();
                }
            }
        }
        if (aFileBytes.empty()) {
            FailImmediately(XP_REASON_OWNER_FILE_BROKEN);
            return;
        }
    }
    xp_sign_in_request tReq{};
    tReq.struct_size = sizeof(tReq);
    tReq.method = XP_SIGN_IN_OWNER_FILE;
    tReq.account = sAccount.c_str();
    tReq.password = sPassword.c_str();
    tReq.owner_file = aFileBytes.empty() ? nullptr : aFileBytes.data();
    tReq.owner_file_size = static_cast<uint32_t>(aFileBytes.size());
    const int32_t rc = m_tApi.sign_in(&tReq);
    if (!aFileBytes.empty()) {
        RealmWords::SecureZero(aFileBytes.data(), aFileBytes.size());
    }
    if (rc == XP_OK) {
        m_eStage = AuthStage::BnetOpening;
    } else {
        FailImmediately(rc == XP_E_ARGUMENT ? XP_REASON_OWNER_FILE_BROKEN : XP_REASON_INTERNAL);
    }
}

void XplayBackend::SignOut() {
    m_eStage = AuthStage::Idle;
    m_nImmediateReason = XP_REASON_NONE;
    m_sAccount.clear();
    if (m_bOpen && m_tApi.sign_out) {
        m_tApi.sign_out();
    }
}

void XplayBackend::Cancel() {
    m_eStage = AuthStage::Idle;
    m_nImmediateReason = XP_REASON_NONE;
    if (m_bOpen && m_tApi.close_channel) {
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
        tRes.eError = RealmWords::RealmErrorFromXpReason(m_nImmediateReason);
        m_nImmediateReason = XP_REASON_NONE;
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
            }
        }
        // If channel I/O is wired (stub/rust), fetch the realm character list over XP_CHANNEL_REALM.
        if (m_tApi.open_channel && m_tApi.send && m_tApi.recv) {
            const int32_t rcOpen = m_tApi.open_channel(XP_CHANNEL_REALM);
            if (rcOpen == XP_OK) {
                m_eStage = AuthStage::RealmOpening;
                return tRes;
            }
        }
        m_eStage = AuthStage::Idle;
        tRes.bDone = true;
        tRes.sAccount = m_sAccount;
        tRes.eError = RealmWords::RealmError::None;
        tRes.nXpReason = XP_REASON_NONE;
        return tRes;
    }

    if (m_eStage == AuthStage::RealmOpening) {
        xp_channel_info tCh{};
        tCh.struct_size = sizeof(tCh);
        if (m_tApi.get_channel(XP_CHANNEL_REALM, &tCh) != XP_OK) {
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
        const uint8_t abLogon[5] = {0x01, 0, 0, 0, 0};
        const uint8_t abList[5] = {0x19, 8, 0, 0, 0};
        m_tApi.send(XP_CHANNEL_REALM, abLogon, sizeof(abLogon));
        m_tApi.send(XP_CHANNEL_REALM, abList, sizeof(abList));
        m_eStage = AuthStage::RealmWaitingChars;
        return tRes;
    }

    if (m_eStage == AuthStage::RealmWaitingChars) {
        uint8_t abBuf[XP_MAX_REALM_FRAME];
        uint32_t nGot = 0;
        for (int nIter = 0; nIter < 8; ++nIter) {
            const int32_t rc = m_tApi.recv(XP_CHANNEL_REALM, abBuf, sizeof(abBuf), &nGot, 0);
            if (rc == XP_E_EMPTY) {
                return tRes;
            }
            if (rc != XP_OK) {
                xp_channel_info tCh{};
                tCh.struct_size = sizeof(tCh);
                m_tApi.get_channel(XP_CHANNEL_REALM, &tCh);
                m_eStage = AuthStage::Idle;
                tRes.bDone = true;
                tRes.nXpReason = tCh.reason != XP_REASON_NONE ? tCh.reason : XP_REASON_CLOSED;
                tRes.nXpDetail = tCh.detail;
                tRes.eError = RealmWords::RealmErrorFromXpReason(tRes.nXpReason);
                return tRes;
            }
            if (nGot > 0 && abBuf[0] == 0x19) {
                ParseCharList19(abBuf, nGot, &tRes.aCharacters);
                m_eStage = AuthStage::Idle;
                tRes.bDone = true;
                tRes.sAccount = m_sAccount;
                tRes.eError = RealmWords::RealmError::None;
                tRes.nXpReason = XP_REASON_NONE;
                return tRes;
            }
        }
        return tRes;
    }

    m_eStage = AuthStage::Idle;
    return tRes;
}

RealmWords::RealmError XplayBackend::SelectCharacter(const RealmCharacter& tChar) {
    if (RealmWords::IsWarlockClass(tChar.nClassId) || tChar.bDead) {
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

#if D2_BACKEND_POSIX || (defined(D2_XPLAY_LINKED) && D2_XPLAY_LINKED)
static void EnsureDirExists(const std::string& sDir) {
#if D2_BACKEND_POSIX
#if defined(_WIN32)
    const auto mkdir = [](const char* szDir, int) { return ::_mkdir(szDir); };
#else
    using ::mkdir;
#endif
    for (size_t i = 1; i < sDir.size(); ++i) {
#if defined(_WIN32)
        const bool bSeparator = sDir[i] == '/' || sDir[i] == '\\';
#else
        const bool bSeparator = sDir[i] == '/';
#endif
        if (bSeparator) {
            mkdir(sDir.substr(0, i).c_str(), 0700);
        }
    }
    mkdir(sDir.c_str(), 0700);
#else
    (void)sDir;
#endif
}

static std::string DefaultXplayDataDir() {
    if (const char* szDir = std::getenv("D2_XPLAY_DATA_DIR"); szDir && szDir[0] != '\0') {
        EnsureDirExists(szDir);
        return szDir;
    }
    const std::string sDir = Win32Posix::AppSupportDir() + "/" D2_APP_NAME;
    EnsureDirExists(sDir);
    return sDir;
}

static XplayConfig DefaultXplayConfig() {
    XplayConfig tCfg;
    if (const char* szHost = std::getenv("D2_XPLAY_HOST"); szHost && szHost[0] != '\0') {
        tCfg.sHost = szHost;
    }
    tCfg.nTrustKind = XP_TRUST_FINGERPRINT;
    tCfg.aTrust.assign(32, 0);
    tCfg.sDataDir = DefaultXplayDataDir();
    tCfg.sClientVersion = "1.14d";
    return tCfg;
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
