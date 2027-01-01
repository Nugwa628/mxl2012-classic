// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Launch/Src/RealmWords.h"
#include "Source/D2Launch/Src/WarlockUnlock.h"
#include "xplay/include/d2_xplay_client.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#if defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD
#if !defined(D2_SOURCE_URL)
#error "D2_SOURCE_URL must be defined for release builds (AGPL-3.0-or-later Corresponding Source)"
#endif
static_assert(sizeof(D2_SOURCE_URL) > sizeof("https://"),
              "D2_SOURCE_URL must be a valid URL for release builds");
#endif

namespace D2Launch::Src::RealmWords {

namespace {

std::string Lowercase(const std::string& s) {
    std::string sOut;
    sOut.reserve(s.size());
    for (unsigned char c : s) {
        sOut.push_back(static_cast<char>(std::tolower(c)));
    }
    return sOut;
}

bool ContainsWord(const std::string& sHaystackLower, const char* szWord) {
    const size_t nLen = std::strlen(szWord);
    size_t nPos = 0;
    while ((nPos = sHaystackLower.find(szWord, nPos)) != std::string::npos) {
        const bool bLeftOk = nPos == 0 || !std::isalnum(static_cast<unsigned char>(sHaystackLower[nPos - 1]));
        const bool bRightOk = (nPos + nLen == sHaystackLower.size()) ||
                              !std::isalnum(static_cast<unsigned char>(sHaystackLower[nPos + nLen]));
        if (bLeftOk && bRightOk) {
            return true;
        }
        nPos += nLen;
    }
    return false;
}

const char* DeviceWord(Platform ePlatform) {
    return ePlatform == Platform::Phone ? "phone" : "computer";
}

}  // namespace

void SecureZero(void* pData, size_t nBytes) {
    if (!pData || nBytes == 0) {
        return;
    }
    volatile uint8_t* p = static_cast<volatile uint8_t*>(pData);
    for (size_t i = 0; i < nBytes; ++i) {
        p[i] = 0;
    }
}

void SecureClearString(std::string& sSecret) {
    if (!sSecret.empty()) {
        SecureZero(&sSecret[0], sSecret.size());
        sSecret.clear();
    }
}

std::string RedactForLog(const std::string& sMaybeSecret) {
    return sMaybeSecret.empty() ? "" : "<redacted>";
}

SecretInput::SecretInput(int nMaxLen) : m_nMaxLen((std::max)(0, nMaxLen)) {
    m_sValue.reserve(static_cast<size_t>(m_nMaxLen));
}

SecretInput::SecretInput(SecretInput&& tOther) noexcept : m_nMaxLen(tOther.m_nMaxLen) {
    m_sValue.reserve(static_cast<size_t>(m_nMaxLen));
    m_sValue.assign(tOther.m_sValue);
    tOther.Clear();
}

SecretInput& SecretInput::operator=(SecretInput&& tOther) noexcept {
    if (this != &tOther) {
        Clear();
        m_nMaxLen = tOther.m_nMaxLen;
        m_sValue.reserve(static_cast<size_t>(m_nMaxLen));
        m_sValue.assign(tOther.m_sValue);
        tOther.Clear();
    }
    return *this;
}

SecretInput::~SecretInput() {
    Clear();
}

bool SecretInput::Type(char c) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc < 0x20 || uc > 0x7E || Length() >= m_nMaxLen) {
        return false;
    }
    m_sValue.push_back(c);
    return true;
}

void SecretInput::Delete() {
    if (!m_sValue.empty()) {
        volatile char* pLast = &m_sValue.back();
        *pLast = '\0';
        m_sValue.pop_back();
    }
}

void SecretInput::Clear() {
    SecureClearString(m_sValue);
}

std::string SecretInput::Masked() const {
    return std::string(m_sValue.size(), '*');
}

bool IsValidAccountNameChar(char c) {
    const unsigned char uc = static_cast<unsigned char>(c);
    return std::isalnum(uc) != 0 || c == '-' || c == '_';
}

bool IsValidAccountName(const std::string& sName) {
    if (sName.empty() || sName.size() > 15) {
        return false;
    }
    if (sName.front() == '_' || sName.back() == '-') {
        return false;
    }
    return std::all_of(sName.begin(), sName.end(), IsValidAccountNameChar);
}

bool IsValidSignInAccountName(const std::string& sName) {
    if (sName.empty() || sName.size() > 31) {
        return false;
    }
    return std::all_of(sName.begin(), sName.end(), IsValidAccountNameChar);
}

