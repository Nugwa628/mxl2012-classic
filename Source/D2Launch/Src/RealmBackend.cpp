// SPDX-License-Identifier: AGPL-3.0-or-later
// Realm backend fake implementation (until client/xplay/stub lands).
#include "Source/D2Launch/Src/RealmBackend.h"

#include <utility>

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
    }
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
    if (tRes.eError == RealmWords::RealmError::None) {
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
    return e;
}

void FakeBackend::LeaveRealmGame() {
    m_bInGame = false;
    m_eInGameError = RealmWords::RealmError::None;
}

IBackend& ActiveBackend() {
    return gpActiveBackend ? *gpActiveBackend : DefaultFake();
}

void SetBackend(IBackend* pBackend) {
    gpActiveBackend = pBackend;
}

}  // namespace D2Launch::Src::RealmBackend
