// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Headers/d2_platform.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#pragma push_macro("rename")
#undef rename
#include <filesystem>
#pragma pop_macro("rename")
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "Source/D2Client/ClientModeInGame.h"
#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/Game/Game.data.h"
#include "Source/D2Client/Game/HostMessages.h"
#include "Source/D2Client/Game/RealmTables.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/DataTbls.h"
#include "Source/D2Common/DataTbls/ItemTbls.h"
#include "Source/D2Common/DataTbls/MonsterTbls.h"
#include "Source/D2Common/DataTbls/ObjectTbls.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Hell/D2Hell.h"
#include "Source/D2Lang/D2Lang.h"
#include "Source/D2Net/Src/Client.h"
#include "Source/D2Net/Src/RealmGame.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/D2Win/D2Win.globals.h"
#include "Source/D2Win/Src/D2WinArchive.h"
#include "Source/Fog/Fog.h"
#include "Source/Fog/Memory.h"
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"
#include "xplay/stub/d2_xplay_stub.h"

namespace DataTbls = D2Common::DATATBLS::DataTbls;
namespace ItemTbls = D2Common::DATATBLS::ItemTbls;
namespace MonsterTbls = D2Common::DATATBLS::MonsterTbls;
namespace ObjectTbls = D2Common::DATATBLS::ObjectTbls;
namespace Items = D2Common::ITEMS::Items;
namespace Mode = D2Client::ClientModeInGame;
namespace HostMessages = D2Client::GAME::HostMessages;
namespace RealmTables = D2Client::GAME::RealmTables;
namespace Client = D2Net::SRC::Client;
namespace RealmGame = D2Net::SRC::RealmGame;
namespace RealmLink = D2Net::SRC::RealmLink;
using namespace std::chrono_literals;

