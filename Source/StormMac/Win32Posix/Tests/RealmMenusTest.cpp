// SPDX-License-Identifier: AGPL-3.0-or-later
// Unit tests for Realm menus: Crockford codes, secret hygiene, build config, private 0700 storage,
// shared layout/flow tables, Warlock guard, ABI errors, and real XplayBackend sign-in methods.

#include "Source/D2Net/Src/RealmLink.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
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

static bool WriteBytesToFile(const std::string& sPath, const void* pData, size_t nBytes) {
    const int fd = ::open(sPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        return false;
    }
    const uint8_t* p = static_cast<const uint8_t*>(pData);
    size_t nWritten = 0;
    while (nWritten < nBytes) {
        const ssize_t n = ::write(fd, p + nWritten, nBytes - nWritten);
        if (n <= 0) {
            ::close(fd);
            return false;
        }
        nWritten += static_cast<size_t>(n);
    }
    ::close(fd);
    return true;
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

static void TestCrockfordCodes() {
    RW::CodeInput tLink(RW::CodeInput::Kind::LinkCode);
    Check(tLink.ExpectedLength() == 8 && tLink.RawByteLength() == 5, "link code dimensions");
    Check(tLink.Capacity() >= 8, "link code reserves full capacity up front");
    const char* pLinkBuf = tLink.RawChars().data();
    Check(tLink.TypeText("k7m4 - oIl9"), "link code accepts normalized Crockford with spaces/hyphens");
    Check(tLink.RawChars().data() == pLinkBuf, "link code buffer never reallocates while typing");
    Check(tLink.IsComplete(), "link code complete at 8 chars");
    Check(tLink.RawChars() == "K7M40119", "link code normalizes O->0 and I/L->1", tLink.RawChars());
    Check(tLink.Formatted() == "K7M4-0119", "link code formatted XXXX-XXXX", tLink.Formatted());
    Check(!tLink.Type('A'), "link code stops at 8 chars");

    std::vector<uint8_t> aLinkBytes;
    Check(tLink.DecodeBytes(&aLinkBytes) && aLinkBytes.size() == 5, "link code decodes to 5 bytes");

    RW::CodeInput tMoved(std::move(tLink));
    Check(tMoved.RawChars() == "K7M40119" && tLink.IsEmpty(), "CodeInput move transfers value and clears source");

    RW::CodeInput tBad(RW::CodeInput::Kind::LinkCode);
    Check(!tBad.Type('U') && !tBad.Type('u') && !tBad.Type('!') && !tBad.Type('@'), "Crockford rejects U and symbols");
    Check(tBad.IsEmpty(), "rejected chars leave buffer empty");

    RW::CodeInput tInvite(RW::CodeInput::Kind::InviteCode);
    Check(tInvite.ExpectedLength() == 16 && tInvite.RawByteLength() == 10, "invite code dimensions");
    Check(tInvite.Capacity() >= 16, "invite code reserves full capacity up front");
    const char* pInvBuf = tInvite.RawChars().data();
    Check(tInvite.TypeText("0000-0000-0000-0001"), "invite code accepts 16 chars with hyphens");
    Check(tInvite.RawChars().data() == pInvBuf, "invite code buffer never reallocates while typing");
    Check(tInvite.IsComplete(), "invite code complete at 16 chars");
    Check(tInvite.Formatted() == "0000-0000-0000-0001", "invite code grouped 4-4-4-4", tInvite.Formatted());

    std::vector<uint8_t> aInvBytes;
    Check(tInvite.DecodeBytes(&aInvBytes) && aInvBytes.size() == 10, "invite code decodes to 10 bytes");
    Check(aInvBytes.size() == 10 && aInvBytes[0] == 0 && aInvBytes[9] == 1, "Crockford decode bit math exact");

    tInvite.Delete();
    Check(!tInvite.IsComplete() && tInvite.Length() == 15, "Delete trims last char");
    tInvite.Clear();
    Check(tInvite.IsEmpty(), "Clear empties code buffer");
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
    Check(RW::RedactForLog(tPass.UnsafeValue()).find("Sec1") == std::string::npos, "RedactForLog never leaks secret");
    Check(RW::RedactForLog("").empty(), "RedactForLog empty stays empty");

    RW::SecretInput tMoved(std::move(tPass));
    Check(tMoved.UnsafeValue() == "Sec1" && tPass.IsEmpty(), "SecretInput move transfers value and clears source");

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
        RW::RealmError::NoRealm,         RW::RealmError::Linked,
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

    // M7: Phone missing-file wording points to Link from your PC; desktop emphasizes THIS computer.
    const RW::Message tMissPhone = RW::ErrorWords(RW::RealmError::OwnerFileMissing, RW::Platform::Phone);
    Check(!tMissPhone.bCanRetry && tMissPhone.aParagraphs.size() >= 2 &&
              tMissPhone.aParagraphs[1].find("Link from your PC") != std::string::npos,
          "phone owner-file error points to link code");
    const RW::Message tBadFile = RW::ErrorWords(RW::RealmError::OwnerFileInvalid, RW::Platform::Desktop);
    Check(tBadFile.aParagraphs.size() >= 2 && tBadFile.aParagraphs[1].find("from this computer") != std::string::npos,
          "invalid owner file clarifies file must be from this computer");

    // M10: NoRealm, Linked, ClassicOff
    const RW::Message tNoRealm = RW::ErrorWords(RW::RealmError::NoRealm, RW::Platform::Desktop);
    Check(!tNoRealm.bCanRetry && tNoRealm.sPrimaryButton.empty(), "NoRealm is a package fault with no retry");
    const RW::Message tLinked = RW::ErrorWordsFromXpReason(XP_REASON_LINKED, 0, RW::Platform::Phone);
    Check(tLinked.bCanRetry && tLinked.sPrimaryButton == "SIGN IN" && !tLinked.aParagraphs.empty() &&
              tLinked.aParagraphs[0].find("Your device is linked. Sign out on your PC, then sign in here.") != std::string::npos,
          "XP_REASON_LINKED shows exact ABI message", tLinked.aParagraphs.empty() ? "" : tLinked.aParagraphs[0]);
    const RW::Message tClassicOff = RW::ErrorWordsFromXpReason(XP_REASON_CLASSIC_OFF, 0, RW::Platform::Desktop);
    const RW::Message tNoAnswer = RW::ErrorWordsFromXpReason(XP_REASON_NO_ANSWER, 0, RW::Platform::Desktop);
    Check(!tClassicOff.bCanRetry && tClassicOff.sTitle != tNoAnswer.sTitle,
          "XP_REASON_CLASSIC_OFF is distinct from unreachable and has no retry");

    // M3: Confirmation messages for Sign Out and Replace Saved Login
    for (RW::Platform ePlat : {RW::Platform::Phone, RW::Platform::Desktop}) {
        const RW::Message tOut = RW::SignOutConfirmWords("Wanderer", ePlat);
        Check(tOut.sPrimaryButton == "SIGN OUT" && tOut.aParagraphs.size() >= 2 &&
                  tOut.aParagraphs[0].find("Wanderer") != std::string::npos &&
                  tOut.aParagraphs[1].find("new code") != std::string::npos,
              "sign out confirm warns new code is needed");
        for (bool bInv : {false, true}) {
            const RW::Message tRep = RW::ReplaceLoginConfirmWords("Wanderer", bInv, ePlat);
            Check(tRep.sPrimaryButton == "CONTINUE" && tRep.aParagraphs.size() >= 2 &&
                      tRep.aParagraphs[0].find("replace") != std::string::npos &&
                      tRep.aParagraphs[0].find("Wanderer") != std::string::npos &&
                      tRep.aParagraphs[1].find("new code") != std::string::npos,
                  "replace login confirm warns saved login will be replaced");
            if (ePlat == RW::Platform::Desktop) {
                for (const std::string& sP : tRep.aParagraphs) {
                    Check(!RW::ContainsTouchOrPhoneWord(sP), "desktop confirm wording clean", sP);
                }
            }
        }
    }

    // Desktop sign-in strings must never mention phone/touch/tap/swipe
    const std::vector<std::string> aDesktopStrings = {
        RW::ChooseMethodIntro(true, RW::Platform::Desktop),
        RW::ChooseMethodIntro(false, RW::Platform::Desktop),
        RW::SavedLoginSubtitle(RW::Platform::Desktop),
        RW::LinkMethodSubtitle(RW::Platform::Desktop),
        RW::InviteMethodSubtitle(),
        RW::OwnerMethodSubtitle(RW::Platform::Desktop),
        RW::ChooseMethodPrivacyNotice(RW::Platform::Desktop, true),
        RW::ChooseMethodPrivacyNotice(RW::Platform::Desktop, false),
        RW::LinkInstructionsLine1(),
        RW::LinkInstructionsLine2(),
        RW::LinkInputHint(RW::Platform::Desktop),
        RW::LinkPrivacyNotice(RW::Platform::Desktop),
        RW::InviteInstructions(),
        RW::InviteInputHint(RW::Platform::Desktop),
        RW::InvitePrivacyNotice(RW::Platform::Desktop),
        RW::OwnerInstructions(),
        RW::OwnerMissingHint(RW::Platform::Desktop),
        RW::OwnerPrivacyNote(RW::Platform::Desktop),
    };
    for (const std::string& s : aDesktopStrings) {
        Check(!s.empty() && RW::IsRenderableAscii(s), "desktop string ASCII", s);
        Check(!ContainsJargon(s), "desktop string plain English", s);
        Check(!RW::ContainsTouchOrPhoneWord(s), "desktop string has no touch/phone words", s);
    }

    // M7 + M12 + M16: Owner file states THIS computer, keyboard needed, and does NOT claim private-key stay-signed-in
    Check(RW::OwnerMethodSubtitle(RW::Platform::Desktop).find("from this computer") != std::string::npos,
          "owner method subtitle states from this computer");
    Check(RW::OwnerInstructions().find("from this computer") != std::string::npos &&
              RW::OwnerInstructions().find("another computer will not work") != std::string::npos,
          "owner instructions clearly state file must be from this computer");
    Check(RW::OwnerMissingHint(RW::Platform::Desktop).find("keyboard") != std::string::npos,
          "owner hint notes keyboard is needed (M16)");
    const std::string sOwnerPriv = RW::OwnerPrivacyNote(RW::Platform::Desktop);
    Check(sOwnerPriv.find("private key") == std::string::npos && sOwnerPriv.find("stays signed in") == std::string::npos,
          "owner privacy note does not claim private key or staying signed in (M12)", sOwnerPriv);
    Check(sOwnerPriv.find("proof") != std::string::npos && sOwnerPriv.find("not saved") != std::string::npos,
          "owner privacy note truthfully states one-time proof is sent and not saved");

    // M12: Invite & Link codes explicitly state private key stay-signed-in
    for (RW::Platform ePlat : {RW::Platform::Phone, RW::Platform::Desktop}) {
        Check(RW::LinkPrivacyNotice(ePlat).find("private key") != std::string::npos,
              "link privacy notice mentions private key");
        Check(RW::InvitePrivacyNotice(ePlat).find("private key") != std::string::npos,
              "invite privacy notice mentions private key");
        Check(RW::ChooseMethodPrivacyNotice(ePlat, false).find("private key") != std::string::npos,
              "chooser without owner file mentions private key");
        const std::string sChooserBoth = RW::ChooseMethodPrivacyNotice(ePlat, true);
        Check(sChooserBoth.find("private key") != std::string::npos &&
                  sChooserBoth.find("used once and not saved") != std::string::npos,
              "chooser with owner file restricts private key claim to codes");
    }

    // All XP_REASON_* values (including XP_REASON_LINKED and unknown 9999)
    const int32_t aAllXpReasons[] = {
        XP_REASON_INTERNAL, XP_REASON_PROTOCOL, XP_REASON_CLOSED, XP_REASON_LOST,
        XP_REASON_NO_NETWORK, XP_REASON_NO_ADDRESS, XP_REASON_NO_ANSWER, XP_REASON_CERTIFICATE,
        XP_REASON_CLASSIC_OFF, XP_REASON_CLIENT_TOO_OLD, XP_REASON_UNAVAILABLE,
        XP_REASON_BAD_CODE, XP_REASON_BAD_PROOF, XP_REASON_UNKNOWN_DEVICE, XP_REASON_NAME_TAKEN,
        XP_REASON_INVALID_NAME, XP_REASON_RATE_LIMITED, XP_REASON_BANNED, XP_REASON_OWNER_PROOF_STALE,
        XP_REASON_ACCOUNT_IN_USE, XP_REASON_NOT_ALLOWED, XP_REASON_TOO_MANY_DEVICES,
        XP_REASON_BAD_PASSWORD, XP_REASON_OWNER_FILE_BROKEN, XP_REASON_OWNER_REFUSED,
        XP_REASON_NO_SAVED_LOGIN, XP_REASON_STORAGE, XP_REASON_OWNER_FILE_OLD, XP_REASON_OTHER_OWNER,
        XP_REASON_LINKED, XP_REASON_NO_ENDPOINT, XP_REASON_TICKET,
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
                Check(!RW::ContainsTouchOrPhoneWord(tMsg.sTitle), "desktop XP_REASON title clean", tMsg.sTitle);
            }
            for (const std::string& sP : tMsg.aParagraphs) {
                Check(!sP.empty() && RW::IsRenderableAscii(sP), "XP_REASON paragraph ASCII", sP);
                Check(!ContainsJargon(sP), "XP_REASON paragraph plain English", sP);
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
        for (const char* sz : {"port", "6112", "Battle.net", "Not Found"}) Check(s.find(sz) == std::string::npos, "refusal without the engine's words", sWhat);
    }
    Check(RW::RefusalWords(0x1f).find("already exists") != std::string::npos, "0x1f: the name is taken");
    Check(RW::RefusalWords(0x29).find("password") != std::string::npos, "0x29: the password");
    Check(RW::RefusalWords(0x2b).find("full") != std::string::npos, "0x2b: the game is full");
    Check(RW::RefusalWords(0x46).find("character") != std::string::npos, "0x46: the character");
}

static void TestOwnerFileFits() {
    const RW::OwnerFileLayout t = RW::BuildOwnerFileLayout();
    Check(t.rcStatusBox.nY >= 94 + 2 * RW::kLineHeight, "the status box is below two lines of instructions");
    Check(t.rcStatusBox.nHeight >= 32 + 2 * RW::kLineHeight, "the status box holds its title and two lines");
    auto fnWidth = [](const std::string& s) { return static_cast<int>(s.size()) * 10; };
    const auto aHintLines = RW::WrapLines(RW::OwnerMissingHint(RW::Platform::Desktop), t.rcStatusBox.nWidth - 24, fnWidth);
    Check(!aHintLines.empty() && aHintLines.size() <= 2, "owner missing hint wraps within 2 lines inside status box");
}

static void TestSharedLayoutsAndFlows() {
    // Licences & source URL checks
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

    // Controller keypads cover all 32 Crockford chars and all 38 account chars
    const auto& aCrockKeys = RW::CrockfordKeypadKeys();
    Check(aCrockKeys.size() == 32, "Crockford keypad has all 32 canonical characters");
    RW::CodeInput tPadLink(RW::CodeInput::Kind::LinkCode);
    for (int i = 0; i < 8; ++i) {
        Check(tPadLink.Type(aCrockKeys[static_cast<size_t>((i * 4) % 32)][0]), "controller keypad enters link code char");
    }
    std::vector<uint8_t> aPadBytes;
    Check(tPadLink.IsComplete() && tPadLink.DecodeBytes(&aPadBytes) && aPadBytes.size() == 5,
          "controller-only link code decodes to 5 bytes");
    const auto& aAccKeys = RW::AccountKeypadKeys();
    Check(aAccKeys.size() == 38, "account keypad has 0-9, A-Z, -, _");

    // Shared layout tables (exact structs used by RealmScreens.cpp) have zero overlap & fit 800x600
    constexpr uint32_t kNoOwnerMask = (1u << XP_SIGN_IN_SAVED) | (1u << XP_SIGN_IN_INVITE) | (1u << XP_SIGN_IN_LINK_CODE);  // 0x0E
    constexpr uint32_t kAllMask = kNoOwnerMask | (1u << XP_SIGN_IN_OWNER_FILE);                                              // 0x1E
    for (uint32_t nMask : {0u, kNoOwnerMask, kAllMask}) {
        for (bool bSaved : {false, true}) {
            const RW::ChooseMethodLayout tChoose = RW::BuildChooseMethodLayout(nMask, bSaved);
            CheckNoOverlapInBounds(RW::LayoutRects(tChoose), "shared ChooseMethodLayout");
            Check(tChoose.bHasSavedRow == (bSaved && ((nMask & (1u << XP_SIGN_IN_SAVED)) != 0)),
                  "ChooseMethod saved row obeys XP_SIGN_IN_SAVED bit");
            if (nMask == kNoOwnerMask) {
                Check(tChoose.aMethods.size() == 2, "0x0E offers only Link and Invite (no owner file, no password)");
                for (const auto& r : tChoose.aMethods) {
                    Check(r.nMethod == XP_SIGN_IN_LINK_CODE || r.nMethod == XP_SIGN_IN_INVITE,
                          "0x0E row is Link or Invite only");
                }
            } else if (nMask == kAllMask) {
                Check(tChoose.aMethods.size() == 3, "0x1E offers Link, Invite, and OwnerFile (no password)");
                Check(tChoose.aMethods[0].nMethod == XP_SIGN_IN_LINK_CODE &&
                          tChoose.aMethods[1].nMethod == XP_SIGN_IN_INVITE &&
                          tChoose.aMethods[2].nMethod == XP_SIGN_IN_OWNER_FILE,
                      "0x1E method order exact");
            } else {
                Check(tChoose.aMethods.empty(), "0x00 offers zero methods");
            }
        }
    }

    for (RW::Platform ePlat : {RW::Platform::Phone, RW::Platform::Desktop}) {
        const RW::LinkCodeLayout tLinkLay = RW::BuildLinkCodeLayout(ePlat);
        CheckNoOverlapInBounds(RW::LayoutRects(tLinkLay), "shared LinkCodeLayout");
        Check(tLinkLay.bHasKeyboardToggle == (ePlat == RW::Platform::Phone), "LinkCode keyboard toggle phone-only");

        const RW::InviteCodeLayout tInvLay = RW::BuildInviteCodeLayout(ePlat);
        CheckNoOverlapInBounds(RW::LayoutRects(tInvLay), "shared InviteCodeLayout");
        Check(tInvLay.bHasKeyboardToggle == (ePlat == RW::Platform::Phone), "InviteCode keyboard toggle phone-only");
    }
    CheckNoOverlapInBounds(RW::LayoutRects(RW::BuildOwnerFileLayout()), "shared OwnerFileLayout");
    CheckNoOverlapInBounds(RW::LayoutRects(RW::BuildConfirmLayout()), "shared ConfirmLayout");
    CheckNoOverlapInBounds(RW::LayoutRects(RW::BuildCharListLayout()), "shared CharListLayout");
    CheckNoOverlapInBounds(RW::LayoutRects(tLicLay), "shared LicencesLayout");
    CheckNoOverlapInBounds(RW::LayoutRects(RW::BuildWaitLayout()), "shared WaitLayout");

    // Shared flow table (exact functions called by RealmScreens.cpp)
    // M1 & M7: unsupported methods are refused
    Check(RW::ChooseMethodAction(XP_SIGN_IN_OWNER_FILE, kNoOwnerMask, false) == RW::ScreenAction::None,
          "0x0E refuses owner file action");
    Check(RW::ChooseMethodAction(XP_SIGN_IN_OWNER_FILE, kAllMask, false) == RW::ScreenAction::OpenOwnerFile,
          "0x1E allows owner file action");
    Check(RW::ChooseMethodAction(99, kAllMask, false) == RW::ScreenAction::None, "unknown sign-in method refused");

    // M3: Link and Invite require confirmation when a login is already saved; direct when none saved
    Check(RW::ChooseMethodAction(XP_SIGN_IN_LINK_CODE, kNoOwnerMask, false) == RW::ScreenAction::OpenLinkCode,
          "link code direct without saved login");
    Check(RW::ChooseMethodAction(XP_SIGN_IN_LINK_CODE, kNoOwnerMask, true) == RW::ScreenAction::OpenConfirmReplaceLink,
          "link code asks confirmation when login is saved (M3)");
    Check(RW::ChooseMethodAction(XP_SIGN_IN_INVITE, kNoOwnerMask, false) == RW::ScreenAction::OpenInviteCode,
          "invite code direct without saved login");
    Check(RW::ChooseMethodAction(XP_SIGN_IN_INVITE, kNoOwnerMask, true) == RW::ScreenAction::OpenConfirmReplaceInvite,
          "invite code asks confirmation when login is saved (M3)");
    Check(RW::ChooseMethodAction(XP_SIGN_IN_OWNER_FILE, kAllMask, true) == RW::ScreenAction::OpenOwnerFile,
          "owner file does not replace saved login");

    // M9 & M10: Error follow-up routing
    const RW::ErrorFollowUp tLinkedFollow = RW::ErrorFollowUpForResult(RW::RealmError::Linked, XP_REASON_LINKED, RW::Platform::Phone);
    Check(tLinkedFollow.ePrimary == RW::ScreenAction::StartSavedSignIn &&
              tLinkedFollow.eBack == RW::ScreenAction::OpenChooseMethod,
          "XP_REASON_LINKED follows up with StartSavedSignIn, never reusing code (M10)");
    const RW::ErrorFollowUp tNoRealmFollow = RW::ErrorFollowUpForResult(RW::RealmError::NoRealm, XP_REASON_NONE, RW::Platform::Desktop);
    Check(tNoRealmFollow.ePrimary == RW::ScreenAction::None && tNoRealmFollow.eBack == RW::ScreenAction::ReturnToTitle,
          "NoRealm has no retry and returns to title (M10)");
    const RW::ErrorFollowUp tUnkDevFollow =
        RW::ErrorFollowUpForResult(RW::RealmError::UnknownDevice, XP_REASON_UNKNOWN_DEVICE, RW::Platform::Desktop);
    Check(tUnkDevFollow.ePrimary == RW::ScreenAction::OpenChooseMethod,
          "UNKNOWN_DEVICE opens chooser instead of repeating refused login (M9)");
    const RW::ErrorFollowUp tClassicFollow =
        RW::ErrorFollowUpForResult(RW::RealmError::Disabled, XP_REASON_CLASSIC_OFF, RW::Platform::Desktop);
    Check(tClassicFollow.ePrimary == RW::ScreenAction::None, "CLASSIC_OFF offers no retry");
    const RW::ErrorFollowUp tCertFollow =
        RW::ErrorFollowUpForResult(RW::RealmError::RealmDown, XP_REASON_CERTIFICATE, RW::Platform::Desktop);
    Check(tCertFollow.ePrimary == RW::ScreenAction::None, "CERTIFICATE offers no retry");
}

static void TestBuildConfigAndPrivateDir() {
    // M10: Fingerprint parsing, placeholder detection, and release vs dev BuildXplayConfig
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

    // Release mode refuses placeholders and ignores D2_XPLAY_HOST
    const RB::XplayConfig tRelBad =
        RB::BuildXplayConfig("127.0.0.1:24112", std::string(64, '0'), "1.14d", "override.example:24112", true, "/tmp", "");
    Check(tRelBad.sHost.empty() && RB::IsAllZeroTrust(tRelBad.aTrust) && tRelBad.sClientVersion.empty(),
          "release config refuses placeholders and ignores D2_XPLAY_HOST");

    const RB::XplayConfig tRelGood = RB::BuildXplayConfig("realm.example.com:24112", sGoodHex, D2_APP_VERSION,
                                                          "127.0.0.1:9999", true, "/tmp", "https://example.org/src");
    Check(tRelGood.sHost == "realm.example.com:24112" && !RB::IsAllZeroTrust(tRelGood.aTrust) &&
              tRelGood.sClientVersion == D2_APP_VERSION,
          "release config keeps baked host/trust/version and ignores D2_XPLAY_HOST");

    // Dev mode allows D2_XPLAY_HOST override
    const RB::XplayConfig tDev =
        RB::BuildXplayConfig("", "", D2_APP_VERSION, "127.0.0.1:24112", false, "/tmp", "");
    Check(tDev.sHost == "127.0.0.1:24112" && tDev.sClientVersion == D2_APP_VERSION,
          "dev config takes D2_XPLAY_HOST and build D2_APP_VERSION");

    // M14: Unbuffered owner file reader
    const std::string sTmpBase = TestTempBase() + "/d2_realm_m14_m15_" + std::to_string(::getpid());
    ::mkdir(sTmpBase.c_str(), 0755);
    const std::string sGoodFile = sTmpBase + "/owner.bin";
    const uint8_t aSample[] = {'R', 'I', 'G', 'P', 0x11, 0x22, 0x33, 0x44};
    Check(WriteBytesToFile(sGoodFile, aSample, sizeof(aSample)), "write fake owner file");
    std::vector<uint8_t> aRead;
    Check(RB::ReadOwnerFileUnbuffered(sGoodFile, &aRead) && aRead.size() == sizeof(aSample) &&
              std::memcmp(aRead.data(), aSample, sizeof(aSample)) == 0,
          "ReadOwnerFileUnbuffered reads exact bytes");
    const std::string sEmptyFile = sTmpBase + "/empty.bin";
    Check(WriteBytesToFile(sEmptyFile, "", 0), "write empty file");
    Check(!RB::ReadOwnerFileUnbuffered(sEmptyFile, &aRead), "ReadOwnerFileUnbuffered rejects empty file");
    const std::string sBigFile = sTmpBase + "/big.bin";
    std::vector<uint8_t> aBig(65537, 0x5A);
    Check(WriteBytesToFile(sBigFile, aBig.data(), aBig.size()), "write >64KiB file");
    Check(!RB::ReadOwnerFileUnbuffered(sBigFile, &aRead), "ReadOwnerFileUnbuffered rejects >65536 byte file");
    Check(!RB::ReadOwnerFileUnbuffered(sTmpBase, &aRead), "ReadOwnerFileUnbuffered rejects directory");

    // M15: Dedicated 0700 login subdir inside pre-existing 0755 parent, tightening & symlink rejection
    const std::string sParent = sTmpBase + "/app_parent";
    ::mkdir(sParent.c_str(), 0755);
    ::chmod(sParent.c_str(), 0755);
    const std::string sSubdir = RB::DefaultLoginSubdir(sParent);
    Check(sSubdir == sParent + "/realm", "DefaultLoginSubdir uses dedicated realm child folder", sSubdir);
    Check(RB::EnsurePrivateLoginDir(sSubdir), "EnsurePrivateLoginDir creates 0700 subdir inside 0755 parent");
    struct stat stParent{}, stSub{};
    Check(::lstat(sParent.c_str(), &stParent) == 0 && (stParent.st_mode & 0777) == 0755,
          "parent app folder remains 0755");
    Check(::lstat(sSubdir.c_str(), &stSub) == 0 && S_ISDIR(stSub.st_mode) && (stSub.st_mode & 0777) == 0700,
          "dedicated login subdir has mode 0700");

    // Wide existing subdir gets tightened to 0700
    ::chmod(sSubdir.c_str(), 0755);
    Check(RB::EnsurePrivateLoginDir(sSubdir), "EnsurePrivateLoginDir tightens wide existing subdir");
    Check(::lstat(sSubdir.c_str(), &stSub) == 0 && (stSub.st_mode & 0777) == 0700,
          "tightened login subdir has mode 0700");

    // Symlink at login subdir is refused
    const std::string sLinkDir = sTmpBase + "/sym_realm";
    ::symlink(sParent.c_str(), sLinkDir.c_str());
    Check(!RB::EnsurePrivateLoginDir(sLinkDir), "EnsurePrivateLoginDir refuses symlink");

    ::unlink(sLinkDir.c_str());
    ::rmdir(sSubdir.c_str());
    ::rmdir(sParent.c_str());
    ::unlink(sGoodFile.c_str());
    ::unlink(sEmptyFile.c_str());
    ::unlink(sBigFile.c_str());
    ::rmdir(sTmpBase.c_str());
}

// Session event trace; capital letter while RealmLink is active.
static std::string gsEnds;
static void NoteEnd(char c) { gsEnds += D2Net::SRC::RealmLink::IsActive() ? static_cast<char>(c - 'a' + 'A') : c; }

namespace MockXp {
struct State {
    bool bOpen = false;
    bool bHasSaved = true;
    int32_t nOpenResult = XP_OK;
    uint32_t nMethods = (1u << XP_SIGN_IN_SAVED) | (1u << XP_SIGN_IN_INVITE) | (1u << XP_SIGN_IN_LINK_CODE) |
                        (1u << XP_SIGN_IN_OWNER_FILE);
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
static uint32_t XP_CALL SignInMethods(void) { return g.nMethods; }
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
    tCfg.sHost = "realm.example.com:24112";
    tCfg.aTrust.assign(32, 0x22);
    tCfg.sDataDir = TestTempBase();
    tCfg.sClientVersion = D2_APP_VERSION;

    // XP_E_NO_REALM surfaces cleanly via LastOpenError and RealmError::NoRealm
    {
        MockXp::g.nOpenResult = XP_E_NO_REALM;
        RB::XplayBackend tNoRealm(tApi, tCfg);
        Check(!tNoRealm.OpenSession() && tNoRealm.LastOpenError() == XP_E_NO_REALM,
              "XplayBackend reports XP_E_NO_REALM on OpenSession failure");
        Check(!D2Net::SRC::RealmLink::IsActive(), "RealmLink stays off after XP_E_NO_REALM");
        tNoRealm.StartSavedLogin();
        const RB::AuthResult tRes = tNoRealm.Poll();
        Check(tRes.bDone && tRes.eError == RW::RealmError::NoRealm && tRes.nXpReason == XP_REASON_NONE,
              "XplayBackend maps XP_E_NO_REALM to RealmError::NoRealm");
        MockXp::g.nOpenResult = XP_OK;
    }

    RB::XplayBackend tXp(tApi, tCfg);
    Check(tXp.OpenSession() && D2Net::SRC::RealmLink::IsActive(), "XplayBackend opens session and sets RealmLink");
    Check(tXp.BuildInfo() == "stub-test-1", "XplayBackend reports xp_build_info");
    Check(tXp.SignInMethods() == 0x1Eu && tXp.SupportsSignInMethod(XP_SIGN_IN_OWNER_FILE),
          "XplayBackend reports 0x1E methods");
    MockXp::g.nMethods = 0x0Eu;
    Check(tXp.SignInMethods() == 0x0Eu && !tXp.SupportsSignInMethod(XP_SIGN_IN_OWNER_FILE),
          "XplayBackend reports 0x0E methods without owner file");
    tXp.StartOwnerFile("/any/file", "OwnerAcc", "Pass123");
    Check(tXp.Poll().nXpReason == XP_REASON_NOT_ALLOWED, "StartOwnerFile refused when bit 4 is unset");
    MockXp::g.nMethods = 0x1Eu;

    std::string sSaved;
    Check(tXp.HasSavedLogin(&sSaved) && sSaved == "SavedHero", "XplayBackend reads saved login");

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

    const int32_t aCases[] = {XP_REASON_BAD_CODE, XP_REASON_BANNED, XP_REASON_UNAVAILABLE,
                              XP_REASON_CLIENT_TOO_OLD, XP_REASON_CLASSIC_OFF, XP_REASON_LINKED};
    for (int32_t nR : aCases) {
        tXp.StartLinkCode(aBytes.data(), aBytes.size(), "Phone");
        MockXp::g.nBnetState = XP_STATE_ENDED;
        MockXp::g.nBnetReason = nR;
        const RB::AuthResult tRes = tXp.Poll();
        Check(tRes.bDone && tRes.nXpReason == nR, "XplayBackend surfaces exact XP_REASON");
    }

    Check(gtTaken.nCalls == 0, "the engine takes over nothing that is not signed in");
    RB::SetEngineLink({});
    MockXp::g.nBnetReason = XP_REASON_NONE;
    tXp.StartLinkCode(aBytes.data(), aBytes.size(), "Phone");
    MockXp::g.nBnetState = XP_STATE_OPEN;
    const RB::AuthResult tNoEngine = tXp.Poll();
    Check(tNoEngine.bDone && !tNoEngine.bEngineTookOver && tNoEngine.nXpReason == XP_REASON_INTERNAL,
          "without the engine no sign-in is good");
    RB::SetEngineLink({TakeOver, LetGo});
    gtTaken.bRefuse = true;
    tXp.StartLinkCode(aBytes.data(), aBytes.size(), "Phone");
    MockXp::g.nBnetState = XP_STATE_OPEN;
    gsEnds.clear();
    const RB::AuthResult tRefused = tXp.Poll();
    Check(tRefused.bDone && !tRefused.bEngineTookOver && tRefused.nXpReason == XP_REASON_INTERNAL && gtTaken.nCalls == 1,
          "nor when the engine refuses");
    Check(gsEnds == "LB" && MockXp::g.nBnetState == XP_STATE_CLOSED,
          "the engine lets go of a refused session, then BNET closes", gsEnds);
    gtTaken = {};

    tXp.StartInviteRedeem(aBytes.data(), aBytes.size(), "NewHero", "Desktop");
    MockXp::g.nBnetState = XP_STATE_OPEN;
    MockXp::g.nBnetReason = XP_REASON_NONE;
    const RB::AuthResult tOk = tXp.Poll();
    Check(tOk.bDone && tOk.eError == RW::RealmError::None && tOk.sAccount == "NewHero" && tOk.bEngineTookOver,
          "XplayBackend invite sign-in open");

    gsEnds.clear();
    tXp.StartSavedLogin();
    Check(gsEnds == "LBI", "a new sign-in: the engine lets go, BNET closes, BNET opens", gsEnds);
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

    tXp.StartOwnerFile("/nonexistent/path/cannot_exist_owner_file", "OwnerAcc", "Pass123");
    const RB::AuthResult tFail = tXp.Poll();
    Check(tFail.bDone && tFail.nXpReason == XP_REASON_OWNER_FILE_BROKEN, "missing owner file fails cleanly");

    gsEnds.clear();
    tXp.SignOut();
    Check(MockXp::g.nSignOutCalls == 1 && !tXp.HasSavedLogin(), "SignOut clears saved login");
    Check(gsEnds == "LS", "sign out: the engine lets go, then every channel closes", gsEnds);
    gsEnds.clear();
    tXp.CloseSession();
    Check(MockXp::g.nCloseCalls == 1 && !D2Net::SRC::RealmLink::IsActive(), "CloseSession clears RealmLink");
    Check(gsEnds == "LC", "first the engine lets go, then the library closes, then the flag goes", gsEnds);
    RB::SetEngineLink({});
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
    const std::string sDir = TestTempBase() + "/d2_realm_menus_exit_test_" + std::to_string(::getpid());
    ::mkdir(sDir.c_str(), 0700);
    std::fflush(nullptr);
    const pid_t nPid = ::fork();
    if (!nPid) {
        ExitWhileReading(sDir);
    }
    int nStatus = -1;
    ::waitpid(nPid, &nStatus, 0);
    ::unlink((sDir + "/xplay-stub-login").c_str());
    ::rmdir(sDir.c_str());
    Check(WIFEXITED(nStatus) && WEXITSTATUS(nStatus) == 0,
          "exit() with a waiting reader: it gets XP_E_STATE and the flag stays on", std::to_string(nStatus));
}

static void TestRealXplayStubLibrary() {
    const std::string sDir = TestTempBase() + "/d2_realm_menus_stub_test_" + std::to_string(::getpid());
    Check(RB::EnsurePrivateLoginDir(sDir), "stub test private dir created 0700");
    ::unlink((sDir + "/xplay-stub-login").c_str());

    // 1) XP_E_NO_REALM on empty host and on strict=1 zero fingerprint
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
        tBadHost.StartSavedLogin();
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

    // 2) xp_sign_in_methods bitmasks: 0x1E (desktop/with owner file) vs 0x0E (owner_file=0 / Android)
    Check(tXp.SignInMethods() == 0x1Eu, "real stub default xp_sign_in_methods is 0x1E");
    Check(RW::BuildChooseMethodLayout(tXp.SignInMethods(), false).aMethods.size() == 3,
          "chooser shows 3 rows for 0x1E");
    Check(xp_stub_script("delay=5 owner_file=0") == XP_OK, "real stub accepts owner_file=0");
    Check(tXp.SignInMethods() == 0x0Eu, "real stub owner_file=0 reports xp_sign_in_methods 0x0E");
    Check(RW::BuildChooseMethodLayout(tXp.SignInMethods(), false).aMethods.size() == 2,
          "chooser hides owner file row for 0x0E");
    const std::string sOwnerPath = sDir + "/fake_owner_proof.bin";
    const std::string sOwnerSecret = "OWNER_FILE_SECRET_BYTES_987654";
    Check(WriteBytesToFile(sOwnerPath, sOwnerSecret.data(), sOwnerSecret.size()), "write fake owner file in scratch dir");
    tXp.StartOwnerFile(sOwnerPath, "OwnerAcc", "SuperSecretOwnerPass77!");
    const RB::AuthResult tOwnerBlocked = WaitPoll(tXp);
    Check(tOwnerBlocked.bDone && tOwnerBlocked.nXpReason == XP_REASON_NOT_ALLOWED,
          "StartOwnerFile refused with XP_REASON_NOT_ALLOWED when owner_file=0");

    // 3) Stub error reasons including CLASSIC_OFF, BAD_CODE, BANNED, CERTIFICATE, RATE_LIMITED
    const struct {
        const char* szScript;
        int32_t nExpectReason;
        const char* szExpectTitleSubstr;
        bool bExpectRetry;
    } aStubCases[] = {
        {"delay=5 sign_in=CLASSIC_OFF", XP_REASON_CLASSIC_OFF, "classic clients", false},
        {"delay=5 sign_in=BAD_CODE", XP_REASON_BAD_CODE, "Code not accepted", true},
        {"delay=5 sign_in=BANNED", XP_REASON_BANNED, "Account closed", false},
        {"delay=5 sign_in=UNAVAILABLE", XP_REASON_UNAVAILABLE, "Realm unavailable", true},
        {"delay=5 sign_in=CLIENT_TOO_OLD", XP_REASON_CLIENT_TOO_OLD, "Update needed", false},
        {"delay=5 sign_in=CERTIFICATE", XP_REASON_CERTIFICATE, "Connection blocked", false},
        {"delay=5 sign_in=RATE_LIMITED:45", XP_REASON_RATE_LIMITED, "Too many tries", true},
        {"delay=5 sign_in=OWNER_FILE_OLD", XP_REASON_OWNER_FILE_OLD, "refresh", true},
        {"delay=5 sign_in=OTHER_OWNER", XP_REASON_OTHER_OWNER, "Wrong copy", true},
    };
    RW::CodeInput tSecretLink(RW::CodeInput::Kind::LinkCode);
    tSecretLink.TypeText("K7M4-P2W9");
    std::vector<uint8_t> aGoodCode;
    Check(tSecretLink.DecodeBytes(&aGoodCode) && aGoodCode.size() == 5, "encode link code for stub tests");
    for (const auto& tc : aStubCases) {
        Check(xp_stub_script(tc.szScript) == XP_OK, "real stub script valid", tc.szScript);
        tXp.StartLinkCode(aGoodCode.data(), aGoodCode.size(), "Phone");
        const RB::AuthResult tRes = WaitPoll(tXp);
        Check(tRes.bDone && tRes.nXpReason == tc.nExpectReason, "real stub delivers exact XP_REASON", tc.szScript);
        const RW::Message tMsg = RW::ErrorWordsFromXpReason(tRes.nXpReason, tRes.nXpDetail, RW::Platform::Desktop);
        Check(tMsg.sTitle.find(tc.szExpectTitleSubstr) != std::string::npos, "real stub error shows right words", tMsg.sTitle);
        Check(tMsg.bCanRetry == tc.bExpectRetry, "real stub error retry flag matches", tc.szScript);
    }

    // 4) XP_REASON_LINKED (48): link code saves login, then follow-up uses StartSavedLogin (never code again!)
    gtTaken = {};
    RB::SetEngineLink({TakeOver, LetGo});
    Check(xp_stub_script("delay=5 sign_in=LINKED") == XP_OK, "real stub sign_in=LINKED");
    tXp.StartLinkCode(aGoodCode.data(), aGoodCode.size(), "Phone");
    const RB::AuthResult tLinkedRes = WaitPoll(tXp);
    Check(tLinkedRes.bDone && tLinkedRes.nXpReason == XP_REASON_LINKED && !tLinkedRes.bEngineTookOver,
          "real stub delivers XP_REASON_LINKED on link code");
    std::string sLinkedSaved;
    Check(tXp.HasSavedLogin(&sLinkedSaved) && !sLinkedSaved.empty(),
          "XP_REASON_LINKED saved the device login", sLinkedSaved);
    const RW::ErrorFollowUp tFollow =
        RW::ErrorFollowUpForResult(tLinkedRes.eError, tLinkedRes.nXpReason, RW::Platform::Phone);
    Check(tFollow.ePrimary == RW::ScreenAction::StartSavedSignIn, "XP_REASON_LINKED primary action is StartSavedSignIn");
    Check(xp_stub_script("delay=5") == XP_OK, "real stub clears sign_in=LINKED after PC signs out");
    tXp.StartSavedLogin();
    const RB::AuthResult tAfterLinked = WaitPoll(tXp);
    Check(tAfterLinked.bDone && tAfterLinked.eError == RW::RealmError::None && tAfterLinked.bEngineTookOver,
          "StartSavedLogin succeeds after XP_REASON_LINKED without reusing code");
    tXp.SignOut();
    Check(!tXp.HasSavedLogin(), "SignOut clears linked login");

    // 5) Real XplayBackend OwnerFile method: signs in, saves NOTHING
    gtTaken = {};
    tXp.StartOwnerFile(sOwnerPath, "OwnerHero", "SuperSecretOwnerPass77!");
    const RB::AuthResult tOwnerOk = WaitPoll(tXp);
    Check(tOwnerOk.bDone && tOwnerOk.eError == RW::RealmError::None && tOwnerOk.sAccount == "OwnerHero" &&
              tOwnerOk.bEngineTookOver,
          "real stub StartOwnerFile succeeds", tOwnerOk.sAccount);
    Check(!tXp.HasSavedLogin(), "StartOwnerFile saves nothing on device");

    // 6) Real XplayBackend InviteRedeem + SavedLogin + SignOut
    gtTaken = {};
    RW::CodeInput tSecretInvite(RW::CodeInput::Kind::InviteCode);
    tSecretInvite.TypeText("9X4M-7Q2W-8K5N-3P6R");
    std::vector<uint8_t> aInviteCode;
    Check(tSecretInvite.DecodeBytes(&aInviteCode) && aInviteCode.size() == 10, "encode invite code for stub");
    tXp.StartInviteRedeem(aInviteCode.data(), aInviteCode.size(), "AureliaAcc", "Desktop");
    const RB::AuthResult tInvOk = WaitPoll(tXp);
    Check(tInvOk.bDone && tInvOk.eError == RW::RealmError::None && tInvOk.sAccount == "AureliaAcc" &&
              tInvOk.bEngineTookOver && gtTaken.nCalls == 1 && gtTaken.sAccount == "AureliaAcc",
          "real stub StartInviteRedeem succeeds and engine takes over");
    xp_channel_info tRealm{};
    tRealm.struct_size = sizeof(tRealm);
    Check(xp_get_channel(XP_CHANNEL_REALM, &tRealm) == XP_OK && tRealm.state == XP_STATE_CLOSED && tRealm.opened == 0,
          "menus leave REALM channel to the engine");

    std::string sSaved;
    Check(tXp.HasSavedLogin(&sSaved) && sSaved == "AureliaAcc", "real stub saved invited login", sSaved);
    tXp.StartSavedLogin();
    const RB::AuthResult tSavedOk = WaitPoll(tXp);
    Check(tSavedOk.bDone && tSavedOk.eError == RW::RealmError::None && tSavedOk.sAccount == "AureliaAcc",
          "real stub StartSavedLogin succeeds");
    tXp.SignOut();
    Check(!tXp.HasSavedLogin(), "real stub SignOut clears saved login");

    // 7) Real XplayBackend LinkCode success
    gtTaken = {};
    tXp.StartLinkCode(aGoodCode.data(), aGoodCode.size(), "Desktop");
    const RB::AuthResult tLinkOk = WaitPoll(tXp);
    Check(tLinkOk.bDone && tLinkOk.eError == RW::RealmError::None && tLinkOk.bEngineTookOver,
          "real stub StartLinkCode succeeds");
    tXp.SignOut();

    // 8) Verify ZERO secrets leaked into xp_next_log across all real XplayBackend sign-in methods
    const std::vector<std::string> aLogs = DrainXpLogs();
    Check(!aLogs.empty(), "stub emitted non-empty diagnostic logs to check");
    for (const std::string& sLine : aLogs) {
        Check(sLine.find("K7M4P2W9") == std::string::npos, "link code never appears in xp_next_log", sLine);
        Check(sLine.find("9X4M7Q2W8K5N3P6R") == std::string::npos, "invite code never appears in xp_next_log", sLine);
        Check(sLine.find("SuperSecretOwnerPass77!") == std::string::npos, "owner password never appears in xp_next_log", sLine);
        Check(sLine.find(sOwnerSecret) == std::string::npos, "owner file bytes never appear in xp_next_log", sLine);
        Check(sLine.find("fake_owner_proof.bin") == std::string::npos, "owner file path never appears in xp_next_log", sLine);
    }

    tXp.CloseSession();
    Check(!D2Net::SRC::RealmLink::IsActive(), "real stub CloseSession clears RealmLink");
    Check(DrainXpLogs().empty(), "CloseSession writes the library's last lines to the log");
    RB::SetEngineLink({});
    xp_stub_script(nullptr);
    ::unlink(sOwnerPath.c_str());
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
    TestRefusalWords();
    TestOwnerFileFits();
    TestSharedLayoutsAndFlows();
    TestBuildConfigAndPrivateDir();
    TestXplayCAbiBackendAndSizes();
#if defined(D2_XPLAY_STUB_TEST) && D2_XPLAY_STUB_TEST
    TestExitWhileReading();
    TestRealXplayStubLibrary();
#endif
    std::printf("RealmMenusTest: %d checks, %d failed\n", gnChecks, gnFailed);
    return gnFailed == 0 ? 0 : 1;
}
