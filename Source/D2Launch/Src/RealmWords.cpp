// SPDX-License-Identifier: AGPL-3.0-or-later
// Realm menus: pure wording, Crockford codes, secret hygiene, Warlock policy, and screen navigation state.
#include "Source/D2Launch/Src/RealmWords.h"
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

int CrockfordValue(char c) {
    const unsigned char uc = static_cast<unsigned char>(c);
    const char u = static_cast<char>(std::toupper(uc));
    if (u >= '0' && u <= '9') {
        return u - '0';
    }
    if (u == 'O') {
        return 0;
    }
    if (u == 'I' || u == 'L') {
        return 1;
    }
    static constexpr const char kAlphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    const char* p = std::strchr(kAlphabet, u);
    if (!p || u == 'U') {
        return -1;
    }
    return static_cast<int>(p - kAlphabet);
}

char CrockfordCanonical(char c) {
    const int nVal = CrockfordValue(c);
    if (nVal < 0) {
        return '\0';
    }
    static constexpr const char kAlphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    return kAlphabet[nVal];
}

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

// ---- secret hygiene ----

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

// ---- Crockford Base32 code input ----

CodeInput::CodeInput(Kind eKind) : m_eKind(eKind) {
    m_sChars.reserve(static_cast<size_t>(ExpectedLength()));
}

CodeInput::CodeInput(CodeInput&& tOther) noexcept : m_eKind(tOther.m_eKind) {
    m_sChars.reserve(static_cast<size_t>(ExpectedLength()));
    m_sChars.assign(tOther.m_sChars);
    tOther.Clear();
}

CodeInput& CodeInput::operator=(CodeInput&& tOther) noexcept {
    if (this != &tOther) {
        Clear();
        m_eKind = tOther.m_eKind;
        m_sChars.reserve(static_cast<size_t>(ExpectedLength()));
        m_sChars.assign(tOther.m_sChars);
        tOther.Clear();
    }
    return *this;
}

CodeInput::~CodeInput() {
    Clear();
}

int CodeInput::ExpectedLength() const {
    return m_eKind == Kind::LinkCode ? 8 : 16;
}

int CodeInput::RawByteLength() const {
    return m_eKind == Kind::LinkCode ? 5 : 10;
}

bool CodeInput::Type(char c) {
    if (c == ' ' || c == '-') {
        return true;  // Separators are silently ignored during typing/pasting
    }
    if (Length() >= ExpectedLength()) {
        return false;
    }
    const char cCanon = CrockfordCanonical(c);
    if (cCanon == '\0') {
        return false;
    }
    m_sChars.push_back(cCanon);
    return true;
}

bool CodeInput::TypeText(const std::string& sText) {
    bool bAllOk = true;
    for (char c : sText) {
        if (!Type(c)) {
            bAllOk = false;
        }
    }
    return bAllOk;
}

void CodeInput::Delete() {
    if (!m_sChars.empty()) {
        volatile char* pLast = &m_sChars.back();
        *pLast = '\0';
        m_sChars.pop_back();
    }
}

void CodeInput::Clear() {
    SecureClearString(m_sChars);
}

std::string CodeInput::Formatted() const {
    std::string sOut;
    sOut.reserve(m_sChars.size() + 3);
    for (size_t i = 0; i < m_sChars.size(); ++i) {
        if (i > 0 && (i % 4) == 0) {
            sOut.push_back('-');
        }
        sOut.push_back(m_sChars[i]);
    }
    return sOut;
}

