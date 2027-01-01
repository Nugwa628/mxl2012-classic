// SPDX-License-Identifier: AGPL-3.0-or-later
#define WIN32POSIX_NO_CRT_REDIRECT 1
#include "Source/D2Net/Src/RealmLink.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "Source/D2Launch/Src/RealmBackend.h"
#include "Source/D2Launch/Src/RealmWords.h"
#include "Source/D2Launch/Src/WarlockUnlock.h"
#include "xplay/include/d2_xplay_client.h"
#if defined(D2_XPLAY_STUB_TEST) && D2_XPLAY_STUB_TEST
#include "xplay/stub/d2_xplay_stub.h"
#endif

static std::string TestTempBase() {
    if (const char* szXdg = std::getenv("XDG_DATA_HOME"); szXdg && szXdg[0] != '\0') {
        return std::string(szXdg);
    }
    return "/tmp";
}

namespace Win32Posix {
std::string AppSupportDir() { return TestTempBase() + "/d2_realm_menus_test_" + std::to_string(::getpid()); }
}

namespace RW = D2Launch::Src::RealmWords;
namespace RB = D2Launch::Src::RealmBackend;

static int gnChecks = 0;
static int gnFailed = 0;

static void Check(bool bOk, const char* szWhat, const std::string& sGot = "") {
    gnChecks++;
    if (!bOk) {
        std::printf("FAILED: %s%s%s\n", szWhat, sGot.empty() ? "" : ": ", sGot.c_str());
        gnFailed++;
    }
}

static bool ContainsJargon(const std::string& sText) {
    static const char* const kJargon[] = {
        "QUIC", "quic", "TLS", "tls", "0xE6", "0xED", "0xE8", "cookie.bin",
        "Ed25519", "Crockford", "base32", "BNCS", "MCP", "D2GS", "exporter",
        "nonce", "ALPN", "socket", "principal", "SeatGrant", "protobuf",
    };
    for (const char* sz : kJargon) {
        if (sText.find(sz) != std::string::npos) {
            return true;
        }
    }
    return false;
}

static std::string ReadFileWhole(const std::string& sPath) {
    std::ifstream tFile(sPath, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(tFile), std::istreambuf_iterator<char>());
}