bool IsValidPassword(const std::string& sPassword) {
    return !sPassword.empty() && sPassword.size() <= 64 && IsRenderableAscii(sPassword);
}

std::string AccountNameHint() {
    return "Use 1 to 15 letters, numbers, hyphens, or underscores.";
}

std::string ValidateSignIn(const std::string& sAccount, const std::string& sPassword) {
    if (sAccount.empty()) {
        return "Enter your account name.";
    }
    if (!IsValidSignInAccountName(sAccount)) {
        return "Account names use 1 to 31 letters, numbers, hyphens, or underscores.";
    }
    if (sPassword.empty()) {
        return "Enter your password.";
    }
    if (!IsValidPassword(sPassword)) {
        return "Password must be 1 to 64 standard characters.";
    }
    return "";
}

std::string ValidateCreateAccount(const std::string& sAccount, const std::string& sPassword, const std::string& sConfirm) {
    if (sAccount.empty()) {
        return "Choose an account name.";
    }
    if (!IsValidAccountName(sAccount)) {
        return AccountNameHint();
    }
    if (sPassword.empty()) {
        return "Choose a password.";
    }
    if (!IsValidPassword(sPassword)) {
        return "Password must be 1 to 64 standard characters.";
    }
    if (sConfirm.empty()) {
        return "Confirm your password.";
    }
    if (sPassword != sConfirm) {
        return "Passwords do not match.";
    }
    return "";
}

Message ErrorWords(RealmError eError, Platform ePlatform) {
    const std::string sDev = DeviceWord(ePlatform);
    switch (eError) {
        case RealmError::None:
            return {};
        case RealmError::Disabled:
            return {"Realm closed to classic clients",
                    {"This realm is not accepting classic clients right now.",
                     "Your offline characters and local saves on this " + sDev + " are unchanged."},
                    "",
                    false};
        case RealmError::BadProof:
            return {"Could not verify your session",
                    {"Your online session could not be verified.",
                     "Try signing in again."},
                    "TRY AGAIN",
                    true};
        case RealmError::AccountExists:
            return {"Name already taken",
                    {"That account name is already in use on the realm.",
                     "Choose a different account name and try again."},
                    "TRY AGAIN",
                    true};
        case RealmError::InvalidName:
            return {"Invalid account name",
                    {"That account name cannot be used.", AccountNameHint()},
                    "TRY AGAIN",
                    true};
        case RealmError::RateLimited:
            return {"Too many tries",
                    {"Too many attempts were made in a short time.",
                     "Wait a minute and try again."},
                    "TRY AGAIN",
                    true};
        case RealmError::Banned:
            return {"Account banned",
                    {"This account is not allowed to join the realm.",
                     "Your offline characters and local saves on this " + sDev + " are unchanged."},
                    "",
                    false};
        case RealmError::AccountClosed:
            return {"Account closed",
                    {"This realm account has been closed.",
                     "Your offline characters and local saves on this " + sDev + " are unchanged."},
                    "",
                    false};
        case RealmError::AccountInUse:
            return {"Already signed in",
                    {"This account is already playing on the realm elsewhere.",
                     "Leave the other game first, then try again."},
                    "TRY AGAIN",
                    true};
        case RealmError::NotAllowed:
            return {"Action not allowed",
                    {"This account cannot do that on the realm."},
                    "",
                    false};
        case RealmError::WrongPassword:
            return {"Wrong password",
                    {"That password was not accepted for this account.",
                     "Check your password and try again."},
                    "TRY AGAIN",
                    true};
        case RealmError::NoAccount:
            return {"Account not found",
                    {"No account with that name exists on the realm.",
                     "Check the spelling, or create a new account."},
                    "TRY AGAIN",
                    true};
        case RealmError::Unavailable:
        case RealmError::RealmDown:
            return {"Realm unavailable",
                    {"Could not reach the realm right now.",
                     "The realm may be down for maintenance, or you may be offline. Try again soon."},
                    "TRY AGAIN",
                    true};
        case RealmError::VersionTooOld:
            return {"Update needed",
                    {"This version of mxl2012-pocket is too old for the realm.",
                     "Install the newest version to play online. Offline play still works."},
                    "",
                    false};
        case RealmError::Disconnected:
            return {"Connection lost",
                    {"You were disconnected from the realm.",
                     "Your online characters are kept safely on the realm server."},
                    "RECONNECT",
                    true};
        case RealmError::NoRealm:
            return {"Realm not configured",
                    {"This build does not have a realm address configured.",
                     "Install an official build of mxl2012-pocket to play online."},
                    "",
                    false};
    }
    return {"Could not sign in", {"Something went wrong while contacting the realm. Try again."}, "TRY AGAIN", true};
}