bool CodeInput::DecodeBytes(std::vector<uint8_t>* pOut) const {
    if (!pOut || !IsComplete()) {
        return false;
    }
    const int nBytes = RawByteLength();
    std::vector<uint8_t> aResult;
    aResult.reserve(static_cast<size_t>(nBytes));
    uint32_t nBits = 0;
    int nBitCount = 0;
    for (char c : m_sChars) {
        const int nVal = CrockfordValue(c);
        if (nVal < 0) {
            if (!aResult.empty()) {
                SecureZero(aResult.data(), aResult.size());
            }
            return false;
        }
        nBits = (nBits << 5) | static_cast<uint32_t>(nVal);
        nBitCount += 5;
        while (nBitCount >= 8) {
            nBitCount -= 8;
            aResult.push_back(static_cast<uint8_t>((nBits >> nBitCount) & 0xFF));
        }
    }
    if (nBitCount != 0 || static_cast<int>(aResult.size()) != nBytes) {
        if (!aResult.empty()) {
            SecureZero(aResult.data(), aResult.size());
        }
        return false;
    }
    *pOut = std::move(aResult);
    return true;
}

// ---- SecretInput ----

SecretInput::SecretInput(int nMaxLen) : m_nMaxLen(std::max(0, nMaxLen)) {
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

// ---- Account name validation ----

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

std::string AccountNameHint() {
    return "Use 1 to 15 letters, numbers, hyphens, or underscores.";
}

// ---- Plain-English error messages ----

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
        case RealmError::BadCode:
            return {"Code not accepted",
                    {"That code was not accepted, or it has expired.",
                     "Check the letters and numbers and try again, or ask for a new code."},
                    "TRY AGAIN",
                    true};
        case RealmError::BadProof:
            return {"Could not verify your login",
                    {"The login file or account details could not be verified.",
                     "Check your account name, password, and login file, then try again."},
                    "TRY AGAIN",
                    true};
        case RealmError::UnknownDevice:
            return {"Sign in again",
                    {"This " + sDev + " is no longer linked to the realm.",
                     "Sign in again using a fresh code from your PC or an invite code."},
                    "SIGN IN AGAIN",
                    true};
        case RealmError::AccountNameTaken:
            return {"Name already taken",
                    {"That account name is already in use on the realm.",
                     "Go back and choose a different account name. Your invite code is still valid."},
                    "TRY AGAIN",
                    true};
        case RealmError::InvalidName:
            return {"Invalid account name",
                    {"That account name cannot be used.", AccountNameHint()},
                    "TRY AGAIN",
                    true};
        case RealmError::RateLimited:
            return {"Too many tries",
                    {"Too many sign-in attempts were made in a short time.",
                     "Wait a minute and try again."},
                    "TRY AGAIN",
                    true};
        case RealmError::Banned:
            return {"Account closed",
                    {"This account is not allowed to join the realm.",
                     ePlatform == Platform::Phone
                         ? "Your offline characters and Wi-Fi saves on this phone are unchanged."
                         : "Your offline characters and local saves on this computer are unchanged."},
                    "",
                    false};
        case RealmError::OwnerProofStale:
            return {"Refresh needed on your PC",
                    {"Your link has expired for safety.",
                     "Sign in once on your PC, then try again on this " + sDev + "."},
                    "TRY AGAIN",
                    true};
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
        case RealmError::TooManyDevices:
            return {"Too many linked devices",
                    {"This account already has the maximum number of linked devices.",
                     "Remove an old device from your PC first, then try again."},
                    "",
                    false};
        case RealmError::Unavailable:
        case RealmError::RealmDown:
            return {"Realm unavailable",
                    {"Could not reach the realm right now.",
                     "The realm may be down for maintenance, or your internet connection may be offline. Try again in a few minutes."},
                    "TRY AGAIN",
                    true};
        case RealmError::VersionTooOld:
            return {"Update needed",
                    {"This version of mxl2012-pocket is too old for the realm.",
                     "Install the newest version to play online. Offline single player still works as before."},
                    "",
                    false};
        case RealmError::OwnerFileMissing:
            if (ePlatform == Platform::Phone) {
                return {"Login file not available here",
                        {"A Diablo II: Resurrected login file cannot be used on this phone.",
                         "Use Link from your PC to sign in instead."},
                        "",
                        false};
            }
            return {"Login file not found",
                    {"No Diablo II: Resurrected login file was chosen on this computer.",
                     "Choose the login file from this computer, or sign in with a link code from another computer."},
                    "TRY AGAIN",
                    true};
        case RealmError::OwnerFileInvalid:
            return {"Could not read login file",
                    {"That file could not be read, or it belongs to another computer.",
                     "Choose the Diablo II: Resurrected login file from this computer and try again."},
                    "TRY AGAIN",
                    true};
        case RealmError::Disconnected:
            return {"Connection lost",
                    {"You were disconnected from the realm.",
                     "Your online characters are kept safely on the realm server."},
                    "RECONNECT",
                    true};
        case RealmError::NoRealm:
            return {"Realm not configured",
                    {"This build does not have a realm address configured.",
                     "Install an official build of mxl2012-pocket to play online. Your offline characters and local saves on this " +
                         sDev + " are unchanged."},
                    "",
                    false};
        case RealmError::Linked:
            return {"Device linked",
                    {"Your device is linked. Sign out on your PC, then sign in here."},
                    "SIGN IN",
                    true};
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
        case XP_REASON_BAD_CODE: return RealmError::BadCode;
        case XP_REASON_BAD_PROOF:
        case XP_REASON_BAD_PASSWORD:
        case XP_REASON_OWNER_REFUSED:
        case XP_REASON_OTHER_OWNER:
        case XP_REASON_SEAT_PROOF: return RealmError::BadProof;
        case XP_REASON_UNKNOWN_DEVICE:
        case XP_REASON_NO_SAVED_LOGIN: return RealmError::UnknownDevice;
        case XP_REASON_NAME_TAKEN: return RealmError::AccountNameTaken;
        case XP_REASON_INVALID_NAME: return RealmError::InvalidName;
        case XP_REASON_RATE_LIMITED: return RealmError::RateLimited;
        case XP_REASON_BANNED:
        case XP_REASON_REVOKED: return RealmError::Banned;
        case XP_REASON_OWNER_PROOF_STALE: return RealmError::OwnerProofStale;
        case XP_REASON_ACCOUNT_IN_USE: return RealmError::AccountInUse;
        case XP_REASON_NOT_ALLOWED:
        case XP_REASON_WARLOCK:
        case XP_REASON_AREA:
        case XP_REASON_PAGE:
        case XP_REASON_NEEDS_EXPANSION: return RealmError::NotAllowed;
        case XP_REASON_TOO_MANY_DEVICES: return RealmError::TooManyDevices;
        case XP_REASON_OWNER_FILE_BROKEN:
        case XP_REASON_OWNER_FILE_OLD: return RealmError::OwnerFileInvalid;
        case XP_REASON_LINKED: return RealmError::Linked;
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
            // ABI.md / d2_xplay_client.h: never offer to go on!
            return {"Connection blocked for safety",
                    {"The realm server could not be verified as genuine.",
                     "For your safety, sign-in was stopped. Check your network, look for a newer version of mxl2012-pocket, and do not share codes here."},
                    "",
                    false};
        case XP_REASON_CLASSIC_OFF:
            return ErrorWords(RealmError::Disabled, ePlatform);
        case XP_REASON_CLIENT_TOO_OLD:
            return ErrorWords(RealmError::VersionTooOld, ePlatform);
        case XP_REASON_BAD_CODE:
            return ErrorWords(RealmError::BadCode, ePlatform);
        case XP_REASON_BAD_PROOF:
        case XP_REASON_SEAT_PROOF:
            return ErrorWords(RealmError::BadProof, ePlatform);
        case XP_REASON_UNKNOWN_DEVICE:
        case XP_REASON_NO_SAVED_LOGIN:
            return ErrorWords(RealmError::UnknownDevice, ePlatform);
        case XP_REASON_NAME_TAKEN:
            return ErrorWords(RealmError::AccountNameTaken, ePlatform);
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
        case XP_REASON_REVOKED:
            return {"Session ended",
                    {"Access for this " + sDev + " was ended by the realm.",
                     "This happens if the device was unlinked, the account signed in elsewhere, or the account was closed."},
                    "",
                    false};
        case XP_REASON_OWNER_PROOF_STALE:
            return ErrorWords(RealmError::OwnerProofStale, ePlatform);
        case XP_REASON_ACCOUNT_IN_USE:
            return ErrorWords(RealmError::AccountInUse, ePlatform);
        case XP_REASON_NOT_ALLOWED:
            return ErrorWords(RealmError::NotAllowed, ePlatform);
        case XP_REASON_TOO_MANY_DEVICES:
            return ErrorWords(RealmError::TooManyDevices, ePlatform);
        case XP_REASON_BAD_PASSWORD:
            return {"Wrong account or password",
                    {"That account name or password was not accepted.",
                     "Check your spelling and try again."},
                    "TRY AGAIN",
                    true};
        case XP_REASON_OWNER_FILE_BROKEN:
            return ErrorWords(RealmError::OwnerFileInvalid, ePlatform);
        case XP_REASON_OWNER_FILE_OLD:
            return {"Login file needs a refresh",
                    {"Your Diablo II: Resurrected login file is out of date.",
                     "Start Diablo II: Resurrected once on your PC, then pick the updated file and try again."},
                    "TRY AGAIN",
                    true};
        case XP_REASON_OTHER_OWNER:
            return {"Wrong copy of the game",
                    {"That account belongs to a different copy of Diablo II: Resurrected.",
                     "Use the login file from the PC that owns this account, or sign in with another account."},
                    "TRY AGAIN",
                    true};
        case XP_REASON_OWNER_REFUSED:
            return {"Ownership could not be verified",
                    {"The realm did not accept your Diablo II: Resurrected login file.",
                     "Make sure you signed in recently on your PC, then try again."},
                    "TRY AGAIN",
                    true};
        case XP_REASON_LINKED:
            return ErrorWords(RealmError::Linked, ePlatform);
        case XP_REASON_STORAGE:
            return {"Could not save login",
                    {"This " + sDev + " could not save your realm login to storage.",
                     "Check free storage space and try again."},
                    "TRY AGAIN",
                    true};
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
                     "Move the character to town in Diablo II: Resurrected first. Your character is safe and unchanged."},
                    "",
                    false};
        case XP_REASON_PAGE:
            return {"Unsupported character items",
                    {"This character has items on a stash or inventory page that cannot be shown here.",
                     "Move those items in Diablo II: Resurrected first. Your character is safe and unchanged."},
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

// ---- Sign-in screen wording ----

std::string ChooseMethodIntro(bool bHasOwnerFile, Platform ePlatform) {
    if (!bHasOwnerFile && ePlatform == Platform::Phone) {
        return "Choose how to sign in to the online realm. Use Link from your PC for an existing account, or an invite code for a new one.";
    }
    return "Choose how to sign in to the online realm. Your offline and local characters are not changed.";
}

std::string SavedLoginSubtitle(Platform ePlatform) {
    return std::string("Sign in using the realm login saved on this ") + DeviceWord(ePlatform);
}

std::string LinkMethodSubtitle(Platform ePlatform) {
    return ePlatform == Platform::Phone
               ? "Enter a short code from a PC already signed in to the realm"
               : "Enter a short code from another computer already signed in";
}

std::string InviteMethodSubtitle() {
    return "Create a new online account with a single-use code from a friend";
}

std::string OwnerMethodSubtitle(Platform ePlatform) {
    (void)ePlatform;
    return "Choose the Diablo II: Resurrected login file from this computer";
}

std::string ChooseMethodPrivacyNotice(Platform ePlatform, bool bHasOwnerFile) {
    const std::string sDev = DeviceWord(ePlatform);
    if (!bHasOwnerFile) {
        return "Codes are never saved or copied. This " + sDev +
               " stays signed in with a private key until you choose Sign out.";
    }
    return "Codes and passwords are never saved or copied. Invite and link codes keep this " + sDev +
           " signed in with a private key; a login file is used once and not saved.";
}

std::string LinkInstructionsLine1() {
    return "1. Open the realm on your PC and choose Link another device.";
}

std::string LinkInstructionsLine2() {
    return "2. Enter the 8-character code shown on your PC below.";
}

std::string LinkInputHint(Platform ePlatform) {
    return ePlatform == Platform::Phone
               ? "Pick characters above with your controller, or use a keyboard."
               : "Use your controller, mouse, or keyboard to enter the code.";
}

std::string LinkPrivacyNotice(Platform ePlatform) {
    const std::string sDev = DeviceWord(ePlatform);
    return "Codes are never saved or logged. This " + sDev +
           " stays signed in with a private key until you choose Sign out.";
}

std::string InviteInstructions() {
    return "Enter the single-use invite code a friend gave you, then choose an account name.";
}

std::string InviteInputHint(Platform ePlatform) {
    const std::string sDev = DeviceWord(ePlatform);
    return "No password needed. This " + sDev + " stays signed in with a private key until Sign out.";
}

std::string InvitePrivacyNotice(Platform ePlatform) {
    const std::string sDev = DeviceWord(ePlatform);
    return "Codes are never saved or copied. This " + sDev +
           " stays signed in with a private key until you choose Sign out.";
}

std::string OwnerInstructions() {
    return "Sign in using the Diablo II: Resurrected login file from this computer. Files copied from another computer will not work.";
}

std::string OwnerMissingHint(Platform ePlatform) {
    (void)ePlatform;
    return "No file is read until you choose it and press Sign in. Use a keyboard to enter your account name and password.";
}

std::string OwnerPrivacyNote(Platform ePlatform) {
    (void)ePlatform;
    return "A one-time proof from the file is sent to the realm when you press Sign in. The file and password are not saved or logged.";
}

Message SignOutConfirmWords(const std::string& sAccount, Platform ePlatform) {
    const std::string sDev = DeviceWord(ePlatform);
    const std::string sWho = sAccount.empty() ? "Your saved realm login" : ("The saved login for " + sAccount);
    return {"Sign out?",
            {sWho + " will be removed from this " + sDev + ".",
             "You will need a new code to sign back in. Invited accounts without another linked device cannot be recovered without help."},
            "SIGN OUT",
            true};
}

Message ReplaceLoginConfirmWords(const std::string& sAccount, bool bInviteCode, Platform ePlatform) {
    const std::string sDev = DeviceWord(ePlatform);
    const std::string sWay = bInviteCode ? "Using an invite code" : "Using a link code";
    const std::string sSaved = sAccount.empty() ? "the saved login" : ("the saved login for " + sAccount);
    return {"Replace saved login?",
            {sWay + " will replace " + sSaved + " on this " + sDev + ".",
             "You will need a new code to sign back in to the old account. Invited accounts without another linked device cannot be recovered without help."},
            "CONTINUE",
            true};
}

const std::vector<std::string>& CrockfordKeypadKeys() {
    static const std::vector<std::string> kKeys = {
        "0", "1", "2", "3", "4", "5", "6", "7", "8",
        "9", "A", "B", "C", "D", "E", "F", "G", "H",
        "J", "K", "M", "N", "P", "Q", "R", "S", "T",
        "V", "W", "X", "Y", "Z",
    };
    return kKeys;
}

const std::vector<std::string>& AccountKeypadKeys() {
    static const std::vector<std::string> kKeys = {
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "0",
        "A", "B", "C", "D", "E", "F", "G", "H", "I", "J",
        "K", "L", "M", "N", "O", "P", "Q", "R", "S", "T",
        "U", "V", "W", "X", "Y", "Z", "-", "_",
    };
    return kKeys;
}

// ---- Warlock policy ----

bool IsWarlockClass(int nClassId) {
    return nClassId == kWarlockClassId;
}

void SanitizeWarlockAppearance(uint8_t (&abEquip1)[16], uint8_t (&abEquip2)[16]) {
    std::memset(abEquip1, 0, sizeof(abEquip1));
    std::memset(abEquip2, 0xFF, sizeof(abEquip2));
    abEquip1[1] = 1;  // Cloaked "RO  " figure (ROTNHTH.COF)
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
            {"Warlock characters can only be played in Diablo II: Resurrected. Your character is safe and unchanged."},
            "",
            false};
}

