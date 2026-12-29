// SPDX-License-Identifier: AGPL-3.0-or-later
// Realm menus: pure wording, input validation, secret hygiene, Warlock policy, and screen navigation state.
// No game engine globals, no files, no sockets, no platform-only headers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace D2Launch::Src::RealmWords {

// Desktop (Linux / Windows) must never show touch or phone wording.
enum class Platform {
    Phone,
    Desktop,
};

// All 13 gateway refusal reasons from contracts/PRINCIPAL.md plus client/transport errors.
enum class RealmError : uint32_t {
    None = 0,
    Disabled = 1,          // Gateway does not accept 1.14d clients
    BadCode = 2,           // Wrong, expired, used, or revoked link/invite code
    BadProof = 3,          // Owner file / login proof did not verify
    UnknownDevice = 4,     // Device link was revoked or not recognized
    AccountNameTaken = 5,  // Invite redemption account name already exists
    InvalidName = 6,       // Account name invalid
    RateLimited = 7,       // Too many attempts
    Banned = 8,            // Account banned / closed
    OwnerProofStale = 9,   // Linked phone needs owner to sign in on PC to refresh
    AccountInUse = 10,     // Already playing on the realm
    NotAllowed = 11,       // Action not allowed for this account
    TooManyDevices = 12,   // Account reached 16-device limit
    Unavailable = 13,      // Gateway temporarily unavailable
    // Client-side / transport errors (100+)
    RealmDown = 100,       // Cannot connect / realm unreachable
    VersionTooOld = 101,   // Client version too old for realm
    OwnerFileMissing = 102,
    OwnerFileInvalid = 103,
    Disconnected = 104,    // Lost connection in game or lobby
    NoRealm = 105,         // Build has no realm host or certificate configured
    Linked = 106,          // Device linked while owner PC is still signed in
};

struct Message {
    std::string sTitle;
    std::vector<std::string> aParagraphs;
    std::string sPrimaryButton;  // Empty when Back alone is shown
    bool bCanRetry = false;
};

// Overwrites memory safely so compilers cannot elide clearing codes or passwords.
void SecureZero(void* pData, size_t nBytes);
void SecureClearString(std::string& sSecret);

// Never exposes secrets in logs; replaces non-empty secret with a fixed placeholder.
std::string RedactForLog(const std::string& sMaybeSecret);

// Crockford Base32 input buffer for PC link codes (8 chars -> 5 bytes) and invite codes (16 chars -> 10 bytes).
// Case-insensitive; ignores spaces and hyphens; maps O->0 and I/L->1; rejects U and non-alphanumeric characters.
class CodeInput {
public:
    enum class Kind {
        LinkCode,    // 8 chars (XXXX-XXXX), 5 raw bytes
        InviteCode,  // 16 chars (XXXX-XXXX-XXXX-XXXX), 10 raw bytes
    };

    explicit CodeInput(Kind eKind = Kind::LinkCode);
    ~CodeInput();

    CodeInput(const CodeInput&) = delete;
    CodeInput& operator=(const CodeInput&) = delete;
    CodeInput(CodeInput&& tOther) noexcept;
    CodeInput& operator=(CodeInput&& tOther) noexcept;

    bool Type(char c);
    bool TypeText(const std::string& sText);
    void Delete();
    void Clear();

    int ExpectedLength() const;
    int RawByteLength() const;
    int Length() const { return static_cast<int>(m_sChars.size()); }
    size_t Capacity() const { return m_sChars.capacity(); }
    bool IsComplete() const { return Length() == ExpectedLength(); }
    bool IsEmpty() const { return m_sChars.empty(); }

    // Raw normalized Crockford characters (uppercase, no hyphens).
    const std::string& RawChars() const { return m_sChars; }
    // Grouped for display: XXXX-XXXX or XXXX-XXXX-XXXX-XXXX.
    std::string Formatted() const;
    // Decodes into exact raw bytes (5 for LinkCode, 10 for InviteCode). False if incomplete or invalid.
    bool DecodeBytes(std::vector<uint8_t>* pOut) const;

private:
    Kind m_eKind;
    std::string m_sChars;
};

// Masked secret buffer (e.g. password for owner-file account login). Zeroed on Clear() and destruction.
class SecretInput {
public:
    explicit SecretInput(int nMaxLen = 64);
    ~SecretInput();

    SecretInput(const SecretInput&) = delete;
    SecretInput& operator=(const SecretInput&) = delete;
    SecretInput(SecretInput&& tOther) noexcept;
    SecretInput& operator=(SecretInput&& tOther) noexcept;

    bool Type(char c);
    void Delete();
    void Clear();

    bool IsEmpty() const { return m_sValue.empty(); }
    int Length() const { return static_cast<int>(m_sValue.size()); }
    size_t Capacity() const { return m_sValue.capacity(); }
    std::string Masked() const;  // '*' per character, never reveals plain text
    const std::string& UnsafeValue() const { return m_sValue; }

private:
    int m_nMaxLen;
    std::string m_sValue;
};

