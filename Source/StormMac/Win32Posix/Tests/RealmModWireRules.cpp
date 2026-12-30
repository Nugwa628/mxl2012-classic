// The bytes of the dev menu, the vendor refresh, the belt refill and stash-send (ModWire.Rules.h), and the Great Runes' letters.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Client/UI/ModWire.Rules.h"
#include "Source/D2Common/DataTbls/ItemTbls.h"
#include "Source/D2Lang/D2Lang.h"
#include "Source/StormMac/Win32Posix/Tests/PadTest.h"

#include <stdio.h>
#include <unistd.h>

#include <iterator>
#include <string>
#include <vector>

namespace Wire = D2Client::UI::ModWire;

int g_nPadChecks;
int g_nPadFailures;

namespace {

using Bytes = std::vector<uint8_t>;

bool Is(const Wire::Frame& t, const Bytes& a) { return Bytes(t.aData, t.aData + t.nLen) == a; }

void TestDevMenu() {
    const Wire::Frame aAll[] = {Wire::EncodeSpawn(Wire::SpawnKind::Kit, 0x0102), Wire::EncodeTravel(111), Wire::EncodeSetLevel(50),
                                Wire::EncodeUnlockWaypoints(), Wire::EncodeCompleteQuests(), Wire::EncodeTravelUber(0x0205)};
    PAD_CHECK(Is(aAll[0], {1, 1, 2, 1}) && Is(aAll[1], {2, 111, 0}) && Is(aAll[2], {3, 50}));
    PAD_CHECK(Is(aAll[3], {5}) && Is(aAll[4], {6}) && Is(aAll[5], {7, 5, 2}));
    PAD_CHECK(Is(Wire::EncodeSpawn(Wire::SpawnKind::Item, 7), {1, 0, 7, 0}));
    for (const Wire::Frame& t : aAll) {
        PAD_CHECK(t.aData[0] != 0x04);  // the set-stat request has no encoder
    }

    Wire::DevReply t;
    const Bytes aOk = {0x80, 1, 0, 2, 'h', 'i'};
    PAD_CHECK(Wire::DecodeDevReply(aOk.data(), 6, &t) && t.nOp == 1 && t.nStatus == 0 && t.sMessage == "hi");
    PAD_CHECK(Wire::DevReplyText(t) == "Done: hi");
    PAD_CHECK(!Wire::DecodeDevReply(aOk.data(), 5, &t) && !Wire::DecodeDevReply(aOk.data(), 3, &t));
    Bytes aLong = {0x80, 1, 2, 200};
    aLong.resize(204, 'x');
    PAD_CHECK(Wire::DecodeDevReply(aLong.data(), 204, &t));
    aLong[3] = 201;
    aLong.resize(205, 'x');
    PAD_CHECK(!Wire::DecodeDevReply(aLong.data(), 205, &t));
    aLong.resize(225, 'x');
    PAD_CHECK(!Wire::DecodeDevReply(aLong.data(), 225, &t));
    const Bytes aOp = {0x81, 1, 0, 0};
    PAD_CHECK(!Wire::DecodeDevReply(aOp.data(), 4, &t));
    for (int i = 0; i < 10; i++) {
        PAD_CHECK(std::string(Wire::DevStatusLabel(static_cast<uint8_t>(i))) != "Failed");
    }
    PAD_CHECK(std::string(Wire::DevStatusLabel(3)) == "Not host" && std::string(Wire::DevStatusLabel(10)) == "Failed");
}

void TestVendorRefresh() {
    PAD_CHECK(Is(Wire::EncodeVendorRefreshRequest(0x01020304), {1, 4, 3, 2, 1}));
    Wire::RerollReply t;
    const Bytes a = {2, 5, 55, 0, 0, 0, 12, 0, 3, 0, 0, 0, 4, 'w', 'a', 'i', 't'};
    PAD_CHECK(Wire::DecodeVendorRefreshReply(a.data(), 17, &t) && t.nStatus == 5 && t.nNpcGuid == 55 && t.nItemCount == 12 &&
              t.nGeneration == 3 && t.sMessage == "wait");
    PAD_CHECK(!Wire::DecodeVendorRefreshReply(a.data(), 16, &t) && !Wire::DecodeVendorRefreshReply(a.data(), 12, &t));
    Bytes aMore = a;
    aMore.push_back(0);
    PAD_CHECK(!Wire::DecodeVendorRefreshReply(aMore.data(), 18, &t));

    Wire::Cooldown tCool;
    PAD_CHECK(tCool.RemainingMs(0) == 0);
    tCool.Arm(1000);
    PAD_CHECK(tCool.RemainingMs(1000) == 2000 && tCool.RemainingMs(2999) == 1 && tCool.RemainingMs(3000) == 0);
    tCool.Arm(0xFFFFFF00u);
    PAD_CHECK(tCool.RemainingMs(0x100) == 2000 - 0x200);
}

void TestBeltRefill() {
    PAD_CHECK(Is(Wire::EncodeBeltSet(true), {1, 1}) && Is(Wire::EncodeBeltSet(false), {1, 0}) && Is(Wire::EncodeBeltQuery(), {2}));
    bool bOn = false;
    const uint8_t aOn[] = {0x81, 1}, aBad[] = {0x81, 2};
    PAD_CHECK(Wire::DecodeBeltStatus(aOn, 2, &bOn) && bOn);
    PAD_CHECK(!Wire::DecodeBeltStatus(aOn, 1, &bOn) && !Wire::DecodeBeltStatus(aBad, 2, &bOn));

    Wire::BeltSync t;
    Wire::Frame f;
    PAD_CHECK(t.Step(true, 100, &f) && Is(f, {2}));
    PAD_CHECK(!t.Step(true, 101, &f));  // waits for the answer
    t.OnStatus(false);
    PAD_CHECK(t.Step(true, 200, &f) && Is(f, {1, 1}));
    PAD_CHECK(!t.Step(true, 1199, &f) && t.Step(true, 1200, &f) && Is(f, {1, 1}));
    t.OnStatus(true);
    PAD_CHECK(!t.Step(true, 9000, &f));
    PAD_CHECK(t.Step(false, 9001, &f) && Is(f, {1, 0}));

    Wire::BeltSync tSilent;
    PAD_CHECK(tSilent.Step(true, 0, &f) && !tSilent.Step(true, 999, &f) && tSilent.Step(true, 1000, &f) && Is(f, {1, 1}));
    tSilent.Reset();
    PAD_CHECK(tSilent.Step(false, 5, &f) && Is(f, {2}) && !tSilent.Step(false, 5000, &f));  // opted out by default
}

void TestStashSend() {
    PAD_CHECK(Is(Wire::EncodeStashSendRequest(0x01020304, 4), {1, 4, 3, 2, 1, 4}));
    PAD_CHECK(Is(Wire::EncodeStashSendRequest(0xFEFFFFFFu, 255), {1, 0xff, 0xff, 0xff, 0xfe, 255}));
    for (int nTab = 0; nTab < 256; nTab++) {
        PAD_CHECK(Wire::IsStashSendTab(static_cast<uint8_t>(nTab)) == (nTab <= 4 || nTab == 255));
    }

    Wire::StashSendReply t;
    const Bytes a = {2, 8, 4, 3, 2, 1, 255, 4, 'f', 'u', 'l', 'l'};
    PAD_CHECK(Wire::DecodeStashSendReply(a.data(), 12, &t) && t.nStatus == 8 && t.nItemGuid == 0x01020304 && t.nTab == 255 && t.sMessage == "full");
    for (int n = 0; n < 12; n++) {
        PAD_CHECK(!Wire::DecodeStashSendReply(a.data(), n, &t));
    }
    PAD_CHECK(!Wire::DecodeStashSendReply(nullptr, 12, &t));
    Bytes aBad = a;
    aBad.push_back(0);
    PAD_CHECK(!Wire::DecodeStashSendReply(aBad.data(), 13, &t));
    aBad = a;
    aBad[0] = 1;
    PAD_CHECK(!Wire::DecodeStashSendReply(aBad.data(), 12, &t));
    for (int nStatus = 0; nStatus < 256; nStatus++) {
        const Bytes aEmpty = {2, static_cast<uint8_t>(nStatus), 7, 0, 0, 0, 2, 0};
        PAD_CHECK(Wire::DecodeStashSendReply(aEmpty.data(), 8, &t) && t.nStatus == nStatus && t.sMessage.empty());
    }
    Bytes aLong = {2, 0, 7, 0, 0, 0, 2, 216};
    aLong.resize(224, 'x');
    PAD_CHECK(Wire::DecodeStashSendReply(aLong.data(), 224, &t) && t.sMessage.size() == 216);
    aLong[7] = 217;
    aLong.resize(225, 'x');
    PAD_CHECK(!Wire::DecodeStashSendReply(aLong.data(), 225, &t));
}

// The runeword name's buffer holds the longest letters, "Shaad", through the game's own conversion (Inv.cpp sFormatRunewordName).
void TestRuneLetters() {
    static const char* const aszLetters[] = {"Sha", "Lah", "Kur", "Ix",  "Thur", "Nas",  "Ath",  "Kra",  "Vith", "Yul",  "Thai", "Rha",
                                             "Xar", "Nih", "Lai", "On",  "Taha", "Ghal", "Qor",  "Krys", "Auhe", "Shaad", "No"};
    static_assert(std::size(aszLetters) == 23, "r34 to r56");
    for (const char* szLetter : aszLetters) {
        D2GemsTxt tGem = {};
        PAD_CHECK(std::string(szLetter).size() < sizeof(tGem.letter));
        snprintf(tGem.letter, sizeof(tGem.letter), "%s", szLetter);
        uint16_t wszRuneLetter[6];
        for (uint16_t& c : wszRuneLetter) {
            c = 0xFFFF;
        }
        D2Lang::toUnicode(wszRuneLetter, tGem.letter, static_cast<int32_t>(std::size(wszRuneLetter)));
        std::string sBack;
        for (int i = 0; i < 6 && wszRuneLetter[i]; i++) {
            sBack += static_cast<char>(wszRuneLetter[i]);
        }
        PAD_CHECK(sBack == szLetter);
    }
}

}  // namespace

int main() {
    TestDevMenu();
    TestVendorRefresh();
    TestBeltRefill();
    TestStashSend();
    TestRuneLetters();
    printf("%d checks, %d failed\n", g_nPadChecks, g_nPadFailures);
    fflush(nullptr);
    _exit(g_nPadFailures ? 1 : 0);
}