// ---- Licences & Source ----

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
        // Keep marker reachable in unconfigured test builds so release checks detect it.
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
        // Reference non-releasable marker whenever a build has no configured source URL.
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

// ---- Text & layout helpers ----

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

bool RectsOverlap(const Rect& a, const Rect& b) {
    return a.nX < b.nX + b.nWidth && b.nX < a.nX + a.nWidth && a.nY < b.nY + b.nHeight && b.nY < a.nY + a.nHeight;
}

ChooseMethodLayout BuildChooseMethodLayout(uint32_t nSignInMethods, bool bHasSaved) {
    ChooseMethodLayout t;
    t.bHasSavedRow = bHasSaved && ((nSignInMethods & (1u << XP_SIGN_IN_SAVED)) != 0);
    if (t.bHasSavedRow) {
        t.rcSavedRow = {kRowX, 78, kRowWidth - 150, 68};
        t.rcSignOutBtn = {kRowX + kRowWidth - 142, 78, 142, 68};
    } else {
        t.bHasIntro = true;
        t.rcIntro = {kRowX, 78, kRowWidth, 58};
    }
    const int nTopY = t.bHasSavedRow ? 156 : 148;
    const int nRowH = 74;
    const int nStep = 82;
    const uint32_t anOrder[] = {XP_SIGN_IN_LINK_CODE, XP_SIGN_IN_INVITE, XP_SIGN_IN_OWNER_FILE};
    int nRow = 0;
    for (uint32_t nMethod : anOrder) {
        if ((nSignInMethods & (1u << nMethod)) != 0) {
            t.aMethods.push_back({nMethod, {kRowX, nTopY + nRow * nStep, kRowWidth, nRowH}});
            nRow++;
        }
    }
    t.rcPrivacy = {kRowX, 430, kRowWidth, 92};
    t.rcBack = kBackButton;
    t.rcLicences = kNextButton;
    return t;
}

