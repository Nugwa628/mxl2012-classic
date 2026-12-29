// SPDX-License-Identifier: AGPL-3.0-or-later
// Realm backend interface and local fake implementation (used until client/xplay/stub lands).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Source/D2Launch/Src/RealmWords.h"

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
    std::string sAccount;
    std::vector<RealmCharacter> aCharacters;
};

// Abstract seam that RealmScreens talks to. Replaced by StubRealmBackend once client/xplay/stub lands.
class IBackend {
public:
    virtual ~IBackend() = default;

    // Auto-discovery of owner login file on desktop (never reads user's real file in tests).
    virtual bool HasAutoOwnerFile() const = 0;
    virtual std::string SourceOfferUrl() const = 0;

    // Start async auth calls. Implementers MUST NOT log, save in plain text, or copy secrets to clipboard.
    virtual void StartLinkCode(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sDeviceLabel) = 0;
    virtual void StartInviteRedeem(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sAccount,
                                   const std::string& sDeviceLabel) = 0;
    virtual void StartOwnerFile(const std::string& sFilePath, const std::string& sAccount, const std::string& sPassword) = 0;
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
    virtual void LeaveRealmGame() = 0;
};

// Lightweight fake backend for unit tests and pre-stub UI development.
class FakeBackend final : public IBackend {
public:
    FakeBackend();

    void SetAutoOwnerFile(bool bHas) { m_bAutoOwnerFile = bHas; }
    void SetSourceOfferUrl(std::string sUrl) { m_sSourceUrl = std::move(sUrl); }
    void SetNextError(RealmWords::RealmError eError) { m_eNextError = eError; }
    void SetDelayPolls(int nPolls) { m_nDelayPolls = nPolls; }
    void SetCharacters(std::vector<RealmCharacter> aChars) { m_aChars = std::move(aChars); }
    void SetInRealmGame(bool bInGame, std::string sAccount = "Wanderer", std::string sRealm = "Median XL Realm");
    void SetInGameError(RealmWords::RealmError eError) { m_eInGameError = eError; }

    // Inspection for tests (note: stores ONLY counts/non-secret metadata, never raw secrets!).
    int LinkCallCount() const { return m_nLinkCalls; }
    int InviteCallCount() const { return m_nInviteCalls; }
    int OwnerCallCount() const { return m_nOwnerCalls; }
    int CancelCallCount() const { return m_nCancelCalls; }
    const std::string& LastAccountSubmitted() const { return m_sLastAccount; }
    const std::vector<std::string>& AuditLog() const { return m_aAuditLog; }

    bool HasAutoOwnerFile() const override { return m_bAutoOwnerFile; }
    std::string SourceOfferUrl() const override { return m_sSourceUrl; }
    void StartLinkCode(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sDeviceLabel) override;
    void StartInviteRedeem(const uint8_t* pCodeBytes, size_t nCodeLen, const std::string& sAccount,
                           const std::string& sDeviceLabel) override;
    void StartOwnerFile(const std::string& sFilePath, const std::string& sAccount, const std::string& sPassword) override;
    void Cancel() override;
    AuthResult Poll() override;
    RealmWords::RealmError SelectCharacter(const RealmCharacter& tChar) override;

    bool IsInRealmGame() const override { return m_bInGame; }
    std::string CurrentAccount() const override { return m_sAccount; }
    std::string CurrentRealmName() const override { return m_sRealmName; }
    RealmWords::RealmError PollInGameError() override;
    void LeaveRealmGame() override;

private:
    bool m_bAutoOwnerFile = false;
    std::string m_sSourceUrl;
    RealmWords::RealmError m_eNextError = RealmWords::RealmError::None;
    RealmWords::RealmError m_eInGameError = RealmWords::RealmError::None;
    int m_nDelayPolls = 0;
    int m_nPollsLeft = 0;
    bool m_bPending = false;
    bool m_bInGame = false;
    std::string m_sAccount;
    std::string m_sRealmName = "Median XL Realm";
    std::string m_sLastAccount;
    std::vector<RealmCharacter> m_aChars;
    std::vector<std::string> m_aAuditLog;
    int m_nLinkCalls = 0;
    int m_nInviteCalls = 0;
    int m_nOwnerCalls = 0;
    int m_nCancelCalls = 0;
};

// Active backend pointer (defaults to an internal FakeBackend until wired to xplay stub).
IBackend& ActiveBackend();
void SetBackend(IBackend* pBackend);  // nullptr resets to default fake

}  // namespace D2Launch::Src::RealmBackend
