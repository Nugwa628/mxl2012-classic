// SPDX-License-Identifier: AGPL-3.0-or-later
// Unit tests for Realm menus: Crockford codes, secret hygiene, desktop/phone wording,
// Warlock guard, all error messages, screen navigation across all inputs, keyboard-hide
// stick/shoulder recovery, and fake/stub backend error handling.

#include "Source/D2Net/Src/RealmLink.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "Source/D2Launch/Src/RealmBackend.h"
#include "Source/D2Launch/Src/RealmWords.h"
#include "xplay/include/d2_xplay_client.h"
#if defined(D2_XPLAY_STUB_TEST) && D2_XPLAY_STUB_TEST
#include "xplay/stub/d2_xplay_stub.h"
#endif

namespace Win32Posix {
// This program has no layer. No check may write where a player's data is.
std::string AppSupportDir() { return "/tmp/d2_realm_menus_test_" + std::to_string(::getpid()); }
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

static void TestCrockfordCodes() {
    // PC link code: 8 Crockford base32 chars -> 5 bytes, formatted XXXX-XXXX
    RW::CodeInput tLink(RW::CodeInput::Kind::LinkCode);
    Check(tLink.ExpectedLength() == 8 && tLink.RawByteLength() == 5, "link code dimensions");
    // Normalization: lowercase, spaces, hyphens, O->0, I->1, L->1; rejects U and symbols
    Check(tLink.TypeText("k7m4 - oIl9"), "link code accepts normalized Crockford with spaces/hyphens");
    Check(tLink.IsComplete(), "link code complete at 8 chars");
    Check(tLink.RawChars() == "K7M40119", "link code normalizes O->0 and I/L->1", tLink.RawChars());
    Check(tLink.Formatted() == "K7M4-0119", "link code formatted XXXX-XXXX", tLink.Formatted());
    Check(!tLink.Type('A'), "link code stops at 8 chars");

    std::vector<uint8_t> aLinkBytes;
    Check(tLink.DecodeBytes(&aLinkBytes) && aLinkBytes.size() == 5, "link code decodes to 5 bytes");

    // Reject U and symbols
    RW::CodeInput tBad(RW::CodeInput::Kind::LinkCode);
    Check(!tBad.Type('U') && !tBad.Type('u') && !tBad.Type('!') && !tBad.Type('@'), "Crockford rejects U and symbols");
    Check(tBad.IsEmpty(), "rejected chars leave buffer empty");

    // Invite code: 16 Crockford chars -> 10 bytes, formatted XXXX-XXXX-XXXX-XXXX
    RW::CodeInput tInvite(RW::CodeInput::Kind::InviteCode);
    Check(tInvite.ExpectedLength() == 16 && tInvite.RawByteLength() == 10, "invite code dimensions");
    Check(tInvite.TypeText("0000-0000-0000-0001"), "invite code accepts 16 chars with hyphens");
    Check(tInvite.IsComplete(), "invite code complete at 16 chars");
    Check(tInvite.Formatted() == "0000-0000-0000-0001", "invite code grouped 4-4-4-4", tInvite.Formatted());

    std::vector<uint8_t> aInvBytes;
    Check(tInvite.DecodeBytes(&aInvBytes) && aInvBytes.size() == 10, "invite code decodes to 10 bytes");
    Check(aInvBytes.size() == 10 && aInvBytes[0] == 0 && aInvBytes[9] == 1, "Crockford decode bit math exact");

    // Backspace and Clear
    tInvite.Delete();
    Check(!tInvite.IsComplete() && tInvite.Length() == 15, "Delete trims last char");
    tInvite.Clear();
    Check(tInvite.IsEmpty(), "Clear empties code buffer");
}

static void TestSecretHygiene() {
    RW::SecretInput tPass(64);
    Check(tPass.UnsafeValue().capacity() >= 64, "SecretInput reserves full max capacity up front");
    const char* pStartBuf = tPass.UnsafeValue().data();
    Check(tPass.Type('S') && tPass.Type('e') && tPass.Type('c') && tPass.Type('1'), "secret accepts printable ASCII");
    for (int i = 4; i < 64; ++i) {
        Check(tPass.Type('a'), "secret accepts up to max length");
    }
    Check(tPass.UnsafeValue().data() == pStartBuf, "SecretInput buffer never reallocates while typing");
    tPass.Clear();
    Check(tPass.Type('S') && tPass.Type('e') && tPass.Type('c') && tPass.Type('1'), "secret accepts after clear");
    Check(!tPass.Type('\n') && !tPass.Type('\x01'), "secret rejects control chars");
    Check(tPass.Masked() == "****", "secret masks every character", tPass.Masked());
    Check(tPass.UnsafeValue() == "Sec1", "secret stores typed value");
    Check(RW::RedactForLog(tPass.UnsafeValue()).find("Sec1") == std::string::npos, "RedactForLog never leaks secret");
    Check(RW::RedactForLog("").empty(), "RedactForLog empty stays empty");

    uint8_t aRaw[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    RW::SecureZero(aRaw, sizeof(aRaw));
    bool bAllZero = true;
    for (uint8_t b : aRaw) {
        if (b != 0) bAllZero = false;
    }
    Check(bAllZero, "SecureZero clears raw bytes");

    tPass.Clear();
    Check(tPass.IsEmpty() && tPass.Masked().empty(), "SecretInput Clear empties buffer");
}

static void TestAccountNames() {
    Check(RW::IsValidAccountName("Wanderer"), "normal account name valid");
    Check(RW::IsValidAccountName("A"), "1-char account name valid");
    Check(RW::IsValidAccountName("Player_123-4567"), "15-char account name valid");
    Check(!RW::IsValidAccountName(""), "empty account name rejected");
    Check(!RW::IsValidAccountName("TooLongAccount16"), "16-char account name rejected");
    Check(!RW::IsValidAccountName("_Leading"), "leading underscore rejected");
    Check(!RW::IsValidAccountName("Trailing-"), "trailing hyphen rejected");
    Check(!RW::IsValidAccountName("Has Space"), "space rejected");
    Check(RW::IsValidSignInAccountName("ExistingAccountNameUpTo31CharsX"), "31-char sign-in account name valid");
    Check(!RW::IsValidSignInAccountName("ExistingAccountNameLongerThan31X"), "32-char sign-in account name rejected");
    Check(RW::IsRenderableAscii(RW::AccountNameHint()), "account hint renderable ASCII");
}

static void TestErrorsAndPlatformWording() {
    const RW::RealmError aAllErrors[] = {
        RW::RealmError::Disabled,        RW::RealmError::BadCode,          RW::RealmError::BadProof,
        RW::RealmError::UnknownDevice,   RW::RealmError::AccountNameTaken, RW::RealmError::InvalidName,
        RW::RealmError::RateLimited,     RW::RealmError::Banned,           RW::RealmError::OwnerProofStale,
        RW::RealmError::AccountInUse,    RW::RealmError::NotAllowed,       RW::RealmError::TooManyDevices,
        RW::RealmError::Unavailable,     RW::RealmError::RealmDown,        RW::RealmError::VersionTooOld,
        RW::RealmError::OwnerFileMissing, RW::RealmError::OwnerFileInvalid, RW::RealmError::Disconnected,
    };

    for (RW::RealmError eErr : aAllErrors) {
        for (RW::Platform ePlat : {RW::Platform::Phone, RW::Platform::Desktop}) {
            const RW::Message tMsg = RW::ErrorWords(eErr, ePlat);
            Check(!tMsg.sTitle.empty(), "error has title");
            Check(!tMsg.aParagraphs.empty(), "error has paragraph");
            Check(RW::IsRenderableAscii(tMsg.sTitle), "error title ASCII", tMsg.sTitle);
            Check(!ContainsJargon(tMsg.sTitle), "error title plain English", tMsg.sTitle);
            if (ePlat == RW::Platform::Desktop) {
                Check(!RW::ContainsTouchOrPhoneWord(tMsg.sTitle), "desktop error title has no touch/phone words", tMsg.sTitle);
            }
            for (const std::string& sP : tMsg.aParagraphs) {
                Check(!sP.empty() && RW::IsRenderableAscii(sP), "error paragraph ASCII", sP);
                Check(!ContainsJargon(sP), "error paragraph plain English", sP);
                if (ePlat == RW::Platform::Desktop) {
                    Check(!RW::ContainsTouchOrPhoneWord(sP), "desktop error has no touch/phone words", sP);
                }
            }
        }
    }

    // Specific required errors from gate: wrong code, banned, realm down, version too old
    const RW::Message tWrong = RW::ErrorWords(RW::RealmError::BadCode, RW::Platform::Phone);
    Check(tWrong.bCanRetry && !tWrong.sPrimaryButton.empty(), "wrong code offers retry");
    const RW::Message tBanned = RW::ErrorWords(RW::RealmError::Banned, RW::Platform::Desktop);
    Check(!tBanned.bCanRetry && tBanned.sPrimaryButton.empty(), "banned does not offer retry");
    const RW::Message tDown = RW::ErrorWords(RW::RealmError::RealmDown, RW::Platform::Desktop);
    Check(tDown.bCanRetry && !tDown.sPrimaryButton.empty(), "realm down offers retry");
    const RW::Message tOld = RW::ErrorWords(RW::RealmError::VersionTooOld, RW::Platform::Phone);
    Check(!tOld.bCanRetry && tOld.sTitle.find("Update") != std::string::npos, "version too old asks for update", tOld.sTitle);

    // Desktop sign-in strings must NEVER mention phone/touch/tap/swipe
    const std::vector<std::string> aDesktopStrings = {
        RW::ChooseMethodIntro(),
        RW::SavedLoginSubtitle(RW::Platform::Desktop),
        RW::AccountLoginMethodSubtitle(),
        RW::LinkMethodSubtitle(RW::Platform::Desktop),
        RW::InviteMethodSubtitle(),
        RW::OwnerMethodSubtitle(RW::Platform::Desktop),
        RW::SecretPrivacyNotice(RW::Platform::Desktop),
        RW::AccountLoginInstructions(),
        RW::AccountLoginHint(RW::Platform::Desktop),
        RW::AccountLoginPrivacyNotice(RW::Platform::Desktop),
        RW::LinkInstructionsLine1(),
        RW::LinkInstructionsLine2(),
        RW::LinkInputHint(RW::Platform::Desktop),
        RW::LinkPrivacyNotice(RW::Platform::Desktop),
        RW::InviteInstructions(),
        RW::InviteInputHint(RW::Platform::Desktop),
        RW::OwnerInstructions(),
        RW::OwnerMissingHint(RW::Platform::Desktop),
        RW::OwnerPrivacyNote(RW::Platform::Desktop),
    };
    for (const std::string& s : aDesktopStrings) {
        Check(!s.empty() && RW::IsRenderableAscii(s), "desktop string ASCII", s);
        Check(!ContainsJargon(s), "desktop string plain English", s);
        Check(!RW::ContainsTouchOrPhoneWord(s), "desktop string has no touch/phone words", s);
    }

    // Point 3: Login file wording must be word-for-word truthful (no false "never sent" / "stays private" / "found automatically").
    for (RW::Platform ePlat : {RW::Platform::Phone, RW::Platform::Desktop}) {
        const std::string sNote = RW::OwnerPrivacyNote(ePlat);
        Check(sNote.find("proof") != std::string::npos && sNote.find("sent to the realm") != std::string::npos,
              "owner file note truthfully states proof is sent", sNote);
        Check(sNote.find("not saved") != std::string::npos && sNote.find("logged") != std::string::npos,
              "owner file note states file/password not saved or logged", sNote);
        Check(sNote.find("never sent") == std::string::npos && sNote.find("stays private") == std::string::npos,
              "owner file note makes no false never-sent claim", sNote);
        const std::string sSub = RW::OwnerMethodSubtitle(ePlat);
        Check(sSub.find("Found automatically") == std::string::npos,
              "owner method never claims auto-probe before button press", sSub);
        const std::string sMiss = RW::OwnerMissingHint(ePlat);
        Check(sMiss.find("until you choose") != std::string::npos,
              "owner hint states file is not read until chosen", sMiss);
    }

    // Point 4: Codes/passwords never saved AND device stays signed in until Sign out.
    for (RW::Platform ePlat : {RW::Platform::Phone, RW::Platform::Desktop}) {
        const std::string sPriv = RW::SecretPrivacyNotice(ePlat);
        Check(sPriv.find("never saved") != std::string::npos && sPriv.find("Sign out") != std::string::npos,
              "privacy notice mentions never saved and stays signed in until Sign out", sPriv);
        const std::string sLinkPriv = RW::LinkPrivacyNotice(ePlat);
        Check(sLinkPriv.find("never saved") != std::string::npos && sLinkPriv.find("Sign out") != std::string::npos,
              "link privacy notice mentions never saved and Sign out", sLinkPriv);
        const std::string sAccPriv = RW::AccountLoginPrivacyNotice(ePlat);
        Check(sAccPriv.find("never saved") != std::string::npos && sAccPriv.find("Sign out") != std::string::npos,
              "account login privacy notice mentions never saved and Sign out", sAccPriv);
    }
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

static void TestLicencesAndLayout() {
    const auto aParas = RW::LicencesAndSourceParagraphs("https://example.org/source");
    Check(aParas.size() >= 6, "licences has all sections");
    bool bHasAgpl = false, bHasUrl = false;
    for (const std::string& s : aParas) {
        Check(RW::IsRenderableAscii(s), "licence line ASCII", s);
        if (s.find("AGPL-3.0-or-later") != std::string::npos) bHasAgpl = true;
        if (s.find("https://example.org/source") != std::string::npos) bHasUrl = true;
    }
    Check(bHasAgpl, "licences names AGPL-3.0-or-later");
    Check(bHasUrl, "licences includes source offer URL");

    // Verify wrapping fits 800x600 panel width (654 px) with conservative 10px/char metric
    auto fnWidth = [](const std::string& s) { return static_cast<int>(s.size()) * 10; };
    for (const std::string& s : aParas) {
        if (s.empty()) continue;
        const auto aLines = RW::WrapLines(s, 650, fnWidth);
        Check(!aLines.empty(), "wrapped lines non-empty");
        for (const std::string& sLine : aLines) {
            Check(fnWidth(sLine) <= 650, "wrapped line fits panel width", sLine);
        }
    }

    // Point 6: Source URL validation & release gate when D2_SOURCE_URL is unset.
    Check(RW::IsValidSourceOfferUrl("https://example.org/mxl2012-pocket"), "https URL valid");
    Check(RW::IsValidSourceOfferUrl("http://example.org/src"), "http URL valid");
    Check(!RW::IsValidSourceOfferUrl(""), "empty URL invalid");
    Check(!RW::IsValidSourceOfferUrl("ftp://example.org/src"), "ftp URL invalid");
    Check(!RW::IsValidSourceOfferUrl("https://example.org/with space"), "space in URL invalid");
    Check(!RW::IsValidSourceOfferUrl("https://"), "hostless URL invalid");
    if (RW::ConfiguredSourceUrl().empty()) {
        Check(!RW::IsBuildReleasable(), "unconfigured D2_SOURCE_URL build is not releasable");
        const auto aUnset = RW::LicencesAndSourceParagraphs("");
        bool bWarned = false;
        for (const std::string& s : aUnset) {
            if (s.find("not for release") != std::string::npos) bWarned = true;
        }
        Check(bWarned, "unset source URL warns test build not for release");
    } else {
        Check(RW::IsBuildReleasable(), "configured D2_SOURCE_URL build is releasable");
    }

    // Point 5: Controller-only on-screen keypad covers all 32 Crockford chars and all 38 account chars without keyboard.
    const auto& aCrockKeys = RW::CrockfordKeypadKeys();
    Check(aCrockKeys.size() == 32, "Crockford keypad has all 32 canonical characters");
    for (const std::string& sKey : aCrockKeys) {
        RW::CodeInput tOne(RW::CodeInput::Kind::LinkCode);
        Check(sKey.size() == 1 && tOne.Type(sKey[0]) && tOne.RawChars() == sKey,
              "every Crockford keypad key is accepted canonically", sKey);
    }
    // Verify a full 8-char link code can be entered purely from keypad keys and decoded to 5 bytes.
    RW::CodeInput tPadLink(RW::CodeInput::Kind::LinkCode);
    for (int i = 0; i < 8; ++i) {
        Check(tPadLink.Type(aCrockKeys[static_cast<size_t>((i * 4) % 32)][0]), "controller keypad enters link code char");
    }
    std::vector<uint8_t> aPadBytes;
    Check(tPadLink.IsComplete() && tPadLink.DecodeBytes(&aPadBytes) && aPadBytes.size() == 5,
          "controller-only link code decodes to 5 bytes");

    const auto& aAccKeys = RW::AccountKeypadKeys();
    Check(aAccKeys.size() == 38, "account keypad has 0-9, A-Z, -, _");
    for (const std::string& sKey : aAccKeys) {
        Check(sKey.size() == 1 && RW::IsValidAccountNameChar(sKey[0]), "account keypad key is valid account char", sKey);
    }

    // Verify LinkCode 9x4 keypad + Del/Clear + phone keyboard toggle have zero overlap.
    std::vector<RW::Rect> aLinkParts;
    aLinkParts.push_back({104, 122, 592, 50});  // code boxes
    for (int i = 0; i < 32; ++i) {
        aLinkParts.push_back({80 + (i % 9) * 72, 186 + (i / 9) * 48, 64, 40});
    }
    aLinkParts.push_back({80 + 5 * 72, 186 + 3 * 48, 136, 40});  // Del
    aLinkParts.push_back({80 + 7 * 72, 186 + 3 * 48, 136, 40});  // Clear
    aLinkParts.push_back({260, 384, 280, 40});                   // Show keyboard (phone)
    aLinkParts.push_back({20, 534, 128, 47});                    // Back
    aLinkParts.push_back({508, 534, 272, 47});                   // Sign in
    for (size_t i = 0; i < aLinkParts.size(); ++i) {
        for (size_t j = i + 1; j < aLinkParts.size(); ++j) {
            Check(!RW::RectsOverlap(aLinkParts[i], aLinkParts[j]), "link code keypad layout has no overlap");
        }
    }

    // Verify unified title menu button rectangles (shared by phone and computer, no legacy Battle.net gateway)
    const RW::Rect aUnifiedTitle[] = {
        {264, 289, 272, 35},  // SINGLE PLAYER
        {264, 338, 272, 35},  // MULTIPLAYER (unchanged for Wi-Fi tests!)
        {264, 378, 272, 35},  // ONLINE REALM
        {264, 418, 272, 35},  // MODS
        {264, 458, 272, 35},  // FILES AND CHARACTERS
        {264, 503, 135, 25},  // CREDITS
        {402, 503, 135, 25},  // CINEMATICS
        {264, 533, 272, 35},  // EXIT DIABLO II
    };
    for (size_t i = 0; i < sizeof(aUnifiedTitle) / sizeof(aUnifiedTitle[0]); ++i) {
        for (size_t j = i + 1; j < sizeof(aUnifiedTitle) / sizeof(aUnifiedTitle[0]); ++j) {
            Check(!RW::RectsOverlap(aUnifiedTitle[i], aUnifiedTitle[j]), "unified title menu buttons do not overlap");
        }
    }
    // Verify Wi-Fi MULTIPLAYER click point (400, 355) still hits MULTIPLAYER
    Check(400 >= aUnifiedTitle[1].nX && 400 < aUnifiedTitle[1].nX + aUnifiedTitle[1].nWidth &&
          355 >= aUnifiedTitle[1].nY && 355 < aUnifiedTitle[1].nY + aUnifiedTitle[1].nHeight,
          "Wi-Fi test click (400, 355) still hits MULTIPLAYER");
}

static void TestAllInputsAndKeyboardHide() {
    const RW::InputSource aInputs[] = {
        RW::InputSource::Touch,
        RW::InputSource::Controller,
        RW::InputSource::Mouse,
        RW::InputSource::Keyboard,
        RW::InputSource::PhoneKeyboard,
    };

    // Every screen reached and left by each input source
    for (RW::InputSource eSrc : aInputs) {
        const RW::Platform ePlat = (eSrc == RW::InputSource::Touch || eSrc == RW::InputSource::PhoneKeyboard)
                                       ? RW::Platform::Phone
                                       : RW::Platform::Desktop;
        RW::ScreenFlow tFlow(ePlat);
        Check(tFlow.OpenRealmFromTitle(eSrc) && tFlow.State().eScreen == RW::ScreenId::ChooseMethod, "enter realm from title");
        Check(tFlow.OpenLicences(eSrc) && tFlow.State().eScreen == RW::ScreenId::Licences, "open licences");
        Check(tFlow.ScrollLicences(4, 30, 19) && tFlow.State().nScrollTop == 4, "scroll licences");
        Check(tFlow.GoBack(eSrc) && tFlow.State().eScreen == RW::ScreenId::ChooseMethod, "leave licences");

        Check(tFlow.ChooseAccountLogin(eSrc) && tFlow.State().eScreen == RW::ScreenId::AccountLogin, "enter account login");
        Check(!tFlow.SubmitCurrent(eSrc, false), "empty account login blocked");
        Check(tFlow.SubmitCurrent(eSrc, true) && tFlow.State().eScreen == RW::ScreenId::Connecting, "submit account login");
        Check(tFlow.OnConnectResult(RW::RealmError::BadProof) && tFlow.State().eScreen == RW::ScreenId::Error, "account login error screen");
        Check(tFlow.GoBack(eSrc) && tFlow.State().eScreen == RW::ScreenId::AccountLogin, "back from error returns to account login");
        Check(tFlow.GoBack(eSrc) && tFlow.State().eScreen == RW::ScreenId::ChooseMethod, "leave account login");

        Check(tFlow.ChooseLinkCode(eSrc) && tFlow.State().eScreen == RW::ScreenId::LinkCode, "enter link code");
        Check(!tFlow.SubmitCurrent(eSrc, false), "incomplete link code blocked");
        Check(tFlow.SubmitCurrent(eSrc, true) && tFlow.State().eScreen == RW::ScreenId::Connecting, "submit link code");
        Check(tFlow.OnConnectResult(RW::RealmError::BadCode) && tFlow.State().eScreen == RW::ScreenId::Error, "error screen reached");
        Check(tFlow.GoBack(eSrc) && tFlow.State().eScreen == RW::ScreenId::LinkCode, "back from error returns to link code");
        Check(tFlow.GoBack(eSrc) && tFlow.State().eScreen == RW::ScreenId::ChooseMethod, "back to choose method");

        Check(tFlow.ChooseInviteCode(eSrc) && tFlow.State().eScreen == RW::ScreenId::InviteCode, "enter invite code");
        Check(tFlow.GoBack(eSrc) && tFlow.State().eScreen == RW::ScreenId::ChooseMethod, "leave invite code");

        Check(tFlow.ChooseOwnerFile(eSrc) && tFlow.State().eScreen == RW::ScreenId::OwnerFile, "enter owner file");
        Check(tFlow.SubmitCurrent(eSrc, true) && tFlow.OnConnectResult(RW::RealmError::None) &&
                  tFlow.State().eScreen == RW::ScreenId::CharSelect,
              "reach char select");
        Check(tFlow.GoBack(eSrc) && tFlow.State().eScreen == RW::ScreenId::ChooseMethod, "leave char select");
        Check(tFlow.GoBack(eSrc) && tFlow.State().eScreen == RW::ScreenId::Title, "return to title");
    }

    // Left stick, LB and RB still work after the phone keyboard was hidden in EACH way
    const RW::KeyboardDismissCause aDismissWays[] = {
        RW::KeyboardDismissCause::HideButton,
        RW::KeyboardDismissCause::BackKey,
        RW::KeyboardDismissCause::PadB,
        RW::KeyboardDismissCause::SubmitEnter,
        RW::KeyboardDismissCause::LeaveScreen,
        RW::KeyboardDismissCause::TapOutside,
    };
    for (RW::KeyboardDismissCause eCause : aDismissWays) {
        RW::ScreenFlow tPhone(RW::Platform::Phone);
        tPhone.OpenRealmFromTitle(RW::InputSource::Touch);
        tPhone.ChooseInviteCode(RW::InputSource::Touch);
        Check(tPhone.OpenPhoneKeyboard(0) && tPhone.State().bTextEntryWanted, "phone keyboard opens for invite field");
        tPhone.DismissPhoneKeyboard(eCause);
        Check(!tPhone.State().bTextEntryWanted, "phone keyboard cleared after dismiss");
        Check(tPhone.CanUseLeftStick(), "left stick works after keyboard hidden");
        Check(tPhone.CanUseShoulderButtons(), "LB and RB work after keyboard hidden");
    }

    // Desktop never opens phone keyboard
    RW::ScreenFlow tDesk(RW::Platform::Desktop);
    tDesk.OpenRealmFromTitle(RW::InputSource::Keyboard);
    tDesk.ChooseLinkCode(RW::InputSource::Keyboard);
    Check(!tDesk.OpenPhoneKeyboard(0) && !tDesk.State().bTextEntryWanted, "desktop never triggers phone soft keyboard");
    Check(tDesk.CanUseLeftStick() && tDesk.CanUseShoulderButtons(), "desktop stick and shoulders always active");
}

static void TestFakeBackendAndStubErrors() {
    RB::FakeBackend tFake;
    RB::SetBackend(&tFake);

    // Stub errors produce exact expected words and never log secrets
    Check(!D2Net::SRC::RealmLink::IsActive(), "RealmLink inactive before OpenSession");
    Check(tFake.OpenSession(), "OpenSession succeeds");
    Check(D2Net::SRC::RealmLink::IsActive(), "RealmLink active after OpenSession");

    const int32_t aAllXpReasons[] = {
        XP_REASON_INTERNAL, XP_REASON_PROTOCOL, XP_REASON_CLOSED, XP_REASON_LOST,
        XP_REASON_NO_NETWORK, XP_REASON_NO_ADDRESS, XP_REASON_NO_ANSWER, XP_REASON_CERTIFICATE,
        XP_REASON_CLASSIC_OFF, XP_REASON_CLIENT_TOO_OLD, XP_REASON_UNAVAILABLE,
        XP_REASON_BAD_CODE, XP_REASON_BAD_PROOF, XP_REASON_UNKNOWN_DEVICE, XP_REASON_NAME_TAKEN,
        XP_REASON_INVALID_NAME, XP_REASON_RATE_LIMITED, XP_REASON_BANNED, XP_REASON_OWNER_PROOF_STALE,
        XP_REASON_ACCOUNT_IN_USE, XP_REASON_NOT_ALLOWED, XP_REASON_TOO_MANY_DEVICES,
        XP_REASON_BAD_PASSWORD, XP_REASON_OWNER_FILE_BROKEN, XP_REASON_OWNER_REFUSED,
        XP_REASON_NO_SAVED_LOGIN, XP_REASON_STORAGE, XP_REASON_OWNER_FILE_OLD, XP_REASON_OTHER_OWNER,
        XP_REASON_NO_ENDPOINT, XP_REASON_TICKET,
        XP_REASON_WARLOCK, XP_REASON_AREA, XP_REASON_MODS, XP_REASON_SEAT_PROOF,
        XP_REASON_GAME_FULL, XP_REASON_GAME_OVER, XP_REASON_REVOKED, XP_REASON_NEEDS_EXPANSION,
        XP_REASON_NOT_TRANSLATABLE, XP_REASON_TOO_SLOW, XP_REASON_PAGE, 9999,
    };
    for (int32_t nReason : aAllXpReasons) {
        for (RW::Platform ePlat : {RW::Platform::Phone, RW::Platform::Desktop}) {
            const RW::Message tMsg = RW::ErrorWordsFromXpReason(nReason, nReason == XP_REASON_RATE_LIMITED ? 45 : 0, ePlat);
            Check(!tMsg.sTitle.empty() && !tMsg.aParagraphs.empty(), "XP_REASON maps to non-empty UI words");
            Check(RW::IsRenderableAscii(tMsg.sTitle), "XP_REASON title ASCII", tMsg.sTitle);
            Check(!ContainsJargon(tMsg.sTitle), "XP_REASON title plain English", tMsg.sTitle);
            if (ePlat == RW::Platform::Desktop) {
                Check(!RW::ContainsTouchOrPhoneWord(tMsg.sTitle), "desktop XP_REASON title no touch/phone words", tMsg.sTitle);
            }
            for (const std::string& sP : tMsg.aParagraphs) {
                Check(!sP.empty() && RW::IsRenderableAscii(sP), "XP_REASON paragraph ASCII", sP);
                Check(!ContainsJargon(sP), "XP_REASON paragraph plain English", sP);
                if (ePlat == RW::Platform::Desktop) {
                    Check(!RW::ContainsTouchOrPhoneWord(sP), "desktop XP_REASON paragraph no touch/phone words", sP);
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

    const RW::Message tLinked = RW::ErrorWordsFromXpReason(XP_REASON_LINKED, 0, RW::Platform::Phone);
    Check(!tLinked.aParagraphs.empty() &&
              tLinked.aParagraphs[0].find("Your device is linked. Sign out on your PC, then sign in here.") != std::string::npos,
          "XP_REASON_LINKED shows exact ABI message", tLinked.aParagraphs.empty() ? "" : tLinked.aParagraphs[0]);

    // Verify 3 reasons added in header review (9fd7a86f5)
    const RW::Message tFileOld = RW::ErrorWordsFromXpReason(XP_REASON_OWNER_FILE_OLD, 0, RW::Platform::Desktop);
    Check(tFileOld.bCanRetry && tFileOld.sTitle.find("refresh") != std::string::npos, "XP_REASON_OWNER_FILE_OLD asks for refresh");
    const RW::Message tOther = RW::ErrorWordsFromXpReason(XP_REASON_OTHER_OWNER, 0, RW::Platform::Desktop);
    Check(tOther.bCanRetry && tOther.sTitle.find("Wrong copy") != std::string::npos, "XP_REASON_OTHER_OWNER explains copy mismatch");
    const RW::Message tPage = RW::ErrorWordsFromXpReason(XP_REASON_PAGE, 0, RW::Platform::Phone);
    Check(!tPage.bCanRetry && tPage.aParagraphs[0].find("page") != std::string::npos, "XP_REASON_PAGE explains unsupported page");

    const RW::RealmError aStubErrors[] = {
        RW::RealmError::BadCode,
        RW::RealmError::Banned,
        RW::RealmError::RealmDown,
        RW::RealmError::VersionTooOld,
    };
    const uint8_t aSecretBytes[5] = {0xDE, 0xAD, 0xBE, 0xEF, 0x42};
    for (RW::RealmError eErr : aStubErrors) {
        tFake.SetNextError(eErr);
        tFake.SetDelayPolls(1);
        tFake.StartLinkCode(aSecretBytes, sizeof(aSecretBytes), "Phone");
        Check(!tFake.Poll().bDone, "async poll waits while pending");
        const RB::AuthResult tRes = tFake.Poll();
        Check(tRes.bDone && tRes.eError == eErr, "fake backend delivers stub error");
        const RW::Message tMsg = RW::ErrorWords(tRes.eError, RW::Platform::Phone);
        Check(!tMsg.sTitle.empty() && !tMsg.aParagraphs.empty(), "stub error maps to non-empty UI words");
    }

    // Existing account password login never logs password and file picker is never probed automatically
    Check(tFake.PickFileCallCount() == 0, "owner file never probed before button press");
    tFake.SetNextError(RW::RealmError::None);
    tFake.SetDelayPolls(0);
    tFake.StartAccountPassword("InvitedHero", "MySecretPass42");
    const RB::AuthResult tAccOk = tFake.Poll();
    Check(tAccOk.bDone && tAccOk.eError == RW::RealmError::None && tFake.AccountCallCount() == 1,
          "account password login works on fake backend");
    for (const std::string& sLog : tFake.AuditLog()) {
        Check(sLog.find("MySecretPass42") == std::string::npos, "account password never logged", sLog);
    }

    // Owner file auth never logs password
    tFake.SetNextError(RW::RealmError::None);
    tFake.SetDelayPolls(0);
    tFake.StartOwnerFile("/secret/path/cookie.bin", "HeroOwner", "SuperSecretPass99");
    const RB::AuthResult tOk = tFake.Poll();
    Check(tOk.bDone && tOk.eError == RW::RealmError::None && tOk.aCharacters.size() == 4, "fake backend returns char list");
    Check(!tOk.bEngineTookOver, "fake backend shows its own list");
    for (const std::string& sLog : tFake.AuditLog()) {
        Check(sLog.find("SuperSecretPass99") == std::string::npos, "password never appears in audit log", sLog);
        Check(sLog.find("cookie.bin") == std::string::npos, "owner file path never appears in audit log", sLog);
    }

    // Warlock selection refused by backend too
    bool bSawWarlock = false;
    for (const RB::RealmCharacter& tCh : tOk.aCharacters) {
        if (RW::IsWarlockClass(tCh.nClassId)) {
            bSawWarlock = true;
            Check(tFake.SelectCharacter(tCh) == RW::RealmError::NotAllowed, "Warlock blocked on select");
        } else {
            Check(tFake.SelectCharacter(tCh) == RW::RealmError::None, "non-Warlock allowed on select");
            tFake.LeaveRealmGame();
        }
    }
    Check(bSawWarlock, "character list includes Warlock");
    tFake.CloseSession();
    Check(!D2Net::SRC::RealmLink::IsActive(), "RealmLink inactive after CloseSession");
    RB::SetBackend(nullptr);
}

// What happens to a session, in order; a capital with the flag still on.
// l: the engine lets go, b: BNET closes, i: a sign-in begins, s: the saved login goes, c: the library closes
static std::string gsEnds;

static void NoteEnd(char c) { gsEnds += D2Net::SRC::RealmLink::IsActive() ? static_cast<char>(c - 'a' + 'A') : c; }

// Scripted C-ABI stub mirroring xplay/stub to test XplayBackend against d2_xplay_client.h structs & rules.
namespace MockXp {
struct State {
    bool bOpen = false;
    bool bHasSaved = true;
    int32_t nBnetState = XP_STATE_CLOSED;
    int32_t nBnetReason = XP_REASON_NONE;
    uint32_t nBnetDetail = 0;
    int32_t nGameState = XP_STATE_CLOSED;
    int32_t nGameReason = XP_REASON_NONE;
    uint32_t nGameOpened = 1;
    uint32_t nLastMethod = 0;
    std::string sLastCode;
    std::string sLastAccount;
    int nSignOutCalls = 0;
    int nCloseCalls = 0;
};
static State g;

static uint32_t XP_CALL AbiVersion(void) { return XP_ABI_VERSION; }
static const char* XP_CALL BuildInfo(void) { return "stub-test-1"; }
static int32_t XP_CALL Open(const xp_config* pCfg) {
    if (!pCfg || pCfg->struct_size != sizeof(xp_config) || pCfg->abi_version != XP_ABI_VERSION) {
        return XP_E_ARGUMENT;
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
static uint32_t XP_CALL SignInMethods(void) {
    return (1u << XP_SIGN_IN_SAVED) | (1u << XP_SIGN_IN_INVITE) | (1u << XP_SIGN_IN_LINK_CODE) |
           (1u << XP_SIGN_IN_OWNER_FILE);
}
static int32_t XP_CALL SignIn(const xp_sign_in_request* pReq) {
    if (!g.bOpen || !pReq || pReq->struct_size != sizeof(xp_sign_in_request)) {
        return XP_E_ARGUMENT;
    }
    g.nLastMethod = pReq->method;
    g.sLastCode = pReq->code ? pReq->code : "";
    g.sLastAccount = pReq->account ? pReq->account : "";
    g.nBnetState = XP_STATE_OPENING;
    NoteEnd('i');
    return XP_OK;
}
static int32_t XP_CALL SignedIn(xp_login_info* pOut) {
    if (!pOut || pOut->struct_size != sizeof(xp_login_info) || g.nBnetState != XP_STATE_OPEN) {
        return XP_E_STATE;
    }
    pOut->principal = XP_PRINCIPAL_OWNER;
    pOut->method = g.nLastMethod;
    std::snprintf(pOut->account, sizeof(pOut->account), "%s", g.sLastAccount.empty() ? "LinkedHero" : g.sLastAccount.c_str());
    return XP_OK;
}
static int32_t XP_CALL SavedLogin(xp_login_info* pOut) {
    if (!g.bHasSaved || !pOut || pOut->struct_size != sizeof(xp_login_info)) {
        return XP_E_EMPTY;
    }
    pOut->principal = XP_PRINCIPAL_INVITED;
    pOut->method = XP_SIGN_IN_INVITE;
    std::snprintf(pOut->account, sizeof(pOut->account), "%s", "SavedHero");
    return XP_OK;
}
static int32_t XP_CALL SignOut(void) {
    g.bHasSaved = false;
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

// The engine's side of a session.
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

static void TestXplayCAbiBackendAndSizes() {
    MockXp::g = {};
    RB::XpApi tApi{};
    tApi.abi_version = MockXp::AbiVersion;
    tApi.build_info = MockXp::BuildInfo;
    tApi.open = MockXp::Open;
    tApi.close = MockXp::Close;
    tApi.sign_in_methods = MockXp::SignInMethods;
    tApi.sign_in = MockXp::SignIn;
    tApi.signed_in = MockXp::SignedIn;
    tApi.saved_login = MockXp::SavedLogin;
    tApi.sign_out = MockXp::SignOut;
    tApi.get_channel = MockXp::GetChannel;
    tApi.close_channel = MockXp::CloseChannel;

    RB::XplayConfig tCfg;
    tCfg.sDataDir = "/tmp";
    RB::XplayBackend tXp(tApi, tCfg);

    Check(tXp.OpenSession() && D2Net::SRC::RealmLink::IsActive(), "XplayBackend opens session and sets RealmLink");
    Check(tXp.BuildInfo() == "stub-test-1", "XplayBackend reports xp_build_info");
    std::string sSaved;
    Check(tXp.HasSavedLogin(&sSaved) && sSaved == "SavedHero", "XplayBackend reads saved login");

    // Test link code round-trip through Crockford encode/decode
    RW::CodeInput tLink(RW::CodeInput::Kind::LinkCode);
    tLink.TypeText("K7M4-P2W9");
    std::vector<uint8_t> aBytes;
    Check(tLink.DecodeBytes(&aBytes), "decode link code for C ABI");
    tXp.StartLinkCode(aBytes.data(), aBytes.size(), "Phone");
    Check(MockXp::g.nLastMethod == XP_SIGN_IN_LINK_CODE && MockXp::g.sLastCode == "K7M4P2W9",
          "XplayBackend passes normalized Crockford link code", MockXp::g.sLastCode);
    Check(!tXp.Poll().bDone, "XplayBackend waits while XP_STATE_OPENING");

    gtTaken = {};
    RB::SetEngineLink({TakeOver, LetGo});

    // Stub delivers XP_REASON_BAD_CODE, BANNED, UNAVAILABLE, CLIENT_TOO_OLD
    const int32_t aCases[] = {XP_REASON_BAD_CODE, XP_REASON_BANNED, XP_REASON_UNAVAILABLE, XP_REASON_CLIENT_TOO_OLD};
    for (int32_t nR : aCases) {
        tXp.StartLinkCode(aBytes.data(), aBytes.size(), "Phone");
        MockXp::g.nBnetState = XP_STATE_ENDED;
        MockXp::g.nBnetReason = nR;
        const RB::AuthResult tRes = tXp.Poll();
        Check(tRes.bDone && tRes.nXpReason == nR, "XplayBackend surfaces exact XP_REASON");
        const RW::Message tMsg = RW::ErrorWordsFromXpReason(tRes.nXpReason, tRes.nXpDetail, RW::Platform::Desktop);
        Check(!tMsg.sTitle.empty() && !RW::ContainsTouchOrPhoneWord(tMsg.sTitle), "XplayBackend stub error desktop-clean");
    }

    Check(gtTaken.nCalls == 0, "the engine takes over nothing that is not signed in");
    RB::SetEngineLink({});
    MockXp::g.nBnetReason = XP_REASON_NONE;
    tXp.StartLinkCode(aBytes.data(), aBytes.size(), "Phone");
    MockXp::g.nBnetState = XP_STATE_OPEN;
    const RB::AuthResult tNoEngine = tXp.Poll();
    Check(tNoEngine.bDone && !tNoEngine.bEngineTookOver && tNoEngine.nXpReason == XP_REASON_INTERNAL, "without the engine no sign-in is good");
    RB::SetEngineLink({TakeOver, LetGo});
    gtTaken.bRefuse = true;
    tXp.StartLinkCode(aBytes.data(), aBytes.size(), "Phone");
    MockXp::g.nBnetState = XP_STATE_OPEN;
    gsEnds.clear();
    const RB::AuthResult tRefused = tXp.Poll();
    Check(tRefused.bDone && !tRefused.bEngineTookOver && tRefused.nXpReason == XP_REASON_INTERNAL && gtTaken.nCalls == 1,
          "nor when the engine refuses");
    Check(!tXp.Poll().bDone, "and it is said once");
    Check(gsEnds == "LB" && MockXp::g.nBnetState == XP_STATE_CLOSED, "the engine lets go of a refused session, then BNET closes", gsEnds);
    gtTaken = {};

    // Success path
    tXp.StartInviteRedeem(aBytes.data(), aBytes.size(), "NewHero", "Desktop");
    MockXp::g.nBnetState = XP_STATE_OPEN;
    MockXp::g.nBnetReason = XP_REASON_NONE;
    const RB::AuthResult tOk = tXp.Poll();
    Check(tOk.bDone && tOk.eError == RW::RealmError::None && tOk.sAccount == "NewHero", "XplayBackend sign-in open");
    Check(tOk.bEngineTookOver && gtTaken.nCalls == 1 && gtTaken.sAccount == "NewHero", "the engine takes over with the account's name", gtTaken.sAccount);

    // The engine reads now: whatever closes a channel, the engine lets go first
    gsEnds.clear();
    tXp.StartSavedLogin();
    Check(gsEnds == "LBI", "a new sign-in: the engine lets go, BNET closes, BNET opens", gsEnds);
    gsEnds.clear();
    tXp.Cancel();
    Check(gsEnds == "LB", "cancel: the engine lets go, then BNET closes", gsEnds);

    // In-game channel state & disconnect error
    MockXp::g.nGameState = XP_STATE_OPEN;
    Check(tXp.IsInRealmGame(), "IsInRealmGame true while GAME open");
    MockXp::g.nGameState = XP_STATE_ENDED;
    MockXp::g.nGameReason = XP_REASON_PAGE;
    MockXp::g.nGameOpened = 2;
    Check(tXp.PollInGameXpReason() == XP_REASON_PAGE, "PollInGameXpReason reports XP_REASON_PAGE");
    Check(tXp.PollInGameXpReason() == XP_REASON_NONE, "PollInGameXpReason fires once per opening");

    // Synchronous failure (e.g. missing owner file) finishes Poll immediately instead of hanging
    tXp.StartOwnerFile("/nonexistent/path/cannot_exist_owner_file", "OwnerAcc", "Pass123");
    const RB::AuthResult tFail = tXp.Poll();
    Check(tFail.bDone && tFail.nXpReason == XP_REASON_OWNER_FILE_BROKEN, "missing owner file fails cleanly without hanging");

    // Saved login choose-method layout (with Saved row + Sign out + 4 methods) has zero overlap
    const RW::Rect aChooseSaved[] = {
        {20, 78, 610, 68},   // Continue as <account>
        {638, 78, 142, 68},  // Sign out
        {20, 152, 760, 64},  // Sign in with account and password
        {20, 222, 760, 64},  // Link from PC
        {20, 292, 760, 64},  // Invite code
        {20, 362, 760, 64},  // Owner file
        {20, 436, 760, 84},  // Privacy & stay-signed-in notice
        {20, 534, 128, 47},  // Back
        {508, 534, 272, 47}, // Licenses & Source
    };
    for (size_t i = 0; i < sizeof(aChooseSaved) / sizeof(aChooseSaved[0]); ++i) {
        for (size_t j = i + 1; j < sizeof(aChooseSaved) / sizeof(aChooseSaved[0]); ++j) {
            Check(!RW::RectsOverlap(aChooseSaved[i], aChooseSaved[j]), "choose-method saved-login layout has no overlap");
        }
    }
    // CharList bottom buttons (BACK, SIGN OUT, PLAY) have zero overlap
    const RW::Rect aCharButtons[] = {
        {20, 534, 128, 47},
        {170, 534, 272, 47},
        {508, 534, 272, 47},
    };
    for (size_t i = 0; i < 3; ++i) {
        for (size_t j = i + 1; j < 3; ++j) {
            Check(!RW::RectsOverlap(aCharButtons[i], aCharButtons[j]), "char list bottom buttons do not overlap");
        }
    }

    gsEnds.clear();
    tXp.SignOut();
    Check(MockXp::g.nSignOutCalls == 1 && !tXp.HasSavedLogin(), "SignOut clears saved login");
    Check(gsEnds == "LS", "sign out: the engine lets go, then every channel closes", gsEnds);
    gsEnds.clear();
    tXp.CloseSession();
    Check(MockXp::g.nCloseCalls == 1 && !D2Net::SRC::RealmLink::IsActive(), "CloseSession clears RealmLink");
    Check(gsEnds == "LC", "first the engine lets go, then the library closes, then the flag goes", gsEnds);
    tXp.CloseSession();
    Check(gsEnds == "LC", "a second end does nothing", gsEnds);
    RB::SetEngineLink({});

    // Verify centered box geometry fits cleanly inside ALL resolutions (640x480, 800x600, 1068x600, 1300x600)
    const struct { int nW; int nH; } aSizes[] = {{640, 480}, {800, 600}, {1068, 600}, {1300, 600}};
    for (const auto& sz : aSizes) {
        const int nBoxW = std::min(520, std::max(240, sz.nW - 40));
        const int nBoxH = std::min(260, std::max(180, sz.nH - 40));
        const int nX = (sz.nW - nBoxW) / 2;
        const int nY = (sz.nH - nBoxH) / 2;
        Check(nX >= 20 && nX + nBoxW <= sz.nW - 20 && nY >= 20 && nY + nBoxH <= sz.nH - 20,
              "in-game box fits with 20px margin at every screen size");
    }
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

// exit() from anywhere: the reader waits in xp_recv, nobody lets go, the backend is destroyed. In a process of its own.
static std::atomic<int32_t> gnReaderGot{1};

[[noreturn]] static void ExitWhileReading(const std::string& sDir) {
    ::alarm(20);
    std::atexit([] {  // after the backend's end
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
    tCfg.sClientVersion = "1.14d";
    static RB::XplayBackend tXp(RB::XpApi::DefaultLinked(), tCfg);
    RB::SetEngineLink({TakeOver, LetGo});
    xp_stub_script("delay=5");
    const uint8_t aCode[5] = {0x12, 0x34, 0x56, 0x78, 0x9A};
    tXp.OpenSession();
    tXp.StartLinkCode(aCode, sizeof(aCode), "Phone");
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
    const std::string sDir = "/tmp/d2_realm_menus_exit_test_" + std::to_string(::getpid());
    ::mkdir(sDir.c_str(), 0700);
    std::fflush(nullptr);
    const pid_t nPid = ::fork();  // before the library is open here
    if (!nPid) {
        ExitWhileReading(sDir);
    }
    int nStatus = -1;
    ::waitpid(nPid, &nStatus, 0);
    ::unlink((sDir + "/xplay-stub-login").c_str());
    ::rmdir(sDir.c_str());
    Check(WIFEXITED(nStatus) && WEXITSTATUS(nStatus) == 0, "exit() with a waiting reader: it gets XP_E_STATE and the flag stays on",
          std::to_string(nStatus));
}

static void TestRealXplayStubLibrary() {
    const std::string sDir = "/tmp/d2_realm_menus_stub_test_" + std::to_string(::getpid());
    ::mkdir(sDir.c_str(), 0700);
    ::unlink((sDir + "/xplay-stub-login").c_str());

    RB::XplayConfig tCfg;
    tCfg.sHost = "127.0.0.1:24112";
    tCfg.nTrustKind = XP_TRUST_FINGERPRINT;
    tCfg.aTrust.assign(32, 0x11);
    tCfg.sDataDir = sDir;
    tCfg.sClientVersion = "1.14d";

    RB::XplayBackend tXp(RB::XpApi::DefaultLinked(), tCfg);
    Check(xp_stub_script("delay=5") == XP_OK, "real stub accepts delay=5 script");
    Check(tXp.OpenSession() && D2Net::SRC::RealmLink::IsActive(), "real stub OpenSession succeeds");
    Check(tXp.BuildInfo().rfind("stub", 0) == 0, "real stub xp_build_info starts with stub", tXp.BuildInfo());

    // 1) Required stub errors: wrong code, banned, realm down (unavailable), version too old, cert, rate limit, new review reasons
    const struct {
        const char* szScript;
        int32_t nExpectReason;
        const char* szExpectTitleSubstr;
        bool bExpectRetry;
    } aStubCases[] = {
        {"delay=5 sign_in=BAD_CODE", XP_REASON_BAD_CODE, "Code not accepted", true},
        {"delay=5 sign_in=BANNED", XP_REASON_BANNED, "Account closed", false},
        {"delay=5 sign_in=UNAVAILABLE", XP_REASON_UNAVAILABLE, "Realm unavailable", true},
        {"delay=5 sign_in=CLIENT_TOO_OLD", XP_REASON_CLIENT_TOO_OLD, "Update needed", false},
        {"delay=5 sign_in=CERTIFICATE", XP_REASON_CERTIFICATE, "Connection blocked", false},
        {"delay=5 sign_in=RATE_LIMITED:45", XP_REASON_RATE_LIMITED, "Too many tries", true},
        {"delay=5 sign_in=OWNER_FILE_OLD", XP_REASON_OWNER_FILE_OLD, "refresh", true},
        {"delay=5 sign_in=OTHER_OWNER", XP_REASON_OTHER_OWNER, "Wrong copy", true},
    };
    const uint8_t aGoodCode[5] = {0x12, 0x34, 0x56, 0x78, 0x9A};
    for (const auto& tc : aStubCases) {
        Check(xp_stub_script(tc.szScript) == XP_OK, "real stub script valid", tc.szScript);
        tXp.StartLinkCode(aGoodCode, sizeof(aGoodCode), "Phone");
        const RB::AuthResult tRes = WaitPoll(tXp);
        Check(tRes.bDone && tRes.nXpReason == tc.nExpectReason, "real stub delivers exact XP_REASON", tc.szScript);
        const RW::Message tMsg = RW::ErrorWordsFromXpReason(tRes.nXpReason, tRes.nXpDetail, RW::Platform::Desktop);
        Check(tMsg.sTitle.find(tc.szExpectTitleSubstr) != std::string::npos, "real stub error shows right words", tMsg.sTitle);
        Check(tMsg.bCanRetry == tc.bExpectRetry, "real stub error retry flag matches", tc.szScript);
        Check(!RW::ContainsTouchOrPhoneWord(tMsg.sTitle), "real stub desktop error clean", tMsg.sTitle);
        if (tc.nExpectReason == XP_REASON_RATE_LIMITED) {
            Check(tRes.nXpDetail == 45 && tMsg.aParagraphs.size() >= 2 &&
                      tMsg.aParagraphs[1].find("45 seconds") != std::string::npos,
                  "real stub rate-limit detail seconds shown");
        }
    }

    // 2) Hand-typed stub keyword in invite account name triggers exact error
    Check(xp_stub_script("delay=5") == XP_OK, "real stub reset to default");
    const uint8_t aInviteCode[10] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    tXp.StartInviteRedeem(aInviteCode, sizeof(aInviteCode), "BANNED", "Desktop");
    const RB::AuthResult tHandErr = WaitPoll(tXp);
    Check(tHandErr.bDone && tHandErr.nXpReason == XP_REASON_BANNED, "real stub hand keyword BANNED triggers XP_REASON_BANNED");

    // 3) Success sign-in: the engine takes over (the characters themselves: RealmHooksBnet.cpp)
    gtTaken = {};
    RB::SetEngineLink({TakeOver, LetGo});
    tXp.StartInviteRedeem(aInviteCode, sizeof(aInviteCode), "AureliaAcc", "Desktop");
    const RB::AuthResult tOk = WaitPoll(tXp);
    Check(tOk.bDone && tOk.eError == RW::RealmError::None && tOk.sAccount == "AureliaAcc",
          "real stub sign-in succeeds", tOk.sAccount);
    Check(tOk.bEngineTookOver && gtTaken.nCalls == 1 && gtTaken.sAccount == "AureliaAcc", "the engine takes the real stub's session over", gtTaken.sAccount);
    xp_channel_info tRealm{};
    tRealm.struct_size = sizeof(tRealm);
    Check(xp_get_channel(XP_CHANNEL_REALM, &tRealm) == XP_OK && tRealm.state == XP_STATE_CLOSED && tRealm.opened == 0,
          "the menus leave the realm's channel to the engine");
    RB::RealmCharacter tHexer, tStubby;
    tHexer.nClassId = RW::kWarlockClassId;
    tStubby.nClassId = 1;
    Check(tXp.SelectCharacter(tHexer) == RW::RealmError::NotAllowed, "Warlock Hexer blocked on select");
    Check(tXp.SelectCharacter(tStubby) == RW::RealmError::None, "Sorceress Stubby allowed");

    // 4) Saved login persisted by real stub, works with StartSavedLogin, cleared by SignOut
    std::string sSaved;
    Check(tXp.HasSavedLogin(&sSaved) && sSaved == "AureliaAcc", "real stub saved invited login", sSaved);
    tXp.StartSavedLogin();
    const RB::AuthResult tSavedOk = WaitPoll(tXp);
    Check(tSavedOk.bDone && tSavedOk.eError == RW::RealmError::None && tSavedOk.sAccount == "AureliaAcc",
          "real stub StartSavedLogin succeeds");
    tXp.SignOut();
    Check(!tXp.HasSavedLogin(), "real stub SignOut clears saved login");

    tXp.CloseSession();
    Check(!D2Net::SRC::RealmLink::IsActive(), "real stub CloseSession clears RealmLink");
    RB::SetEngineLink({});
    xp_stub_script(nullptr);
    ::unlink((sDir + "/xplay-stub-login").c_str());
    ::rmdir(sDir.c_str());
}
#endif

int main() {
    TestCrockfordCodes();
    TestSecretHygiene();
    TestAccountNames();
    TestErrorsAndPlatformWording();
    TestWarlockPolicy();
    TestLicencesAndLayout();
    TestAllInputsAndKeyboardHide();
    TestFakeBackendAndStubErrors();
    TestXplayCAbiBackendAndSizes();
#if defined(D2_XPLAY_STUB_TEST) && D2_XPLAY_STUB_TEST
    TestExitWhileReading();
    TestRealXplayStubLibrary();
#endif
    std::printf("RealmMenusTest: %d checks, %d failed\n", gnChecks, gnFailed);
    return gnFailed == 0 ? 0 : 1;
}