LinkCodeLayout BuildLinkCodeLayout(Platform ePlatform) {
    LinkCodeLayout t;
    t.rcPanel = kWholePanel;
    constexpr int kBoxW = 62, kBoxH = 50, kGap = 10, kMidGap = 32;
    constexpr int kTotalW = 8 * kBoxW + 6 * kGap + kMidGap;
    constexpr int kStartBoxX = (kScreenWidth - kTotalW) / 2;
    constexpr int kBoxY = 122;
    t.rcCodeBoxes = {kStartBoxX, kBoxY, kTotalW, kBoxH};
    for (int i = 0; i < 8; ++i) {
        const int nBx = kStartBoxX + i * (kBoxW + kGap) + (i >= 4 ? (kMidGap - kGap) : 0);
        t.aCharBoxes[i] = {nBx, kBoxY, kBoxW, kBoxH};
    }
    constexpr int kCols = 9, kKeyW = 64, kKeyH = 40, kGapX = 8, kGapY = 8;
    constexpr int kStartX = (kScreenWidth - (kCols * kKeyW + (kCols - 1) * kGapX)) / 2;
    constexpr int kStartY = 186;
    for (int i = 0; i < 32; ++i) {
        t.aKeypadKeys[i] = {kStartX + (i % kCols) * (kKeyW + kGapX), kStartY + (i / kCols) * (kKeyH + kGapY), kKeyW, kKeyH};
    }
    const int nRow3Y = kStartY + 3 * (kKeyH + kGapY);
    t.rcDel = {kStartX + 5 * (kKeyW + kGapX), nRow3Y, 2 * kKeyW + kGapX, kKeyH};
    t.rcClear = {kStartX + 7 * (kKeyW + kGapX), nRow3Y, 2 * kKeyW + kGapX, kKeyH};
    t.bHasKeyboardToggle = (ePlatform == Platform::Phone);
    if (t.bHasKeyboardToggle) {
        t.rcKeyboardToggle = {260, 384, 280, 40};
        t.rcHint = {50, 434, 700, 28};
        t.rcPrivacy = {50, 470, 700, 44};
    } else {
        t.rcHint = {50, 398, 700, 28};
        t.rcPrivacy = {50, 452, 700, 44};
    }
    t.rcBack = kBackButton;
    t.rcSignIn = kNextButton;
    return t;
}