// Realm account name validation:
// - Invite account creation: 1..15 characters; letters, digits, '-' and '_'; cannot start with '_' or end with '-'.
// - Existing account sign-in (owner file): 1..31 characters (contracts/ABI.md section 4).
bool IsValidAccountNameChar(char c);
bool IsValidAccountName(const std::string& sName);
bool IsValidSignInAccountName(const std::string& sName);
std::string AccountNameHint();

// Plain-English error title & paragraphs for every RealmError; never contains technical terms or desktop touch words.
Message ErrorWords(RealmError eError, Platform ePlatform);

// Plain-English error title & paragraphs for every XP_REASON_* code in xplay/include/d2_xplay_client.h.
// Unknown reasons are shown like XP_REASON_PROTOCOL (contracts/ABI.md section 7).
// XP_REASON_CERTIFICATE never offers retry or continue.
Message ErrorWordsFromXpReason(int32_t nReason, uint32_t nDetail, Platform ePlatform);
RealmError RealmErrorFromXpReason(int32_t nReason);
// Why the realm refused a character or a game: the result in its answers 0x01, 0x03, 0x04 and 0x07.
std::string RefusalWords(int32_t nResult);
// Results of our own beside them: the realm refused the logon to it, and it has no realm to choose.
constexpr int32_t kNotLetIn = 0x100, kNoRealms = 0x101;

std::string ChooseMethodIntro(bool bHasOwnerFile, Platform ePlatform);
std::string SavedLoginSubtitle(Platform ePlatform);
std::string LinkMethodSubtitle(Platform ePlatform);
std::string InviteMethodSubtitle();
std::string OwnerMethodSubtitle(Platform ePlatform);
std::string ChooseMethodPrivacyNotice(Platform ePlatform, bool bHasOwnerFile);
std::string LinkInstructionsLine1();
std::string LinkInstructionsLine2();
std::string LinkInputHint(Platform ePlatform);
std::string LinkPrivacyNotice(Platform ePlatform);
std::string InviteInstructions();
std::string InviteInputHint(Platform ePlatform);
std::string InvitePrivacyNotice(Platform ePlatform);
std::string OwnerInstructions();
std::string OwnerMissingHint(Platform ePlatform);
std::string OwnerPrivacyNote(Platform ePlatform);
Message SignOutConfirmWords(const std::string& sAccount, Platform ePlatform);
Message ReplaceLoginConfirmWords(const std::string& sAccount, bool bInviteCode, Platform ePlatform);

// Controller-only on-screen keypad character sets (all 32 Crockford Base32 chars; all valid account name chars).
const std::vector<std::string>& CrockfordKeypadKeys();
const std::vector<std::string>& AccountKeypadKeys();

// ---- Warlock character select policy ----

constexpr int kWarlockClassId = 7;
constexpr uint16_t kWarlockLocaleStringId = 0x3395;

bool IsWarlockClass(int nClassId);
// Sanitizes Warlock equipment preview slots to the cloaked "RO  " figure (abEquip1[1] = 1, rest 0; abEquip2 = 0xFF).
void SanitizeWarlockAppearance(uint8_t (&abEquip1)[16], uint8_t (&abEquip2)[16]);
const char* WarlockClassNameFallback();
const char* WarlockSlotSubtitle();
Message WarlockBlockedWords(const std::string& sCharName);

// ---- Licences & Source (AGPL-3.0-or-later Section 13) ----

bool IsValidSourceOfferUrl(const std::string& sUrl);
// Returns the single build-configured source URL (from -DD2_SOURCE_URL), or "" when unset/invalid.
std::string ConfiguredSourceUrl();
// False when -DD2_SOURCE_URL was not configured to a valid http(s) URL (build must not be released).
bool IsBuildReleasable();
#if !((defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD) || (defined(D2_HAS_VALID_SOURCE_URL) && D2_HAS_VALID_SOURCE_URL))
// Compiled only into unconfigured/non-release builds so release binaries never carry the forbidden marker.
const char* UnconfiguredSourceMarker();
#endif
std::vector<std::string> LicencesAndSourceParagraphs(const std::string& sSourceUrl);

// ---- Text / layout helpers ----

// True if text uses only printable ASCII (0x20..0x7E) that Diablo II's bitmap fonts render without '?'.
bool IsRenderableAscii(const std::string& sText);
// True if text contains touch/phone words that must never appear on desktop.
bool ContainsTouchOrPhoneWord(const std::string& sText);
// Word-wrapping matching WifiScreens.cpp.
std::vector<std::string> WrapLines(const std::string& sText, int nMaxWidth, const std::function<int(const std::string&)>& fnWidth);

struct Rect {
    int nX = 0;
    int nY = 0;
    int nWidth = 0;
    int nHeight = 0;
};

