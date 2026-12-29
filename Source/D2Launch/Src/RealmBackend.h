// SPDX-License-Identifier: AGPL-3.0-or-later
// Realm backend interface and local fake implementation (used until client/xplay/stub lands).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Source/D2Launch/Src/RealmWords.h"
#include "xplay/include/d2_xplay_client.h"

namespace D2Launch::Src::RealmBackend {

struct RealmCharacter {
    std::string sName;
    int nClassId = 0;       // 0..6 classic/expansion, 7 = Warlock (unplayable on 1.14d)
    int nLevel = 1;
    bool bHardcore = false;
    bool bExpansion = true;
    bool bDead = false;
};

struct AuthResult {
    bool bDone = false;
    RealmWords::RealmError eError = RealmWords::RealmError::None;
    int32_t nXpReason = 0;   // XP_REASON_* when backed by d2_xplay
    uint32_t nXpDetail = 0;  // XP detail (e.g. rate limit wait seconds)
    std::string sAccount;
    bool bEngineTookOver = false;  // the engine has the chat server now, and its own screens show the characters
    std::vector<RealmCharacter> aCharacters;  // without the engine
};

// The engine's side of a session. It is set from outside, so that this file does without the engine.
struct EngineLink {
    bool (*pfnTakeOver)(const char* szAccount) = nullptr;  // once BNET is open; from then on nobody else receives from it
    void (*pfnLetGo)() = nullptr;                          // the engine's connections and readers, before any channel closes
};
void SetEngineLink(const EngineLink& tLink);

// Abstract seam that RealmScreens talks to. Plugged into xplay/stub or xplay/ffi when D2_XPLAY is linked.
class IBackend {
public:
    virtual ~IBackend() = default;

    // Session lifecycle around RealmLink::SetActive (contracts/ABI.md section 5).
    virtual bool OpenSession() = 0;
    virtual void CloseSession() = 0;
    virtual int32_t LastOpenError() const { return XP_OK; }

    // Sign-in methods supported by this build (bitmask from xp_sign_in_methods).
    virtual uint32_t SignInMethods() const = 0;
    bool SupportsSignInMethod(uint32_t nMethod) const {
        return nMethod < 32 && (SignInMethods() & (1u << nMethod)) != 0;
    }

    // Owner login file is NEVER looked for before the player explicitly presses the Choose File button.
    virtual bool PickOwnerFile(std::string* psPathOut) = 0;
    virtual bool HasSavedLogin(std::string* psAccountOut = nullptr) const = 0;
    virtual std::string SourceOfferUrl() const = 0;
    virtual std::string BuildInfo() const = 0;

    // Start async auth calls. Implementers MUST NOT log, save in plain text, or copy secrets to clipboard.
    virtual void StartSavedLogin() = 0;
    virtual void StartAccountPassword(const std::string& sAccount, const std::string& sPassword) = 0;
    virtual void StartLinkCode(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sDeviceLabel) = 0;
    virtual void StartInviteRedeem(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sAccount,
                                   const std::string& sDeviceLabel) = 0;
    virtual void StartOwnerFile(const std::string& sFilePath, const std::string& sAccount, const std::string& sPassword) = 0;
    virtual void SignOut() = 0;
    virtual void Cancel() = 0;

    // Poll async state once per frame.
    virtual AuthResult Poll() = 0;

    // Character selection check (also enforced locally by WarlockPolicy).
    virtual RealmWords::RealmError SelectCharacter(const RealmCharacter& tChar) = 0;

    // Active realm session state (for in-game RealmBoxes / EscMenu).
    virtual bool IsInRealmGame() const = 0;
    virtual std::string CurrentAccount() const = 0;
    virtual std::string CurrentRealmName() const = 0;
    virtual RealmWords::RealmError PollInGameError() = 0;
    virtual int32_t PollInGameXpReason() { return XP_REASON_NONE; }
    virtual void LeaveRealmGame() = 0;
};

// Lightweight fake backend for unit tests and pre-stub UI development.
class FakeBackend final : public IBackend {
public:
    FakeBackend();

    void SetPickedOwnerFile(std::string sPath) { m_sPickedOwnerFile = std::move(sPath); }
    void SetSavedLogin(bool bHas, std::string sAccount = "Wanderer") {
        m_bHasSavedLogin = bHas;
        m_sSavedAccount = std::move(sAccount);
    }
    void SetSourceOfferUrl(std::string sUrl) { m_sSourceUrl = std::move(sUrl); }
    void SetBuildInfo(std::string sInfo) { m_sBuildInfo = std::move(sInfo); }
    void SetSignInMethods(uint32_t nMask) { m_nSignInMethods = nMask; }
    void SetLastOpenError(int32_t nErr) { m_nLastOpenError = nErr; }
    void SetNextError(RealmWords::RealmError eError) {
        m_eNextError = eError;
        m_nNextXpReason = 0;
        m_nNextXpDetail = 0;
    }
    void SetNextXpReason(int32_t nReason, uint32_t nDetail = 0) {
        m_nNextXpReason = nReason;
        m_nNextXpDetail = nDetail;
        m_eNextError = RealmWords::RealmErrorFromXpReason(nReason);
    }
    void SetDelayPolls(int nPolls) { m_nDelayPolls = nPolls; }
    void SetCharacters(std::vector<RealmCharacter> aChars) { m_aChars = std::move(aChars); }
    void SetInRealmGame(bool bInGame, std::string sAccount = "Wanderer", std::string sRealm = "Median XL Realm");
    void SetInGameError(RealmWords::RealmError eError) { m_eInGameError = eError; }
    void SetInGameXpReason(int32_t nReason) {
        m_nInGameXpReason = nReason;
        m_eInGameError = RealmWords::RealmErrorFromXpReason(nReason);
    }