RealmError RealmErrorFromXpReason(int32_t nReason) {
    switch (nReason) {
        case XP_REASON_NONE: return RealmError::None;
        case XP_REASON_CLASSIC_OFF: return RealmError::Disabled;
        case XP_REASON_CLIENT_TOO_OLD: return RealmError::VersionTooOld;
        case XP_REASON_UNAVAILABLE: return RealmError::Unavailable;
        case XP_REASON_NO_NETWORK:
        case XP_REASON_NO_ADDRESS:
        case XP_REASON_NO_ANSWER: return RealmError::RealmDown;
        case XP_REASON_LOST:
        case XP_REASON_CLOSED:
        case XP_REASON_TOO_SLOW: return RealmError::Disconnected;
        case XP_REASON_BAD_PROOF:
        case XP_REASON_SEAT_PROOF: return RealmError::BadProof;
        case XP_REASON_EXISTS: return RealmError::AccountExists;
        case XP_REASON_INVALID_NAME: return RealmError::InvalidName;
        case XP_REASON_RATE_LIMITED: return RealmError::RateLimited;
        case XP_REASON_BANNED:
        case XP_REASON_REVOKED: return RealmError::Banned;
        case XP_REASON_ACCOUNT_CLOSED: return RealmError::AccountClosed;
        case XP_REASON_IN_USE: return RealmError::AccountInUse;
        case XP_REASON_WRONG_PASSWORD: return RealmError::WrongPassword;
        case XP_REASON_NO_ACCOUNT: return RealmError::NoAccount;
        case XP_REASON_NOT_ALLOWED:
        case XP_REASON_WARLOCK:
        case XP_REASON_AREA:
        case XP_REASON_PAGE:
        case XP_REASON_NEEDS_EXPANSION: return RealmError::NotAllowed;
        default: return RealmError::RealmDown;
    }
}