bool RectsOverlap(const Rect& a, const Rect& b);

// Shared 800x600 screen layout and transition tables used directly by both RealmScreens and RealmMenusTest.
constexpr int kScreenWidth = 800;
constexpr int kScreenHeight = 600;
constexpr int kLineHeight = 22;
constexpr int kButtonsY = 534;
constexpr int kButtonHeight = 47;
constexpr int kRowX = 20;
constexpr int kRowWidth = 760;
constexpr int kArrowWidth = 60;
constexpr Rect kWholePanel = {kRowX, 78, kRowWidth, 446};
constexpr Rect kBackButton = {kRowX, kButtonsY, 128, kButtonHeight};
constexpr Rect kNextButton = {508, kButtonsY, 272, kButtonHeight};

struct MethodRowLayout {
    uint32_t nMethod = 0;
    Rect rc{};
};

struct ChooseMethodLayout {
    bool bHasIntro = false;
    Rect rcIntro{};
    bool bHasSavedRow = false;
    Rect rcSavedRow{};
    Rect rcSignOutBtn{};
    std::vector<MethodRowLayout> aMethods;
    Rect rcPrivacy{};
    Rect rcBack{};
    Rect rcLicences{};
};

struct LinkCodeLayout {
    Rect rcPanel{};
    Rect rcCodeBoxes{};
    Rect aCharBoxes[8]{};
    Rect aKeypadKeys[32]{};
    Rect rcDel{};
    Rect rcClear{};
    bool bHasKeyboardToggle = false;
    Rect rcKeyboardToggle{};
    Rect rcHint{};
    Rect rcPrivacy{};
    Rect rcBack{};
    Rect rcSignIn{};
};

struct InviteCodeLayout {
    Rect rcPanel{};
    Rect rcInviteField{};
    Rect rcAccountField{};
    Rect aKeypadKeys[40]{};
    bool bHasKeyboardToggle = false;
    Rect rcKeyboardToggle{};
    Rect rcHint{};
    Rect rcPrivacy{};
    Rect rcBack{};
    Rect rcCreate{};
};

struct OwnerFileLayout {
    Rect rcPanel{};
    Rect rcStatusBox{};
    Rect rcAccountField{};
    Rect rcPasswordField{};
    Rect rcPickFile{};
    Rect rcPrivacy{};
    Rect rcBack{};
    Rect rcSignIn{};
};

struct ConfirmLayout {
    Rect rcPanel{};
    Rect rcBack{};
    Rect rcConfirm{};
};

struct CharListLayout {
    Rect aRows[4]{};
    Rect rcDetailPanel{};
    Rect rcBack{};
    Rect rcSignOut{};
    Rect rcPlay{};
};

struct LicencesLayout {
    Rect rcTextPanel{};
    Rect rcUp{};
    Rect rcDown{};
    Rect rcBack{};
};

struct WaitLayout {
    Rect rcPanel{};
    Rect rcCancel{};
};

ChooseMethodLayout BuildChooseMethodLayout(uint32_t nSignInMethods, bool bHasSaved);
LinkCodeLayout BuildLinkCodeLayout(Platform ePlatform);
InviteCodeLayout BuildInviteCodeLayout(Platform ePlatform);
OwnerFileLayout BuildOwnerFileLayout();
ConfirmLayout BuildConfirmLayout();
CharListLayout BuildCharListLayout();
LicencesLayout BuildLicencesLayout();
WaitLayout BuildWaitLayout();

std::vector<Rect> LayoutRects(const ChooseMethodLayout& t);
std::vector<Rect> LayoutRects(const LinkCodeLayout& t);
std::vector<Rect> LayoutRects(const InviteCodeLayout& t);
std::vector<Rect> LayoutRects(const OwnerFileLayout& t);
std::vector<Rect> LayoutRects(const ConfirmLayout& t);
std::vector<Rect> LayoutRects(const CharListLayout& t);
std::vector<Rect> LayoutRects(const LicencesLayout& t);
std::vector<Rect> LayoutRects(const WaitLayout& t);

enum class ScreenAction {
    None,
    OpenChooseMethod,
    OpenLinkCode,
    OpenInviteCode,
    OpenOwnerFile,
    OpenConfirmSignOut,
    OpenConfirmReplaceLink,
    OpenConfirmReplaceInvite,
    StartSavedSignIn,
    ReturnToTitle,
    RetryCurrent,
};

ScreenAction ChooseMethodAction(uint32_t nMethod, uint32_t nSupportedMethods, bool bHasSavedLogin);

struct ErrorFollowUp {
    ScreenAction ePrimary = ScreenAction::None;
    ScreenAction eBack = ScreenAction::OpenChooseMethod;
};

ErrorFollowUp ErrorFollowUpForResult(RealmError eError, int32_t nXpReason, Platform ePlatform);

}  // namespace D2Launch::Src::RealmWords