InviteCodeLayout BuildInviteCodeLayout(Platform ePlatform) {
    InviteCodeLayout t;
    t.rcPanel = kWholePanel;
    t.rcInviteField = {220, 88, 520, 38};
    t.rcAccountField = {220, 136, 520, 38};
    constexpr int kCols = 10, kKeyW = 60, kKeyH = 38, kGapX = 6, kGapY = 6;
    constexpr int kStartX = (kScreenWidth - (kCols * kKeyW + (kCols - 1) * kGapX)) / 2;
    constexpr int kStartY = 186;
    for (int i = 0; i < 40; ++i) {
        t.aKeypadKeys[i] = {kStartX + (i % kCols) * (kKeyW + kGapX), kStartY + (i / kCols) * (kKeyH + kGapY), kKeyW, kKeyH};
    }
    t.bHasKeyboardToggle = (ePlatform == Platform::Phone);
    if (t.bHasKeyboardToggle) {
        t.rcKeyboardToggle = {260, 368, 280, 38};
        t.rcHint = {46, 416, 708, 44};
        t.rcPrivacy = {46, 468, 708, 44};
    } else {
        t.rcHint = {46, 382, 708, 44};
        t.rcPrivacy = {46, 444, 708, 44};
    }
    t.rcBack = kBackButton;
    t.rcCreate = kNextButton;
    return t;
}