Message ErrorWordsFromXpReason(int32_t nReason, uint32_t nDetail, Platform ePlatform) {
    const std::string sDev = DeviceWord(ePlatform);
    switch (nReason) {
        case XP_REASON_NONE:
            return {};
        case XP_REASON_INTERNAL:
            return {"Something went wrong",
                    {"An unexpected error stopped the online connection.",
                     "Your offline characters and local saves on this " + sDev + " are unchanged."},
                    "TRY AGAIN",
                    true};
        case XP_REASON_PROTOCOL:
        case XP_REASON_NOT_TRANSLATABLE:
            return {"Unexpected realm reply",
                    {"The realm sent something this version of mxl2012-pocket could not understand.",
                     "Look for a newer version of mxl2012-pocket, or try again later."},
                    "TRY AGAIN",
                    true};
        case XP_REASON_CLOSED:
            return {"Disconnected",
                    {"The realm closed the connection.", "Your online characters are kept safely on the realm."},
                    "TRY AGAIN",
                    true};
        case XP_REASON_LOST:
            return ErrorWords(RealmError::Disconnected, ePlatform);
        case XP_REASON_NO_NETWORK:
            return {"No internet connection",
                    {"This " + sDev + " appears to be offline.",
                     "Check your internet connection and try again."},
                    "TRY AGAIN",
                    true};
        case XP_REASON_NO_ADDRESS:
        case XP_REASON_NO_ANSWER:
        case XP_REASON_UNAVAILABLE:
            return ErrorWords(RealmError::RealmDown, ePlatform);
        case XP_REASON_CERTIFICATE:
            // ABI.md: never offer retry or continue on certificate mismatch.
            return {"Connection blocked for safety",
                    {"The realm server could not be verified as genuine.",
                     "Check your network or look for a newer version of mxl2012-pocket."},
                    "",
                    false};
        case XP_REASON_CLASSIC_OFF:
            return ErrorWords(RealmError::Disabled, ePlatform);
        case XP_REASON_CLIENT_TOO_OLD:
            return ErrorWords(RealmError::VersionTooOld, ePlatform);
        case XP_REASON_BAD_PROOF:
        case XP_REASON_SEAT_PROOF:
            return ErrorWords(RealmError::BadProof, ePlatform);
        case XP_REASON_EXISTS:
            return ErrorWords(RealmError::AccountExists, ePlatform);
        case XP_REASON_INVALID_NAME:
            return ErrorWords(RealmError::InvalidName, ePlatform);
        case XP_REASON_RATE_LIMITED: {
            Message tMsg = ErrorWords(RealmError::RateLimited, ePlatform);
            if (nDetail > 0) {
                tMsg.aParagraphs[1] = "Wait " + std::to_string(nDetail) +
                                      (nDetail == 1 ? " second" : " seconds") + " and try again.";
            }
            return tMsg;
        }
        case XP_REASON_BANNED:
            return ErrorWords(RealmError::Banned, ePlatform);
        case XP_REASON_ACCOUNT_CLOSED:
            return ErrorWords(RealmError::AccountClosed, ePlatform);
        case XP_REASON_IN_USE:
            return ErrorWords(RealmError::AccountInUse, ePlatform);
        case XP_REASON_NOT_ALLOWED:
            return ErrorWords(RealmError::NotAllowed, ePlatform);
        case XP_REASON_WRONG_PASSWORD:
            return ErrorWords(RealmError::WrongPassword, ePlatform);
        case XP_REASON_NO_ACCOUNT:
            return ErrorWords(RealmError::NoAccount, ePlatform);
        case XP_REASON_REVOKED:
            return {"Session ended",
                    {"Your online session was ended by the realm.",
                     "This happens if the account was closed or banned."},
                    "",
                    false};
        case XP_REASON_NO_ENDPOINT:
        case XP_REASON_TICKET:
            return {"Could not enter game",
                    {"The game ticket expired or was not ready.",
                     "Choose the game again from the list."},
                    "TRY AGAIN",
                    true};
        case XP_REASON_WARLOCK:
            return WarlockBlockedWords("");
        case XP_REASON_AREA:
            return {"Character location not supported",
                    {"This character is in an area that only exists in Diablo II: Resurrected.",
                     "Move the character to town in Diablo II: Resurrected first. Your character is safe."},
                    "",
                    false};
        case XP_REASON_PAGE:
            return {"Unsupported character items",
                    {"This character has items on a stash or inventory page that cannot be shown here.",
                     "Move those items in Diablo II: Resurrected first. Your character is safe."},
                    "",
                    false};
        case XP_REASON_MODS:
            return {"Different mod version",
                    {"Your installed Median XL files do not match the realm.",
                     "Install the matching Median XL version and try again."},
                    "",
                    false};
        case XP_REASON_GAME_FULL:
            return {"Game is full", {"That game already has the maximum number of players."}, "TRY AGAIN", true};
        case XP_REASON_GAME_OVER:
            return {"Game has ended", {"That game is no longer open on the realm."}, "TRY AGAIN", true};
        case XP_REASON_NEEDS_EXPANSION:
            return {"Expansion required",
                    {"That game requires the expansion, which is not available on this account."},
                    "",
                    false};
        case XP_REASON_TOO_SLOW:
            return {"Connection fell behind",
                    {"The game could not keep up with messages from the realm.",
                     "Your online character is kept safely on the realm."},
                    "TRY AGAIN",
                    true};
        default:
            // ABI.md section 7: show an unknown reason like XP_REASON_PROTOCOL.
            return ErrorWordsFromXpReason(XP_REASON_PROTOCOL, 0, ePlatform);
    }
}

std::string RefusalWords(int32_t nResult) {
    switch (nResult) {
        case 0x02:
        case 0x0a:
        case 0x0b:
        case 0x0c:
        case 0x0d: return "The realm is not available right now. Try again in a few minutes.";
        case 0x1e: return "That game name cannot be used. Choose another name.";
        case 0x1f: return "A game with that name already exists. Choose another name.";
        case 0x20: return "The realm cannot open or join games right now. Wait a minute and try again.";
        case 0x29: return "That is not the password of this game.";
        case 0x2a: return "That game does not exist any more.";
        case 0x2b: return "That game is full.";
        case 0x2c: return "The level of your character does not fit this game.";
        case 0x46: return "The realm could not find this character. Choose your character again.";
        case 0x6e: return "A Hardcore character that has died cannot play any more.";
        case 0x71: return "Hardcore characters and others cannot play in the same game.";
        case 0x73: return "Your character must finish Normal difficulty first.";
        case 0x74: return "Your character must finish Nightmare difficulty first.";
        case 0x78: return "That game is only for expansion characters.";
        case 0x79: return "That game is not for expansion characters.";
        case 0x7a: return "The realm did not allow this. Choose your character again.";
        case 0x7b: return "This character has expired on the realm.";
        case 0x7d: return "Ladder characters and others cannot play in the same game.";
        case 0x7e:
        case 0x7f: return ErrorWords(RealmError::Banned, Platform::Desktop).aParagraphs[0];
        case kNotLetIn: return "The realm did not let you in. Try again in a few minutes.";
        case kNoRealms: return "There is no realm to play on right now. Try again in a few minutes.";
        default: return "The realm did not accept this. Try again in a few minutes.";
    }
}

