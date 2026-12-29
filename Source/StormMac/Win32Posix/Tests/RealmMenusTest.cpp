// SPDX-License-Identifier: AGPL-3.0-or-later
// Unit tests for Realm menus: Crockford codes, secret hygiene, desktop/phone wording,
// Warlock guard, all error messages, screen navigation across all inputs, keyboard-hide
// stick/shoulder recovery, and fake/stub backend error handling.

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "Source/D2Launch/Src/RealmBackend.h"
#include "Source/D2Launch/Src/RealmWords.h"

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
    RW::SecretInput tPass(32);
    Check(tPass.Type('S') && tPass.Type('e') && tPass.Type('c') && tPass.Type('1'), "secret accepts printable ASCII");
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
        RW::LinkMethodSubtitle(RW::Platform::Desktop),
        RW::InviteMethodSubtitle(),
        RW::OwnerMethodSubtitle(RW::Platform::Desktop, true),
        RW::OwnerMethodSubtitle(RW::Platform::Desktop, false),
        RW::SecretPrivacyNotice(RW::Platform::Desktop),
        RW::LinkInstructionsLine1(),
        RW::LinkInstructionsLine2(),
        RW::LinkInputHint(RW::Platform::Desktop),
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

    // Verify phone title menu button rectangles (including ONLINE REALM) have zero overlap
    const RW::Rect aPhoneTitle[] = {
        {264, 289, 272, 35},  // SINGLE PLAYER
        {264, 338, 272, 35},  // MULTIPLAYER (unchanged for Wi-Fi tests!)
        {264, 378, 272, 35},  // ONLINE REALM
        {264, 418, 272, 35},  // MODS
        {264, 458, 272, 35},  // FILES AND CHARACTERS
        {264, 503, 135, 25},  // CREDITS
        {402, 503, 135, 25},  // CINEMATICS
        {264, 533, 272, 35},  // EXIT DIABLO II
    };
    for (size_t i = 0; i < sizeof(aPhoneTitle) / sizeof(aPhoneTitle[0]); ++i) {
        for (size_t j = i + 1; j < sizeof(aPhoneTitle) / sizeof(aPhoneTitle[0]); ++j) {
            Check(!RW::RectsOverlap(aPhoneTitle[i], aPhoneTitle[j]), "phone title menu buttons do not overlap");
        }
    }
    // Verify Wi-Fi MULTIPLAYER click point (400, 355) still hits MULTIPLAYER
    Check(400 >= aPhoneTitle[1].nX && 400 < aPhoneTitle[1].nX + aPhoneTitle[1].nWidth &&
          355 >= aPhoneTitle[1].nY && 355 < aPhoneTitle[1].nY + aPhoneTitle[1].nHeight,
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

    // Owner file auth never logs password
    tFake.SetNextError(RW::RealmError::None);
    tFake.SetDelayPolls(0);
    tFake.StartOwnerFile("/secret/path/cookie.bin", "HeroOwner", "SuperSecretPass99");
    const RB::AuthResult tOk = tFake.Poll();
    Check(tOk.bDone && tOk.eError == RW::RealmError::None && tOk.aCharacters.size() == 4, "fake backend returns char list");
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
    RB::SetBackend(nullptr);
}

int main() {
    TestCrockfordCodes();
    TestSecretHygiene();
    TestAccountNames();
    TestErrorsAndPlatformWording();
    TestWarlockPolicy();
    TestLicencesAndLayout();
    TestAllInputsAndKeyboardHide();
    TestFakeBackendAndStubErrors();
    std::printf("RealmMenusTest: %d checks, %d failed\n", gnChecks, gnFailed);
    return gnFailed == 0 ? 0 : 1;
}