OwnerFileLayout BuildOwnerFileLayout() {
    OwnerFileLayout t;
    t.rcPanel = kWholePanel;
    t.rcStatusBox = {60, 144, 680, 82};
    t.rcAccountField = {250, 234, 490, 42};
    t.rcPasswordField = {250, 290, 490, 42};
    t.rcPickFile = {210, 354, 380, 44};
    t.rcPrivacy = {56, 430, 688, 72};
    t.rcBack = kBackButton;
    t.rcSignIn = kNextButton;
    return t;
}

ConfirmLayout BuildConfirmLayout() {
    ConfirmLayout t;
    t.rcPanel = kWholePanel;
    t.rcBack = kBackButton;
    t.rcConfirm = kNextButton;
    return t;
}

CharListLayout BuildCharListLayout() {
    CharListLayout t;
    for (int i = 0; i < 4; ++i) {
        t.aRows[i] = {kRowX, 78 + i * 82, kRowWidth, 76};
    }
    t.rcDetailPanel = {kRowX, 412, kRowWidth, 110};
    t.rcBack = kBackButton;
    t.rcSignOut = {170, kButtonsY, 272, kButtonHeight};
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

std::vector<Rect> LayoutRects(const ChooseMethodLayout& t) {
    std::vector<Rect> a;
    if (t.bHasIntro) a.push_back(t.rcIntro);
    if (t.bHasSavedRow) {
        a.push_back(t.rcSavedRow);
        a.push_back(t.rcSignOutBtn);
    }
    for (const auto& r : t.aMethods) a.push_back(r.rc);
    a.push_back(t.rcPrivacy);
    a.push_back(t.rcBack);
    a.push_back(t.rcLicences);
    return a;
}

std::vector<Rect> LayoutRects(const LinkCodeLayout& t) {
    std::vector<Rect> a;
    a.push_back(t.rcCodeBoxes);
    for (const Rect& r : t.aKeypadKeys) a.push_back(r);
    a.push_back(t.rcDel);
    a.push_back(t.rcClear);
    if (t.bHasKeyboardToggle) a.push_back(t.rcKeyboardToggle);
    a.push_back(t.rcHint);
    a.push_back(t.rcPrivacy);
    a.push_back(t.rcBack);
    a.push_back(t.rcSignIn);
    return a;
}

std::vector<Rect> LayoutRects(const InviteCodeLayout& t) {
    std::vector<Rect> a;
    a.push_back(t.rcInviteField);
    a.push_back(t.rcAccountField);
    for (const Rect& r : t.aKeypadKeys) a.push_back(r);
    if (t.bHasKeyboardToggle) a.push_back(t.rcKeyboardToggle);
    a.push_back(t.rcHint);
    a.push_back(t.rcPrivacy);
    a.push_back(t.rcBack);
    a.push_back(t.rcCreate);
    return a;
}

std::vector<Rect> LayoutRects(const OwnerFileLayout& t) {
    return {t.rcStatusBox, t.rcAccountField, t.rcPasswordField, t.rcPickFile, t.rcPrivacy, t.rcBack, t.rcSignIn};
}

std::vector<Rect> LayoutRects(const ConfirmLayout& t) {
    return {t.rcPanel, t.rcBack, t.rcConfirm};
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

ScreenAction ChooseMethodAction(uint32_t nMethod, uint32_t nSupportedMethods, bool bHasSavedLogin) {
    if (nMethod >= 32 || (nSupportedMethods & (1u << nMethod)) == 0) {
        return ScreenAction::None;
    }
    switch (nMethod) {
        case XP_SIGN_IN_SAVED:
            return bHasSavedLogin ? ScreenAction::StartSavedSignIn : ScreenAction::None;
        case XP_SIGN_IN_LINK_CODE:
            return bHasSavedLogin ? ScreenAction::OpenConfirmReplaceLink : ScreenAction::OpenLinkCode;
        case XP_SIGN_IN_INVITE:
            return bHasSavedLogin ? ScreenAction::OpenConfirmReplaceInvite : ScreenAction::OpenInviteCode;
        case XP_SIGN_IN_OWNER_FILE:
            return ScreenAction::OpenOwnerFile;
        default:
            return ScreenAction::None;
    }
}

ErrorFollowUp ErrorFollowUpForResult(RealmError eError, int32_t nXpReason, Platform ePlatform) {
    if (nXpReason == XP_REASON_LINKED || eError == RealmError::Linked) {
        return {ScreenAction::StartSavedSignIn, ScreenAction::OpenChooseMethod};
    }
    if (eError == RealmError::NoRealm) {
        return {ScreenAction::None, ScreenAction::ReturnToTitle};
    }
    if (nXpReason == XP_REASON_UNKNOWN_DEVICE || nXpReason == XP_REASON_NO_SAVED_LOGIN) {
        return {ScreenAction::OpenChooseMethod, ScreenAction::OpenChooseMethod};
    }
    const Message tMsg = nXpReason != XP_REASON_NONE ? ErrorWordsFromXpReason(nXpReason, 0, ePlatform)
                                                     : ErrorWords(eError, ePlatform);
    if (!tMsg.bCanRetry || tMsg.sPrimaryButton.empty()) {
        return {ScreenAction::None, ScreenAction::RetryCurrent};
    }
    return {ScreenAction::RetryCurrent, ScreenAction::RetryCurrent};
}

}  // namespace D2Launch::Src::RealmWords