std::string SignInIntro(Platform ePlatform) {
    (void)ePlatform;
    return "Sign in with your Median XL realm account name and password.";
}

std::string SignInPrivacyNotice(Platform ePlatform) {
    const std::string sDev = DeviceWord(ePlatform);
    return "Your password is never saved or logged. Your offline characters on this " + sDev + " are unchanged.";
}

std::string CreateAccountIntro(Platform ePlatform) {
    (void)ePlatform;
    return "Create a new account to play online on the Median XL realm.";
}

std::string CreateAccountPrivacyNotice(Platform ePlatform) {
    const std::string sDev = DeviceWord(ePlatform);
    return "Your password is never saved or logged. Your offline characters on this " + sDev + " are unchanged.";
}

bool IsWarlockClass(int nClassId) {
    return nClassId == kWarlockClassId;
}

bool IsLockedWarlock(int nClassId) {
    return IsWarlockClass(nClassId) && !WarlockUnlocked();
}

void SanitizeWarlockAppearance(uint8_t (&abEquip1)[16], uint8_t (&abEquip2)[16]) {
    std::memset(abEquip1, 0, sizeof(abEquip1));
    std::memset(abEquip2, 0xFF, sizeof(abEquip2));
    abEquip1[1] = 1;  // Cloaked "RO  " figure (ROTNHTH.COF).
}

const char* WarlockClassNameFallback() {
    return "Warlock";
}

const char* WarlockSlotSubtitle() {
    return "Resurrected Only";
}

Message WarlockBlockedWords(const std::string& sCharName) {
    const std::string sWho = sCharName.empty() ? "This character" : sCharName;
    return {sWho + " cannot be played here",
            {"This realm does not let the classic client play Warlocks yet."},
            "",
            false};
}

bool IsValidSourceOfferUrl(const std::string& sUrl) {
    if (sUrl.size() < 10 || !IsRenderableAscii(sUrl)) {
        return false;
    }
    const bool bHttps = sUrl.rfind("https://", 0) == 0;
    const bool bHttp = sUrl.rfind("http://", 0) == 0;
    if (!bHttps && !bHttp) {
        return false;
    }
    const size_t nHostStart = bHttps ? 8 : 7;
    if (nHostStart >= sUrl.size() || sUrl[nHostStart] == '/' || sUrl[nHostStart] == ' ') {
        return false;
    }
    return sUrl.find(' ') == std::string::npos;
}

std::string ConfiguredSourceUrl() {
#if defined(D2_SOURCE_URL)
    const std::string sUrl = D2_SOURCE_URL;
    return IsValidSourceOfferUrl(sUrl) ? sUrl : "";
#else
    return "";
#endif
}

#if !((defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD) || (defined(D2_HAS_VALID_SOURCE_URL) && D2_HAS_VALID_SOURCE_URL))
const char* UnconfiguredSourceMarker() {
    return "UNCONFIGURED-SOURCE-URL: not for release (set -DD2_SOURCE_URL)";
}
#endif

bool IsBuildReleasable() {
    const bool bOk = IsValidSourceOfferUrl(ConfiguredSourceUrl());
#if !((defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD) || (defined(D2_HAS_VALID_SOURCE_URL) && D2_HAS_VALID_SOURCE_URL))
    if (!bOk) {
        static volatile const char* s_pMarker = UnconfiguredSourceMarker();
        (void)s_pMarker;
    }
#endif
    return bOk;
}