namespace {

int s_nChecks = 0;
int s_nFailures = 0;
std::string s_sCase;

void Check(bool bOk, const char* szWhat) {
    s_nChecks++;
    if (!bOk) {
        s_nFailures++;
        fprintf(stderr, "FAIL: %s: %s\n", s_sCase.c_str(), szWhat);
    }
}

double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

template <typename F>
bool Wait(const F& fnDone, double fSeconds = 3.0) {
    for (const double fEnd = Now() + fSeconds; !fnDone();) {
        if (Now() > fEnd) return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

struct CapturedCall {
    uint32_t nKind = 0;
    uint32_t nRowSize = 0;
    uint32_t nRowCount = 0;
    std::vector<uint8_t> aBytes;
};

std::vector<CapturedCall> s_aCalls;
bool s_bForwardToReal = true;
uint32_t s_nForceErrorKind = 0;
int32_t s_nForceErrorCode = XP_OK;
uint32_t s_nSkipForwardKind = 0;
int s_nSoundTxtOpens = 0;
int s_nFakeSoundHdrCount = 0;

void ResetCaptures() {
    s_aCalls.clear();
    s_nForceErrorKind = 0;
    s_nForceErrorCode = XP_OK;
    s_nSkipForwardKind = 0;
}

const CapturedCall* FindKind(uint32_t nKind) {
    for (auto it = s_aCalls.rbegin(); it != s_aCalls.rend(); ++it) {
        if (it->nKind == nKind) return &(*it);
    }
    return nullptr;
}

uint32_t ReadU32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int32_t ChannelState(int32_t nChannel) {
    xp_channel_info t = {};
    t.struct_size = sizeof(t);
    xp_get_channel(nChannel, &t);
    return t.state;
}

xp_channel_info ChannelInfo(int32_t nChannel) {
    xp_channel_info t = {};
    t.struct_size = sizeof(t);
    xp_get_channel(nChannel, &t);
    return t;
}

std::string TempDir(const char* szTag) {
    const char* szXdg = getenv("XDG_DATA_HOME");
    std::filesystem::path tBase = (szXdg && *szXdg) ? std::filesystem::path(szXdg) : std::filesystem::temp_directory_path();
    std::filesystem::path tDir = tBase / ("d2_realm_tables_" + std::string(szTag));
    std::error_code tErr;
    std::filesystem::remove_all(tDir, tErr);
    std::filesystem::create_directories(tDir, tErr);
    return tDir.string();
}

void OpenStub(const std::string& sDir, const char* szScript) {
    xp_close();
    Check(xp_stub_script(szScript) == XP_OK, "xp_stub_script");
    uint8_t aFp[32];
    memset(aFp, 0x42, sizeof(aFp));
    xp_config tCfg = {};
    tCfg.struct_size = sizeof(tCfg);
    tCfg.abi_version = XP_ABI_VERSION;
    tCfg.host = "127.0.0.1:4000";
    tCfg.trust = aFp;
    tCfg.trust_size = sizeof(aFp);
    tCfg.trust_kind = XP_TRUST_FINGERPRINT;
    tCfg.data_dir = sDir.c_str();
    tCfg.client_version = "test";
    Check(xp_open(&tCfg) == XP_OK, "xp_open");
}

void StubSignInAndJoin() {
    if (ChannelState(XP_CHANNEL_BNET) != XP_STATE_OPEN) {
        xp_credentials t = {};
        t.struct_size = sizeof(t);
        t.reserved = 0;
        t.account = "Tester";
        t.password = "secret123";
        Check(xp_sign_in(&t) == XP_OK && Wait([] { return ChannelState(XP_CHANNEL_BNET) == XP_STATE_OPEN; }), "sign in");
    }
    xp_close_channel(XP_CHANNEL_REALM);
    Check(xp_open_channel(XP_CHANNEL_REALM) == XP_OK && Wait([] { return ChannelState(XP_CHANNEL_REALM) == XP_STATE_OPEN; }), "open realm");
    const std::vector<uint8_t> aFrames[] = {{1, 0, 0, 0, 0}, {7, 'S', 't', 'u', 'b', 'b', 'y', 0}, {4, 1, 0, 's', 't', 'u', 'b', 0, 0}};
    for (const auto& t : aFrames) {
        uint8_t aAnswer[XP_MAX_REALM_FRAME];
        uint32_t n = 0;
        Check(xp_send(XP_CHANNEL_REALM, t.data(), (uint32_t)t.size()) == XP_OK &&
                  xp_recv(XP_CHANNEL_REALM, aAnswer, sizeof(aAnswer), &n, 1000) == XP_OK,
              "realm handshake");
    }
}

struct FakeTables {
    std::vector<D2ItemStatCostTxt> aStats;
    std::vector<D2SkillsTxt> aSkills;
    std::vector<D2MonStatsTxt> aMonsters;
    std::vector<D2MonStats2Txt> aLooks;
    std::vector<D2ObjectsTxt> aObjects;
    std::vector<D2StatesTxt> aStates;
    int nCharStats = 8;
    uint8_t aCharStatsBacking[64] = {};
    std::vector<D2ExperienceTxt> aExperience;
    std::vector<D2ItemsTxt> aItems;
    std::vector<D2ItemTypesTxt> aItemTypes;
    std::vector<uint32_t> aEquiv;
    int nEquivDwords = 0;
    std::vector<D2RunesTxt> aRunes;
    int nSetItems = 11;
    int nUniqueItems = 22;
    int nBooks = 33;
    int nMissiles = 44;
    int nOverlays = 55;
    int nSounds = 66;
    int nSuperUniques = 77;
    int nPetTypes = 88;

    void SetEquiv(int nType, int nTarget) {
        aEquiv[(size_t)nType * (size_t)nEquivDwords + (size_t)(nTarget >> 5)] |= 1u << (nTarget & 31);
    }

    void Install() {
        auto& t = MonsterTbls::sgtDataTable;
        memset(&t, 0, sizeof(t));
        Items::sgptDataTable = &t;

        t.pTxtItemStatCost = aStats.empty() ? nullptr : aStats.data();
        t.nTxtItemStatCostSize = (int)aStats.size();

        t.pTxtSkills = aSkills.empty() ? nullptr : aSkills.data();
        t.nTxtSkillsCount = (int)aSkills.size();

        t.pTxtMonStats = aMonsters.empty() ? nullptr : aMonsters.data();
        t.nTxtMonStatsSize = (int)aMonsters.size();

        t.pTxtMonStatsEx = aLooks.empty() ? nullptr : aLooks.data();
        t.nTxtMonStatsExSize = (int)aLooks.size();

        ObjectTbls::sgpTxtObjects = aObjects.empty() ? nullptr : aObjects.data();
        ObjectTbls::nTxtObjectsSize = (int)aObjects.size();

        t.pTxtStates = aStates.empty() ? nullptr : aStates.data();
        t.nTxtStatesSize = (int)aStates.size();

        t.pTxtCharStats = nCharStats > 0 ? reinterpret_cast<D2CharStatsTxt*>(aCharStatsBacking) : nullptr;
        t.nTxtCharStatsSize = nCharStats;
        t.pTxtExperience = aExperience.empty() ? nullptr : aExperience.data();

        D2ItemsTableStrc* pItemsTbl = ItemTbls::ItemsGetSize();
        memset(pItemsTbl, 0, sizeof(*pItemsTbl));
        pItemsTbl->pItems = aItems.empty() ? nullptr : aItems.data();
        pItemsTbl->nSize = (int)aItems.size();

        t.pTxtItemTypes = aItemTypes.empty() ? nullptr : aItemTypes.data();
        t.nTxtItemTypesSize = (int)aItemTypes.size();
        t.nItemTypesEquivRowDwords = nEquivDwords;
        t.pTxtItemTypesUnknown = aEquiv.empty() ? nullptr : aEquiv.data();

        D2RunesTxtTableStrc* pRunesTbl = ItemTbls::GetRuneTableSize();
        pRunesTbl->pTable = aRunes.empty() ? nullptr : aRunes.data();
        pRunesTbl->nSize = (int)aRunes.size();

        D2BooksTableStrc* pBooksTbl = ItemTbls::BooksGetTableInfo();
        pBooksTbl->nSize = nBooks;
        pBooksTbl->pTable = nullptr;

        t.nTxtSetItemsSize = nSetItems;
        t.nTxtUniqueItemsSize = nUniqueItems;
        t.nTxtMissilesSize = nMissiles;
        t.nTxtOverlaySize = nOverlays;
        t.nTxtSoundsSize = nSounds;
        t.nTxtSuperUniquesSize = nSuperUniques;
        t.nTxtPetTypeSize = nPetTypes;
    }
};

FakeTables MakeTestTables() {
    FakeTables f;

    // 1. Stats: 3 rows exercising every field, flag bit, clamp, negative saveAdd.
    f.aStats.resize(3);
    memset(f.aStats.data(), 0, f.aStats.size() * sizeof(D2ItemStatCostTxt));
    f.aStats[0].sendBits = 11;
    f.aStats[0].sendParamBits = 5;
    f.aStats[0].aItemStatFlags[0] = 0xFD;  // every bit except bit 1 (signed=0)
    f.aStats[0].encode = 3;
    f.aStats[0].saveBits[0] = 9;
    f.aStats[0].saveParamBits = 16;
    f.aStats[0].valshift = 4;
    f.aStats[0].saveAdd[0] = 0x12345678;

    f.aStats[1].sendBits = 21;
    f.aStats[1].sendParamBits = 0;
    f.aStats[1].aItemStatFlags[0] = 0x02;  // signed=1
    f.aStats[1].encode = 2;
    f.aStats[1].saveBits[0] = 32;
    f.aStats[1].saveParamBits = 33;  // > 32 -> 255
    f.aStats[1].valshift = 8;
    f.aStats[1].saveAdd[0] = -100;

    f.aStats[2].sendBits = 7;
    f.aStats[2].sendParamBits = 14;
    f.aStats[2].aItemStatFlags[0] = 0xFF;  // bit 1 set -> only bit 0 in output
    f.aStats[2].encode = 1;
    f.aStats[2].saveBits[0] = 15;
    f.aStats[2].saveParamBits = -1;  // < 0 -> 255
    f.aStats[2].valshift = 0;
    f.aStats[2].saveAdd[0] = 0;

    // 2. Skills: 4 rows covering all flag bit combinations and signed anim.
    f.aSkills.resize(4);
    memset(f.aSkills.data(), 0, f.aSkills.size() * sizeof(D2SkillsTxt));
    f.aSkills[0].anim = 0x05;
    f.aSkills[0].aFlagBytes[0] = 0xFB;  // bit 2 off
    f.aSkills[0].aFlagBytes[4] = 0xFB;  // bit 2 off
    f.aSkills[1].anim = 0x12;
    f.aSkills[1].aFlagBytes[0] = 0x04;  // charges
    f.aSkills[2].anim = (char)0xFE;
    f.aSkills[2].aFlagBytes[4] = 0x04;  // starts
    f.aSkills[3].anim = 0x7F;
    f.aSkills[3].aFlagBytes[0] = 0xFF;
    f.aSkills[3].aFlagBytes[4] = 0xFF;

    // 3. Monsters: positive, zero, -1, and other negative.
    f.aMonsters.resize(4);
    memset(f.aMonsters.data(), 0, f.aMonsters.size() * sizeof(D2MonStatsTxt));
    f.aMonsters[0].MonStatsEx = 0;
    f.aMonsters[1].MonStatsEx = 0x1234;
    f.aMonsters[2].MonStatsEx = -1;
    f.aMonsters[3].MonStatsEx = -7;

    // 4. Looks: 2 rows with distinct component bytes.
    f.aLooks.resize(2);
    memset(f.aLooks.data(), 0, f.aLooks.size() * sizeof(D2MonStats2Txt));
    for (int i = 0; i < 16; i++) {
        f.aLooks[0].aComponents[i] = (uint8_t)(i + 1);
        f.aLooks[1].aComponents[i] = (uint8_t)(0xF0 - i);
    }

    // 5. Objects: mode bits 0..7 including non-1 byte (2) that must not set a bit.
    f.aObjects.resize(3);
    memset(f.aObjects.data(), 0, f.aObjects.size() * sizeof(D2ObjectsTxt));
    f.aObjects[0].Mode[0] = true;
    f.aObjects[0].Mode[2] = true;
    f.aObjects[0].Mode[7] = true;
    const uint8_t nTwo = 2;
    memcpy(&f.aObjects[1].Mode[1], &nTwo, 1);
    f.aObjects[1].Mode[3] = true;
    f.aObjects[1].Mode[5] = true;
    // row 2 all zero

    // 6. States: allowed iff setfunc <= 0 && remfunc <= 0 && (aFlagBytes[0] & 8) == 0.
    f.aStates.resize(6);
    memset(f.aStates.data(), 0, f.aStates.size() * sizeof(D2StatesTxt));
    f.aStates[0].setfunc = 0;
    f.aStates[0].remfunc = 0;
    f.aStates[0].aFlagBytes[0] = 0xF7;  // all bits except 8 -> allowed (1)
    f.aStates[1].setfunc = -2;
    f.aStates[1].remfunc = -1;
    f.aStates[1].aFlagBytes[0] = 0;  // <= 0 -> allowed (1)
    f.aStates[2].setfunc = 1;  // > 0 -> 0
    f.aStates[3].remfunc = 2;  // > 0 -> 0
    f.aStates[4].aFlagBytes[0] = 8;  // transform -> 0
    f.aStates[5].setfunc = 5;
    f.aStates[5].remfunc = 6;
    f.aStates[5].aFlagBytes[0] = 8;  // 0

    // 7. Classes: 8 classes exercising <0, 0, normal, 255, >255; class 7 reads class 0's column.
    f.nCharStats = 8;
    f.aExperience.resize(2);
    memset(f.aExperience.data(), 0, f.aExperience.size() * sizeof(D2ExperienceTxt));
    f.aExperience[0].Class[0] = -5;
    f.aExperience[0].Class[1] = 0;
    f.aExperience[0].Class[2] = 99;
    f.aExperience[0].Class[3] = 120;
    f.aExperience[0].Class[4] = 255;
    f.aExperience[0].Class[5] = 300;
    f.aExperience[0].Class[6] = 42;

    // 8. Items + ItemTypes: 256 types (edge of room) with equivalence matrix across all 8 dwords.
    f.aItemTypes.resize(256);
    memset(f.aItemTypes.data(), 0, f.aItemTypes.size() * sizeof(D2ItemTypesTxt));
    f.nEquivDwords = 8;
    f.aEquiv.assign((size_t)256 * 8, 0);
    // Type 0 has bit 4 set to prove wType2 == 0 is NOT consulted.
    f.SetEquiv(0, 4);
    // Type 10: armor (50), body part (40), charm (13), type 10, type 255; varinvgfx = 3.
    f.aItemTypes[10].varinvgfx = 3;
    for (int t : {10, 13, 40, 50, 255}) f.SetEquiv(10, t);
    // Type 20: weapon (45), scroll (22), book (18), type 64; varinvgfx = 5 (only wType counts for PICTURES).
    f.aItemTypes[20].varinvgfx = 5;
    for (int t : {18, 20, 22, 45, 64}) f.SetEquiv(20, t);
    // Type 30: gold (4), player body part (7), type 31, type 32; varinvgfx = 0.
    for (int t : {4, 7, 30, 31, 32}) f.SetEquiv(30, t);

    f.aItems.resize(4);
    memset(f.aItems.data(), 0, f.aItems.size() * sizeof(D2ItemsTxt));
    // Item 0: code "abc ", wType=10, wType2=20, stackable, compact, quest+diffcheck, hasInv, comp=9.
    memcpy(&f.aItems[0].dwCode, "abc ", 4);
    f.aItems[0].wType = 10;
    f.aItems[0].wType2 = 20;
    f.aItems[0].bComponent = 9;
    f.aItems[0].bStackable = true;
    f.aItems[0].bCompactSave = 1;
    f.aItems[0].bQuest = 1;
    f.aItems[0].bQuestDiffCheck = 1;
    f.aItems[0].bHasInv = true;
    // Item 1: code "r01 ", wType=30 (varinvgfx=0), wType2=20 (varinvgfx=5 must NOT set PICTURES), quest=1 but diffcheck=0.
    memcpy(&f.aItems[1].dwCode, "r01 ", 4);
    f.aItems[1].wType = 30;
    f.aItems[1].wType2 = 20;
    f.aItems[1].bComponent = 0x1F;
    f.aItems[1].bQuest = 1;
    f.aItems[1].bQuestDiffCheck = 0;
    // Item 2: code "r02 ", wType=30, wType2=0 (must NOT inherit type 0's bit 4? type 30 already has 4; use type 5 instead).
    f.SetEquiv(5, 5);
    memcpy(&f.aItems[2].dwCode, "r02 ", 4);
    f.aItems[2].wType = 5;
    f.aItems[2].wType2 = 0;
    f.aItems[2].bComponent = 2;
    // Item 3: code "xyz1", wType=5, wType2=-1, quest=0 & diffcheck=1.
    memcpy(&f.aItems[3].dwCode, "xyz1", 4);
    f.aItems[3].wType = 5;
    f.aItems[3].wType2 = -1;
    f.aItems[3].bComponent = (char)0x80;
    f.aItems[3].bQuest = 0;
    f.aItems[3].bQuestDiffCheck = 1;

    // 9. Runes: 2 rows with itypes, etypes, negative/zero slots, and item class references.
    f.aRunes.resize(2);
    memset(f.aRunes.data(), 0, f.aRunes.size() * sizeof(D2RunesTxt));
    f.aRunes[0].wStringId = 0x3456;
    f.aRunes[0].complete = 7;  // non-zero -> 1
    f.aRunes[0].itype1 = 10;
    f.aRunes[0].itype2 = 20;
    f.aRunes[0].itype3 = 0;
    f.aRunes[0].itype4 = -1;
    f.aRunes[0].itype5 = 255;
    f.aRunes[0].itype6 = 30;
    f.aRunes[0].etype1 = 5;
    f.aRunes[0].etype2 = -1;
    f.aRunes[0].etype3 = 18;
    f.aRunes[0].rune1 = 1;   // "r01 "
    f.aRunes[0].rune2 = 2;   // "r02 "
    f.aRunes[0].rune3 = 3;   // "xyz1"
    f.aRunes[0].rune4 = 0;   // none
    f.aRunes[0].rune5 = -1;  // none
    f.aRunes[0].rune6 = 1;   // "r01 "

    f.aRunes[1].wStringId = 0x0001;
    f.aRunes[1].complete = 0;
    f.aRunes[1].itype1 = -1;
    f.aRunes[1].rune1 = -1;

    // 10. Counts: 9 distinct numbers.
    f.nSetItems = 0x101;
    f.nUniqueItems = 0x202;
    f.nBooks = 0x303;
    f.nMissiles = 0x404;
    f.nOverlays = 0x505;
    f.nSounds = 0x606;
    f.nSuperUniques = 0x707;
    f.nPetTypes = 0x808;
    return f;
}

void CheckBytes(const char* szLabel, const CapturedCall* pCall, uint32_t nRowSize, uint32_t nRowCount,
                const std::vector<uint8_t>& aExpected) {
    Check(pCall != nullptr, szLabel);
    if (!pCall) return;
    Check(pCall->nRowSize == nRowSize, szLabel);
    Check(pCall->nRowCount == nRowCount, szLabel);
    Check(pCall->aBytes == aExpected, szLabel);
}

void TestA_HandWorkedBytes() {
    s_sCase = "a.hand_worked_bytes";
    const std::string sDir = TempDir("a");
    OpenStub(sDir, "strict=1 delay=1");
    FakeTables f = MakeTestTables();
    f.Install();
    ResetCaptures();

    // Flag off: Send must do nothing.
    RealmLink::SetActive(false);
    Check(!RealmTables::Send(), "flag off returns false");
    Check(s_aCalls.empty(), "flag off makes zero xp_set_tables calls");

    // Flag on: all 10 kinds sent with exact bytes.
    RealmLink::SetActive(true);
    Check(RealmTables::Send(), "flag on sends all 10 kinds");
    Check(s_aCalls.size() == 10, "exactly 10 xp_set_tables calls");

    // Kind 1: stats (3 rows * 12 bytes, little-endian saveAdd, saveParamBits outside 0..32 -> 255).
    const std::vector<uint8_t> aExpStats = {
        11, 5, 0, 3, 9, 16, 4, 0, 0x78, 0x56, 0x34, 0x12,
        21, 0, 1, 2, 32, 255, 8, 0, 0x9C, 0xFF, 0xFF, 0xFF,
        7, 14, 1, 1, 15, 255, 0, 0, 0x00, 0x00, 0x00, 0x00,
    };
    CheckBytes("kind 1 stats", FindKind(XP_TABLE_STATS), XP_ROW_STATS, 3, aExpStats);

    // Kind 2: skills (4 rows * 2 bytes).
    const std::vector<uint8_t> aExpSkills = {0x05, 0x00, 0x12, 0x01, 0xFE, 0x02, 0x7F, 0x03};
    CheckBytes("kind 2 skills", FindKind(XP_TABLE_SKILLS), XP_ROW_SKILLS, 4, aExpSkills);

    // Kind 3: monsters (4 rows * 2 bytes).
    const std::vector<uint8_t> aExpMonsters = {0x00, 0x00, 0x34, 0x12, 0xFF, 0xFF, 0xFF, 0xFF};
    CheckBytes("kind 3 monsters", FindKind(XP_TABLE_MONSTERS), XP_ROW_MONSTERS, 4, aExpMonsters);

    // Kind 4: looks (2 rows * 16 bytes).
    const std::vector<uint8_t> aExpLooks = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
        0xF0, 0xEF, 0xEE, 0xED, 0xEC, 0xEB, 0xEA, 0xE9, 0xE8, 0xE7, 0xE6, 0xE5, 0xE4, 0xE3, 0xE2, 0xE1,
    };
    CheckBytes("kind 4 looks", FindKind(XP_TABLE_LOOKS), XP_ROW_LOOKS, 2, aExpLooks);

    // Kind 5: objects (3 rows * 1 byte). Row 0: bits 0,2,7 = 0x85. Row 1: bits 3,5 = 0x28. Row 2: 0x00.
    const std::vector<uint8_t> aExpObjects = {0x85, 0x28, 0x00};
    CheckBytes("kind 5 objects", FindKind(XP_TABLE_OBJECTS), XP_ROW_OBJECTS, 3, aExpObjects);

    // Kind 6: states (6 rows * 1 byte).
    const std::vector<uint8_t> aExpStates = {1, 1, 0, 0, 0, 0};
    CheckBytes("kind 6 states", FindKind(XP_TABLE_STATES), XP_ROW_STATES, 6, aExpStates);

    // Kind 7: classes (8 rows * 1 byte).
    const std::vector<uint8_t> aExpClasses = {0, 0, 99, 120, 255, 255, 42, 0};
    CheckBytes("kind 7 classes", FindKind(XP_TABLE_CLASSES), XP_ROW_CLASSES, 8, aExpClasses);

    // Kind 8: items (4 rows * 40 bytes).
    std::vector<uint8_t> aExpItems(4 * 40, 0);
    // Row 0: code="abc ", flags=0x1F7B, comp=9, types={10,13,18,20,22,40,45,50,64,255}.
    aExpItems[0] = 'a'; aExpItems[1] = 'b'; aExpItems[2] = 'c'; aExpItems[3] = ' ';
    aExpItems[4] = 0x7B; aExpItems[5] = 0x1F; aExpItems[6] = 9; aExpItems[7] = 0;
    aExpItems[8 + 1] = 0x24;  // bits 2,5
    aExpItems[8 + 2] = 0x54;  // bits 2,4,6
    aExpItems[8 + 5] = 0x21;  // bits 0,5
    aExpItems[8 + 6] = 0x04;  // bit 2
    aExpItems[8 + 8] = 0x01;  // bit 0
    aExpItems[8 + 31] = 0x80; // bit 7
    // Row 1: code="r01 ", flags=0x0386, comp=0x1F, types={4,7,18,20,22,30,31,32,45,64}.
    uint8_t* p1 = aExpItems.data() + 40;
    p1[0] = 'r'; p1[1] = '0'; p1[2] = '1'; p1[3] = ' ';
    p1[4] = 0x86; p1[5] = 0x03; p1[6] = 0x1F; p1[7] = 0;
    p1[8 + 0] = 0x90;  // bits 4,7
    p1[8 + 2] = 0x54;  // bits 2,4,6
    p1[8 + 3] = 0xC0;  // bits 6,7
    p1[8 + 4] = 0x01;  // bit 0
    p1[8 + 5] = 0x20;  // bit 5
    p1[8 + 8] = 0x01;  // bit 0
    // Row 2: code="r02 ", flags = 0 (wType2=0 must NOT add type 4), comp=2, types={5}
    uint8_t* p2 = aExpItems.data() + 80;
    p2[0] = 'r'; p2[1] = '0'; p2[2] = '2'; p2[3] = ' ';
    p2[4] = 0x00; p2[5] = 0x00; p2[6] = 2; p2[7] = 0;
    p2[8 + 0] = 0x20;  // bit 5
    // Row 3: code="xyz1", flags = 0 (wType2=-1 ignored, quest=0 & diffcheck=1 -> 0), comp=0x80, types={5}
    uint8_t* p3 = aExpItems.data() + 120;
    p3[0] = 'x'; p3[1] = 'y'; p3[2] = 'z'; p3[3] = '1';
    p3[4] = 0x00; p3[5] = 0x00; p3[6] = 0x80; p3[7] = 0;
    p3[8 + 0] = 0x20;  // bit 5
    CheckBytes("kind 8 items", FindKind(XP_TABLE_ITEMS), XP_ROW_ITEMS, 4, aExpItems);

    // Kind 9: runes (2 rows * 48 bytes).
    std::vector<uint8_t> aExpRunes(2 * 48, 0);
    // Row 0: string_id=0x3456, complete=1, itypes={10,20,0,0,255,30}, etypes={5,0,18}, runes={"r01 ","r02 ","xyz1",0,0,"r01 "}.
    aExpRunes[0] = 0x56; aExpRunes[1] = 0x34;
    aExpRunes[2] = 1; aExpRunes[3] = 0;
    aExpRunes[4] = 10; aExpRunes[6] = 20; aExpRunes[12] = 255; aExpRunes[14] = 30;
    aExpRunes[16] = 5; aExpRunes[20] = 18;
    memcpy(aExpRunes.data() + 24, "r01 ", 4);
    memcpy(aExpRunes.data() + 28, "r02 ", 4);
    memcpy(aExpRunes.data() + 32, "xyz1", 4);
    memcpy(aExpRunes.data() + 44, "r01 ", 4);
    // Row 1: string_id=1, rest 0.
    aExpRunes[48 + 0] = 1;
    CheckBytes("kind 9 runes", FindKind(XP_TABLE_RUNES), XP_ROW_RUNES, 2, aExpRunes);

    // Kind 10: counts (1 row * 36 bytes: set, unique, books, missiles, overlay, sounds, superuniques, pettype, itemtypes).
    const std::vector<uint8_t> aExpCounts = {
        0x01, 0x01, 0x00, 0x00, 0x02, 0x02, 0x00, 0x00, 0x03, 0x03, 0x00, 0x00,
        0x04, 0x04, 0x00, 0x00, 0x05, 0x05, 0x00, 0x00, 0x06, 0x06, 0x00, 0x00,
        0x07, 0x07, 0x00, 0x00, 0x08, 0x08, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
    };
    CheckBytes("kind 10 counts", FindKind(XP_TABLE_COUNTS), XP_ROW_COUNTS, 1, aExpCounts);

    RealmLink::SetActive(false);
    xp_close();
}

// One flag at a time, so that no two of them can be mixed up.
void TestA_EachItemFlagAlone() {
    s_sCase = "a.each_item_flag";
    OpenStub(TempDir("a2"), "strict=1 delay=1");
    FakeTables f = MakeTestTables();
    const struct {
        int nBaseType;
        uint16_t nFlag;
    } aTypes[] = {{50, 0x0001}, {45, 0x0002}, {4, 0x0004}, {40, 0x0040}, {7, 0x0080}, {22, 0x0100}, {18, 0x0200}, {13, 0x0400}};
    std::vector<uint16_t> aExpect;
    const size_t nFirst = f.aItems.size();
    const auto Add = [&](int nType, uint16_t nFlag) -> D2ItemsTxt& {
        D2ItemsTxt& r = f.aItems.emplace_back();
        memset(&r, 0, sizeof(r));
        r.wType = (short)nType;
        aExpect.push_back(nFlag);
        return r;
    };
    constexpr int kPlain = 120;  // a type that is nothing else
    int nType = 100;
    for (const auto& t : aTypes) {
        f.SetEquiv(nType, t.nBaseType);
        Add(nType++, t.nFlag);
    }
    Add(kPlain, 0x0008).bStackable = true;
    Add(kPlain, 0x0010).bCompactSave = 1;
    Add(kPlain, 0x0000).bQuest = 1;
    Add(kPlain, 0x0000).bQuestDiffCheck = 1;
    D2ItemsTxt& tQuest = Add(kPlain, 0x0020);
    tQuest.bQuest = 1;
    tQuest.bQuestDiffCheck = 1;
    f.aItemTypes[kPlain + 1].varinvgfx = 1;
    Add(kPlain + 1, 0x0800);
    Add(kPlain, 0x1000).bHasInv = true;
    f.Install();
    ResetCaptures();
    RealmLink::SetActive(true);
    Check(RealmTables::Send(), "sent");
    const CapturedCall* pItems = FindKind(XP_TABLE_ITEMS);
    Check(pItems && pItems->nRowCount == nFirst + aExpect.size(), "all items sent");
    for (size_t i = 0; pItems && i < aExpect.size() && nFirst + i < pItems->nRowCount; i++) {
        const uint8_t* p = pItems->aBytes.data() + (nFirst + i) * XP_ROW_ITEMS;
        Check((uint16_t)(p[4] | (p[5] << 8)) == aExpect[i], ("flag of added item " + std::to_string(i)).c_str());
    }
    RealmLink::SetActive(false);
    xp_close();
}

void TestB_LimitsAndMissing() {
    s_sCase = "b.limits_and_missing";
    const std::string sDir = TempDir("b");
    OpenStub(sDir, "strict=1 delay=1");
    RealmLink::SetActive(true);

    // Null sgptDataTable: no crash, returns false, nothing sent for sgptDataTable-backed kinds.
    {
        FakeTables f = MakeTestTables();
        f.Install();
        Items::sgptDataTable = nullptr;
        ResetCaptures();
        Check(!RealmTables::Send(), "null sgptDataTable fails cleanly");
        Check(FindKind(XP_TABLE_STATS) == nullptr, "null sgptDataTable skips stats");
        Check(FindKind(XP_TABLE_COUNTS) == nullptr, "null sgptDataTable skips counts");
    }

    // Missing / negative / >65536 count per table.
    auto CheckRejectedKind = [&](const char* szTag, uint32_t nKind, auto fnBreak) {
        FakeTables f = MakeTestTables();
        f.Install();
        fnBreak(f);
        ResetCaptures();
        Check(!RealmTables::Send(), szTag);
        Check(FindKind(nKind) == nullptr, szTag);
    };

    CheckRejectedKind("stats null ptr", XP_TABLE_STATS, [](FakeTables&) { MonsterTbls::sgtDataTable.pTxtItemStatCost = nullptr; });
    CheckRejectedKind("stats count 0", XP_TABLE_STATS, [](FakeTables&) { MonsterTbls::sgtDataTable.nTxtItemStatCostSize = 0; });
    CheckRejectedKind("stats count -1", XP_TABLE_STATS, [](FakeTables&) { MonsterTbls::sgtDataTable.nTxtItemStatCostSize = -1; });
    CheckRejectedKind("stats count 65537", XP_TABLE_STATS, [](FakeTables&) { MonsterTbls::sgtDataTable.nTxtItemStatCostSize = 65537; });
    CheckRejectedKind("skills null ptr", XP_TABLE_SKILLS, [](FakeTables&) { MonsterTbls::sgtDataTable.pTxtSkills = nullptr; });
    CheckRejectedKind("skills count -5", XP_TABLE_SKILLS, [](FakeTables&) { MonsterTbls::sgtDataTable.nTxtSkillsCount = -5; });
    CheckRejectedKind("monsters null ptr", XP_TABLE_MONSTERS, [](FakeTables&) { MonsterTbls::sgtDataTable.pTxtMonStats = nullptr; });
    CheckRejectedKind("looks null ptr", XP_TABLE_LOOKS, [](FakeTables&) { MonsterTbls::sgtDataTable.pTxtMonStatsEx = nullptr; });
    CheckRejectedKind("objects null ptr", XP_TABLE_OBJECTS, [](FakeTables&) { ObjectTbls::sgpTxtObjects = nullptr; });
    CheckRejectedKind("objects count 0", XP_TABLE_OBJECTS, [](FakeTables&) { ObjectTbls::nTxtObjectsSize = 0; });
    CheckRejectedKind("states null ptr", XP_TABLE_STATES, [](FakeTables&) { MonsterTbls::sgtDataTable.pTxtStates = nullptr; });
    CheckRejectedKind("states count 65537", XP_TABLE_STATES, [](FakeTables&) { MonsterTbls::sgtDataTable.nTxtStatesSize = 65537; });
    CheckRejectedKind("classes null exp", XP_TABLE_CLASSES, [](FakeTables&) { MonsterTbls::sgtDataTable.pTxtExperience = nullptr; });
    CheckRejectedKind("classes count 0", XP_TABLE_CLASSES, [](FakeTables&) { MonsterTbls::sgtDataTable.nTxtCharStatsSize = 0; });
    CheckRejectedKind("items null ptr", XP_TABLE_ITEMS, [](FakeTables&) { ItemTbls::ItemsGetSize()->pItems = nullptr; });
    CheckRejectedKind("items count 65537", XP_TABLE_ITEMS, [](FakeTables&) { ItemTbls::ItemsGetSize()->nSize = 65537; });
    CheckRejectedKind("items 257 item types", XP_TABLE_ITEMS, [](FakeTables& f) {
        f.aItemTypes.resize(257);
        f.nEquivDwords = 9;
        f.aEquiv.assign((size_t)257 * 9, 0);
        f.Install();
    });
    CheckRejectedKind("items bad equiv stride", XP_TABLE_ITEMS, [](FakeTables&) { MonsterTbls::sgtDataTable.nItemTypesEquivRowDwords = 1; });
    CheckRejectedKind("runes null ptr", XP_TABLE_RUNES, [](FakeTables&) { ItemTbls::GetRuneTableSize()->pTable = nullptr; });
    CheckRejectedKind("runes class == item count", XP_TABLE_RUNES, [](FakeTables& f) { f.aRunes[0].rune2 = (int)f.aItems.size(); });
    CheckRejectedKind("runes class > item count", XP_TABLE_RUNES, [](FakeTables& f) { f.aRunes[0].rune6 = 9999; });
    CheckRejectedKind("counts negative missiles", XP_TABLE_COUNTS, [](FakeTables&) { MonsterTbls::sgtDataTable.nTxtMissilesSize = -1; });
    CheckRejectedKind("counts 0 books", XP_TABLE_COUNTS, [](FakeTables&) { ItemTbls::BooksGetTableInfo()->nSize = 0; });
    CheckRejectedKind("counts > 65536 sounds", XP_TABLE_COUNTS, [](FakeTables&) { MonsterTbls::sgtDataTable.nTxtSoundsSize = 65537; });

    // Count exactly at limit (65536) succeeds.
    {
        FakeTables f = MakeTestTables();
        f.aStates.resize(XP_MAX_TABLE_ROWS);
        memset(f.aStates.data(), 0, f.aStates.size() * sizeof(D2StatesTxt));
        f.Install();
        ResetCaptures();
        Check(RealmTables::Send(), "65536 rows accepted");
        const CapturedCall* pStates = FindKind(XP_TABLE_STATES);
        Check(pStates && pStates->nRowCount == XP_MAX_TABLE_ROWS, "states row_count == 65536");
    }

    // xp_set_tables failure: no crash, returns false.
    {
        FakeTables f = MakeTestTables();
        f.Install();
        ResetCaptures();
        s_nForceErrorKind = XP_TABLE_SKILLS;
        s_nForceErrorCode = XP_E_STATE;
        Check(!RealmTables::Send(), "xp_set_tables error reported");
    }

    // SoundCount priority, caching, and CountSoundTxtRows edge cases (missing/empty/broken never halt).
    {
        FakeTables f = MakeTestTables();
        f.nSounds = 777;
        f.Install();
        s_nFakeSoundHdrCount = 555;
        Check(RealmTables::SoundCount() == 777, "SoundCount prefers sgptDataTable->nTxtSoundsSize");
        MonsterTbls::sgtDataTable.nTxtSoundsSize = 0;
        Check(RealmTables::SoundCount() == 555, "SoundCount falls back to SoundHdr");
        s_nFakeSoundHdrCount = 0;
        s_nSoundTxtOpens = 0;
        Check(RealmTables::SoundCount() == 0, "SoundCount returns 0 when sounds.txt missing");
        const int nOpensFirst = s_nSoundTxtOpens;
        Check(nOpensFirst == 1, "SoundCount attempted sounds.txt once");
        Check(RealmTables::SoundCount() == 0, "SoundCount still 0");
        Check(s_nSoundTxtOpens == nOpensFirst + 1, "a failed read of sounds.txt is tried again");

        auto CountStr = [](const std::string& s) {
            return RealmTables::CountSoundTxtRows(reinterpret_cast<const uint8_t*>(s.data()), s.size());
        };
        Check(RealmTables::CountSoundTxtRows(nullptr, 0) == 0, "CountSoundTxtRows null");
        Check(CountStr("") == 0, "CountSoundTxtRows empty");
        Check(CountStr("Sound\tIndex\r\n") == 0, "CountSoundTxtRows header only");
        Check(CountStr("Sound\rBad\n") == 0, "CountSoundTxtRows bare CR in header");
        Check(CountStr("Sound\r\nRow1\rBad\n") == 0, "CountSoundTxtRows bare CR in body");
        Check(CountStr("Sound\tCol\r\nRow1\t1\r\nExpansion\t\r\nRow2\t2\r\nPartialNoCrlf") == 2,
              "CountSoundTxtRows skips Expansion and partial tail");
        std::string sTooMany = "Sound\r\n";
        sTooMany.reserve(8 + 65537 * 3);
        for (int i = 0; i <= (int)XP_MAX_TABLE_ROWS; i++) sTooMany += "a\r\n";
        Check(CountStr(sTooMany) == 0, "CountSoundTxtRows rejects > 65536 rows");
    }

    RealmLink::SetActive(false);
    xp_close();
}

void TestC_StrictStubAndLifecycle() {
    s_sCase = "c.strict_stub_and_lifecycle";
    const std::string sDir = TempDir("c");

    // 1. All 10 kinds via ClientModeInGame::QServerStartServer -> GAME opens.
    OpenStub(sDir, "strict=1 delay=1");
    FakeTables f = MakeTestTables();
    f.Install();
    StubSignInAndJoin();
    ResetCaptures();
    RealmLink::SetActive(true);
    geGameType = GAMETYPE_BNET;
    Mode::ClientAppModeQueue(APPMODE_ENTERGAME);
    Mode::QServerStartServer();
    Check(s_aCalls.size() == 10, "QServerStartServer sent all 10 kinds");
    Check(ChannelState(XP_CHANNEL_GAME) == XP_STATE_OPEN && Client::IsConnected(), "GAME opens with all 10 kinds");
    Client::ShutdownConnection();

    // 2. Mod change between two games: second game sends the new tables and opens.
    FakeTables f2 = MakeTestTables();
    f2.aSkills.resize(2);
    f2.aSkills[0].anim = 0x33;
    f2.aSkills[1].anim = 0x44;
    f2.nSounds = 1234;
    f2.Install();
    StubSignInAndJoin();
    ResetCaptures();
    geGameType = GAMETYPE_BNET;
    Mode::ClientAppModeQueue(APPMODE_ENTERGAME);
    Mode::QServerStartServer();
    Check(s_aCalls.size() == 10, "second game resends all 10 kinds");
    const CapturedCall* pSkills2 = FindKind(XP_TABLE_SKILLS);
    Check(pSkills2 && pSkills2->nRowCount == 2 && pSkills2->aBytes[0] == 0x33 && pSkills2->aBytes[2] == 0x44,
          "second game sent updated skills table");
    const CapturedCall* pCounts2 = FindKind(XP_TABLE_COUNTS);
    Check(pCounts2 && ReadU32(pCounts2->aBytes.data() + 20) == 1234u, "second game sent updated counts");
    Check(ChannelState(XP_CHANNEL_GAME) == XP_STATE_OPEN && Client::IsConnected(), "second GAME opens");
    Client::ShutdownConnection();
    xp_close();

    // 3. Leaving out any one of the 10 kinds ends GAME with XP_REASON_INTERNAL under strict=1.
    for (uint32_t nDrop = XP_TABLE_STATS; nDrop <= XP_TABLE_COUNTS; nDrop++) {
        OpenStub(sDir, "strict=1 delay=1");
        f.Install();
        StubSignInAndJoin();
        ResetCaptures();
        s_nSkipForwardKind = nDrop;
        geGameType = GAMETYPE_BNET;
        Mode::ClientAppModeQueue(APPMODE_ENTERGAME);
        Mode::QServerStartServer();
        Check(!Client::IsConnected(), "missing one kind does not connect");
        Check(RealmGame::GetEnd().nReason == XP_REASON_INTERNAL, "missing one kind ends with INTERNAL");
        Client::ShutdownConnection();
        xp_close();
    }

    // 4. 257 item types leaves out kind 8 -> GAME ends with INTERNAL under strict=1.
    OpenStub(sDir, "strict=1 delay=1");
    f.Install();
    MonsterTbls::sgtDataTable.nTxtItemTypesSize = 257;
    StubSignInAndJoin();
    ResetCaptures();
    geGameType = GAMETYPE_BNET;
    Mode::ClientAppModeQueue(APPMODE_ENTERGAME);
    Mode::QServerStartServer();
    Check(FindKind(XP_TABLE_ITEMS) == nullptr, "257 item types skips kind 8");
    Check(!Client::IsConnected() && RealmGame::GetEnd().nReason == XP_REASON_INTERNAL,
          "257 item types ends GAME with INTERNAL");
    Client::ShutdownConnection();
    xp_close();

    // 5. A second game of the same client whose table can't be sent doesn't start with the first game's; the next one does.
    OpenStub(sDir, "strict=1 delay=1");
    f.Install();
    for (int nGame = 1; nGame <= 3; nGame++) {
        StubSignInAndJoin();
        ResetCaptures();
        if (nGame == 2) {
            s_nForceErrorKind = XP_TABLE_SKILLS;
            s_nForceErrorCode = XP_E_ARGUMENT;
        }
        geGameType = GAMETYPE_BNET;
        Mode::ClientAppModeQueue(APPMODE_ENTERGAME);
        Mode::QServerStartServer();
        if (nGame == 2) {
            Check(!Client::IsConnected() && RealmGame::GetEnd().nReason == XP_REASON_INTERNAL, "a table that can't be sent ends the second game");
        } else {
            Check(Client::IsConnected() && ChannelState(XP_CHANNEL_GAME) == XP_STATE_OPEN, "the games before and after it open");
        }
        Client::ShutdownConnection();
    }
    xp_close();

    // 6. Flag off: Send itself does nothing. The call sites aren't run: a TCP/IP start would connect to a real port.
    OpenStub(sDir, "strict=1 delay=1");
    f.Install();
    ResetCaptures();
    RealmLink::SetActive(false);
    Check(!RealmTables::Send(), "flag off Send returns false");
    Check(s_aCalls.empty(), "flag off sends nothing");
    xp_close();
}

void Check0x5DSound(const char* szTag, int16_t nSound, bool bExpectAccept) {
    const uint16_t u = (uint16_t)nSound;
    const uint8_t aPacket[6] = {0x5d, 0x21, 0x10, 0x00, (uint8_t)(u & 0xffu), (uint8_t)(u >> 8)};
    HostMessages::Reset();
    const bool bAccepted = HostMessages::Accepts(aPacket);
    Check(bAccepted == bExpectAccept, szTag);
    if (!bExpectAccept) {
        const char* szBy = HostMessages::StoppedBy();
        Check(szBy != nullptr && strcmp(szBy, "scmd.sound") == 0, szTag);
    }
}

void TestF_HostMessagesSound() {
    s_sCase = "f.host_messages_0x5d_sound";
    FakeTables f = MakeTestTables();
    f.nSounds = 100;
    f.Install();
    RealmLink::SetActive(true);
    s_nFakeSoundHdrCount = 0;

    // Engine count > 0: last valid (99) passes, next (100) refused.
    Check0x5DSound("0x5D engine count last valid passes", 99, true);
    Check0x5DSound("0x5D engine count next refused", 100, false);

    // Engine count == 0, SoundHdr count == 250: uses SoundCount() -> 249 passes, 250 refused.
    MonsterTbls::sgtDataTable.nTxtSoundsSize = 0;
    s_nFakeSoundHdrCount = 250;
    Check0x5DSound("0x5D SoundHdr fallback last valid passes", 249, true);
    Check0x5DSound("0x5D SoundHdr fallback next refused", 250, false);

    // SoundCount() == 0 (no engine count, no SoundHdr, no MPQs): refuses nothing by count.
    s_nFakeSoundHdrCount = 0;
    Check0x5DSound("0x5D SoundCount 0 allows valid sound", 1, true);
    Check0x5DSound("0x5D SoundCount 0 refuses nothing by count", 5000, true);

    // Flag off: offline/singleplayer unaffected.
    RealmLink::SetActive(false);
    Check0x5DSound("0x5D flag off unaffected", 5000, true);
}

bool LoadMedianMapCounts(std::map<std::string, uint32_t>& mClassic) {
    const char* szMap = getenv("XPLAY_MEDIAN_MAP");
#ifdef XPLAY_MEDIAN_MAP_PATH
    if (!szMap || !*szMap) szMap = XPLAY_MEDIAN_MAP_PATH;
#endif
    if (!szMap || !*szMap) return false;
    std::ifstream tFile(szMap);
    if (!tFile) return false;
    bool bSchema = false;
    std::string sLine;
    while (std::getline(tFile, sLine)) {
        if (sLine == "schema 1") {
            bSchema = true;
        } else if (sLine.rfind("table ", 0) == 0) {
            std::istringstream tIn(sLine.substr(6));
            std::string sName;
            uint32_t nNative = 0, nClassic = 0;
            if (tIn >> sName >> nNative >> nClassic) {
                mClassic[sName] = nClassic;
            }
        }
    }
    return bSchema && !mClassic.empty();
}

// bMedian: the files are the mod's, so the counts must also be those of median.map; any other game files have their own.
void TestDE_RealTables(const char* szMpqDir, bool bMedian) {
    s_sCase = "d_e.real_tables";
    if (!szMpqDir || !*szMpqDir || !std::filesystem::exists(std::filesystem::path(szMpqDir) / "d2data.mpq")) {
        printf("SKIP: real MPQ directory not available\n");
        return;
    }

    std::map<std::string, uint32_t> mMap;
    Check(LoadMedianMapCounts(mMap), "load median.map counts");
    if (mMap.empty()) return;

    setenv("D2_MPQ_DIR", szMpqDir, 1);
    D2Win::Src::D2WinArchive::MPQ_d2data = D2Hell::ArchiveLoadMPQ((char*)"d2data.mpq", 0, nullptr, 1000);
    D2Win::Src::D2WinArchive::MPQ_d2exp = D2Hell::ArchiveLoadMPQ((char*)"d2exp.mpq", 0, nullptr, 3000);
    D2Win::Src::D2WinArchive::MPQ_patch_d2 = D2Hell::ArchiveLoadMPQ((char*)"patch_d2.mpq", 0, nullptr, 5000);
    Check(D2Win::Src::D2WinArchive::MPQ_d2data != nullptr, "open d2data.mpq");
    Check(D2Win::Src::D2WinArchive::MPQ_d2exp != nullptr, "open d2exp.mpq");
    Check(D2Win::Src::D2WinArchive::MPQ_patch_d2 != nullptr, "open patch_d2.mpq");
    if (!D2Win::Src::D2WinArchive::MPQ_d2data || !D2Win::Src::D2WinArchive::MPQ_d2exp || !D2Win::Src::D2WinArchive::MPQ_patch_d2) {
        return;
    }

    Fog::Memory::InitMemoryManagers(nullptr);
    Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);
    DataTbls::SgtDataTableSetupIfUseTxt(1);
    Check(D2Lang::StrTable::strtable::TablesLoadStrings(nullptr, nullptr, Fog::D2CheckExpansionGame()) != 0, "TablesLoadStrings");
    DataTbls::InitTxtFiles(nullptr, 0, 1);

    const std::string sDir = TempDir("real");
    OpenStub(sDir, "strict=1 delay=1");
    StubSignInAndJoin();
    ResetCaptures();
    s_nSoundTxtOpens = 0;
    RealmLink::SetActive(true);
    geGameType = GAMETYPE_BNET;
    Mode::ClientAppModeQueue(APPMODE_ENTERGAME);
    Mode::QServerStartServer();
    Check(s_aCalls.size() == 10, "QServerStartServer sent all 10 kinds from real tables");
    Check(Client::IsConnected() && ChannelState(XP_CHANNEL_GAME) == XP_STATE_OPEN, "GAME opens with real tables");
    Check(s_nSoundTxtOpens == 1, "sounds.txt counted once for mod folder");
    Client::ShutdownConnection();

    // Second send in the same mod folder must reuse the cached sound count.
    Check(RealmTables::Send(), "second RealmTables::Send on real tables");
    Check(s_nSoundTxtOpens == 1, "sounds.txt not re-opened on second game in same mod");

    const D2DataTableTxtStrc* pData = Items::sgptDataTable;
    const D2BooksTableStrc* pBooks = ItemTbls::BooksGetTableInfo();
    const D2ItemsTableStrc* pItemsTbl = ItemTbls::ItemsGetSize();
    const D2RunesTxtTableStrc* pRunesTbl = ItemTbls::GetRuneTableSize();
    const int nSoundsCount = RealmTables::SoundCount();
    struct RawCount {
        const char* szName;
        int nEngine;
        bool bInMap;
    };
    const RawCount aRaw[] = {
        {"itemstatcost", pData->nTxtItemStatCostSize, true},
        {"skills", pData->nTxtSkillsCount, true},
        {"monstats", pData->nTxtMonStatsSize, true},
        {"monstats2", pData->nTxtMonStatsExSize, true},
        {"objects", ObjectTbls::nTxtObjectsSize, true},
        {"states", pData->nTxtStatesSize, true},
        {"charstats", pData->nTxtCharStatsSize, true},
        {"missiles", pData->nTxtMissilesSize, true},
        {"overlay", pData->nTxtOverlaySize, true},
        {"sounds", nSoundsCount, true},
        {"superuniques", pData->nTxtSuperUniquesSize, true},
        {"pettype", pData->nTxtPetTypeSize, true},
        {"itemtypes", pData->nTxtItemTypesSize, true},
        {"items", pItemsTbl ? pItemsTbl->nSize : -1, false},
        {"runes", pRunesTbl ? pRunesTbl->nSize : -1, false},
        {"setitems", pData->nTxtSetItemsSize, false},
        {"uniqueitems", pData->nTxtUniqueItemsSize, false},
        {"books", pBooks ? pBooks->nSize : -1, false},
    };
    for (const auto& t : aRaw) {
        if (t.bInMap) {
            const auto it = mMap.find(t.szName);
            const uint32_t nMap = it != mMap.end() ? it->second : 0;
            const bool bEq = it != mMap.end() && t.nEngine >= 0 && (uint32_t)t.nEngine == nMap;
            printf("count %-14s engine=%d map=%u %s\n", t.szName, t.nEngine, nMap, bEq ? "OK" : bMedian ? "DIFF" : "other files");
            Check(bMedian ? bEq : t.nEngine > 0, t.szName);
        } else {
            printf("count %-14s engine=%d (>0)\n", t.szName, t.nEngine);
            Check(t.nEngine > 0, t.szName);
        }
    }

    const CapturedCall* pCounts = FindKind(XP_TABLE_COUNTS);
    Check(pCounts != nullptr && pCounts->aBytes.size() == XP_ROW_COUNTS, "counts row present");
    if (pCounts && pCounts->aBytes.size() == XP_ROW_COUNTS) {
        const auto RowsOf = [](uint32_t nKind) -> uint32_t {
            const CapturedCall* p = FindKind(nKind);
            return p ? p->nRowCount : 0;
        };
        Check(RowsOf(XP_TABLE_STATS) == (uint32_t)pData->nTxtItemStatCostSize, "sent stats count");
        Check(RowsOf(XP_TABLE_SKILLS) == (uint32_t)pData->nTxtSkillsCount, "sent skills count");
        Check(RowsOf(XP_TABLE_MONSTERS) == (uint32_t)pData->nTxtMonStatsSize, "sent monstats count");
        Check(RowsOf(XP_TABLE_LOOKS) == (uint32_t)pData->nTxtMonStatsExSize, "sent monstats2 count");
        Check(RowsOf(XP_TABLE_OBJECTS) == (uint32_t)ObjectTbls::nTxtObjectsSize, "sent objects count");
        Check(RowsOf(XP_TABLE_STATES) == (uint32_t)pData->nTxtStatesSize, "sent states count");
        Check(RowsOf(XP_TABLE_CLASSES) == (uint32_t)pData->nTxtCharStatsSize, "sent charstats count");
        Check(ReadU32(pCounts->aBytes.data() + 0) == (uint32_t)pData->nTxtSetItemsSize, "sent setitems count");
        Check(ReadU32(pCounts->aBytes.data() + 4) == (uint32_t)pData->nTxtUniqueItemsSize, "sent uniqueitems count");
        Check(ReadU32(pCounts->aBytes.data() + 8) == (uint32_t)pBooks->nSize, "sent books count");
        Check(ReadU32(pCounts->aBytes.data() + 12) == (uint32_t)pData->nTxtMissilesSize, "sent missiles count");
        Check(ReadU32(pCounts->aBytes.data() + 16) == (uint32_t)pData->nTxtOverlaySize, "sent overlay count");
        Check(ReadU32(pCounts->aBytes.data() + 20) == (uint32_t)nSoundsCount, "sent sounds count");
        Check(ReadU32(pCounts->aBytes.data() + 24) == (uint32_t)pData->nTxtSuperUniquesSize, "sent superuniques count");
        Check(ReadU32(pCounts->aBytes.data() + 28) == (uint32_t)pData->nTxtPetTypeSize, "sent pettype count");
        Check(ReadU32(pCounts->aBytes.data() + 32) == (uint32_t)pData->nTxtItemTypesSize, "sent itemtypes count");
    }

    // Test (e): ITEMSIsA of a real unit of each item class vs kind 8 types bitset and type flags.
    s_sCase = "e.items_is_a";
    const CapturedCall* pItems = FindKind(XP_TABLE_ITEMS);
    const int nTypes = Items::sgptDataTable->nTxtItemTypesSize;
    Check(pItems != nullptr && pItems->nRowCount == (uint32_t)ItemTbls::ItemsGetSize()->nSize, "items row count");
    if (pItems && nTypes > 0 && nTypes <= 256) {
        int nTypeMismatches = 0;
        int nFlagMismatches = 0;
        for (uint32_t nClass = 0; nClass < pItems->nRowCount; nClass++) {
            D2UnitStrc tUnit = {};
            tUnit.eUnitType = UNIT_ITEM;
            tUnit.nClassId = (int32_t)nClass;
            const uint8_t* pRow = pItems->aBytes.data() + (size_t)nClass * XP_ROW_ITEMS;
            const uint16_t nFlags = (uint16_t)(pRow[4] | ((uint16_t)pRow[5] << 8));
            const uint8_t* pTypes = pRow + 8;
            for (int t = 0; t < nTypes; t++) {
                const bool bEngine = Items::ITEMSIsA(&tUnit, (eD2ItemTypes)t) != 0;
                const bool bBit = ((pTypes[t / 8] >> (t % 8)) & 1u) != 0;
                if (bEngine != bBit) {
                    nTypeMismatches++;
                }
            }
            const struct {
                int nType;
                uint16_t nBit;
            } aFlagTypes[] = {
                {50, 1u << 0}, {45, 1u << 1}, {4, 1u << 2},  {40, 1u << 6},
                {7, 1u << 7},  {22, 1u << 8}, {18, 1u << 9}, {13, 1u << 10},
            };
            for (const auto& ft : aFlagTypes) {
                const bool bEngine = Items::ITEMSIsA(&tUnit, (eD2ItemTypes)ft.nType) != 0;
                const bool bFlag = (nFlags & ft.nBit) != 0;
                if (bEngine != bFlag) {
                    nFlagMismatches++;
                }
            }
        }
        printf("items_is_a classes=%u types=%d type_mismatches=%d flag_mismatches=%d\n",
               pItems->nRowCount, nTypes, nTypeMismatches, nFlagMismatches);
        Check(nTypeMismatches == 0, "ITEMSIsA matches types bitset for every class and type");
        Check(nFlagMismatches == 0, "ITEMSIsA matches type flags for every class");
    }

    s_sCase = "f.real_host_messages_0x5d_sound";
    Check0x5DSound("real mod 0x5D last valid passes", (int16_t)(nSoundsCount - 1), true);
    Check0x5DSound("real mod 0x5D next refused", (int16_t)nSoundsCount, false);

    RealmLink::SetActive(false);
    xp_close();
    DataTbls::FreeTables();
    D2Lang::StrTable::strtable::StringTableFreeStringTables();

    // Mod change: switch to original 1.14d MPQ folder if provided and verify tables + sounds reload.
    const char* szOrigDir = getenv("D2_ORIG_MPQ_DIR");
    if (szOrigDir && *szOrigDir && std::filesystem::exists(std::filesystem::path(szOrigDir) / "Patch_D2.mpq")) {
        s_sCase = "d.mod_change_original";
        D2Hell::ArchiveFreeMpqFile(D2Win::Src::D2WinArchive::MPQ_patch_d2);
        D2Hell::ArchiveFreeMpqFile(D2Win::Src::D2WinArchive::MPQ_d2exp);
        D2Hell::ArchiveFreeMpqFile(D2Win::Src::D2WinArchive::MPQ_d2data);
        D2Win::Src::D2WinArchive::MPQ_patch_d2 = nullptr;
        D2Win::Src::D2WinArchive::MPQ_d2exp = nullptr;
        D2Win::Src::D2WinArchive::MPQ_d2data = nullptr;

        setenv("D2_MPQ_DIR", szOrigDir, 1);
        Win32Posix::MpqDir_Store(szOrigDir);
        Win32Posix::ModDir_Store("");
        D2Win::Src::D2WinArchive::MPQ_d2data = D2Hell::ArchiveLoadMPQ((char*)"d2data.mpq", 0, nullptr, 1000);
        D2Win::Src::D2WinArchive::MPQ_d2exp = D2Hell::ArchiveLoadMPQ((char*)"d2exp.mpq", 0, nullptr, 3000);
        D2Win::Src::D2WinArchive::MPQ_patch_d2 = D2Hell::ArchiveLoadMPQ((char*)"patch_d2.mpq", 0, nullptr, 5000);
        Check(D2Win::Src::D2WinArchive::MPQ_d2data && D2Win::Src::D2WinArchive::MPQ_d2exp && D2Win::Src::D2WinArchive::MPQ_patch_d2,
              "open original MPQs");
        DataTbls::SgtDataTableSetupIfUseTxt(1);
        Check(D2Lang::StrTable::strtable::TablesLoadStrings(nullptr, nullptr, Fog::D2CheckExpansionGame()) != 0, "original strings");
        DataTbls::InitTxtFiles(nullptr, 0, 1);

        OpenStub(sDir, "strict=1 delay=1");
        StubSignInAndJoin();
        ResetCaptures();
        const int nOpensBefore = s_nSoundTxtOpens;
        RealmLink::SetActive(true);
        geGameType = GAMETYPE_BNET;
        Mode::ClientAppModeQueue(APPMODE_ENTERGAME);
        Mode::QServerStartServer();
        const int nOrigSounds = RealmTables::SoundCount();
        printf("mod_change original sounds=%d skills=%d items=%d\n", nOrigSounds, Items::sgptDataTable->nTxtSkillsCount,
               ItemTbls::ItemsGetSize()->nSize);
        Check(s_aCalls.size() == 10, "original mod sends all 10 kinds");
        Check(s_nSoundTxtOpens == nOpensBefore + 1, "mod change re-counted sounds.txt once");
        Check(nOrigSounds > 0 && nOrigSounds != nSoundsCount, "original sound count differs from mod");
        Check(Client::IsConnected() && ChannelState(XP_CHANNEL_GAME) == XP_STATE_OPEN, "GAME opens after mod change");
        Check0x5DSound("real original 0x5D last valid passes", (int16_t)(nOrigSounds - 1), true);
        Check0x5DSound("real original 0x5D next refused", (int16_t)nOrigSounds, false);
        Client::ShutdownConnection();
        RealmLink::SetActive(false);
        xp_close();
        DataTbls::FreeTables();
        D2Lang::StrTable::strtable::StringTableFreeStringTables();
    }
}

}  // namespace

