// What a realm's server can send: the checks of Wi-Fi play hold there too, page 6 is the realm's alone, and 0xEC is a message of its mods.
// SPDX-License-Identifier: AGPL-3.0-or-later
#define main ServerMessagesMain
#include "Source/StormMac/Win32Posix/Tests/ServerMessagesTest.cpp"
#undef main

#include "Source/D2Client/Engine/Cursor.data.h"
#include "Source/D2Client/Game/ModChannels.h"
#include "Source/D2Client/Game/RosterPets.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "xplay/include/d2_xplay_client.h"

#if D2_REALM_TEST_NO_WIFI
namespace Win32Posix::Wifi {
Role Now() { return Role::None; }
void ClientFault(const char*) {}
}  // namespace Win32Posix::Wifi
constexpr bool kHasWifi = false;
#else
constexpr bool kHasWifi = true;
#endif

namespace {
std::vector<std::vector<uint8_t>> g_aModMessages;
bool g_bModHalts;
std::vector<std::pair<uint16_t, std::vector<uint8_t>>> g_aOptional;
std::vector<std::vector<uint8_t>> g_aSent;
int g_nModResets;
int g_anHasMod[3];
}  // namespace

extern "C" {
void __wrap__ZN8D2Client4GAME11ModChannels8DispatchEtPKhi(uint16_t nChannel, const uint8_t* pPayload, int nPayload) {
    g_aOptional.emplace_back(nChannel, std::vector<uint8_t>(pPayload, pPayload + nPayload));
    if (g_bModHalts) {
        HaltHere(nullptr, nullptr);
    }
}
void __real__ZN8D2Client4GAME11ModChannels5ResetEv();
void __wrap__ZN8D2Client4GAME11ModChannels5ResetEv() {
    g_nModResets++;
    __real__ZN8D2Client4GAME11ModChannels5ResetEv();
}
int32_t XP_CALL __wrap_xp_has_dev_menu() { return g_anHasMod[0]; }
int32_t XP_CALL __wrap_xp_has_vendor_refresh() { return g_anHasMod[1]; }
int32_t XP_CALL __wrap_xp_has_belt_refill() { return g_anHasMod[2]; }
void __stdcall __wrap__ZN8D2Client4GAME3Msg27NET_D2GS_CLIENT_Send_ExternEPhi(uint8_t* pBytes, int32_t nSize) { g_aSent.emplace_back(pBytes, pBytes + nSize); }
}

extern "C" void __wrap__ZN8D2Client2UI10ExtraPages13HandleMessageEPKhi(const uint8_t* pBytes, int nBytes) {
    g_aModMessages.emplace_back(pBytes, pBytes + nBytes);
    if (g_bModHalts) {
        HaltHere(nullptr, nullptr);
    }
}