    // Inspection for tests (note: stores ONLY counts/non-secret metadata, never raw secrets!).
    int AccountCallCount() const { return m_nAccountCalls; }
    int LinkCallCount() const { return m_nLinkCalls; }
    int InviteCallCount() const { return m_nInviteCalls; }
    int OwnerCallCount() const { return m_nOwnerCalls; }
    int PickFileCallCount() const { return m_nPickFileCalls; }
    int CancelCallCount() const { return m_nCancelCalls; }
    bool IsSessionOpen() const { return m_bSessionOpen; }
    const std::string& LastAccountSubmitted() const { return m_sLastAccount; }
    const std::vector<std::string>& AuditLog() const { return m_aAuditLog; }

    bool OpenSession() override;
    void CloseSession() override;
    int32_t LastOpenError() const override { return m_nLastOpenError; }
    uint32_t SignInMethods() const override { return m_nSignInMethods; }
    bool PickOwnerFile(std::string* psPathOut) override;
    bool HasSavedLogin(std::string* psAccountOut = nullptr) const override;
    std::string SourceOfferUrl() const override {
        return m_sSourceUrl.empty() ? RealmWords::ConfiguredSourceUrl() : m_sSourceUrl;
    }
    std::string BuildInfo() const override { return m_sBuildInfo; }
    void StartSavedLogin() override;
    void StartAccountPassword(const std::string& sAccount, const std::string& sPassword) override;
    void StartLinkCode(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sDeviceLabel) override;
    void StartInviteRedeem(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sAccount,
                           const std::string& sDeviceLabel) override;
    void StartOwnerFile(const std::string& sFilePath, const std::string& sAccount, const std::string& sPassword) override;
    void SignOut() override;
    void Cancel() override;
    AuthResult Poll() override;
    RealmWords::RealmError SelectCharacter(const RealmCharacter& tChar) override;

    bool IsInRealmGame() const override { return m_bInGame; }
    std::string CurrentAccount() const override { return m_sAccount; }
    std::string CurrentRealmName() const override { return m_sRealmName; }
    RealmWords::RealmError PollInGameError() override;
    int32_t PollInGameXpReason() override;
    void LeaveRealmGame() override;

private:
    bool m_bSessionOpen = false;
    std::string m_sPickedOwnerFile;
    bool m_bHasSavedLogin = false;
    std::string m_sSavedAccount;
    std::string m_sSourceUrl;
    std::string m_sBuildInfo = "fake-local";
    uint32_t m_nSignInMethods = (1u << XP_SIGN_IN_SAVED) | (1u << XP_SIGN_IN_INVITE) | (1u << XP_SIGN_IN_LINK_CODE) |
                                (1u << XP_SIGN_IN_OWNER_FILE);
    int32_t m_nLastOpenError = XP_OK;
    RealmWords::RealmError m_eNextError = RealmWords::RealmError::None;
    int32_t m_nNextXpReason = 0;
    uint32_t m_nNextXpDetail = 0;
    RealmWords::RealmError m_eInGameError = RealmWords::RealmError::None;
    int32_t m_nInGameXpReason = XP_REASON_NONE;
    int m_nDelayPolls = 0;
    int m_nPollsLeft = 0;
    bool m_bPending = false;
    bool m_bInGame = false;
    std::string m_sAccount;
    std::string m_sRealmName = "Median XL Realm";
    std::string m_sLastAccount;
    std::vector<RealmCharacter> m_aChars;
    std::vector<std::string> m_aAuditLog;
    int m_nAccountCalls = 0;
    int m_nLinkCalls = 0;
    int m_nInviteCalls = 0;
    int m_nOwnerCalls = 0;
    int m_nPickFileCalls = 0;
    int m_nCancelCalls = 0;
};

// C-ABI function table matching xplay/include/d2_xplay_client.h.
// Allows XplayBackend to talk to d2_xplay (stub or Rust) and be unit-tested cleanly against a scripted C-ABI mock.
struct XpApi {
    uint32_t (XP_CALL *abi_version)(void) = nullptr;
    const char* (XP_CALL *build_info)(void) = nullptr;
    int32_t (XP_CALL *open)(const xp_config*) = nullptr;
    int32_t (XP_CALL *close)(void) = nullptr;
    uint32_t (XP_CALL *sign_in_methods)(void) = nullptr;
    int32_t (XP_CALL *sign_in)(const xp_sign_in_request*) = nullptr;
    int32_t (XP_CALL *signed_in)(xp_login_info*) = nullptr;
    int32_t (XP_CALL *saved_login)(xp_login_info*) = nullptr;
    int32_t (XP_CALL *sign_out)(void) = nullptr;
    int32_t (XP_CALL *get_channel)(int32_t, xp_channel_info*) = nullptr;
    int32_t (XP_CALL *close_channel)(int32_t) = nullptr;