extern "C" {

// The engine keeps the locks of its memory pools until the program ends; any other leak fails the test.
const char* __lsan_default_suppressions() { return "leak:Fog::Memory::InitPoolSystem\n"; }

void __wrap_D2CRASH_ReportHalt(int nLine, void*) {
    fprintf(stderr, "FAIL: %s: halt at line %d\n", s_sCase.c_str(), nLine);
    _exit(2);
}

int32_t __real_xp_set_tables(uint32_t kind, uint32_t row_size, uint32_t row_count, const void* rows);
int32_t __wrap_xp_set_tables(uint32_t kind, uint32_t row_size, uint32_t row_count, const void* rows) {
    CapturedCall t;
    t.nKind = kind;
    t.nRowSize = row_size;
    t.nRowCount = row_count;
    if (rows && row_size > 0 && row_count > 0 && row_count <= XP_MAX_TABLE_ROWS) {
        const auto* p = static_cast<const uint8_t*>(rows);
        t.aBytes.assign(p, p + (size_t)row_size * row_count);
    }
    s_aCalls.push_back(std::move(t));
    if (s_nForceErrorKind == kind) {
        return s_nForceErrorCode;
    }
    if (s_nSkipForwardKind == kind || !s_bForwardToReal) {
        return XP_OK;
    }
    return __real_xp_set_tables(kind, row_size, row_count, rows);
}

void __wrap__ZN8D2Client8_Message15MessageGameLoopEPFjjE(uint32_t (*pfn)(uint32_t)) {
    for (const double fEnd = Now() + 5.0; !pfn(0);) {
        if (Now() > fEnd) {
            fprintf(stderr, "FAIL: %s: MessageGameLoop timeout\n", s_sCase.c_str());
            _exit(3);
        }
        std::this_thread::sleep_for(1ms);
    }
}

int32_t __real__ZN3Fog6Source5SFile18SFileOpenFileThunkEPcPP13D2MPQFileStrc(char* szFilename, D2MPQFileStrc** ppFile);
int32_t __wrap__ZN3Fog6Source5SFile18SFileOpenFileThunkEPcPP13D2MPQFileStrc(char* szFilename, D2MPQFileStrc** ppFile) {
    if (szFilename && strstr(szFilename, "sounds.txt")) {
        s_nSoundTxtOpens++;
    }
    return __real__ZN3Fog6Source5SFile18SFileOpenFileThunkEPcPP13D2MPQFileStrc(szFilename, ppFile);
}

int __real__ZN8D2Client5Sound8SoundHdr16GetTxtSoundsSizeEv();
int __wrap__ZN8D2Client5Sound8SoundHdr16GetTxtSoundsSizeEv() {
    if (s_nFakeSoundHdrCount > 0) {
        return s_nFakeSoundHdrCount;
    }
    return __real__ZN8D2Client5Sound8SoundHdr16GetTxtSoundsSizeEv();
}

}  // extern "C"

int main(int argc, char** argv) {
    const std::string sMode = argc >= 2 ? argv[1] : "unit";
    if (sMode == "unit") {
        TestA_HandWorkedBytes();
        TestA_EachItemFlagAlone();
        TestB_LimitsAndMissing();
        TestC_StrictStubAndLifecycle();
        TestF_HostMessagesSound();
    } else if (sMode == "real" || sMode == "median") {
        const bool bMedian = sMode == "median";
        TestDE_RealTables(argc >= 3 ? argv[2] : getenv(bMedian ? "XPLAY_MEDIAN_MPQ_DIR" : "RD_TEST_DATA_DIR"), bMedian);
    } else {
        fprintf(stderr, "usage: %s [unit | real [mpq_dir] | median [mpq_dir]]\n", argv[0]);
        return 2;
    }
    if (s_nFailures) {
        fprintf(stderr, "FAILED: %d of %d checks\n", s_nFailures, s_nChecks);
        return 1;
    }
    printf("PASS: %d checks (%s)\n", s_nChecks, sMode.c_str());
    return 0;
}