namespace {

enum Where { kOffline, kWifi, kRealm };

void In(Where eWhere, const char* szName, const std::function<void()>& fn) {
    if (eWhere == kWifi && !kHasWifi) {
        return;
    }
    Case(szName, eWhere == kWifi ? Role::Guest : Role::None, [&] {
        D2Net::SRC::RealmLink::SetActive(eWhere == kRealm);
        fn();
    });
}

void Give(std::vector<uint8_t> a) { SCmd::D2GSPacketHandleTo0xAF((char*)a.data(), (uint32_t)a.size()); }

std::vector<uint8_t> Mod(size_t nPayload, int nSays = -1, uint16_t nId = 101, uint16_t nChannel = 6) {
    const int n = nSays < 0 ? (int)nPayload : nSays;
    std::vector<uint8_t> a = {0xec, (uint8_t)nChannel, (uint8_t)(nChannel >> 8), (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)nId, (uint8_t)(nId >> 8)};
    a.resize(5 + nPayload, 0x55);
    return a;
}

void Ends(const char* szRule) {
    const char* sz = HostMessages::StoppedBy();
    Check(std::string(sz ? sz : "") == szRule, std::string("expected the fault '") + szRule + "', got '" + (sz ? sz : "") + "'");
}

// Whether fn ends the process as a halt does here.
bool Halts(const std::function<void()>& fn) {
    fflush(nullptr);
    const pid_t nPid = fork();
    if (nPid == 0) {
        fn();
        _exit(0);
    }
    int nStatus = 0;
    waitpid(nPid, &nStatus, 0);
    return WIFEXITED(nStatus) && WEXITSTATUS(nStatus) == 3;
}

const char* PageRule(int nPage) {
    uint32_t nCode;
    memcpy(&nCode, "cha ", 4);
    Bits t({});
    t.Put(ITEMFLAG_IDENTIFIED | ITEMFLAG_COMPACT, 32).Put(100, 10).Put(0, 3).Put(0, 4).Put(15, 4).Put(15, 4).Put((uint32_t)nPage + 1, 3).Put(nCode, 32);
    const std::vector<uint8_t> a = t.Bytes();
    HostMessages::HostItem tItem = {};
    const char* szRule = HostMessages::WrongItem(a.data(), (int)a.size(), &tItem);
    if (!szRule) {
        Check(tItem.nPage == nPage && tItem.nX == 15 && tItem.nY == 15, "another place");
    }
    return szRule ? szRule : "";
}

int RealmCases() {
    // One of the rules, and the halt nobody foresaw.
    const std::vector<uint8_t> aNoType = {0x0a, 6, kGuid, 0, 0, 0};
    In(kRealm, "realm: a unit of no type ends the connection", [&] {
        Give(aNoType);
        Ends("scmd.unit_type");
        Check(g_sFault.empty(), "Wi-Fi play heard of it");
        Give(Mod(4));
        Check(g_aModMessages.empty(), "a message is taken after a fault");
        HostMessages::Reset();
        Give(Mod(4));
        Check(g_aModMessages.size() == 1, "a new connection takes nothing");
    });
    In(kWifi, "wi-fi: the same goes to Wi-Fi play", [&] {
        Give(aNoType);
        Ends("scmd.unit_type");
        Check(g_sFault == "scmd.unit_type", "it heard '" + g_sFault + "'");
    });
    In(kOffline, "offline: the checks are off", [&] {
        Check(HostMessages::Accepts(aNoType.data()) && !HostMessages::Fault("test") && !HostMessages::Stopped(), "a message is refused");
        Check(Halts([] { HostMessages::Handle(HaltHere, nullptr, nullptr); }), "a halt is caught");
    });
    In(kRealm, "realm: a halt ends the connection, not the app", [] {
        HostMessages::Handle(HaltHere, nullptr, nullptr);
        Ends("scmd.halt");
        HostMessages::Reset();
        CUnit::pPlayerUnit = MakeMonster(77);
        HostMessages::StepWorld([] { HostMessages::Handle(HaltHere, nullptr, nullptr); });
        Ends("scmd.halt");
    });

    // A whole 0x9C of an item with a code no table has.
    In(kRealm, "realm: a bad item ends the connection, not the app", [] {
        D2UnitStrc* pPlayer = MakeMonster(77);
        pPlayer->eUnitType = UNIT_PLAYER;
        pPlayer->pInventory = D2Common::INVENTORY::Inventory::CreatePlayerInventory(nullptr, pPlayer);
        CUnit::pPlayerUnit = pPlayer;
        Bits t({0x9c, 4, 0, 0, 100, 0, 0, 0});
        t.Put(ITEMFLAG_IDENTIFIED | ITEMFLAG_COMPACT, 32).Put(100, 10).Put(0, 3).Put(0, 4).Put(0, 8).Put(1, 3).Put(0x20787878, 32);
        Give(t.Done(2));
        Ends("item.code");
    });

    for (int nPage = 0; nPage <= 4; nPage++) {
        for (Where e : {kWifi, kRealm}) {
            In(e, e == kWifi ? "wi-fi: a page of the game's own" : "realm: a page of the game's own", [&] { Check(!*PageRule(nPage), PageRule(nPage)); });
        }
    }
    In(kWifi, "wi-fi: the shared stash, and no page 6", [] { Check(!*PageRule(5) && std::string(PageRule(6)) == "item.place", "wrong pages"); });
    In(kRealm, "realm: page 6, and no shared stash", [] { Check(!*PageRule(6) && std::string(PageRule(5)) == "item.place", "wrong pages"); });

    In(kRealm, "realm: 0xEC reaches its mod whole, in its place among the others", [] {
        std::vector<uint8_t> a = Mod(2), aLong = Mod(224, -1, 103), aStat = {0x00};
        a.insert(a.end(), aStat.begin(), aStat.end());
        a.insert(a.end(), aLong.begin(), aLong.end());
        a.insert(a.end(), aStat.begin(), aStat.end());
        Give(a);
        Ends("");
        Check(g_aModMessages.size() == 2 && g_aModMessages[0] == Mod(2) && g_aModMessages[1] == aLong, "other messages");
    });
    const auto Wrong = [](const char* szName, const std::vector<uint8_t>& a, const char* szRule = "scmd.mod_size") {
        In(kRealm, szName, [&] {
            Give(a);
            Ends(szRule);
            Check(g_aModMessages.empty(), "it is handed on");
        });
    };
    for (size_t n = 1; n < 5; n++) {
        std::vector<uint8_t> a = Mod(8);
        a.resize(n);
        Wrong("realm: 0xEC cut in its head", a);
    }
    Wrong("realm: 0xEC without its last byte", Mod(7, 8));
    Wrong("realm: 0xEC of 225 bytes", Mod(225));
    Wrong("realm: 0xEC that says 65535", Mod(300, 0xffff));
    Wrong("realm: 0xEC with nothing in it", Mod(0));
    Wrong("realm: 0xEC with half an id", Mod(1));
    for (int nChannel : {0, 5, 7, 0x106, 65535}) {
        Wrong("realm: 0xEC of another channel", Mod(14, -1, 102, (uint16_t)nChannel), "scmd.mod");
    }
    for (int nId : {0, 1, 2, 100, 104, 0x166, 0xffff}) {
        Wrong("realm: 0xEC with an id that isn't the server's", Mod(14, -1, (uint16_t)nId), "scmd.mod");
    }
    In(kRealm, "realm: the optional mods' messages go to their channels, from one byte on", [] {
        g_aOptional.clear();
        std::vector<uint8_t> a = Mod(1, -1, 0x55, 8);
        a.resize(6);
        for (uint16_t nChannel : {9, 10, 11}) {
            const std::vector<uint8_t> aMore = Mod(nChannel == 9 ? 224 : 4, -1, 101, nChannel);
            a.insert(a.end(), aMore.begin(), aMore.end());
        }
        Give(a);
        Ends("");
        Check(g_aModMessages.empty() && g_aOptional.size() == 4, "other messages");
        Check(g_aOptional.size() == 4 && g_aOptional[0].first == 8 && g_aOptional[0].second.size() == 1 && g_aOptional[1].first == 9 &&
                  g_aOptional[1].second.size() == 224 && g_aOptional[2].first == 10 && g_aOptional[2].second.size() == 4 &&
                  g_aOptional[3].first == 11 && g_aOptional[3].second.size() == 4,
              "other channels or sizes");
    });
    for (uint16_t nChannel : {8, 9, 10, 11}) {
        Wrong("realm: an optional mod's message with nothing in it", Mod(0, -1, 101, nChannel));
        Wrong("realm: an optional mod's message of 225 bytes", Mod(225, -1, 101, nChannel));
    }
    In(kRealm, "realm: a halt in an optional mod", [] {
        g_aOptional.clear();
        g_bModHalts = true;
        std::vector<uint8_t> a = Mod(4, -1, 101, 8), aTwo = Mod(5, -1, 101, 8);
        a.insert(a.end(), aTwo.begin(), aTwo.end());
        Give(a);
        Ends("scmd.halt");
        Check(g_aOptional.size() == 1, "the next message is taken");
        g_bModHalts = false;
    });
    In(kRealm, "realm: a request goes out only when the game has the mod", [] {
        namespace Mods = D2Client::GAME::ModChannels;
        const uint8_t aPayload[3] = {1, 2, 3};
        g_aSent.clear();
        g_anHasMod[0] = 1, g_anHasMod[1] = 0, g_anHasMod[2] = 1;
        Check(Mods::Has(8) && !Mods::Has(9) && Mods::Has(10) && !Mods::Has(6) && !Mods::Has(7), "what the game has");
        Check(!Mods::Send(9, aPayload, 3) && !Mods::Send(6, aPayload, 3) && !Mods::Send(8, aPayload, 0) && !Mods::Send(8, aPayload, 225),
              "it is sent");
        Check(Mods::Send(10, aPayload, 3), "it is not sent");
        Check(g_aSent == std::vector<std::vector<uint8_t>>{{0xec, 10, 0, 3, 0, 1, 2, 3}}, "another frame");
        g_anHasMod[0] = g_anHasMod[2] = 0;
    });
    In(kOffline, "offline: no optional mod", [] {
        g_anHasMod[0] = 1;
        Check(!D2Client::GAME::ModChannels::Has(8), "a mod without a realm");
        g_anHasMod[0] = 0;
    });
    In(kRealm, "realm: a new connection resets the mods", [] {
        const int nBefore = g_nModResets;
        HostMessages::Reset();
        Check(g_nModResets == nBefore + 1, "no reset");
    });
    In(kRealm, "realm: the three the server has", [] {
        for (int nId : {101, 102, 103}) {
            Give(Mod(14, -1, (uint16_t)nId));
        }
        Ends("");
        Check(g_aModMessages.size() == 3, "one is left out");
    });
    In(kRealm, "realm: a halt in the mod", [] {
        g_bModHalts = true;
        std::vector<uint8_t> a = Mod(4), aTwo = Mod(5);
        a.insert(a.end(), aTwo.begin(), aTwo.end());
        Give(a);
        Ends("scmd.halt");
        Check(g_aModMessages.size() == 1, "the next message is taken");
    });
    for (Where e : {kOffline, kWifi}) {
        In(e, e == kOffline ? "offline: no 0xEC, and 0xB0 still halts" : "wi-fi: no 0xEC, and 0xB0 still halts", [] {
            Give(Mod(4));
            Check(g_aModMessages.empty() && !HostMessages::Stopped(), "0xEC is taken");
            Check(Halts([] { Give({0xb0}); }), "0xB0 is taken");
        });
    }
    return g_nFailures;
}

// What the rules say of one message, in a connection of its own.
std::string RuleFor(const std::vector<uint8_t>& a) {
    std::vector<uint8_t> aWhole = a;
    aWhole.resize(600);
    HostMessages::Reset();
    const bool bGood = HostMessages::Accepts(aWhole.data());
    const char* sz = HostMessages::StoppedBy();
    Check(bGood == !sz, "the answer and the fault differ");
    HostMessages::Reset();
    return sz ? sz : "";
}

void Rules(const char* szWhat, const std::vector<uint8_t>& a, const char* szRule) {
    const std::string s = RuleFor(a);
    Check(s == szRule, std::string(szWhat) + ": expected '" + szRule + "', got '" + s + "'");
}

std::vector<uint8_t> Head(uint8_t nMessage, size_t nSize, std::initializer_list<std::pair<size_t, uint8_t>> aSet) {
    std::vector<uint8_t> a(nSize);
    a[0] = nMessage;
    for (const auto& [nAt, n] : aSet) {
        a[nAt] = n;
    }
    return a;
}

std::vector<uint8_t> Joined(const std::string& sName, const std::string& sTexts) {
    std::vector<uint8_t> a = Head(0x5b, 0x22, {{3, 5}});
    memcpy(&a[8], sName.data(), sName.size());
    a.insert(a.end(), sTexts.begin(), sTexts.end());
    a[1] = (uint8_t)a.size();
    return a;
}

std::vector<uint8_t> RuneRecord(uint8_t nAction, size_t nSize, uint16_t nRecord) {
    return Head(0xa6, nSize, {{1, nAction}, {2, (uint8_t)nSize}, {3, (uint8_t)(nSize >> 8)}, {4, (uint8_t)nRecord}, {5, (uint8_t)(nRecord >> 8)}});
}

// Bytes a message says it has, against what is read of it.
void SizeCases(Where eWhere) {
    const auto Named = [eWhere](const char* sz) {
        static std::string s;
        s = std::string(eWhere == kWifi ? "wi-fi: " : "realm: ") + sz;
        return s.c_str();
    };
    In(eWhere, Named("0x16 with more units than bytes"), [] {
        Rules("two", Head(0x16, 22, {{1, 22}, {3, 2}}), "");
        Rules("what our host states", Head(0x16, 31, {{1, 31}, {3, 2}}), "");
        Rules("one byte less", Head(0x16, 21, {{1, 21}, {3, 2}}), "scmd.size");
        Rules("255 in 13", Head(0x16, 13, {{1, 13}, {3, 255}}), "scmd.size");
    });
    In(eWhere, Named("0x3E shorter than its numbers"), [] {
        Rules("the shortest", Head(0x3e, 7, {{1, 7}}), "");
        for (uint8_t n : {0, 1, 2, 6}) {
            Rules("shorter", Head(0x3e, 7, {{1, n}}), "scmd.size");
        }
    });
    In(eWhere, Named("0x9C and 0x9D without an item, and past the copy"), [] {
        for (uint8_t n : {0, 1, 8}) {
            Rules("0x9C", Head(0x9c, 20, {{2, n}}), "scmd.size");
        }
        for (uint8_t n : {0, 8, 13}) {
            Rules("0x9D", Head(0x9d, 20, {{2, n}}), "scmd.size");
        }
        Rules("0x9C of 252", Head(0x9c, 252, {{2, 252}}), "scmd.no_player");
        Rules("0x9C of 253", Head(0x9c, 253, {{2, 253}}), "scmd.size");
        Rules("0x9D of 255", Head(0x9d, 255, {{2, 255}}), "scmd.no_player");
    });
    In(eWhere, Named("0xA8, 0xAA and 0xAC shorter than their heads"), [] {
        Rules("0xA8", Head(0xa8, 10, {{1, UNIT_MONSTER}, {2, 99}, {6, 10}, {7, 1}}), "");
        Rules("0xAA", Head(0xaa, 8, {{1, UNIT_MONSTER}, {2, 99}, {6, 8}}), "");
        for (uint8_t n : {0, 7, 8, 9}) {
            Rules("0xA8 short", Head(0xa8, 10, {{1, UNIT_MONSTER}, {2, 99}, {6, n}, {7, 1}}), "scmd.size");
        }
        for (uint8_t n : {0, 6, 7}) {
            Rules("0xAA short", Head(0xaa, 8, {{1, UNIT_MONSTER}, {2, 99}, {6, n}}), "scmd.size");
        }
        Rules("0xAC", Head(0xac, 14, {{1, 0xff}, {2, 0xff}, {3, 0xff}, {4, 0xff}, {12, 14}}), "scmd.guid");
        for (uint8_t n : {0, 12, 13}) {
            Rules("0xAC short", Head(0xac, 14, {{12, n}}), "scmd.size");
        }
    });
    In(eWhere, Named("0x5B with names that don't end"), [] {
        D2Common::ITEMS::Items::sgptDataTable->nTxtCharStatsSize = 7;
        const std::string s0(1, 0);
        Rules("no guild", Joined("Hero", s0 + s0), "");
        Rules("the longest", Joined(std::string(15, 'H'), "ABC" + s0 + std::string(27, 'g') + s0), "");
        Rules("a hero's name without end", Joined(std::string(16, 'H'), s0 + s0), "scmd.size");
        Rules("nothing behind the head", Joined("Hero", ""), "scmd.size");
        Rules("one text alone", Joined("Hero", s0), "scmd.size");
        Rules("a tag without end", Joined("Hero", "ABC"), "scmd.size");
        Rules("a guild without end", Joined("Hero", "ABC" + s0 + "guild"), "scmd.size");
        Rules("a tag of four, whose end has no room", Joined("Hero", "ABCD" + s0 + s0), "scmd.size");
        Rules("a tag of five", Joined("Hero", "ABCDE" + s0 + s0), "scmd.size");
        Rules("a guild of 28", Joined("Hero", s0 + std::string(28, 'g') + s0), "scmd.size");
    });

    // The dispatcher: every message lies whole in what came.
    In(eWhere, Named("a message that says it has no bytes"), [] {
        for (uint8_t nMessage : {0x3e, 0xa6}) {
            Give({nMessage, 0, 0, 0, 0, 0, 0, 0});
            Ends("scmd.size");
            HostMessages::Reset();
        }
    });
    In(eWhere, Named("a message that says it goes on past the packet"), [] {
        Give(Head(0x16, 22, {{1, 23}, {3, 2}}));
        Ends("scmd.size");
        HostMessages::Reset();
        std::vector<uint8_t> a = {0x00, 0x00}, aCut = Head(0x3e, 7, {{1, 8}});
        a.insert(a.end(), aCut.begin(), aCut.end());
        Give(a);
        Ends("scmd.size");
    });
    In(eWhere, Named("a message whose size is cut off is not looked up behind the packet"), [] {
        std::vector<uint8_t> a = {0x00, 0x9c, 4, 20, 0, 0, 0, 0};
        SCmd::D2GSPacketHandleTo0xAF((char*)a.data(), 3);
        Ends("");
    });
    In(eWhere, Named("a message of the table's size, cut"), [] {
        Give({0x00, 0x7a, 1, 0, 0, 0, 5, 0});
        Ends("scmd.size");
        Check(!D2Client::GAME::RosterPets::FindRosterPet(0), "it is handled");
    });
    In(eWhere, Named("whole messages in one packet"), [] {
        std::vector<uint8_t> a = {0x00}, aPet = Head(0x7a, 13, {{1, 1}, {9, 44}});
        a.insert(a.end(), aPet.begin(), aPet.end());
        a.push_back(0x00);
        Give(a);
        Ends("");
        Check(D2Client::GAME::RosterPets::FindRosterPet(44), "it is left out");
    });

    // Of pets only the entries count.
    const auto Hireling = [](int nGuid) { return Head(0x81, 20, {{1, 7}, {4, 77}, {8, (uint8_t)nGuid}, {9, (uint8_t)(nGuid >> 8)}}); };
    const auto Pet = [](int nGuid, bool bCome) { return Head(0x7a, 13, {{1, bCome}, {2, 3}, {5, 77}, {9, (uint8_t)nGuid}, {10, (uint8_t)(nGuid >> 8)}}); };
    In(eWhere, Named("the same hireling, told again and again"), [&] {
        for (int i = 0; i < 5000; i++) {
            Give(Hireling(300));
        }
        Ends("");
    });
    In(eWhere, Named("the player's own hireling dies and comes back"), [&] {
        CUnit::pPlayerUnit = MakeMonster(77);
        for (int nGuid = 1001; nGuid <= 5096; nGuid++) {  // away from the monster that stands here
            Give(Hireling(nGuid));
            Give(Pet(nGuid, false));
            Give(Pet(nGuid, false));
        }
        Ends("");
        Give(Hireling(6000));
        Ends("scmd.pets");
    });
    In(eWhere, Named("pets that come and go"), [&] {
        for (int i = 0; i < 5000; i++) {
            Give(Pet(1 + i % 7, i / 7 % 2 == 0));
        }
        Ends("");
        for (int nGuid = 1; nGuid <= 7; nGuid++) {
            Give(Pet(nGuid, false));
        }
        for (int nGuid = 1; nGuid <= 4096; nGuid++) {
            Give(Pet(nGuid, true));
        }
        for (int nGuid = 5000; nGuid < 5010; nGuid++) {
            Give(Pet(nGuid, false));  // none of them is here
        }
        Ends("");
        Give(Pet(4097, true));
        Ends("scmd.pets");
    });

    In(eWhere, Named("the emptied hand, and what the pointer shows then"), [] {
        namespace Cursor = D2Client::Cursor;
        D2UnitStrc* pPlayer = MakeMonster(77);
        pPlayer->eUnitType = UNIT_PLAYER;
        pPlayer->pInventory = D2Common::INVENTORY::Inventory::CreatePlayerInventory(nullptr, pPlayer);
        CUnit::pPlayerUnit = pPlayer;
        const auto Empty = [] {
            Give({0x58, 0, 0, 0, 0, 5, 0});
            HostMessages::Reset();  // the window that closes after it needs the game's files
        };
        D2UnitStrc* pItem = MakeItem();
        for (int nType : {2, 3, 4, 5}) {  // at rest, pressed or moving
            Cursor::ItemSetItemOnHand(pItem);
            Cursor::ItemTypeOnHand = nType;
            Empty();
            Check(!Cursor::GetCursorItem() && Cursor::GetItemType() == 1, "the item stays, type " + std::to_string(nType));
        }
        Cursor::SetCursorItem(pItem, 1);
        Empty();
        Check(Cursor::GetCursorItem() == pItem && Cursor::GetItemType() == 6, "the scroll that is about to identify is gone");
        for (int bAlt : {0, 1}) {
            Cursor::UISetCursorToSpecialIcon(1, bAlt);
            const int nType = Cursor::GetItemType();
            Empty();
            Check(nType > 6 && Cursor::GetItemType() == nType, "repairing or selling is over");
        }
    });
}

int ReviewedCases() {
    SizeCases(kWifi);
    SizeCases(kRealm);
    constexpr size_t kRow = 6 + sizeof(D2RunesTxt);
    const auto Table = [] {
        auto& t = D2Common::DATATBLS::ItemTbls::nTxtRunesSize;
        t.nSize = 3;
        t.pTable = Zeroed<D2RunesTxt>(3);
    };
    In(kWifi, "wi-fi: 0xA6 only for a row that is there, and whole", [&] {
        Table();
        std::vector<uint8_t> a = RuneRecord(0, kRow, 2);
        a[6] = 0x5a;
        Give(a);
        Ends("");
        Check(*(const uint8_t*)&D2Common::DATATBLS::ItemTbls::nTxtRunesSize.pTable[2] == 0x5a, "it is left out");
        Rules("past the table", RuneRecord(0, kRow, 3), "scmd.unused");
        Rules("the last number", RuneRecord(0, kRow, 0xffff), "scmd.unused");
        Rules("another action", RuneRecord(1, kRow, 2), "scmd.unused");
        Rules("the head alone", RuneRecord(0, 6, 2), "scmd.unused");
        Rules("a byte less", RuneRecord(0, kRow - 1, 2), "scmd.unused");
        Rules("a byte more", RuneRecord(0, kRow + 1, 2), "scmd.unused");
    });
    In(kRealm, "realm: no 0xA6, no stash of Wi-Fi play, no watcher", [&] {
        Table();
        Rules("0xA6", RuneRecord(0, kRow, 2), "scmd.unused");
        Rules("0xA6 with another action", RuneRecord(1, 6, 0), "scmd.unused");
        Rules("0x2B", Head(0x2b, 16, {}), "scmd.unused");
        Rules("0xAE", Head(0xae, 8, {{1, 5}}), "scmd.unused");
    });
    In(kWifi, "wi-fi: its stash and the watcher as ever", [] {
        Rules("0x2B", Head(0x2b, 16, {}), "");
        Rules("0xAE", Head(0xae, 8, {{1, 5}}), "");
    });
    In(kOffline, "offline: none of it", [] {
        for (const auto& a : {RuneRecord(0, 6, 0xffff), Head(0x9c, 20, {}), Head(0x2b, 16, {}), Head(0x16, 13, {{1, 13}, {3, 255}})}) {
            Rules("a broken one", a, "");
        }
        std::vector<uint8_t> aPet = Head(0x7a, 13, {{1, 1}, {9, 44}});
        SCmd::D2GSPacketHandleTo0xAF((char*)aPet.data(), 5);  // read past its end, as the original does
        Check(!HostMessages::Stopped() && D2Client::GAME::RosterPets::FindRosterPet(44), "the original's way is gone");
    });
    return g_nFailures;
}

}  // namespace

int main() {
    Fog::Memory::InitMemoryManagers(nullptr);
    Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);
    MakeTables();
    g_pMonster = MakeMonster(kGuid);
    RealmCases();
    const int nFailures = ReviewedCases();
    printf("%d failed\n", nFailures);
    fflush(nullptr);
    _exit(nFailures ? 1 : 0);
}