std::vector<std::string> LicencesAndSourceParagraphs(const std::string& sSourceUrl) {
    const std::string sEffectiveUrl = IsValidSourceOfferUrl(sSourceUrl) ? sSourceUrl : ConfiguredSourceUrl();
    std::vector<std::string> aOut;
    aOut.push_back("mxl2012-pocket - Open Source & Licenses");
    aOut.push_back("");
    aOut.push_back("This app is free software licensed under the GNU Affero General Public License, version 3 or later (AGPL-3.0-or-later).");
    aOut.push_back("");
    aOut.push_back("Corresponding Source Code:");
    aOut.push_back("Anyone who uses this app or plays on this realm may download the full source code for both at no charge:");
    aOut.push_back(sEffectiveUrl.empty() ? "Source URL not configured (test build only - not for release)." : sEffectiveUrl);
    if (sEffectiveUrl.empty()) {
        (void)IsBuildReleasable();
    }
    aOut.push_back("");
    aOut.push_back("Game Files:");
    aOut.push_back("No Diablo II or Median XL art, sounds, text, or game data are included. The app uses only the game files from your own install.");
    aOut.push_back("");
    aOut.push_back("Third-Party Software:");
    aOut.push_back("Built with SDL3 (zlib license), Mbed TLS (Apache-2.0 or GPL-2.0), and Rust networking libraries (MIT or Apache-2.0).");
    aOut.push_back("");
    aOut.push_back("GNU Affero General Public License v3.0 Summary:");
    aOut.push_back("You may run, study, share, and modify this software. If you run a modified version on a network server, players interacting with it must be offered the full Corresponding Source code under AGPL-3.0-or-later.");
    aOut.push_back("This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY.");
    return aOut;
}

bool IsRenderableAscii(const std::string& sText) {
    for (unsigned char c : sText) {
        if (c < 0x20 || c > 0x7E) {
            return false;
        }
    }
    return true;
}