    static XpApi DefaultLinked();  // Populated when d2_xplay is linked, null pointers otherwise.
};

struct XplayConfig {
    std::string sHost;
    std::string sServerName;
    std::vector<uint8_t> aTrust;
    uint32_t nTrustKind = XP_TRUST_FINGERPRINT;
    std::string sDataDir;
    std::string sClientVersion;
    std::string sSourceOfferUrl;
};

bool ParseFingerprintHex(const std::string& sHex, std::vector<uint8_t>* pOut);
bool IsAllZeroTrust(const std::vector<uint8_t>& aTrust);
bool IsPlaceholderHost(const std::string& sHost);
bool IsPlaceholderVersion(const std::string& sVersion);
std::string DefaultLoginSubdir(const std::string& sAppDir);
bool EnsurePrivateLoginDir(const std::string& sDir);
bool ReadOwnerFileUnbuffered(const std::string& sFilePath, std::vector<uint8_t>* pOut);
XplayConfig BuildXplayConfig(const std::string& sBuildHost, const std::string& sBuildTrustHex,
                             const std::string& sBuildVersion, const char* szEnvHost, bool bReleaseBuild,
                             const std::string& sDataDir, const std::string& sSourceUrl);

// Real C-ABI backend speaking xplay/include/d2_xplay_client.h (works with both xplay/stub and xplay/ffi).
class XplayBackend final : public IBackend {
public:
    XplayBackend(XpApi tApi, XplayConfig tConfig);
    ~XplayBackend() override;

    bool OpenSession() override;
    void CloseSession() override;
    int32_t LastOpenError() const override { return m_nLastOpenError; }
    uint32_t SignInMethods() const override;
    bool PickOwnerFile(std::string* psPathOut) override;
    bool HasSavedLogin(std::string* psAccountOut = nullptr) const override;
    std::string SourceOfferUrl() const override {
        return m_tConfig.sSourceOfferUrl.empty() ? RealmWords::ConfiguredSourceUrl() : m_tConfig.sSourceOfferUrl;
    }
    std::string BuildInfo() const override;

    void StartSavedLogin() override;
    void StartAccountPassword(const std::string& sAccount, const std::string& sPassword) override;
    void StartLinkCode(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sDeviceLabel) override;
    void StartInviteRedeem(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sAccount,
                           const std::string& sDeviceLabel) override;
    void StartOwnerFile(const std::string& sFilePath, const std::string& sAccount, const std::string& sPassword) override;
    void SignOut() override;
    void Cancel() override;
    AuthResult Poll() override;
    RealmWords::RealmError SelectCharacter(const RealmCharacter& tChar) override;

    bool IsInRealmGame() const override;
    std::string CurrentAccount() const override { return m_sAccount; }
    std::string CurrentRealmName() const override { return m_sRealmName; }
    RealmWords::RealmError PollInGameError() override;
    int32_t PollInGameXpReason() override;
    void LeaveRealmGame() override;

private:
    enum class AuthStage {
        Idle,
        BnetOpening,
        ImmediateError,
    };

    static std::string EncodeCrockford(const uint8_t* pBytes, size_t nLen);
    bool EnsureOpen();
    void PrepareSignInChannel();
    void FailImmediately(int32_t nXpReason, RealmWords::RealmError eError = RealmWords::RealmError::None);

    XpApi m_tApi;
    XplayConfig m_tConfig;
    bool m_bOpen = false;
    int32_t m_nLastOpenError = XP_OK;
    AuthStage m_eStage = AuthStage::Idle;
    int32_t m_nImmediateReason = XP_REASON_NONE;
    RealmWords::RealmError m_eImmediateError = RealmWords::RealmError::None;
    uint32_t m_nLastGameOpened = 0;
    int32_t m_nLastGameError = XP_REASON_NONE;
    std::string m_sAccount;
    std::string m_sRealmName = "Median XL Realm";
};

// Active backend pointer (defaults to XplayBackend when D2_XPLAY is linked, else FakeBackend).
IBackend& ActiveBackend();
void SetBackend(IBackend* pBackend);  // nullptr resets to default backend

}  // namespace D2Launch::Src::RealmBackend