static bool DirContainsNeedle(const std::string& sDir, const std::string& sNeedle) {
    DIR* pDir = ::opendir(sDir.c_str());
    if (!pDir) {
        return false;
    }
    bool bFound = false;
    while (const dirent* pEnt = ::readdir(pDir)) {
        if (std::strcmp(pEnt->d_name, ".") == 0 || std::strcmp(pEnt->d_name, "..") == 0) {
            continue;
        }
        const std::string sPath = sDir + "/" + pEnt->d_name;
        struct stat st{};
        if (::lstat(sPath.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
            if (ReadFileWhole(sPath).find(sNeedle) != std::string::npos) {
                bFound = true;
            }
        }
    }
    ::closedir(pDir);
    return bFound;
}

static void CheckNoOverlapInBounds(const std::vector<RW::Rect>& aRects, const char* szLabel) {
    for (size_t i = 0; i < aRects.size(); ++i) {
        const RW::Rect& r = aRects[i];
        Check(r.nX >= 0 && r.nY >= 0 && r.nWidth > 0 && r.nHeight > 0 &&
                  r.nX + r.nWidth <= RW::kScreenWidth && r.nY + r.nHeight <= RW::kScreenHeight,
              szLabel, "rect out of 800x600 bounds");
        for (size_t j = i + 1; j < aRects.size(); ++j) {
            Check(!RW::RectsOverlap(aRects[i], aRects[j]), szLabel, "overlapping rects");
        }
    }
}

static void TestSecretHygiene() {
    RW::SecretInput tPass(64);
    Check(tPass.Capacity() >= 64, "SecretInput reserves full max capacity up front");
    const char* pStartBuf = tPass.UnsafeValue().data();
    Check(tPass.Type('S') && tPass.Type('e') && tPass.Type('c') && tPass.Type('1'), "secret accepts printable ASCII");
    for (int i = 4; i < 64; ++i) {
        Check(tPass.Type('a'), "secret accepts up to max length");
    }
    Check(!tPass.Type('b'), "secret rejects past max length");
    Check(tPass.UnsafeValue().data() == pStartBuf, "SecretInput buffer never reallocates while typing");
    tPass.Clear();
    Check(tPass.IsEmpty() && tPass.Capacity() >= 64, "SecretInput Clear empties buffer while keeping capacity");

    Check(tPass.Type('S') && tPass.Type('e') && tPass.Type('c') && tPass.Type('1'), "secret accepts after clear");
    Check(!tPass.Type('\n') && !tPass.Type('\x01'), "secret rejects control chars");
    Check(tPass.Masked() == "****", "secret masks every character", tPass.Masked());
    Check(tPass.UnsafeValue() == "Sec1", "secret stores typed value");
    tPass.Delete();
    Check(tPass.UnsafeValue() == "Sec" && tPass.Masked() == "***", "SecretInput Delete removes last byte");
    Check(RW::RedactForLog(tPass.UnsafeValue()).find("Sec") == std::string::npos, "RedactForLog never leaks secret");
    Check(RW::RedactForLog("").empty(), "RedactForLog empty stays empty");

    RW::SecretInput tMoved(std::move(tPass));
    Check(tMoved.UnsafeValue() == "Sec" && tPass.IsEmpty(), "SecretInput move transfers value and clears source");

    uint8_t aRaw[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    RW::SecureZero(aRaw, sizeof(aRaw));
    bool bAllZero = true;
    for (uint8_t b : aRaw) {
        if (b != 0) bAllZero = false;
    }
    Check(bAllZero, "SecureZero clears raw bytes");

    tMoved.Clear();
    Check(tMoved.IsEmpty() && tMoved.Masked().empty(), "SecretInput Clear empties buffer");
}

static void TestValidation() {
    Check(RW::IsValidAccountName("Wanderer"), "normal create account name valid");
    Check(RW::IsValidAccountName("A"), "1-char create account name valid");
    Check(RW::IsValidAccountName("Player_123-4567"), "15-char create account name valid");
    Check(!RW::IsValidAccountName(""), "empty create account name rejected");
    Check(!RW::IsValidAccountName("TooLongAccount16"), "16-char create account name rejected");
    Check(!RW::IsValidAccountName("_Leading"), "leading underscore rejected on create");
    Check(!RW::IsValidAccountName("Trailing-"), "trailing hyphen rejected on create");
    Check(!RW::IsValidAccountName("Has Space"), "space rejected on create");

    Check(RW::IsValidSignInAccountName("A"), "1-char sign-in name valid");
    Check(RW::IsValidSignInAccountName("ExistingAccountNameUpTo31CharsX"), "31-char sign-in account name valid");
    Check(!RW::IsValidSignInAccountName(""), "empty sign-in name rejected");
    Check(!RW::IsValidSignInAccountName("ExistingAccountNameLongerThan31X"), "32-char sign-in account name rejected");

    Check(RW::IsValidPassword("p"), "1-byte password valid");
    Check(RW::IsValidPassword(std::string(64, 'x')), "64-byte password valid");
    Check(!RW::IsValidPassword(""), "empty password rejected");
    Check(!RW::IsValidPassword(std::string(65, 'x')), "65-byte password rejected");
    Check(!RW::IsValidPassword("bad\npass"), "control char in password rejected");

    Check(RW::ValidateSignIn("Wanderer", "SecretPass1!").empty(), "valid sign-in accepted");
    Check(!RW::ValidateSignIn("", "SecretPass1!").empty(), "sign-in requires username");
    Check(!RW::ValidateSignIn("Wanderer", "").empty(), "sign-in requires password");
    Check(!RW::ValidateSignIn("ExistingAccountNameLongerThan31X", "SecretPass1!").empty(), "sign-in enforces 31-byte cap");
    Check(!RW::ValidateSignIn("Wanderer", std::string(65, 'p')).empty(), "sign-in enforces 64-byte password cap");

    Check(RW::ValidateCreateAccount("NewHero", "SecretPass1!", "SecretPass1!").empty(), "valid create account accepted");
    Check(!RW::ValidateCreateAccount("TooLongAccount16", "SecretPass1!", "SecretPass1!").empty(), "create enforces 15-byte cap");
    Check(!RW::ValidateCreateAccount("NewHero", "", "").empty(), "create requires password");
    Check(!RW::ValidateCreateAccount("NewHero", "SecretPass1!", "").empty(), "create requires confirm password");
    const std::string sMismatch = RW::ValidateCreateAccount("NewHero", "UniquePassA9!", "UniquePassB8!");
    Check(!sMismatch.empty() && sMismatch.find("match") != std::string::npos, "confirm mismatch reports clear error", sMismatch);
    Check(sMismatch.find("UniquePassA9!") == std::string::npos && sMismatch.find("UniquePassB8!") == std::string::npos,
          "confirm mismatch never leaks password text", sMismatch);
    Check(RW::IsRenderableAscii(RW::AccountNameHint()), "account hint renderable ASCII");
}

static void TestErrorsAndPlatformWording() {
    const RW::RealmError aAllErrors[] = {
        RW::RealmError::Disabled,      RW::RealmError::BadProof,      RW::RealmError::AccountExists,
        RW::RealmError::InvalidName,   RW::RealmError::RateLimited,   RW::RealmError::Banned,
        RW::RealmError::AccountClosed, RW::RealmError::AccountInUse,  RW::RealmError::NotAllowed,
        RW::RealmError::WrongPassword, RW::RealmError::NoAccount,     RW::RealmError::Unavailable,
        RW::RealmError::RealmDown,     RW::RealmError::VersionTooOld, RW::RealmError::Disconnected,
        RW::RealmError::NoRealm,
    };

    for (RW::RealmError eErr : aAllErrors) {
        for (RW::Platform ePlat : {RW::Platform::Phone, RW::Platform::Desktop}) {
            const RW::Message tMsg = RW::ErrorWords(eErr, ePlat);
            Check(!tMsg.sTitle.empty() && !tMsg.aParagraphs.empty(), "error has title and paragraph");
            Check(RW::IsRenderableAscii(tMsg.sTitle) && !ContainsJargon(tMsg.sTitle), "error title plain ASCII", tMsg.sTitle);
            if (ePlat == RW::Platform::Desktop) {
                Check(!RW::ContainsTouchOrPhoneWord(tMsg.sTitle), "desktop error title has no touch/phone words", tMsg.sTitle);
            }
            for (const std::string& sP : tMsg.aParagraphs) {
                Check(!sP.empty() && RW::IsRenderableAscii(sP) && !ContainsJargon(sP), "error paragraph plain ASCII", sP);
                if (ePlat == RW::Platform::Desktop) {
                    Check(!RW::ContainsTouchOrPhoneWord(sP), "desktop error has no touch/phone words", sP);
                }
            }
        }
    }

    const RW::Message tNoRealm = RW::ErrorWords(RW::RealmError::NoRealm, RW::Platform::Desktop);
    Check(!tNoRealm.bCanRetry && tNoRealm.sPrimaryButton.empty(), "NoRealm is a package fault with no retry");
    const RW::Message tClassicOff = RW::ErrorWordsFromXpReason(XP_REASON_CLASSIC_OFF, 0, RW::Platform::Desktop);
    const RW::Message tNoAnswer = RW::ErrorWordsFromXpReason(XP_REASON_NO_ANSWER, 0, RW::Platform::Desktop);
    Check(!tClassicOff.bCanRetry && tClassicOff.sTitle != tNoAnswer.sTitle,
          "XP_REASON_CLASSIC_OFF is distinct from unreachable and has no retry");

    const std::vector<std::string> aDesktopStrings = {
        RW::SignInIntro(RW::Platform::Desktop),
        RW::SignInPrivacyNotice(RW::Platform::Desktop),
        RW::CreateAccountIntro(RW::Platform::Desktop),
        RW::CreateAccountPrivacyNotice(RW::Platform::Desktop),
    };
    for (const std::string& s : aDesktopStrings) {
        Check(!s.empty() && RW::IsRenderableAscii(s) && !ContainsJargon(s) && !RW::ContainsTouchOrPhoneWord(s),
              "desktop sign-in string clean", s);
    }

    const int32_t aAllXpReasons[] = {
        XP_REASON_INTERNAL, XP_REASON_PROTOCOL, XP_REASON_CLOSED, XP_REASON_LOST,
        XP_REASON_NO_NETWORK, XP_REASON_NO_ADDRESS, XP_REASON_NO_ANSWER, XP_REASON_CERTIFICATE,
        XP_REASON_CLASSIC_OFF, XP_REASON_CLIENT_TOO_OLD, XP_REASON_UNAVAILABLE,
        XP_REASON_BAD_PROOF, XP_REASON_EXISTS, XP_REASON_INVALID_NAME, XP_REASON_RATE_LIMITED,
        XP_REASON_BANNED, XP_REASON_ACCOUNT_CLOSED, XP_REASON_IN_USE, XP_REASON_NOT_ALLOWED,
        XP_REASON_WRONG_PASSWORD, XP_REASON_NO_ACCOUNT,
        XP_REASON_NO_ENDPOINT, XP_REASON_TICKET, XP_REASON_WARLOCK, XP_REASON_AREA,
        XP_REASON_MODS, XP_REASON_SEAT_PROOF, XP_REASON_GAME_FULL, XP_REASON_GAME_OVER,
        XP_REASON_REVOKED, XP_REASON_NEEDS_EXPANSION, XP_REASON_NOT_TRANSLATABLE,
        XP_REASON_TOO_SLOW, XP_REASON_PAGE, 9999,
    };
    for (int32_t nReason : aAllXpReasons) {
        for (RW::Platform ePlat : {RW::Platform::Phone, RW::Platform::Desktop}) {
            const RW::Message tMsg = RW::ErrorWordsFromXpReason(nReason, nReason == XP_REASON_RATE_LIMITED ? 45 : 0, ePlat);
            Check(!tMsg.sTitle.empty() && !tMsg.aParagraphs.empty(), "XP_REASON maps to non-empty UI words");
            Check(RW::IsRenderableAscii(tMsg.sTitle) && !ContainsJargon(tMsg.sTitle), "XP_REASON title plain ASCII", tMsg.sTitle);
            if (ePlat == RW::Platform::Desktop) {
                Check(!RW::ContainsTouchOrPhoneWord(tMsg.sTitle), "desktop XP_REASON title clean", tMsg.sTitle);
            }
            for (const std::string& sP : tMsg.aParagraphs) {
                Check(!sP.empty() && RW::IsRenderableAscii(sP) && !ContainsJargon(sP), "XP_REASON paragraph plain ASCII", sP);
                if (ePlat == RW::Platform::Desktop) {
                    Check(!RW::ContainsTouchOrPhoneWord(sP), "desktop XP_REASON paragraph clean", sP);
                }
            }
        }
    }
    const RW::Message tCert = RW::ErrorWordsFromXpReason(XP_REASON_CERTIFICATE, 0, RW::Platform::Desktop);
    Check(!tCert.bCanRetry && tCert.sPrimaryButton.empty(), "XP_REASON_CERTIFICATE never offers retry/continue");
    const RW::Message tRate = RW::ErrorWordsFromXpReason(XP_REASON_RATE_LIMITED, 45, RW::Platform::Phone);
    Check(tRate.aParagraphs.size() >= 2 && tRate.aParagraphs[1].find("45 seconds") != std::string::npos,
          "XP_REASON_RATE_LIMITED shows detail seconds");
    const RW::Message tUnk = RW::ErrorWordsFromXpReason(9999, 0, RW::Platform::Desktop);
    const RW::Message tProto = RW::ErrorWordsFromXpReason(XP_REASON_PROTOCOL, 0, RW::Platform::Desktop);
    Check(tUnk.sTitle == tProto.sTitle, "unknown XP_REASON falls back to XP_REASON_PROTOCOL");
}

static void TestWarlockPolicy() {
    Check(RW::IsWarlockClass(7), "class 7 is Warlock");
    for (int c = 0; c < 7; ++c) {
        Check(!RW::IsWarlockClass(c), "classes 0..6 are not Warlock");
    }
    uint8_t aEq1[16];
    uint8_t aEq2[16];
    std::memset(aEq1, 0x42, sizeof(aEq1));
    std::memset(aEq2, 0x11, sizeof(aEq2));
    RW::SanitizeWarlockAppearance(aEq1, aEq2);
    Check(aEq1[0] == 0 && aEq1[1] == 1 && aEq1[2] == 0 && aEq1[15] == 0, "Warlock equip1 sanitized to cloaked RO");
    bool bEq2Clear = true;
    for (uint8_t v : aEq2) {
        if (v != 0xFF) bEq2Clear = false;
    }
    Check(bEq2Clear, "Warlock equip2 sanitized to 0xFF");

    const std::string sSub = RW::WarlockSlotSubtitle();
    Check(!sSub.empty() && sSub.size() <= 20 && RW::IsRenderableAscii(sSub), "Warlock slot subtitle short and ASCII", sSub);
    const RW::Message tWhy = RW::WarlockBlockedWords("Malakor");
    Check(tWhy.sTitle.find("Malakor") != std::string::npos, "Warlock blocked title names character", tWhy.sTitle);
    Check(!tWhy.aParagraphs.empty() && tWhy.aParagraphs[0].find("Warlock") != std::string::npos, "Warlock blocked message explains why");
}

static void TestRefusalWords() {
    for (int32_t n = 0; n < 256; ++n) {
        const std::string s = RW::RefusalWords(n);
        const std::string sWhat = std::to_string(n) + ": " + s;
        Check(s.size() > 15 && s.size() < 120 && s.back() == '.' && RW::IsRenderableAscii(s), "refusal is a sentence", sWhat);
        Check(!ContainsJargon(s) && !RW::ContainsTouchOrPhoneWord(s), "refusal in plain words", sWhat);
        for (const char* sz : {"port", "6112", "Battle.net", "Not Found"}) {
            Check(s.find(sz) == std::string::npos, "refusal without engine words", sWhat);
        }
    }
    Check(RW::RefusalWords(0x1f).find("already exists") != std::string::npos, "0x1f: the name is taken");
    Check(RW::RefusalWords(0x29).find("password") != std::string::npos, "0x29: the password");
    Check(RW::RefusalWords(0x2b).find("full") != std::string::npos, "0x2b: the game is full");
    Check(RW::RefusalWords(0x46).find("character") != std::string::npos, "0x46: the character");
}

static void TestSharedLayoutsAndFlows() {
    const auto aParas = RW::LicencesAndSourceParagraphs("https://example.org/source");
    Check(aParas.size() >= 6, "licences has all sections");
    auto fnWidth = [](const std::string& s) { return static_cast<int>(s.size()) * 10; };
    const RW::LicencesLayout tLicLay = RW::BuildLicencesLayout();
    const int nLicMaxW = tLicLay.rcTextPanel.nWidth - 40;
    for (const std::string& s : aParas) {
        Check(RW::IsRenderableAscii(s), "licence line ASCII", s);
        if (!s.empty()) {
            const auto aLines = RW::WrapLines(s, nLicMaxW, fnWidth);
            Check(!aLines.empty(), "wrapped lines non-empty");
            for (const std::string& sLine : aLines) {
                Check(fnWidth(sLine) <= nLicMaxW, "wrapped line fits shared licences panel width", sLine);
            }
        }
    }
    Check(RW::IsValidSourceOfferUrl("https://example.org/mxl2012-pocket"), "https URL valid");
    Check(!RW::IsValidSourceOfferUrl("ftp://example.org/src"), "ftp URL invalid");
    Check(!RW::IsValidSourceOfferUrl("https://example.org/with space"), "space in URL invalid");

    for (RW::Platform ePlat : {RW::Platform::Phone, RW::Platform::Desktop}) {
        const RW::SignInLayout tSignIn = RW::BuildSignInLayout(ePlat);
        CheckNoOverlapInBounds(RW::LayoutRects(tSignIn), "shared SignInLayout");
        Check(tSignIn.bHasKeyboardToggle == (ePlat == RW::Platform::Phone), "SignIn keyboard toggle phone-only");

        const RW::CreateAccountLayout tCreate = RW::BuildCreateAccountLayout(ePlat);
        CheckNoOverlapInBounds(RW::LayoutRects(tCreate), "shared CreateAccountLayout");
        Check(tCreate.bHasKeyboardToggle == (ePlat == RW::Platform::Phone), "CreateAccount keyboard toggle phone-only");
    }
    CheckNoOverlapInBounds(RW::LayoutRects(RW::BuildCharListLayout()), "shared CharListLayout");
    CheckNoOverlapInBounds(RW::LayoutRects(tLicLay), "shared LicencesLayout");
    CheckNoOverlapInBounds(RW::LayoutRects(RW::BuildWaitLayout()), "shared WaitLayout");

    const RW::ErrorFollowUp tNoRealmFollow = RW::ErrorFollowUpForResult(RW::RealmError::NoRealm, XP_REASON_NONE, RW::Platform::Desktop);
    Check(tNoRealmFollow.ePrimary == RW::ScreenAction::None && tNoRealmFollow.eBack == RW::ScreenAction::ReturnToTitle,
          "NoRealm has no retry and returns to title");
    const RW::ErrorFollowUp tClassicFollow =
        RW::ErrorFollowUpForResult(RW::RealmError::Disabled, XP_REASON_CLASSIC_OFF, RW::Platform::Desktop);
    Check(tClassicFollow.ePrimary == RW::ScreenAction::None, "CLASSIC_OFF offers no retry");
    const RW::ErrorFollowUp tCertFollow =
        RW::ErrorFollowUpForResult(RW::RealmError::RealmDown, XP_REASON_CERTIFICATE, RW::Platform::Desktop);
    Check(tCertFollow.ePrimary == RW::ScreenAction::None, "CERTIFICATE offers no retry");
    const RW::ErrorFollowUp tWrongPwFollow =
        RW::ErrorFollowUpForResult(RW::RealmError::WrongPassword, XP_REASON_WRONG_PASSWORD, RW::Platform::Desktop);
    Check(tWrongPwFollow.ePrimary == RW::ScreenAction::RetryCurrent, "WRONG_PASSWORD offers retry");
}

static void TestInputTailClipping() {
    auto fnCharWidth = [](const std::string& s) {
        int nPx = 0;
        for (size_t i = 0; i < s.size();) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (c < 0x80) {
                nPx += (c == 'W' || c == 'M') ? 18 : 10;
                i += 1;
            } else {
                nPx += 16;
                i += (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4;
            }
        }
        return nPx;
    };

    const RW::SignInLayout tSignIn = RW::BuildSignInLayout(RW::Platform::Desktop);
    const RW::CreateAccountLayout tCreate = RW::BuildCreateAccountLayout(RW::Platform::Desktop);
    const int nSignInBudget = tSignIn.rcAccountField.nWidth - 24;
    const int nCreateBudget = tCreate.rcPasswordField.nWidth - 24;

    Check(RW::FitInputTail("", nSignInBudget, fnCharWidth).empty(), "FitInputTail empty input stays empty");
    Check(RW::FitInputTail("Wanderer", 0, fnCharWidth).empty(), "FitInputTail zero budget yields empty");
    Check(RW::FitInputTail("Wanderer", nSignInBudget, fnCharWidth) == "Wanderer", "short username fits without clipping");

    // 64-char masked password fits inside both sign-in and create-account password boxes with caret visible.
    RW::SecretInput tLongPass(64);
    for (int i = 0; i < 64; ++i) {
        tLongPass.Type('p');
    }
    const std::string sMasked = tLongPass.Masked();
    for (const RW::Rect& rc : {tSignIn.rcPasswordField, tCreate.rcPasswordField}) {
        const int nBudget = rc.nWidth - 24;
        const std::string sTail = RW::FitInputTail(sMasked, nBudget, fnCharWidth);
        const int nW = fnCharWidth(sTail);
        const int nCaretX = rc.nX + 12 + nW + 2;
        Check(!sTail.empty() && nW <= nBudget, "64-char masked password clips to inner budget", std::to_string(nW));
        Check(sMasked.size() >= sTail.size() && sMasked.compare(sMasked.size() - sTail.size(), sTail.size(), sTail) == 0,
              "clipped password is a trailing suffix");
        Check(nCaretX < rc.nX + rc.nWidth - 8, "caret stays visible inside password field");
    }

    // 31-char wide username (WWWW...) fits inside sign-in account field with caret visible.
    const std::string sWideUser = std::string(30, 'W') + "Z";
    const std::string sUserTail = RW::FitInputTail(sWideUser, nSignInBudget, fnCharWidth);
    const int nUserW = fnCharWidth(sUserTail);
    const int nUserCaretX = tSignIn.rcAccountField.nX + 12 + nUserW + 2;
    Check(!sUserTail.empty() && sUserTail.back() == 'Z' && nUserW <= nSignInBudget,
          "31-char wide username clips to trailing suffix within budget", sUserTail);
    Check(nUserCaretX < tSignIn.rcAccountField.nX + tSignIn.rcAccountField.nWidth - 8,
          "caret stays visible inside username field");

    // UTF-8 multibyte input never splits a 2-, 3-, or 4-byte codepoint at the clip boundary.
    const std::string sUtf8 = "J\xC3\xBCrgen\xE2\x82\xAC\xE6\x97\xA5\xF0\x9F\x98\x80tail";
    for (int nBudget = 1; nBudget <= fnCharWidth(sUtf8) + 8; ++nBudget) {
        const std::string sTail = RW::FitInputTail(sUtf8, nBudget, fnCharWidth);
        Check(fnCharWidth(sTail) <= nBudget, "UTF-8 tail fits budget", std::to_string(nBudget));
        if (!sTail.empty()) {
            const unsigned char cLead = static_cast<unsigned char>(sTail[0]);
            Check((cLead & 0xC0) != 0x80, "UTF-8 tail never begins on a continuation byte", std::to_string(nBudget));
        }
    }
    Check(fnCharWidth(RW::FitInputTail(sMasked, nCreateBudget, fnCharWidth)) <= nCreateBudget,
          "create password field budget honored");
}

static void TestBuildConfigAndLastUsername() {
    std::vector<uint8_t> aFp;
    const std::string sGoodHex = "0123456789abcdefABCDEF01234567890123456789abcdefABCDEF0123456789";
    Check(RB::ParseFingerprintHex(sGoodHex, &aFp) && aFp.size() == 32 && aFp[0] == 0x01 && aFp[7] == 0xEF &&
              !RB::IsAllZeroTrust(aFp),
          "ParseFingerprintHex decodes 64-hex SHA-256");
    std::vector<uint8_t> aZeroFp;
    Check(RB::ParseFingerprintHex(std::string(64, '0'), &aZeroFp) && RB::IsAllZeroTrust(aZeroFp),
          "IsAllZeroTrust detects all-zero fingerprint");
    Check(!RB::ParseFingerprintHex("short", &aFp) && !RB::ParseFingerprintHex(std::string(64, 'g'), &aFp),
          "ParseFingerprintHex rejects bad length or non-hex");

    Check(RB::IsPlaceholderHost("") && RB::IsPlaceholderHost("localhost") && RB::IsPlaceholderHost("127.0.0.1:24112") &&
              RB::IsPlaceholderHost("[::1]:24112") && RB::IsPlaceholderHost("0.0.0.0") &&
              RB::IsPlaceholderHost("unconfigured.invalid") && RB::IsPlaceholderHost("host with space") &&
              RB::IsPlaceholderHost("realm.example.com;version=0.1.0"),
          "IsPlaceholderHost refuses empty, loopback, placeholders, and marker delimiters");
    Check(!RB::IsPlaceholderHost("realm.example.com:24112"), "IsPlaceholderHost accepts valid realm host");
    Check(RB::IsPlaceholderVersion("") && RB::IsPlaceholderVersion("1.14d"), "IsPlaceholderVersion refuses empty and 1.14d");
    Check(!RB::IsPlaceholderVersion(D2_APP_VERSION), "build D2_APP_VERSION is not a placeholder", D2_APP_VERSION);
#if defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD
    Check(std::string(RB::ReleaseBuildMarker()).rfind("D2_RELEASE_BUILD=1;host=", 0) == 0,
          "release build embeds positive release marker");
#else
    Check(std::string(RB::ReleaseBuildMarker()).empty(), "non-release build omits positive release marker");
#endif
#if !((defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD) || (defined(D2_HAS_VALID_SOURCE_URL) && D2_HAS_VALID_SOURCE_URL))
    Check(std::string(RW::UnconfiguredSourceMarker()).find("UNCONFIGURED-SOURCE-URL") != std::string::npos,
          "unconfigured build retains UNCONFIGURED-SOURCE-URL marker");
    Check(!RW::IsBuildReleasable(), "unconfigured build reports not releasable");
#endif

    const RB::XplayConfig tRelBad =
        RB::BuildXplayConfig("127.0.0.1:24112", std::string(64, '0'), "1.14d", "override.example:24112", true, "/tmp", "");
    Check(tRelBad.sHost.empty() && RB::IsAllZeroTrust(tRelBad.aTrust) && tRelBad.sClientVersion.empty(),
          "release config refuses placeholders and ignores D2_XPLAY_HOST");

    const RB::XplayConfig tRelGood = RB::BuildXplayConfig("realm.example.com:24112", sGoodHex, D2_APP_VERSION,
                                                          "127.0.0.1:9999", true, "/tmp", "https://example.org/src");
    Check(tRelGood.sHost == "realm.example.com:24112" && !RB::IsAllZeroTrust(tRelGood.aTrust) &&
              tRelGood.sClientVersion == D2_APP_VERSION,
          "release config keeps baked host/trust/version and ignores D2_XPLAY_HOST");

    const RB::XplayConfig tDev =
        RB::BuildXplayConfig("", "", D2_APP_VERSION, "127.0.0.1:24112", false, "/tmp", "");
    Check(tDev.sHost == "127.0.0.1:24112" && tDev.sClientVersion == D2_APP_VERSION,
          "dev config takes D2_XPLAY_HOST and build D2_APP_VERSION");

    const std::string sTmpBase = TestTempBase() + "/d2_realm_lastuser_" + std::to_string(::getpid());
    ::mkdir(sTmpBase.c_str(), 0755);
    const std::string sParent = sTmpBase + "/app_parent";
    ::mkdir(sParent.c_str(), 0755);
    ::chmod(sParent.c_str(), 0755);
    const std::string sSubdir = RB::DefaultLoginSubdir(sParent);
    Check(sSubdir == sParent + "/realm", "DefaultLoginSubdir uses dedicated realm child folder", sSubdir);
    Check(RB::EnsurePrivateLoginDir(sSubdir), "EnsurePrivateLoginDir creates 0700 subdir inside 0755 parent");
    struct stat stParent{}, stSub{};
    Check(::lstat(sParent.c_str(), &stParent) == 0 && (stParent.st_mode & 0777) == 0755, "parent app folder remains 0755");
    Check(::lstat(sSubdir.c_str(), &stSub) == 0 && S_ISDIR(stSub.st_mode) && (stSub.st_mode & 0777) == 0700,
          "dedicated login subdir has mode 0700");

    ::chmod(sSubdir.c_str(), 0755);
    Check(RB::EnsurePrivateLoginDir(sSubdir), "EnsurePrivateLoginDir tightens wide existing subdir");
    Check(::lstat(sSubdir.c_str(), &stSub) == 0 && (stSub.st_mode & 0777) == 0700, "tightened subdir has mode 0700");

    const std::string sLinkDir = sTmpBase + "/sym_realm";
    ::symlink(sParent.c_str(), sLinkDir.c_str());
    Check(!RB::EnsurePrivateLoginDir(sLinkDir), "EnsurePrivateLoginDir refuses symlink");

    // Last-username persistence: saves valid username only, rejects invalid names and symlinks.
    Check(RB::LoadLastUsername(sSubdir).empty(), "no last username initially");
    Check(RB::SaveLastUsername(sSubdir, "Aurelia_01"), "SaveLastUsername writes valid username");
    Check(RB::LoadLastUsername(sSubdir) == "Aurelia_01", "LoadLastUsername reads saved username");
    struct stat stFile{};
    const std::string sUserFile = sSubdir + "/last_username.txt";
    Check(::lstat(sUserFile.c_str(), &stFile) == 0 && S_ISREG(stFile.st_mode) && (stFile.st_mode & 0777) == 0600,
          "last_username.txt has mode 0600");
    Check(RB::SaveLastUsername(sSubdir, "Vaelen-99"), "SaveLastUsername overwrites atomically");
    Check(RB::LoadLastUsername(sSubdir) == "Vaelen-99", "LoadLastUsername reflects updated username");
    Check(!RB::SaveLastUsername(sSubdir, "bad name with spaces"), "SaveLastUsername rejects invalid username");
    Check(!RB::SaveLastUsername(sSubdir, "line1\npassword"), "SaveLastUsername rejects newline injection");
    Check(RB::LoadLastUsername(sSubdir) == "Vaelen-99", "failed save leaves previous valid username intact");

    ::unlink(sUserFile.c_str());
    const std::string sTarget = sTmpBase + "/victim.txt";
    {
        std::ofstream tOut(sTarget, std::ios::binary);
        tOut << "untouched";
    }
    ::symlink(sTarget.c_str(), sUserFile.c_str());
    Check(!RB::SaveLastUsername(sSubdir, "Hero"), "SaveLastUsername refuses symlink destination");
    Check(RB::LoadLastUsername(sSubdir).empty(), "LoadLastUsername refuses symlink");
    Check(ReadFileWhole(sTarget) == "untouched", "symlink target untouched");

    ::unlink(sUserFile.c_str());
    ::unlink(sTarget.c_str());
    ::unlink(sLinkDir.c_str());
    ::rmdir(sSubdir.c_str());
    ::rmdir(sParent.c_str());
    ::rmdir(sTmpBase.c_str());
}

static std::string gsEnds;
static void NoteEnd(char c) { gsEnds += D2Net::SRC::RealmLink::IsActive() ? static_cast<char>(c - 'a' + 'A') : c; }

namespace MockXp {
struct State {
    bool bOpen = false;
    int32_t nOpenResult = XP_OK;
    int32_t nBnetState = XP_STATE_CLOSED;
    int32_t nBnetReason = XP_REASON_NONE;
    uint32_t nBnetDetail = 0;
    int32_t nGameState = XP_STATE_CLOSED;
    int32_t nGameReason = XP_REASON_NONE;
    uint32_t nGameOpened = 1;
    bool bLastCreate = false;
    std::string sLastAccount;
    int nSignInCalls = 0;
    int nCreateCalls = 0;
    int nSignOutCalls = 0;
    int nCloseCalls = 0;
};
static State g;

static uint32_t XP_CALL AbiVersion(void) { return XP_ABI_VERSION; }
static const char* XP_CALL BuildInfo(void) { return "stub-test-2"; }
static int32_t XP_CALL Open(const xp_config* pCfg) {
    if (!pCfg || pCfg->struct_size != sizeof(xp_config) || pCfg->abi_version != XP_ABI_VERSION) {
        return XP_E_ARGUMENT;
    }
    if (g.nOpenResult != XP_OK) {
        return g.nOpenResult;
    }
    g.bOpen = true;
    return XP_OK;
}
static int32_t XP_CALL Close(void) {
    g.bOpen = false;
    g.nBnetState = XP_STATE_CLOSED;
    g.nGameState = XP_STATE_CLOSED;
    g.nCloseCalls++;
    NoteEnd('c');
    return XP_OK;
}
static int32_t XP_CALL SignIn(const xp_credentials* pCred) {
    if (!g.bOpen || !pCred || pCred->struct_size != sizeof(xp_credentials) || pCred->reserved != 0 ||
        !pCred->account || !pCred->password) {
        return XP_E_ARGUMENT;
    }
    g.bLastCreate = false;
    g.sLastAccount = pCred->account;
    g.nSignInCalls++;
    g.nBnetState = XP_STATE_OPENING;
    NoteEnd('i');
    return XP_OK;
}
static int32_t XP_CALL CreateAccount(const xp_credentials* pCred) {
    if (!g.bOpen || !pCred || pCred->struct_size != sizeof(xp_credentials) || pCred->reserved != 0 ||
        !pCred->account || !pCred->password) {
        return XP_E_ARGUMENT;
    }
    g.bLastCreate = true;
    g.sLastAccount = pCred->account;
    g.nCreateCalls++;
    g.nBnetState = XP_STATE_OPENING;
    NoteEnd('r');
    return XP_OK;
}
static int32_t XP_CALL SignedIn(xp_login_info* pOut) {
    if (!pOut || pOut->struct_size != sizeof(xp_login_info) || g.nBnetState != XP_STATE_OPEN) {
        return XP_E_STATE;
    }
    pOut->reserved = 0;
    std::snprintf(pOut->account, sizeof(pOut->account), "%s", g.sLastAccount.empty() ? "Hero" : g.sLastAccount.c_str());
    return XP_OK;
}
static int32_t XP_CALL SignOut(void) {
    g.nBnetState = XP_STATE_CLOSED;
    g.nSignOutCalls++;
    NoteEnd('s');
    return XP_OK;
}
static int32_t XP_CALL GetChannel(int32_t nCh, xp_channel_info* pOut) {
    if (!g.bOpen || !pOut || pOut->struct_size != sizeof(xp_channel_info)) {
        return XP_E_ARGUMENT;
    }
    if (nCh == XP_CHANNEL_BNET) {
        pOut->state = g.nBnetState;
        pOut->reason = g.nBnetReason;
        pOut->detail = g.nBnetDetail;
        pOut->opened = 1;
        return XP_OK;
    }
    if (nCh == XP_CHANNEL_GAME) {
        pOut->state = g.nGameState;
        pOut->reason = g.nGameReason;
        pOut->opened = g.nGameOpened;
        return XP_OK;
    }
    return XP_E_ARGUMENT;
}
static int32_t XP_CALL CloseChannel(int32_t nCh) {
    if (nCh == XP_CHANNEL_BNET) {
        g.nBnetState = XP_STATE_CLOSED;
        NoteEnd('b');
    }
    if (nCh == XP_CHANNEL_GAME) g.nGameState = XP_STATE_CLOSED;
    return XP_OK;
}
}  // namespace MockXp

static void LetGo() { NoteEnd('l'); }

static struct {
    int nCalls = 0;
    bool bRefuse = false;
    std::string sAccount;
} gtTaken;

static bool TakeOver(const char* szAccount) {
    gtTaken.nCalls++;
    gtTaken.sAccount = szAccount;
    return !gtTaken.bRefuse;
}

static void TestXplayCAbiBackend() {
    MockXp::g = {};
    RB::XpApi tApi{};
    tApi.abi_version = MockXp::AbiVersion;
    tApi.build_info = MockXp::BuildInfo;
    tApi.open = MockXp::Open;
    tApi.close = MockXp::Close;
    tApi.sign_in = MockXp::SignIn;
    tApi.create_account = MockXp::CreateAccount;
    tApi.signed_in = MockXp::SignedIn;
    tApi.sign_out = MockXp::SignOut;
    tApi.get_channel = MockXp::GetChannel;
    tApi.close_channel = MockXp::CloseChannel;

    const std::string sMockDir = TestTempBase() + "/d2_realm_mock_dir_" + std::to_string(::getpid());
    Check(RB::EnsurePrivateLoginDir(sMockDir), "mock data dir created");
    ::unlink((sMockDir + "/last_username.txt").c_str());

    RB::XplayConfig tCfg;
    tCfg.sHost = "realm.example.com:24112";
    tCfg.aTrust.assign(32, 0x22);
    tCfg.sDataDir = sMockDir;
    tCfg.sClientVersion = D2_APP_VERSION;

    {
        MockXp::g.nOpenResult = XP_E_NO_REALM;
        RB::XplayBackend tNoRealm(tApi, tCfg);
        Check(!tNoRealm.OpenSession() && tNoRealm.LastOpenError() == XP_E_NO_REALM,
              "XplayBackend reports XP_E_NO_REALM on OpenSession failure");
        Check(!D2Net::SRC::RealmLink::IsActive(), "RealmLink stays off after XP_E_NO_REALM");
        tNoRealm.StartSignIn("Wanderer", "Pass123!");
        const RB::AuthResult tRes = tNoRealm.Poll();
        Check(tRes.bDone && tRes.eError == RW::RealmError::NoRealm && tRes.nXpReason == XP_REASON_NONE,
              "XplayBackend maps XP_E_NO_REALM to RealmError::NoRealm");
        MockXp::g.nOpenResult = XP_OK;
    }

    RB::XplayBackend tXp(tApi, tCfg);
    Check(tXp.OpenSession() && D2Net::SRC::RealmLink::IsActive(), "XplayBackend opens session and sets RealmLink");
    Check(tXp.BuildInfo() == "stub-test-2", "XplayBackend reports xp_build_info");
    Check(tXp.LastUsername().empty(), "LastUsername initially empty");

    tXp.StartSignIn("PlayerOne", "NeverSavedPass99!");
    Check(MockXp::g.nSignInCalls == 1 && !MockXp::g.bLastCreate && MockXp::g.sLastAccount == "PlayerOne",
          "XplayBackend calls xp_sign_in with credentials");
    Check(!tXp.Poll().bDone, "XplayBackend waits while XP_STATE_OPENING");

    gtTaken = {};
    RB::SetEngineLink({TakeOver, LetGo});

    const int32_t aCases[] = {XP_REASON_NO_ACCOUNT, XP_REASON_WRONG_PASSWORD, XP_REASON_ACCOUNT_CLOSED,
                              XP_REASON_BANNED, XP_REASON_IN_USE, XP_REASON_EXISTS, XP_REASON_INVALID_NAME,
                              XP_REASON_UNAVAILABLE, XP_REASON_CLIENT_TOO_OLD, XP_REASON_CLASSIC_OFF,
                              XP_REASON_CERTIFICATE};
    for (int32_t nR : aCases) {
        tXp.StartSignIn("FailAcc", "NeverSavedPass99!");
        MockXp::g.nBnetState = XP_STATE_ENDED;
        MockXp::g.nBnetReason = nR;
        const RB::AuthResult tRes = tXp.Poll();
        Check(tRes.bDone && tRes.nXpReason == nR, "XplayBackend surfaces exact XP_REASON");
    }
    Check(tXp.LastUsername().empty(), "failed sign-in never saves username");
    Check(gtTaken.nCalls == 0, "the engine takes over nothing that is not signed in");

    RB::SetEngineLink({});
    MockXp::g.nBnetReason = XP_REASON_NONE;
    tXp.StartSignIn("PlayerOne", "NeverSavedPass99!");
    MockXp::g.nBnetState = XP_STATE_OPEN;
    const RB::AuthResult tNoEngine = tXp.Poll();
    Check(tNoEngine.bDone && !tNoEngine.bEngineTookOver && tNoEngine.nXpReason == XP_REASON_INTERNAL,
          "without the engine no sign-in is good");
    Check(tXp.LastUsername().empty(), "refused takeover does not save username");

    RB::SetEngineLink({TakeOver, LetGo});
    gtTaken.bRefuse = true;
    tXp.StartSignIn("PlayerOne", "NeverSavedPass99!");
    MockXp::g.nBnetState = XP_STATE_OPEN;
    gsEnds.clear();
    const RB::AuthResult tRefused = tXp.Poll();
    Check(tRefused.bDone && !tRefused.bEngineTookOver && tRefused.nXpReason == XP_REASON_INTERNAL && gtTaken.nCalls == 1,
          "nor when the engine refuses");
    Check(gsEnds == "LB" && MockXp::g.nBnetState == XP_STATE_CLOSED,
          "the engine lets go of a refused session, then BNET closes", gsEnds);
    gtTaken = {};

    tXp.StartCreateAccount("NewHero", "NeverSavedCreatePw88!");
    Check(MockXp::g.nCreateCalls == 1 && MockXp::g.bLastCreate && MockXp::g.sLastAccount == "NewHero",
          "XplayBackend calls xp_create_account");
    MockXp::g.nBnetState = XP_STATE_OPEN;
    MockXp::g.nBnetReason = XP_REASON_NONE;
    const RB::AuthResult tOk = tXp.Poll();
    Check(tOk.bDone && tOk.eError == RW::RealmError::None && tOk.sAccount == "NewHero" && tOk.bEngineTookOver,
          "XplayBackend create-account open");
    Check(tXp.LastUsername() == "NewHero", "successful create-account remembers username");
    Check(!DirContainsNeedle(sMockDir, "NeverSavedCreatePw88!"), "create-account password never written to disk");

    gsEnds.clear();
    tXp.StartSignIn("PlayerTwo", "NeverSavedPass99!");
    Check(gsEnds == "LBI", "a new sign-in: the engine lets go, BNET closes, BNET opens", gsEnds);
    MockXp::g.nBnetState = XP_STATE_OPEN;
    const RB::AuthResult tOk2 = tXp.Poll();
    Check(tOk2.bDone && tOk2.sAccount == "PlayerTwo" && tOk2.bEngineTookOver, "XplayBackend sign-in open");
    Check(tXp.LastUsername() == "PlayerTwo", "successful sign-in updates remembered username");
    Check(!DirContainsNeedle(sMockDir, "NeverSavedPass99!"), "sign-in password never written to disk");

    gsEnds.clear();
    tXp.Cancel();
    Check(gsEnds == "LB", "cancel: the engine lets go, then BNET closes", gsEnds);

    MockXp::g.nGameState = XP_STATE_OPEN;
    Check(tXp.IsInRealmGame(), "IsInRealmGame true while GAME open");
    MockXp::g.nGameState = XP_STATE_ENDED;
    MockXp::g.nGameReason = XP_REASON_PAGE;
    MockXp::g.nGameOpened = 2;
    Check(tXp.PollInGameXpReason() == XP_REASON_PAGE, "PollInGameXpReason reports XP_REASON_PAGE");
    Check(tXp.PollInGameXpReason() == XP_REASON_NONE, "PollInGameXpReason fires once per opening");

    gsEnds.clear();
    tXp.SignOut();
    Check(MockXp::g.nSignOutCalls == 1, "SignOut calls xp_sign_out");
    Check(gsEnds == "LS", "sign out: the engine lets go, then every channel closes", gsEnds);
    gsEnds.clear();
    tXp.CloseSession();
    Check(MockXp::g.nCloseCalls == 1 && !D2Net::SRC::RealmLink::IsActive(), "CloseSession clears RealmLink");
    Check(gsEnds == "LC", "first the engine lets go, then the library closes, then the flag goes", gsEnds);
    RB::SetEngineLink({});
    ::unlink((sMockDir + "/last_username.txt").c_str());
    ::rmdir(sMockDir.c_str());
}

#if defined(D2_XPLAY_STUB_TEST) && D2_XPLAY_STUB_TEST
static RB::AuthResult WaitPoll(RB::XplayBackend& tXp, int nMaxMs = 2000) {
    const auto tEnd = std::chrono::steady_clock::now() + std::chrono::milliseconds(nMaxMs);
    while (std::chrono::steady_clock::now() < tEnd) {
        RB::AuthResult tRes = tXp.Poll();
        if (tRes.bDone) {
            return tRes;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return {};
}

static std::vector<std::string> DrainXpLogs() {
    std::vector<std::string> aLines;
    char aBuf[512];
    uint32_t nSize = 0;
    while (xp_next_log(aBuf, sizeof(aBuf), &nSize) == XP_OK) {
        aLines.emplace_back(aBuf, nSize);
    }
    return aLines;
}

static std::atomic<int32_t> gnReaderGot{1};

[[noreturn]] static void ExitWhileReading(const std::string& sDir) {
    ::alarm(20);
    std::atexit([] {
        for (int i = 0; i < 300 && gnReaderGot == 1; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        ::_exit(gnReaderGot != XP_E_STATE ? 11 : !D2Net::SRC::RealmLink::IsActive() ? 12 : 0);
    });
    RB::XplayConfig tCfg;
    tCfg.sHost = "127.0.0.1:24112";
    tCfg.nTrustKind = XP_TRUST_FINGERPRINT;
    tCfg.aTrust.assign(32, 0x11);
    tCfg.sDataDir = sDir;
    tCfg.sClientVersion = D2_APP_VERSION;
    static RB::XplayBackend tXp(RB::XpApi::DefaultLinked(), tCfg);
    RB::SetEngineLink({TakeOver, LetGo});
    xp_stub_script("delay=5");
    tXp.OpenSession();
    tXp.StartSignIn("ReaderAcc", "ReaderPass1!");
    if (!WaitPoll(tXp).bEngineTookOver) {
        ::_exit(10);
    }
    std::thread([] {
        static uint8_t aFrame[XP_MAX_BNET_FRAME];
        uint32_t nSize = 0;
        int32_t n;
        do {
            n = xp_recv(XP_CHANNEL_BNET, aFrame, sizeof(aFrame), &nSize, 1000);
        } while (n == XP_OK || n == XP_E_EMPTY);
        gnReaderGot = n;
    }).detach();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::exit(1);
}

static void TestExitWhileReading() {
    const std::string sDir = TestTempBase() + "/d2_realm_menus_exit_test_" + std::to_string(::getpid());
    ::mkdir(sDir.c_str(), 0700);
    std::fflush(nullptr);
    const pid_t nPid = ::fork();
    if (!nPid) {
        ExitWhileReading(sDir);
    }
    int nStatus = -1;
    ::waitpid(nPid, &nStatus, 0);
    ::unlink((sDir + "/last_username.txt").c_str());
    ::rmdir(sDir.c_str());
    Check(WIFEXITED(nStatus) && WEXITSTATUS(nStatus) == 0,
          "exit() with a waiting reader: it gets XP_E_STATE and the flag stays on", std::to_string(nStatus));
}

static void TestRealXplayStubLibrary() {
    const std::string sDir = TestTempBase() + "/d2_realm_menus_stub_test_" + std::to_string(::getpid());
    Check(RB::EnsurePrivateLoginDir(sDir), "stub test private dir created 0700");
    ::unlink((sDir + "/last_username.txt").c_str());

    {
        RB::XplayConfig tEmptyHost;
        tEmptyHost.sHost = "";
        tEmptyHost.nTrustKind = XP_TRUST_FINGERPRINT;
        tEmptyHost.aTrust.assign(32, 0x11);
        tEmptyHost.sDataDir = sDir;
        tEmptyHost.sClientVersion = D2_APP_VERSION;
        RB::XplayBackend tBadHost(RB::XpApi::DefaultLinked(), tEmptyHost);
        Check(xp_stub_script("delay=5") == XP_OK, "stub script set for empty host check");
        Check(!tBadHost.OpenSession() && tBadHost.LastOpenError() == XP_E_NO_REALM,
              "real stub returns XP_E_NO_REALM for empty host");
        tBadHost.StartSignIn("Hero", "Pass123!");
        const RB::AuthResult tRes = tBadHost.Poll();
        Check(tRes.bDone && tRes.eError == RW::RealmError::NoRealm, "empty host maps to RealmError::NoRealm");

        RB::XplayConfig tZeroFp;
        tZeroFp.sHost = "127.0.0.1:24112";
        tZeroFp.nTrustKind = XP_TRUST_FINGERPRINT;
        tZeroFp.aTrust.assign(32, 0);
        tZeroFp.sDataDir = sDir;
        tZeroFp.sClientVersion = D2_APP_VERSION;
        RB::XplayBackend tBadFp(RB::XpApi::DefaultLinked(), tZeroFp);
        Check(xp_stub_script("delay=5 strict=1") == XP_OK, "stub script strict=1");
        Check(!tBadFp.OpenSession() && tBadFp.LastOpenError() == XP_E_NO_REALM,
              "real stub strict=1 returns XP_E_NO_REALM for all-zero fingerprint");
    }

    RB::XplayConfig tCfg;
    tCfg.sHost = "127.0.0.1:24112";
    tCfg.nTrustKind = XP_TRUST_FINGERPRINT;
    tCfg.aTrust.assign(32, 0x11);
    tCfg.sDataDir = sDir;
    tCfg.sClientVersion = D2_APP_VERSION;

    RB::XplayBackend tXp(RB::XpApi::DefaultLinked(), tCfg);
    Check(xp_stub_script("delay=5") == XP_OK, "real stub accepts delay=5 script");
    Check(tXp.OpenSession() && D2Net::SRC::RealmLink::IsActive(), "real stub OpenSession succeeds");
    Check(tXp.BuildInfo().rfind("stub", 0) == 0, "real stub xp_build_info starts with stub", tXp.BuildInfo());

    // Scripted sign_in= and create_account= reasons.
    const struct {
        const char* szScript;
        bool bCreate;
        int32_t nExpectReason;
        const char* szExpectTitleSubstr;
        bool bExpectRetry;
    } aStubCases[] = {
        {"delay=5 sign_in=CLASSIC_OFF", false, XP_REASON_CLASSIC_OFF, "classic clients", false},
        {"delay=5 sign_in=NO_ACCOUNT", false, XP_REASON_NO_ACCOUNT, "Account not found", true},
        {"delay=5 sign_in=WRONG_PASSWORD", false, XP_REASON_WRONG_PASSWORD, "Wrong password", true},
        {"delay=5 sign_in=ACCOUNT_CLOSED", false, XP_REASON_ACCOUNT_CLOSED, "Account closed", false},
        {"delay=5 sign_in=BANNED", false, XP_REASON_BANNED, "Account banned", false},
        {"delay=5 sign_in=IN_USE", false, XP_REASON_IN_USE, "Already signed in", true},
        {"delay=5 sign_in=UNAVAILABLE", false, XP_REASON_UNAVAILABLE, "Realm unavailable", true},
        {"delay=5 sign_in=CLIENT_TOO_OLD", false, XP_REASON_CLIENT_TOO_OLD, "Update needed", false},
        {"delay=5 sign_in=CERTIFICATE", false, XP_REASON_CERTIFICATE, "Connection blocked", false},
        {"delay=5 sign_in=RATE_LIMITED:45", false, XP_REASON_RATE_LIMITED, "Too many tries", true},
        {"delay=5 create_account=EXISTS", true, XP_REASON_EXISTS, "already taken", true},
        {"delay=5 create_account=INVALID_NAME", true, XP_REASON_INVALID_NAME, "Invalid account name", true},
        {"delay=5 create_account=RATE_LIMITED:30", true, XP_REASON_RATE_LIMITED, "Too many tries", true},
    };
    for (const auto& tc : aStubCases) {
        Check(xp_stub_script(tc.szScript) == XP_OK, "real stub script valid", tc.szScript);
        if (tc.bCreate) {
            tXp.StartCreateAccount("TestCreate", "StubSecretPass1!");
        } else {
            tXp.StartSignIn("TestUser", "StubSecretPass1!");
        }
        const RB::AuthResult tRes = WaitPoll(tXp);
        Check(tRes.bDone && tRes.nXpReason == tc.nExpectReason, "real stub delivers exact XP_REASON", tc.szScript);
        const RW::Message tMsg = RW::ErrorWordsFromXpReason(tRes.nXpReason, tRes.nXpDetail, RW::Platform::Desktop);
        Check(tMsg.sTitle.find(tc.szExpectTitleSubstr) != std::string::npos, "real stub error shows right words", tMsg.sTitle);
        Check(tMsg.bCanRetry == tc.bExpectRetry, "real stub error retry flag matches", tc.szScript);
    }

    // Manual reason-name accounts in stub (no underscores).
    Check(xp_stub_script("delay=5") == XP_OK, "reset stub script for manual reason accounts");
    const struct {
        const char* szAccount;
        int32_t nExpectReason;
    } aManualCases[] = {
        {"NOACCOUNT", XP_REASON_NO_ACCOUNT},
        {"WRONGPASSWORD", XP_REASON_WRONG_PASSWORD},
        {"EXISTS", XP_REASON_EXISTS},
        {"ACCOUNTCLOSED", XP_REASON_ACCOUNT_CLOSED},
        {"BANNED", XP_REASON_BANNED},
        {"INUSE", XP_REASON_IN_USE},
        {"RATELIMITED", XP_REASON_RATE_LIMITED},
        {"UNAVAILABLE", XP_REASON_UNAVAILABLE},
        {"CERTIFICATE", XP_REASON_CERTIFICATE},
    };
    for (const auto& tc : aManualCases) {
        tXp.StartSignIn(tc.szAccount, "ManualSecretPass2!");
        const RB::AuthResult tRes = WaitPoll(tXp);
        Check(tRes.bDone && tRes.nXpReason == tc.nExpectReason, "manual reason-name account triggers reason", tc.szAccount);
    }

    // Successful create_account and sign_in + last-username persistence + zero password leakage.
    gtTaken = {};
    RB::SetEngineLink({TakeOver, LetGo});
    const std::string sCreateSecret = "SuperSecretCreatePass77!";
    tXp.StartCreateAccount("AureliaAcc", sCreateSecret);
    const RB::AuthResult tCreateOk = WaitPoll(tXp);
    Check(tCreateOk.bDone && tCreateOk.eError == RW::RealmError::None && tCreateOk.sAccount == "AureliaAcc" &&
              tCreateOk.bEngineTookOver && gtTaken.nCalls == 1 && gtTaken.sAccount == "AureliaAcc",
          "real stub StartCreateAccount succeeds and engine takes over");
    Check(tXp.LastUsername() == "AureliaAcc", "StartCreateAccount persisted last username only");

    xp_channel_info tRealm{};
    tRealm.struct_size = sizeof(tRealm);
    Check(xp_get_channel(XP_CHANNEL_REALM, &tRealm) == XP_OK && tRealm.state == XP_STATE_CLOSED && tRealm.opened == 0,
          "menus leave REALM channel to the engine");

    // Verify stub MCP 0x19 hero list contains Stubby and Warlock Hexer (class 8 on wire = class 7).
    Check(xp_open_channel(XP_CHANNEL_REALM) == XP_OK, "open stub REALM for 0x19 hero list check");
    for (int i = 0; i < 200; ++i) {
        xp_get_channel(XP_CHANNEL_REALM, &tRealm);
        if (tRealm.state != XP_STATE_OPENING) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    Check(tRealm.state == XP_STATE_OPEN, "stub REALM opened");
    const uint8_t aStartup[5] = {0x01, 0, 0, 0, 0};
    const uint8_t aCharList[5] = {0x19, 8, 0, 0, 0};
    Check(xp_send(XP_CHANNEL_REALM, aStartup, sizeof(aStartup)) == XP_OK, "send MCP 0x01");
    Check(xp_send(XP_CHANNEL_REALM, aCharList, sizeof(aCharList)) == XP_OK, "send MCP 0x19");
    uint8_t aBuf[XP_MAX_REALM_FRAME];
    uint32_t nGot = 0;
    Check(xp_recv(XP_CHANNEL_REALM, aBuf, sizeof(aBuf), &nGot, 500) == XP_OK && aBuf[0] == 0x01, "recv MCP 0x01");
    Check(xp_recv(XP_CHANNEL_REALM, aBuf, sizeof(aBuf), &nGot, 500) == XP_OK && aBuf[0] == 0x19 && nGot > 9,
          "recv MCP 0x19 hero list");
    bool bSawWarlock = false;
    bool bSawStubby = false;
    if (nGot > 9 && aBuf[0] == 0x19) {
        uint16_t nHeroes = static_cast<uint16_t>(aBuf[7] | (aBuf[8] << 8));
        size_t nPos = 9;
        for (uint16_t i = 0; i < nHeroes && nPos + 4 < nGot; ++i) {
            nPos += 4;
            const char* szName = reinterpret_cast<const char*>(aBuf + nPos);
            const size_t nNameLen = ::strnlen(szName, nGot - nPos);
            nPos += nNameLen + 1;
            if (nPos >= nGot) break;
            const uint8_t* pLooks = aBuf + nPos;
            const size_t nLooksLen = ::strnlen(reinterpret_cast<const char*>(pLooks), nGot - nPos);
            if (nLooksLen > 13) {
                const int nClassId = static_cast<int>(pLooks[13]) - 1;
                if (std::strcmp(szName, "Hexer") == 0 && RW::IsWarlockClass(nClassId)) bSawWarlock = true;
                if (std::strcmp(szName, "Stubby") == 0 && !RW::IsWarlockClass(nClassId)) bSawStubby = true;
            }
            nPos += nLooksLen + 1;
        }
    }
    Check(bSawStubby && bSawWarlock, "stub MCP 0x19 hero list reports Stubby and class-7 Warlock Hexer");
    xp_close_channel(XP_CHANNEL_REALM);

    tXp.SignOut();
    gtTaken = {};
    const std::string sSignInSecret = "SuperSecretSignInPass88!";
    tXp.StartSignIn("ReturningHero", sSignInSecret);
    const RB::AuthResult tSignInOk = WaitPoll(tXp);
    Check(tSignInOk.bDone && tSignInOk.eError == RW::RealmError::None && tSignInOk.sAccount == "ReturningHero" &&
              tSignInOk.bEngineTookOver,
          "real stub StartSignIn succeeds");
    Check(tXp.LastUsername() == "ReturningHero", "StartSignIn updated last username");

    Check(!DirContainsNeedle(sDir, sCreateSecret), "create password never appears on disk");
    Check(!DirContainsNeedle(sDir, sSignInSecret), "sign-in password never appears on disk");
    Check(!DirContainsNeedle(sDir, "StubSecretPass1!"), "failed sign-in password never appears on disk");

    const std::vector<std::string> aLogs = DrainXpLogs();
    Check(!aLogs.empty(), "stub emitted diagnostic logs to audit");
    for (const std::string& sLine : aLogs) {
        Check(sLine.find(sCreateSecret) == std::string::npos, "create password never appears in xp_next_log", sLine);
        Check(sLine.find(sSignInSecret) == std::string::npos, "sign-in password never appears in xp_next_log", sLine);
        Check(sLine.find("StubSecretPass1!") == std::string::npos, "failed password never appears in xp_next_log", sLine);
        Check(sLine.find("ManualSecretPass2!") == std::string::npos, "manual password never appears in xp_next_log", sLine);
    }

    tXp.CloseSession();
    Check(!D2Net::SRC::RealmLink::IsActive(), "real stub CloseSession clears RealmLink");
    Check(DrainXpLogs().empty(), "CloseSession flushes library log lines");
    RB::SetEngineLink({});
    xp_stub_script(nullptr);
    ::unlink((sDir + "/last_username.txt").c_str());
    ::rmdir(sDir.c_str());
}

struct WarlockStub {
    std::string sDir = TestTempBase() + "/d2_realm_menus_warlock_test_" + std::to_string(::getpid());
    RB::XplayConfig tCfg;
    WarlockStub() {
        Check(RB::EnsurePrivateLoginDir(sDir), "warlock test private dir");
        ::setenv("D2_XPLAY_STUB_CLASS7", "1", 1);
        tCfg.sHost = "127.0.0.1:24112";
        tCfg.nTrustKind = XP_TRUST_FINGERPRINT;
        tCfg.aTrust.assign(32, 0x11);
        tCfg.sDataDir = sDir;
        tCfg.sClientVersion = D2_APP_VERSION;
        RB::SetEngineLink({TakeOver, LetGo});
        gtTaken = {};
        Check(xp_stub_script("delay=5") == XP_OK, "warlock stub script");
    }
    ~WarlockStub() {
        ::unsetenv("D2_XPLAY_STUB_CLASS7");
        WarlockUnlocked() = false;
        RB::SetEngineLink({});
        xp_stub_script(nullptr);
        ::unlink((sDir + "/last_username.txt").c_str());
        ::rmdir(sDir.c_str());
    }
};

static bool SignInUnlocks(RB::XplayBackend& tXp) {
    tXp.StartSignIn("WarlockAcc", "WarlockPass1!");
    return WaitPoll(tXp).bEngineTookOver && WarlockUnlocked();
}

static const RB::RealmCharacter gtHexer{"Hexer", RW::kWarlockClassId, 42, false, true, false};

static void unlocked_warlock_is_selectable() {
    WarlockStub tStub;
    RB::XplayBackend tXp(RB::XpApi::DefaultLinked(), tStub.tCfg);
    Check(RW::IsLockedWarlock(RW::kWarlockClassId), "Warlock locked before sign-in");
    Check(SignInUnlocks(tXp), "sign-in with class 7 unlocks the Warlock");
    Check(!RW::IsLockedWarlock(RW::kWarlockClassId), "unlocked Warlock is not locked");
    Check(tXp.SelectCharacter(gtHexer) == RW::RealmError::None, "unlocked Warlock is selectable");
    tXp.CloseSession();
}

static void sign_out_locks_again() {
    WarlockStub tStub;
    RB::XplayBackend tXp(RB::XpApi::DefaultLinked(), tStub.tCfg);
    Check(SignInUnlocks(tXp), "unlocked before sign-out");
    tXp.SignOut();
    Check(!WarlockUnlocked() && tXp.SelectCharacter(gtHexer) == RW::RealmError::NotAllowed, "sign-out locks the Warlock");
    Check(SignInUnlocks(tXp), "unlocked again");
    tXp.CloseSession();
    Check(!WarlockUnlocked(), "closing the session locks the Warlock");
    WarlockUnlocked() = true;
    tXp.StartSignIn("WarlockAcc", "WarlockPass1!");
    Check(!WarlockUnlocked(), "a sign-in attempt starts locked");
    tXp.Cancel();
    ::unsetenv("D2_XPLAY_STUB_CLASS7");
    Check(!SignInUnlocks(tXp) && !WarlockUnlocked(), "a realm without class 7 stays locked");
    tXp.CloseSession();
}
#endif

int main() {
    TestSecretHygiene();
    TestValidation();
    TestErrorsAndPlatformWording();
    TestWarlockPolicy();
    TestRefusalWords();
    TestSharedLayoutsAndFlows();
    TestInputTailClipping();
    TestBuildConfigAndLastUsername();
    TestXplayCAbiBackend();
#if defined(D2_XPLAY_STUB_TEST) && D2_XPLAY_STUB_TEST
    TestExitWhileReading();
    TestRealXplayStubLibrary();
    unlocked_warlock_is_selectable();
    sign_out_locks_again();
#endif
    std::printf("RealmMenusTest: %d checks, %d failed\n", gnChecks, gnFailed);
    return gnFailed == 0 ? 0 : 1;
}
