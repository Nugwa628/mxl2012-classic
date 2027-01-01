// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace D2Launch::Src::RealmWords {

enum class Platform {
    Phone,
    Desktop,
};

enum class RealmError : uint32_t {
    None = 0,
    Disabled = 1,
    BadProof = 2,
    AccountExists = 3,
    InvalidName = 4,
    RateLimited = 5,
    Banned = 6,
    AccountClosed = 7,
    AccountInUse = 8,
    NotAllowed = 9,
    WrongPassword = 10,
    NoAccount = 11,
    Unavailable = 12,
    RealmDown = 100,
    VersionTooOld = 101,
    Disconnected = 104,
    NoRealm = 105,
};

struct Message {
    std::string sTitle;
    std::vector<std::string> aParagraphs;
    std::string sPrimaryButton;
    bool bCanRetry = false;
};

void SecureZero(void* pData, size_t nBytes);
void SecureClearString(std::string& sSecret);
std::string RedactForLog(const std::string& sMaybeSecret);

// Password buffer pre-reserving capacity and wiping memory via SecureZero on clear/move/destroy.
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
    std::string Masked() const;
    const std::string& UnsafeValue() const { return m_sValue; }

private:
    int m_nMaxLen;
    std::string m_sValue;
};

bool IsValidAccountNameChar(char c);
bool IsValidAccountName(const std::string& sName);
bool IsValidSignInAccountName(const std::string& sName);
bool IsValidPassword(const std::string& sPassword);
std::string AccountNameHint();
std::string ValidateSignIn(const std::string& sAccount, const std::string& sPassword);
std::string ValidateCreateAccount(const std::string& sAccount, const std::string& sPassword, const std::string& sConfirm);

Message ErrorWords(RealmError eError, Platform ePlatform);
Message ErrorWordsFromXpReason(int32_t nReason, uint32_t nDetail, Platform ePlatform);
RealmError RealmErrorFromXpReason(int32_t nReason);
std::string RefusalWords(int32_t nResult);
constexpr int32_t kNotLetIn = 0x100, kNoRealms = 0x101;

std::string SignInIntro(Platform ePlatform);
std::string SignInPrivacyNotice(Platform ePlatform);
std::string CreateAccountIntro(Platform ePlatform);
std::string CreateAccountPrivacyNotice(Platform ePlatform);

constexpr int kWarlockClassId = 7;
constexpr uint16_t kWarlockLocaleStringId = 0x3395;
constexpr int kCloakedFigureId = 24;  // D2Comp index of the cloaked "RO  " figure

bool IsWarlockClass(int nClassId);
bool IsLockedWarlock(int nClassId);
void SanitizeWarlockAppearance(uint8_t (&abEquip1)[16], uint8_t (&abEquip2)[16]);
const char* WarlockClassNameFallback();
const char* WarlockSlotSubtitle();
Message WarlockBlockedWords(const std::string& sCharName);

bool IsValidSourceOfferUrl(const std::string& sUrl);
std::string ConfiguredSourceUrl();
bool IsBuildReleasable();
#if !((defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD) || (defined(D2_HAS_VALID_SOURCE_URL) && D2_HAS_VALID_SOURCE_URL))
const char* UnconfiguredSourceMarker();
#endif
std::vector<std::string> LicencesAndSourceParagraphs(const std::string& sSourceUrl);

bool IsRenderableAscii(const std::string& sText);
bool ContainsTouchOrPhoneWord(const std::string& sText);
std::vector<std::string> WrapLines(const std::string& sText, int nMaxWidth, const std::function<int(const std::string&)>& fnWidth);
std::string FitInputTail(const std::string& sText, int nMaxWidth, const std::function<int(const std::string&)>& fnWidth);

struct Rect {
    int nX = 0;
    int nY = 0;
    int nWidth = 0;
    int nHeight = 0;
};

bool RectsOverlap(const Rect& a, const Rect& b);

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
constexpr Rect kMidButton = {170, kButtonsY, 272, kButtonHeight};
constexpr Rect kNextButton = {508, kButtonsY, 272, kButtonHeight};

struct SignInLayout {
    Rect rcPanel{};
    Rect rcAccountField{};
    Rect rcPasswordField{};
    Rect rcStatus{};
    Rect rcCreateAccount{};
    bool bHasKeyboardToggle = false;
    Rect rcKeyboardToggle{};
    Rect rcPrivacy{};
    Rect rcBack{};
    Rect rcLicences{};
    Rect rcSignIn{};
};

struct CreateAccountLayout {
    Rect rcPanel{};
    Rect rcAccountField{};
    Rect rcPasswordField{};
    Rect rcConfirmField{};
    Rect rcStatus{};
    bool bHasKeyboardToggle = false;
    Rect rcKeyboardToggle{};
    Rect rcPrivacy{};
    Rect rcBack{};
    Rect rcCreate{};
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

SignInLayout BuildSignInLayout(Platform ePlatform);
CreateAccountLayout BuildCreateAccountLayout(Platform ePlatform);
CharListLayout BuildCharListLayout();
LicencesLayout BuildLicencesLayout();
WaitLayout BuildWaitLayout();

std::vector<Rect> LayoutRects(const SignInLayout& t);
std::vector<Rect> LayoutRects(const CreateAccountLayout& t);
std::vector<Rect> LayoutRects(const CharListLayout& t);
std::vector<Rect> LayoutRects(const LicencesLayout& t);
std::vector<Rect> LayoutRects(const WaitLayout& t);

enum class ScreenAction {
    None,
    OpenSignIn,
    OpenCreateAccount,
    ReturnToTitle,
    RetryCurrent,
};

struct ErrorFollowUp {
    ScreenAction ePrimary = ScreenAction::None;
    ScreenAction eBack = ScreenAction::RetryCurrent;
};

ErrorFollowUp ErrorFollowUpForResult(RealmError eError, int32_t nXpReason, Platform ePlatform);

}  // namespace D2Launch::Src::RealmWords
