// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Source/D2Launch/Src/RealmWords.h"
#include "xplay/include/d2_xplay_client.h"

namespace D2Launch::Src::RealmBackend {

struct RealmCharacter {
    std::string sName;
    int nClassId = 0;  // 0..6 classic/expansion, 7 = Warlock (unplayable on 1.14d)
    int nLevel = 1;
    bool bHardcore = false;
    bool bExpansion = true;
    bool bDead = false;
};

struct AuthResult {
    bool bDone = false;
    RealmWords::RealmError eError = RealmWords::RealmError::None;
    int32_t nXpReason = 0;
    uint32_t nXpDetail = 0;
    std::string sAccount;
    bool bEngineTookOver = false;
    std::vector<RealmCharacter> aCharacters;
};

// Engine hooks injected from outside so RealmBackend stays decoupled from engine globals.
struct EngineLink {
    bool (*pfnTakeOver)(const char* szAccount) = nullptr;
    void (*pfnLetGo)() = nullptr;
};
void SetEngineLink(const EngineLink& tLink);

class IBackend {
public:
    virtual ~IBackend() = default;

    virtual bool OpenSession() = 0;
    virtual void CloseSession() = 0;
    virtual int32_t LastOpenError() const { return XP_OK; }

    virtual std::string LastUsername() const = 0;
    virtual std::string SourceOfferUrl() const = 0;
    virtual std::string BuildInfo() const = 0;

    // Implementers must never log, persist, or copy plaintext passwords.
    virtual void StartSignIn(const std::string& sAccount, const std::string& sPassword) = 0;
    virtual void StartCreateAccount(const std::string& sAccount, const std::string& sPassword) = 0;
    virtual void SignOut() = 0;
    virtual void Cancel() = 0;

    virtual AuthResult Poll() = 0;
    virtual RealmWords::RealmError SelectCharacter(const RealmCharacter& tChar) = 0;

    virtual bool IsInRealmGame() const = 0;
    virtual std::string CurrentAccount() const = 0;
    virtual std::string CurrentRealmName() const = 0;
    virtual RealmWords::RealmError PollInGameError() = 0;
    virtual int32_t PollInGameXpReason() { return XP_REASON_NONE; }
    virtual void LeaveRealmGame() = 0;
};

class FakeBackend final : public IBackend {
public:
    FakeBackend();

    void SetLastUsername(std::string sAccount) { m_sLastUsername = std::move(sAccount); }
    void SetSourceOfferUrl(std::string sUrl) { m_sSourceUrl = std::move(sUrl); }
    void SetBuildInfo(std::string sInfo) { m_sBuildInfo = std::move(sInfo); }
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

    int SignInCallCount() const { return m_nSignInCalls; }
    int CreateAccountCallCount() const { return m_nCreateCalls; }
    int CancelCallCount() const { return m_nCancelCalls; }
    bool IsSessionOpen() const { return m_bSessionOpen; }
    const std::string& LastAccountSubmitted() const { return m_sLastAccount; }
    const std::vector<std::string>& AuditLog() const { return m_aAuditLog; }

    bool OpenSession() override;
    void CloseSession() override;
    int32_t LastOpenError() const override { return m_nLastOpenError; }
    std::string LastUsername() const override { return m_sLastUsername; }
    std::string SourceOfferUrl() const override {
        return m_sSourceUrl.empty() ? RealmWords::ConfiguredSourceUrl() : m_sSourceUrl;
    }
    std::string BuildInfo() const override { return m_sBuildInfo; }
    void StartSignIn(const std::string& sAccount, const std::string& sPassword) override;
    void StartCreateAccount(const std::string& sAccount, const std::string& sPassword) override;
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
    std::string m_sLastUsername;
    std::string m_sSourceUrl;
    std::string m_sBuildInfo = "fake-local";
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
    int m_nSignInCalls = 0;
    int m_nCreateCalls = 0;
    int m_nCancelCalls = 0;
};

// C-ABI v3 function table matching xplay/include/d2_xplay_client.h.
struct XpApi {
    uint32_t (XP_CALL *abi_version)(void) = nullptr;
    const char* (XP_CALL *build_info)(void) = nullptr;
    int32_t (XP_CALL *open)(const xp_config*) = nullptr;
    int32_t (XP_CALL *close)(void) = nullptr;
    int32_t (XP_CALL *sign_in)(const xp_credentials*) = nullptr;
    int32_t (XP_CALL *create_account)(const xp_credentials*) = nullptr;
    int32_t (XP_CALL *signed_in)(xp_login_info*) = nullptr;
    int32_t (XP_CALL *sign_out)(void) = nullptr;
    int32_t (XP_CALL *get_channel)(int32_t, xp_channel_info*) = nullptr;
    int32_t (XP_CALL *close_channel)(int32_t) = nullptr;

    static XpApi DefaultLinked();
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
const char* ReleaseBuildMarker();
std::string DefaultLoginSubdir(const std::string& sAppDir);
bool EnsurePrivateLoginDir(const std::string& sDir);
std::string LoadLastUsername(const std::string& sDataDir);
bool SaveLastUsername(const std::string& sDataDir, const std::string& sUsername);
XplayConfig BuildXplayConfig(const std::string& sBuildHost, const std::string& sBuildTrustHex,
                             const std::string& sBuildVersion, const char* szEnvHost, bool bReleaseBuild,
                             const std::string& sDataDir, const std::string& sSourceUrl, const char* szEnvTrust = nullptr);

class XplayBackend final : public IBackend {
public:
    XplayBackend(XpApi tApi, XplayConfig tConfig);
    ~XplayBackend() override;

    bool OpenSession() override;
    void CloseSession() override;
    int32_t LastOpenError() const override { return m_nLastOpenError; }
    std::string LastUsername() const override;
    std::string SourceOfferUrl() const override {
        return m_tConfig.sSourceOfferUrl.empty() ? RealmWords::ConfiguredSourceUrl() : m_tConfig.sSourceOfferUrl;
    }
    std::string BuildInfo() const override;

    void StartSignIn(const std::string& sAccount, const std::string& sPassword) override;
    void StartCreateAccount(const std::string& sAccount, const std::string& sPassword) override;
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

    bool EnsureOpen();
    void PrepareSignInChannel();
    void StartCredentials(const std::string& sAccount, const std::string& sPassword, bool bCreate);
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

IBackend& ActiveBackend();
void SetBackend(IBackend* pBackend);

}  // namespace D2Launch::Src::RealmBackend
