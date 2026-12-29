// What a realm's server can send: the checks of Wi-Fi play hold there too, page 6 is the realm's alone, and 0xEC is a message of its mods.
// SPDX-License-Identifier: AGPL-3.0-or-later
#define main ServerMessagesMain
#include "Source/StormMac/Win32Posix/Tests/ServerMessagesTest.cpp"
#undef main

#include "Source/D2Net/Src/RealmLink.h"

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
}  // namespace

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

std::vector<uint8_t> Mod(size_t nPayload, int nSays = -1) {
    const int n = nSays < 0 ? (int)nPayload : nSays;
    std::vector<uint8_t> a = {0xec, 6, 0, (uint8_t)n, (uint8_t)(n >> 8)};
    a.resize(a.size() + nPayload, 0x55);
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
        std::vector<uint8_t> a = Mod(0), aLong = Mod(224), aStat = {0x00};
        a.insert(a.end(), aStat.begin(), aStat.end());
        a.insert(a.end(), aLong.begin(), aLong.end());
        a.insert(a.end(), aStat.begin(), aStat.end());
        Give(a);
        Ends("");
        Check(g_aModMessages.size() == 2 && g_aModMessages[0] == Mod(0) && g_aModMessages[1] == aLong, "other messages");
    });
    const auto Wrong = [](const char* szName, const std::vector<uint8_t>& a) {
        In(kRealm, szName, [&] {
            Give(a);
            Ends("scmd.mod_size");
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

}  // namespace

int main() {
    Fog::Memory::InitMemoryManagers(nullptr);
    Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);
    MakeTables();
    g_pMonster = MakeMonster(kGuid);
    const int nFailures = RealmCases();
    printf("%d failed\n", nFailures);
    fflush(nullptr);
    _exit(nFailures ? 1 : 0);
}