bool ContainsTouchOrPhoneWord(const std::string& sText) {
    const std::string sLow = Lowercase(sText);
    static const char* const kWords[] = {
        "phone", "touch", "tap", "tapping", "swipe", "finger", "screen keyboard", "show keyboard",
    };
    for (const char* sz : kWords) {
        if (ContainsWord(sLow, sz)) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> WrapLines(const std::string& sText, int nMaxWidth,
                                   const std::function<int(const std::string&)>& fnWidth) {
    std::vector<std::string> aLines;
    if (sText.empty()) {
        aLines.push_back("");
        return aLines;
    }
    size_t nFrom = 0;
    while (nFrom < sText.size()) {
        size_t nTo = sText.size();
        while (nTo > nFrom + 1 && fnWidth(sText.substr(nFrom, nTo - nFrom)) > nMaxWidth) {
            const size_t nSpace = sText.rfind(' ', nTo - 1);
            if (nSpace != std::string::npos && nSpace > nFrom) {
                nTo = nSpace;
            } else {
                nTo--;
            }
        }
        aLines.push_back(sText.substr(nFrom, nTo - nFrom));
        nFrom = nTo + (nTo < sText.size() && sText[nTo] == ' ' ? 1 : 0);
    }
    return aLines;
}

std::string FitInputTail(const std::string& sText, int nMaxWidth,
                         const std::function<int(const std::string&)>& fnWidth) {
    if (sText.empty() || nMaxWidth <= 0) {
        return "";
    }
    if (fnWidth(sText) <= nMaxWidth) {
        return sText;
    }
    for (size_t i = 1; i < sText.size(); ++i) {
        if ((static_cast<unsigned char>(sText[i]) & 0xC0) == 0x80) {
            continue;
        }
        std::string sTail = sText.substr(i);
        if (fnWidth(sTail) <= nMaxWidth) {
            return sTail;
        }
    }
    return "";
}

bool RectsOverlap(const Rect& a, const Rect& b) {
    return a.nX < b.nX + b.nWidth && b.nX < a.nX + a.nWidth && a.nY < b.nY + b.nHeight && b.nY < a.nY + a.nHeight;
}

SignInLayout BuildSignInLayout(Platform ePlatform) {
    SignInLayout t;
    t.rcPanel = kWholePanel;
    t.rcAccountField = {250, 152, 470, 42};
    t.rcPasswordField = {250, 210, 470, 42};
    t.rcStatus = {56, 264, 688, 32};
    t.rcCreateAccount = {240, 308, 320, 42};
    t.bHasKeyboardToggle = (ePlatform == Platform::Phone);
    if (t.bHasKeyboardToggle) {
        t.rcKeyboardToggle = {260, 364, 280, 40};
        t.rcPrivacy = {56, 420, 688, 64};
    } else {
        t.rcPrivacy = {56, 384, 688, 64};
    }
    t.rcBack = kBackButton;
    t.rcLicences = kMidButton;
    t.rcSignIn = kNextButton;
    return t;
}

CreateAccountLayout BuildCreateAccountLayout(Platform ePlatform) {
    CreateAccountLayout t;
    t.rcPanel = kWholePanel;
    t.rcAccountField = {270, 140, 450, 42};
    t.rcPasswordField = {270, 196, 450, 42};
    t.rcConfirmField = {270, 252, 450, 42};
    t.rcStatus = {56, 306, 688, 36};
    t.bHasKeyboardToggle = (ePlatform == Platform::Phone);
    if (t.bHasKeyboardToggle) {
        t.rcKeyboardToggle = {260, 354, 280, 40};
        t.rcPrivacy = {56, 408, 688, 64};
    } else {
        t.rcPrivacy = {56, 376, 688, 64};
    }
    t.rcBack = kBackButton;
    t.rcCreate = kNextButton;
    return t;
}

CharListLayout BuildCharListLayout() {
    CharListLayout t;
    for (int i = 0; i < 4; ++i) {
        t.aRows[i] = {kRowX, 78 + i * 82, kRowWidth, 76};
    }
    t.rcDetailPanel = {kRowX, 412, kRowWidth, 110};
    t.rcBack = kBackButton;
    t.rcSignOut = kMidButton;
    t.rcPlay = kNextButton;
    return t;
}

LicencesLayout BuildLicencesLayout() {
    LicencesLayout t;
    t.rcTextPanel = {kRowX, 78, kRowWidth - kArrowWidth - 6, 446};
    const int nScrollX = kRowX + kRowWidth - kArrowWidth;
    t.rcUp = {nScrollX, 78, kArrowWidth, 220};
    t.rcDown = {nScrollX, 304, kArrowWidth, 220};
    t.rcBack = kBackButton;
    return t;
}

WaitLayout BuildWaitLayout() {
    WaitLayout t;
    t.rcPanel = {150, 200, 500, 170};
    t.rcCancel = {264, 400, 272, kButtonHeight};
    return t;
}

std::vector<Rect> LayoutRects(const SignInLayout& t) {
    std::vector<Rect> a = {t.rcAccountField, t.rcPasswordField, t.rcStatus, t.rcCreateAccount};
    if (t.bHasKeyboardToggle) a.push_back(t.rcKeyboardToggle);
    a.push_back(t.rcPrivacy);
    a.push_back(t.rcBack);
    a.push_back(t.rcLicences);
    a.push_back(t.rcSignIn);
    return a;
}

std::vector<Rect> LayoutRects(const CreateAccountLayout& t) {
    std::vector<Rect> a = {t.rcAccountField, t.rcPasswordField, t.rcConfirmField, t.rcStatus};
    if (t.bHasKeyboardToggle) a.push_back(t.rcKeyboardToggle);
    a.push_back(t.rcPrivacy);
    a.push_back(t.rcBack);
    a.push_back(t.rcCreate);
    return a;
}

std::vector<Rect> LayoutRects(const CharListLayout& t) {
    return {t.aRows[0], t.aRows[1], t.aRows[2], t.aRows[3], t.rcDetailPanel, t.rcBack, t.rcSignOut, t.rcPlay};
}

std::vector<Rect> LayoutRects(const LicencesLayout& t) {
    return {t.rcTextPanel, t.rcUp, t.rcDown, t.rcBack};
}

std::vector<Rect> LayoutRects(const WaitLayout& t) {
    return {t.rcPanel, t.rcCancel};
}

ErrorFollowUp ErrorFollowUpForResult(RealmError eError, int32_t nXpReason, Platform ePlatform) {
    if (eError == RealmError::NoRealm) {
        return {ScreenAction::None, ScreenAction::ReturnToTitle};
    }
    const Message tMsg = nXpReason != XP_REASON_NONE ? ErrorWordsFromXpReason(nXpReason, 0, ePlatform)
                                                     : ErrorWords(eError, ePlatform);
    if (!tMsg.bCanRetry || tMsg.sPrimaryButton.empty()) {
        return {ScreenAction::None, ScreenAction::RetryCurrent};
    }
    return {ScreenAction::RetryCurrent, ScreenAction::RetryCurrent};
}

}  // namespace D2Launch::Src::RealmWords
