// The engine's chat server and realm server connections over the realm library, against the scripted one. No game files.
//   (no argument)    every rule at and beyond its edge, each phase and its end.
//   fuzz SECONDS     made-up frames for both channels, from fixed seeds.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <dirent.h>
#include <execinfo.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <random>
#include <string>
#include <vector>

#include "Source/Bnclient/BnDownload.h"
#include "Source/Bnclient/BnMessQueue.h"
#include "Source/Bnclient/BnRealm.h"
#include "Source/Bnclient/BnSend.h"
#include "Source/Bnclient/BnSend.data.h"
#include "Source/Bnclient/Bnclient.h"
#include "Source/Bnclient/net_sid.h"
#include "Source/D2Client/D2IniConfigStrc.h"
#include "Source/D2Client/mcp0x03data.h"
#include "Source/D2Launch/D2Launch.globals.h"
#include "Source/D2Launch/Launcher.h"
#include "Source/D2Launch/Src/RealmBackend.h"
#include "Source/D2Launch/Src/RealmScreens.h"
#include "Source/D2MCPClient/Src/McpConnect.h"
#include "Source/D2MCPClient/Src/McpConnect.data.h"
#include "Source/D2MCPClient/Src/McpRealm.h"
#include "Source/D2Net/Src/Client.h"
#include "Source/D2Net/Src/RealmGame.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/Fog/Fog.h"
#include "xplay/stub/d2_xplay_stub.h"

namespace D2MCPClient::McpConnect {
int32_t __fastcall SendStartUp(int* pnStartupInfo);
void __fastcall SendCharCreate2(char* szCharName, DWORD dwCharClassFlags, WORD dwUnused);
void __fastcall SendCharLogon(char* szText);
void __fastcall SendUnknown1(char* szText, uint16_t wRequestIdArg);
void __fastcall SendUnknown2(char* szText, uint16_t wRequestIdArg);
void __fastcall SendUnknown3(char* szText1, char* szText2);
void __fastcall SendUnknown4(char* szText);
void __stdcall SendUnknown5();
void __stdcall SendUnknown6();
void __stdcall SendUnknown7();
}  // namespace D2MCPClient::McpConnect

using namespace Bnclient;
namespace Mcp = D2MCPClient::McpConnect;
namespace McpRealm = D2MCPClient::McpRealm;
using Bytes = std::vector<uint8_t>;

namespace {

std::atomic<int> g_nNetCalls{0}, g_nSocketSends{0};
std::mutex g_tSent;
std::vector<std::pair<int32_t, Bytes>> g_aSent;  // what went to xp_send, with its channel
char g_szFolder[] = "/tmp/realm-hooks-XXXXXX";
int g_nChecks, g_nFailed;
const char* g_szCase = "";

void Check(bool bGood, const std::string& sWhat) {
    ++g_nChecks;
    if (bGood) return;
    ++g_nFailed;
    fprintf(stderr, "  FAIL %s: %s\n", g_szCase, sWhat.c_str());
}

template <class A, class B>
void Same(A a, B b, const std::string& sWhat) {
    Check((long long)a == (long long)b, sWhat + ": expected " + std::to_string((long long)b) + ", got " + std::to_string((long long)a));
}

struct Out {
    Bytes a;
    Out& U8(uint32_t n) { a.push_back((uint8_t)n); return *this; }
    Out& U16(uint32_t n) { return U8(n).U8(n >> 8); }
    Out& U32(uint32_t n) { return U16(n).U16(n >> 16); }
    Out& Fill(size_t n, uint8_t b = 0) { a.insert(a.end(), n, b); return *this; }
    Out& Text(const std::string& s) { a.insert(a.end(), s.begin(), s.end()); return U8(0); }
};

Bytes Bnet(uint8_t nId, const Out& t = {}) {
    Out o;
    o.U8(0xff).U8(nId).U16((uint32_t)t.a.size() + 4);
    o.a.insert(o.a.end(), t.a.begin(), t.a.end());
    return o.a;
}

Bytes RealmFrame(uint8_t nId, const Out& t = {}) {
    Out o;
    o.U8(nId);
    o.a.insert(o.a.end(), t.a.begin(), t.a.end());
    return o.a;
}

Out Event(uint32_t nEvent, const std::string& sName, const std::string& sText) {
    return Out().U32(nEvent).Fill(20).Text(sName).Text(sText);
}

std::string X(size_t n) { return std::string(n, 'x'); }

std::string Hero(size_t nRealm, size_t nName, size_t nLooks, char nClass) {
    std::string s = "PX2D" + X(nRealm) + "," + X(nName) + ",";
    std::string sLooks(nLooks, '\x01');
    if (nLooks > 13) sLooks[13] = nClass;
    return s + sLooks;
}

const char* Name(int e) { return e == 0 ? "Use" : e == 1 ? "Drop" : "Broken"; }

// In a block of its exact size, so that the address checker sees every read behind it.
template <class Fn>
int Judge(Fn fnCheck, Bytes& a) {
    uint32_t n = (uint32_t)a.size();
    uint8_t* p = (uint8_t*)malloc(a.size() ? a.size() : 1);
    if (!a.empty()) memcpy(p, a.data(), a.size());
    const int e = (int)fnCheck(p, &n);
    if (e == 0) {
        Check(n <= a.size(), "a checked frame does not grow");
        a.assign(p, p + n);
    }
    free(p);
    return e;
}

enum { kUse, kDrop, kBroken };

void BnetRule(const char* sz, Bytes a, int eWant, size_t nWantSize = 0) {
    const size_t nBefore = a.size();
    const int e = Judge(BnRealm::CheckFrame, a);
    Check(e == eWant, std::string("BNET ") + sz + ": expected " + Name(eWant) + ", got " + Name(e));
    if (e == kUse && eWant == kUse) Same(a.size(), nWantSize ? nWantSize : nBefore, std::string("BNET ") + sz + " size");
}

void RealmRule(const char* sz, Bytes a, int eWant, size_t nWantSize = 0) {
    const size_t nBefore = a.size();
    const int e = Judge(McpRealm::CheckFrame, a);
    Check(e == eWant, std::string("REALM ") + sz + ": expected " + Name(eWant) + ", got " + Name(e));
    if (e == kUse && eWant == kUse) Same(a.size(), nWantSize ? nWantSize : nBefore, std::string("REALM ") + sz + " size");
}

[[noreturn]] void Finish();

xp_channel_info Info(int32_t nChannel) {
    xp_channel_info t{};
    t.struct_size = sizeof(t);
    xp_get_channel(nChannel, &t);
    return t;
}

bool Until(const std::function<bool()>& fn, int nMs = 5000) {
    for (int i = 0; i < nMs / 5; ++i) {
        if (fn()) return true;
        Sleep(5);
    }
    return fn();
}

void OpenLibrary() {
    static const uint8_t aPrint[32] = {1};
    static bool bFolder;
    if (!bFolder) Check(mkdtemp(g_szFolder) != nullptr, "a folder for the login");
    bFolder = true;
    xp_config t{};
    t.struct_size = sizeof(t);
    t.abi_version = XP_ABI_VERSION;
    t.host = "127.0.0.1:24990";
    t.trust = aPrint;
    t.trust_size = sizeof(aPrint);
    t.trust_kind = XP_TRUST_FINGERPRINT;
    t.data_dir = g_szFolder;
    t.client_version = "test";
    Same(xp_open(&t), XP_OK, "xp_open");
}

void OpenBnet(const char* szScript = "delay=1") {
    Same(xp_stub_script(szScript), XP_OK, szScript);
    xp_sign_in_request t{};
    t.struct_size = sizeof(t);
    t.method = XP_SIGN_IN_INVITE;
    t.code = "ABCD-EFGH";
    t.account = "Tester";
    Same(xp_sign_in(&t), XP_OK, "xp_sign_in");
    Check(Until([] { return Info(XP_CHANNEL_BNET).state != XP_STATE_OPENING; }), "BNET opens");
}

void SignIn(const char* szScript = "delay=1") {
    D2Net::SRC::RealmLink::SetActive(true);
    static bool bOpen;
    if (!bOpen) OpenLibrary(), Init();
    bOpen = true;
    if (Info(XP_CHANNEL_BNET).state != XP_STATE_CLOSED) BnSend::Disconnect();
    OpenBnet(szScript);
    const bool bGood = BnRealm::SignedIn();
    Check(bGood, "SignedIn");
    if (!bGood) Finish();
}

// As the menus do: the realm's answer to 0x3E, then the connection.
void OpenRealm() {
    void* p = BnSend::SendLogonRealmEx((char*)"Stub", (char*)"password");
    Check(p != nullptr, "an answer to 0x3E");
    if (!p) return;
    Mcp::MCPConnectCreateThread((uint32_t*)((char*)p + 4));
    Same(WaitForSingleObject(Mcp::GetMCPThread(), 20000), WAIT_OBJECT_0, "the realm's thread ends");
}

bool Pump(const std::function<bool()>& fn) {
    return Until([&] {
        Mcp::ReadAndParsePacket();
        return fn();
    });
}

void Give(int32_t nChannel, const Bytes& a) { Same(xp_stub_receive(nChannel, a.data(), (uint32_t)a.size()), XP_OK, "xp_stub_receive"); }

void Finish() {
    xp_close();
    if (DIR* pFolder = opendir(g_szFolder)) {
        while (const dirent* p = readdir(pFolder)) unlink((std::string(g_szFolder) + "/" + p->d_name).c_str());
        closedir(pFolder);
        rmdir(g_szFolder);
    }
    printf("%s %s, %d checks\n", g_nFailed ? "FAIL" : "ok  ", g_szCase, g_nChecks);
    fflush(nullptr);
    _exit(g_nFailed ? 1 : 0);
}

std::vector<std::pair<pid_t, const char*>> g_aCases;

// Side by side, each in a process of its own.
void Case(const char* szName, const std::function<void()>& fn) {
    fflush(nullptr);
    const pid_t nPid = fork();
    if (!nPid) {
        alarm(150);
        g_szCase = szName;
        Fog::Memory::InitMemoryManagers(nullptr);
        Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);
        fn();
        Finish();
    }
    g_aCases.emplace_back(nPid, szName);
}

int Results() {
    size_t nBad = 0;
    for (auto [nPid, szName] : g_aCases) {
        int nStatus = 0;
        waitpid(nPid, &nStatus, 0);
        nBad += nStatus != 0;
        if (WIFSIGNALED(nStatus)) printf("FAIL %s: signal %d\n", szName, WTERMSIG(nStatus));
        else if (WEXITSTATUS(nStatus) > 1) printf("FAIL %s: exit %d\n", szName, WEXITSTATUS(nStatus));
    }
    printf("%zu of %zu cases passed\n", g_aCases.size() - nBad, g_aCases.size());
    return nBad != 0;
}

void BnetRules() {
    BnetRule("empty", {}, kBroken);
    BnetRule("3 bytes", {0xff, 0x0b, 4}, kBroken);
    BnetRule("wrong first byte", {0xfe, 0x0b, 5, 0, 0}, kBroken);
    BnetRule("size beyond the frame", {0xff, 0x0b, 6, 0, 0}, kBroken);
    BnetRule("size short of the frame", {0xff, 0x0b, 4, 0, 0}, kBroken);

    BnetRule("0A", Bnet(0x0a, Out().Text(X(49)).Text("PX2D").Text("a")), kUse);
    BnetRule("0A name of 50", Bnet(0x0a, Out().Text(X(50)).Text("").Text("")), kBroken);
    BnetRule("0A two texts", Bnet(0x0a, Out().Text("a").Text("b")), kBroken);
    BnetRule("0A no end", Bnet(0x0a, Out().Text("a").Text("b").Fill(3, 'c')), kBroken);

    BnetRule("0B", Bnet(0x0b, Out().Text(X(255)).Text("b").Text("")), kUse);
    BnetRule("0B none", Bnet(0x0b, Out().Text("")), kUse);
    BnetRule("0B name of 256", Bnet(0x0b, Out().Text(X(256)).Text("")), kBroken);
    BnetRule("0B no empty one", Bnet(0x0b, Out().Text("a")), kBroken);
    BnetRule("0B nothing", Bnet(0x0b), kBroken);

    BnetRule("0F", Bnet(0x0f, Event(5, "a", "hi")), kUse);
    BnetRule("0F fills the queue", Bnet(0x0f, Event(5, "abc", X(0x120 - 24 - 4 - 1))), kUse);
    BnetRule("0F one more", Bnet(0x0f, Event(5, "abc", X(0x120 - 24 - 4))), kUse, 4 + 0x120);
    BnetRule("0F name of 49", Bnet(0x0f, Event(5, X(49), "")), kUse);
    BnetRule("0F name of 50", Bnet(0x0f, Event(5, X(50), "")), kDrop);
    BnetRule("0F channel of 31", Bnet(0x0f, Event(7, "a", X(31))), kUse);
    BnetRule("0F channel of 32", Bnet(0x0f, Event(7, "a", X(32))), kUse, 4 + 24 + 2 + 32);
    BnetRule("0F half a character", Bnet(0x0f, Event(7, "a", X(30) + "\xc3\xa4")), kUse, 4 + 24 + 2 + 31);
    BnetRule("0F 23 bytes", Bnet(0x0f, Out().Fill(23)), kBroken);
    BnetRule("0F no text", Bnet(0x0f, Out().U32(5).Fill(20).Text("a")), kBroken);
    BnetRule("0F text without end", Bnet(0x0f, Out().U32(5).Fill(20).Text("a").Fill(9, 'x')), kBroken);
    for (uint32_t nEvent : {1u, 2u, 9u}) {
        const size_t nCut = 4 + 24 + 2 + 5;
        BnetRule("0F hero", Bnet(0x0f, Event(nEvent, "a", Hero(31, 15, 33, 7))), kUse);
        BnetRule("0F hero, no looks", Bnet(0x0f, Event(nEvent, "a", "PX2D")), kUse);
        BnetRule("0F hero, realm of 32", Bnet(0x0f, Event(nEvent, "a", Hero(32, 15, 33, 7))), kUse, nCut);
        BnetRule("0F hero, name of 16", Bnet(0x0f, Event(nEvent, "a", Hero(4, 16, 33, 7))), kUse, nCut);
        BnetRule("0F hero, 32 looks", Bnet(0x0f, Event(nEvent, "a", Hero(4, 4, 32, 7))), kUse, nCut);
        BnetRule("0F hero, class 8", Bnet(0x0f, Event(nEvent, "a", Hero(4, 4, 33, 8))), kUse, nCut);
        BnetRule("0F hero, no commas", Bnet(0x0f, Event(nEvent, "a", "PX2D" + X(60))), kUse, nCut);
        BnetRule("0F another product", Bnet(0x0f, Event(nEvent, "a", "RATS 0 0")), kUse);
        BnetRule("0F empty", Bnet(0x0f, Event(nEvent, "a", "")), kUse);
    }

    BnetRule("1C", Bnet(0x1c, Out().Fill(4)), kUse);
    BnetRule("1C 3 bytes", Bnet(0x1c, Out().Fill(3)), kBroken);
    BnetRule("26 64 texts", Bnet(0x26, Out().U32(1).U32(64).U32(0).Fill(64)), kUse);
    BnetRule("26 65 texts", Bnet(0x26, Out().U32(1).U32(65).U32(0).Fill(65)), kBroken);
    BnetRule("26 a text short", Bnet(0x26, Out().U32(1).U32(3).U32(0).Fill(2)), kBroken);
    BnetRule("26 product wraps", Bnet(0x26, Out().U32(0x10000).U32(0x10000).U32(0)), kBroken);
    BnetRule("26 11 bytes", Bnet(0x26, Out().Fill(11)), kBroken);
    BnetRule("3E refused", Bnet(0x3e, Out().Fill(8)), kUse);
    BnetRule("3E 7 bytes", Bnet(0x3e, Out().Fill(7)), kBroken);
    BnetRule("3E 9 bytes", Bnet(0x3e, Out().Fill(9)), kBroken);
    BnetRule("3E 0x48 bytes", Bnet(0x3e, Out().Fill(0x48)), kBroken);
    BnetRule("3E 0x49 bytes", Bnet(0x3e, Out().Fill(0x49)), kUse);
    BnetRule("3E 0x148 bytes", Bnet(0x3e, Out().Fill(0x48).Text(X(0xff))), kUse);
    BnetRule("3E 0x149 bytes", Bnet(0x3e, Out().Fill(0x48).Text(X(0x100))), kBroken);
    BnetRule("3E no end", Bnet(0x3e, Out().Fill(0x48).Fill(5, 'x')), kBroken);
    auto Realms = [](uint32_t n, const std::string& sName = "a") {
        Out o;
        o.U32(0).U32(n);
        for (uint32_t i = 0; i < n; ++i) o.U32(1).Text(sName).Text("");
        return o;
    };
    BnetRule("40", Bnet(0x40, Out().U32(0).U32(1).U32(1).Text("a").Text("b")), kUse);
    BnetRule("40 511 realms", Bnet(0x40, Realms(511)), kUse);
    BnetRule("40 512 realms", Bnet(0x40, Realms(512)), kBroken);
    BnetRule("40 none", Bnet(0x40, Realms(0)), kUse);
    BnetRule("40 name of 23", Bnet(0x40, Realms(1, X(23))), kUse);
    BnetRule("40 name of 24", Bnet(0x40, Realms(1, X(24))), kBroken);
    BnetRule("40 second name of 24", Bnet(0x40, Out().U32(0).U32(2).U32(1).Text("a").Text("").U32(1).Text(X(24)).Text("")), kBroken);
    BnetRule("40 no name", Bnet(0x40, Realms(1, "")), kBroken);
    BnetRule("40 line break in a name", Bnet(0x40, Realms(1, "a\nb")), kBroken);
    BnetRule("40 long description", Bnet(0x40, Out().U32(0).U32(1).U32(1).Text("a").Text(X(300))), kUse);
    BnetRule("40 one missing", Bnet(0x40, Out().U32(0).U32(2).U32(1).Text("a").Text("b")), kBroken);

    auto News = [](uint32_t nSays, uint32_t nHas, size_t nText) {
        Out o;
        o.U8(nSays).Fill(12);
        for (uint32_t i = 0; i < nHas; ++i) o.U32(i).Text(X(nText));
        return Bnet(0x46, o);
    };
    BnetRule("46 none", News(0, 0, 0), kUse);
    BnetRule("46 127", News(127, 127, 3), kUse);
    BnetRule("46 128", News(128, 128, 3), kDrop);
    BnetRule("46 one missing", News(3, 2, 3), kBroken);
    BnetRule("46 text of 1023", News(2, 2, 1023), kUse);
    BnetRule("46 text of 1024", News(2, 2, 1024), kUse, 4 + 13 + 2 * (4 + 1024));
    BnetRule("46 12 bytes", Bnet(0x46, Out().Fill(12)), kBroken);
    g_nNewsMaxCacheSize.nCount = 0x100 - 5;
    BnetRule("46 fills the table", News(5, 5, 3), kUse);
    BnetRule("46 beyond the table", News(6, 6, 3), kDrop);
    g_nNewsMaxCacheSize.nCount = 0;

    for (int nId : {0x00, 0x04, 0x05, 0x06, 0x07, 0x09, 0x15, 0x1d, 0x25, 0x28, 0x29, 0x2a, 0x31, 0x33, 0x3a, 0x3d, 0x41, 0x42, 0x4a, 0x4c,
                    0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0xe0, 0xff}) {
        BnetRule("of a sign-in, a download or nothing", Bnet((uint8_t)nId, Out().Fill(1)), kDrop);
    }
}

void RealmRules() {
    RealmRule("empty", {}, kBroken);
    RealmRule("1025 bytes", Bytes(1025, 1), kBroken);
    const std::pair<int, size_t> atLeast[] = {{0x01, 5}, {0x02, 5}, {0x03, 11}, {0x04, 19}, {0x07, 5}, {0x0a, 7}, {0x0b, 5}, {0x0c, 5},
                                              {0x0d, 5}, {0x0f, 5}, {0x10, 17}, {0x14, 5}, {0x18, 5}};
    for (auto [nId, nSize] : atLeast) {
        char sz[16];
        snprintf(sz, sizeof(sz), "%02X", nId);
        RealmRule(sz, RealmFrame((uint8_t)nId, Out().Fill(nSize - 1)), kUse);
        RealmRule(sz, RealmFrame((uint8_t)nId, Out().Fill(nSize - 2)), kBroken);
    }
    auto Game = [](uint32_t nToken) { return Out().U16(1).U32(1).U8(1).U32(nToken); };
    RealmRule("05", RealmFrame(0x05, Game(4).Text(X(31)).Text(X(32))), kUse);
    RealmRule("05 name of 32", RealmFrame(0x05, Game(4).Text(X(32)).Text("")), kBroken);
    RealmRule("05 text of 33", RealmFrame(0x05, Game(4).Text("a").Text(X(33))), kBroken);
    RealmRule("05 no texts", RealmFrame(0x05, Game(4)), kBroken);
    RealmRule("05 no end", RealmFrame(0x05, Game(4).Text("a").Fill(3, 'x')), kBroken);
    RealmRule("05 end of the list", RealmFrame(0x05, Game(0xfffffffe)), kUse);
    RealmRule("05 no server", RealmFrame(0x05, Game(0xffffffff)), kUse);
    RealmRule("05 end, a byte short", RealmFrame(0x05, Out().Fill(10)), kBroken);

    auto About = [](uint32_t nToken, uint32_t nPlayers) { return Out().U16(1).U32(nToken).U32(60).U8(1).U8(255).U8(8).U8(nPlayers); };
    auto Names = [](Out o, int n, size_t nName) {
        for (int i = 0; i < n; ++i) o.Text(X(nName));
        return o;
    };
    RealmRule("06 no game", RealmFrame(0x06, About(0xffffffff, 0)), kUse);
    RealmRule("06 no game, short", RealmFrame(0x06, Out().U16(1).U32(0xffffffff).Fill(7)), kBroken);
    RealmRule("06 16 players", RealmFrame(0x06, Names(About(4, 16).Fill(32).Text(X(31)), 16, 15)), kUse);
    RealmRule("06 17 players", RealmFrame(0x06, Names(About(4, 17).Fill(32).Text(""), 17, 1)), kBroken);
    RealmRule("06 a player missing", RealmFrame(0x06, Names(About(4, 3).Fill(32).Text(""), 2, 3)), kBroken);
    RealmRule("06 name of 16", RealmFrame(0x06, Names(About(4, 1).Fill(32).Text(""), 1, 16)), kBroken);
    RealmRule("06 text of 32", RealmFrame(0x06, Names(About(4, 2).Fill(32).Text(X(32)), 2, 4)), kUse, 1 + 14 + 32 + 32 + 10);
    RealmRule("06 no text", RealmFrame(0x06, About(4, 0).Fill(32)), kBroken);
    RealmRule("06 31 of 32", RealmFrame(0x06, About(4, 0).Fill(31)), kBroken);
    {
        Bytes a = RealmFrame(0x06, About(4, 1).Fill(32).Text(X(40)).Text("Somebody"));
        Same(Judge(McpRealm::CheckFrame, a), kUse, "06 long text");
        Check(!strcmp((char*)a.data() + a.size() - 9, "Somebody"), "06 keeps the names behind a text that was cut");
    }
    for (int nId : {0x00, 0x08, 0x09, 0x13, 0x15, 0x16, 0x1a, 0xe0, 0xff}) {
        RealmRule("nobody asks", RealmFrame((uint8_t)nId, Out().Fill(40)), kDrop);
    }
    RealmRule("0E", RealmFrame(0x0e, Out().Fill(40)), kBroken);

    auto Ladder = [](uint32_t nTotal, uint32_t nPart, uint32_t nOffset, size_t nHas) {
        return RealmFrame(0x11, Out().U8(1).U16(nTotal).U16(nPart).U16(nOffset).Fill(nHas));
    };
    RealmRule("11", Ladder(28680, 100, 28580, 100), kUse);
    RealmRule("11 none", Ladder(0, 0, 0, 0), kUse);
    RealmRule("11 total 28681", Ladder(28681, 100, 0, 100), kBroken);
    RealmRule("11 beyond its total", Ladder(200, 100, 101, 100), kBroken);
    RealmRule("11 part beyond the frame", Ladder(200, 100, 0, 99), kBroken);
    RealmRule("11 short", RealmFrame(0x11, Out().Fill(6)), kBroken);
    RealmRule("12", RealmFrame(0x12, Out().U8(0).Text(X(1021))), kUse);
    RealmRule("12 no end", RealmFrame(0x12, Out().U8(0).Fill(5, 'x')), kBroken);

    for (uint8_t nId : {(uint8_t)0x17, (uint8_t)0x19}) {
        auto Heroes = [&](uint32_t nSays, int nHas, size_t nName, size_t nLooks, char nClass = 1) {
            Out o;
            o.U16(8).U16(nHas).U16(0).U16(nSays);
            for (int i = 0; i < nHas; ++i) {
                if (nId == 0x19) o.U32(0xffffffff);
                std::string sLooks = X(nLooks);
                if (nLooks > 13) sLooks[13] = nClass;
                o.Text(X(nName)).Text(sLooks);
            }
            return RealmFrame(nId, o);
        };
        RealmRule("heroes", Heroes(8, 8, 15, 33), kUse);
        RealmRule("a Warlock", Heroes(1, 1, 5, 33, 8), kUse);
        RealmRule("a class beyond the Warlock", Heroes(1, 1, 5, 33, 9), kBroken);
        RealmRule("no heroes", Heroes(0, 0, 0, 0), kUse);
        RealmRule("hero missing", Heroes(3, 2, 5, 33), kBroken);
        RealmRule("hero without a name", Heroes(1, 1, 0, 33), kBroken);
        RealmRule("hero's name of 16", Heroes(1, 1, 16, 33), kBroken);
        RealmRule("hero's looks of 32", Heroes(1, 1, 5, 32), kBroken);
        for (int i = 0; i < 4; ++i) {
            Bytes a = Heroes(0, 0, 0, 0);
            a[1 + 2 * i] = 0;
            a[2 + 2 * i] = 1;
            RealmRule("hero count of 256", a, kBroken);
        }
        RealmRule("heroes, 8 bytes", RealmFrame(nId, Out().Fill(7)), kBroken);
    }
}

void Starting() {
    Check(!BnRealm::SignedIn(), "off without the realm");
    D2Net::SRC::RealmLink::SetActive(true);
    OpenLibrary();
    Init();
    Check(!BnRealm::SignedIn(), "not before BNET is open");
    Shutdown();
    OpenBnet();
    Check(!BnRealm::SignedIn(), "not without the lobby's queue");
    Check(!BnRealm::IsRunning(), "no reader then");
    Init();
    Check(BnRealm::SignedIn(), "SignedIn");
    Check(BnRealm::SignedIn(), "SignedIn again");
    Check(BnSend::IsSocketConnected(), "connected");
    uint32_t nState = 0;
    BnSend::GetConnectionState(&nState);
    Same(nState, 4, "the state after a logon");
    Same(BnRealm::EndReason(), 0, "no reason");
    Shutdown();
    Check(!BnRealm::IsRunning() && !IsQueueReady(), "the queue's end ends the reader first");
}

void Talking() {
    SignIn();
    char* szChannels = BnSend::SendGetChannelList(1);
    Check(szChannels && !strcmp(szChannels, "Diablo II"), "the channels");
    const uint32_t* pRealms = (const uint32_t*)BnSend::SendQueryRealms2();
    Check(pRealms != nullptr, "the realms");
    Check(BnSend::SendJoinChannel((char*)"Diablo II", 0, 1), "join a channel");
    int nEvent = 0;
    char aEvent[0x120];
    Check(Until([&] { return DequeueMessage(&nEvent, aEvent) != 0; }), "the channel's event");

    char aLong[XP_MAX_BNET_FRAME] = {};
    Same(BnSend::Send(0x0e, aLong, XP_MAX_BNET_FRAME - 4), XP_MAX_BNET_FRAME, "the longest body");
    Check(BnSend::Send(0x0e, aLong, XP_MAX_BNET_FRAME - 3) < 0, "a longer one is not sent");
    Check(BnSend::Send(0x0e, aLong, 0xffffffff) < 0, "nor the longest of all");

    const DWORD nStart = GetTickCount();
    for (uint8_t nId : {(uint8_t)0x02, (uint8_t)0x3a, (uint8_t)0x51, (uint8_t)0x09, (uint8_t)0x15, (uint8_t)0x33, (uint8_t)0x41}) {
        _net_sid::ResetRequireResponse(nId);
        Same(BnSend::Send(nId, aLong, 8), XP_E_REFUSED, "refused");
        Check(_net_sid::WaitForPacketId(nId), "nobody waits for what was refused");
    }
    Check(GetTickCount() - nStart < 1000, "at once");
    Check(BnSend::IsSocketConnected() && Info(XP_CHANNEL_BNET).state == XP_STATE_OPEN, "and the connection goes on");

    void* p = BnSend::SendLogonRealmEx((char*)"Stub", (char*)"password");
    Check(p != nullptr, "0x3E");
    if (p) {
        uint32_t aState[0x148 / 4];
        memcpy(aState, (char*)p + 4, sizeof(aState));
        Same(aState[0], 1, "its first word");
    }
}

void Ending() {
    SignIn();
    Check(BnSend::Disconnect(), "Disconnect");
    Check(!BnRealm::IsRunning() && !BnSend::IsSocketConnected(), "no reader");
    Same(Info(XP_CHANNEL_BNET).state, XP_STATE_CLOSED, "closed");
    Same(BnRealm::EndReason(), 0, "our own end has no reason");
    Check(BnSend::Disconnect(), "twice");

    SignIn("delay=1 drop_bnet=150:BANNED");
    _net_sid::ResetRequireResponse(0x26);
    const DWORD nStart = GetTickCount();
    Check(!_net_sid::WaitForPacketId(0x26), "no answer comes");
    Check(GetTickCount() - nStart < 5000, "and the wait ends with the connection");
    Same(BnRealm::EndReason(), XP_REASON_BANNED, "the reason");
    Check(!BnSend::IsSocketConnected(), "not connected");
    BnSend::FreeChannelListData();
    Check(BnSend::SendGetChannelList(1) != nullptr, "an empty list of channels, not none");
    Check(BnSend::Disconnect(), "Disconnect after the end");
    Same(BnRealm::EndReason(), XP_REASON_BANNED, "the reason stays");

    SignIn();
    Same(BnRealm::EndReason(), 0, "a new one begins without");
    Check(BnSend::SendGetChannelList(1)[0] != 0, "and works");
    uint32_t nDetail = 0;
    Give(XP_CHANNEL_BNET, Bnet(0x0a, Out().Text(X(50)).Text("").Text("")));
    Check(Until([] { return !BnRealm::IsRunning(); }), "a broken message ends it");
    Same(BnRealm::EndReason(&nDetail), XP_REASON_PROTOCOL, "as broken");
    Same(nDetail, 0x0a, "and which");

    SignIn();
    D2Net::SRC::RealmLink::SetActive(false);
    Check(BnSend::Disconnect(), "Disconnect after the flag went");
    Check(!BnRealm::IsRunning(), "ends the reader too");
    Same(Info(XP_CHANNEL_BNET).state, XP_STATE_CLOSED, "and the channel");
}

void Unasked() {
    SignIn();
    char* szBefore = BnSend::SendGetChannelList(1);
    Give(XP_CHANNEL_BNET, Bnet(0x0b, Out().Text("Other").Text("")));
    Give(XP_CHANNEL_BNET, Bnet(0x0f, Event(5, "a", "behind it")));
    int nEvent = 0;
    char aEvent[0x120];
    Check(Until([&] { return DequeueMessage(&nEvent, aEvent) != 0; }), "the frame behind it");
    xp_close_channel(XP_CHANNEL_BNET);
    Check(Until([] { return !BnRealm::IsRunning(); }), "the end");
    char* szAfter = BnSend::SendGetChannelList(1);  // without a connection: the one that is there
    Check(szAfter == szBefore && !strcmp(szAfter, "Diablo II"), "a list in use is not replaced");
}

struct Hero19 {
    std::string sName;
    int nClass, nLevel;  // as sent: the class counts from 1
};

std::vector<Hero19> Heroes19(const uint8_t* p) {
    std::vector<Hero19> a;
    int n = p[7] | p[8] << 8;
    for (p += 9; n-- > 0;) {
        const char* szName = (const char*)p + 4;
        const uint8_t* pLooks = (const uint8_t*)szName + strlen(szName) + 1;
        a.push_back({szName, pLooks[13], pLooks[25]});
        p = pLooks + strlen((const char*)pLooks) + 1;
    }
    return a;
}

void Lobby() {
    SignIn();
    Mcp::FreeMCP();
    Check(!Mcp::HasPeerName() && !Mcp::ReadAndParsePacket(), "never opened");
    OpenRealm();
    Same(Mcp::GetD2GSJoinResult(), 0, "startup");
    Check(Mcp::HasPeerName(), "open");

    Mcp::SendCharList2();
    Check(Pump([] { return Mcp::GetCharListPacket() != nullptr; }), "the characters");

    const std::vector<Hero19> aHeroes = Heroes19((const uint8_t*)Mcp::GetCharListPacket());
    Same(aHeroes.size(), 4, "heroes");
    auto Has = [&](const char* szName, int nClass, int nLevel) {
        for (const Hero19& t : aHeroes) {
            if (t.sName == szName) return t.nClass == nClass && t.nLevel == nLevel;
        }
        return false;
    };
    Check(Has("Hexer", 8, 42), "Hexer is a Warlock of level 42");
    Check(Has("Stubby", 2, 30), "Stubby is a Sorceress of level 30");

    Mcp::SetCharLogonSuccess(0);
    Mcp::SendCharLogonThunk((char*)"Stubby");
    Check(Pump([] { return Mcp::GetCharLogonSuccess(); }), "a hero is chosen");
    Same(Mcp::GetD2GSJoinResult(), 0, "and taken");

    static int nEntries;
    Mcp::SetGameListCallbacks([](uint32_t, uint32_t, uint32_t, uint8_t, void*) { ++nEntries; }, nullptr);
    Mcp::SendRequestLadderData(1, 7);
    Check(Pump([] { return nEntries == 1; }), "an empty ladder");
    // A full ladder: one entry of 12 + 17 bytes, 2387 of 12, and 7 bytes that are no entry.
    nEntries = 0;
    for (uint32_t nAt = 0; nAt < 28680;) {
        const uint32_t nPart = 28680 - nAt < 1000 ? 28680 - nAt : 1000;
        Bytes a = RealmFrame(0x11, Out().U8(1).U16(28680).U16(nPart).U16(nAt).Fill(nPart));
        if (!nAt) a[8 + 4] = 1, a[8 + 8] = 5;
        Mcp::HandleIncomingPacket((char*)a.data(), (uint32_t)a.size());
        nAt += nPart;
    }
    Same(nEntries, 2388, "a full ladder's entries");
    Mcp::SetGameListCallbacks(nullptr, nullptr);
    Mcp::SendRequestLadderData(1, 8);

    char szSearch[64] = "";
    Mcp::SendGameList(szSearch, 9);
    Check(Pump([] { return Mcp::GetD2GSJoinResult() == 0x33; }), "the games up to their end");

    Mcp::SendJoinGame((char*)"stub", (char*)"", 10);
    Check(Pump([] { return Mcp::GetD2GSRequestId() == 10; }), "joined");
    Same(Mcp::GetD2GSJoinResult(), 0, "without a refusal");
    Check(Mcp::GetD2GSConnectIp()[0] != 0, "the address that nobody dials");
    Check(Mcp::GetD2GSGameToken() != 0, "a token");

    Mcp::SendJoinGame((char*)"locked", (char*)"no", 11);
    Check(Pump([] { return Mcp::GetD2GSRequestId() == 11; }), "the wrong password");
    Same(Mcp::GetD2GSJoinResult(), 0x29, "is refused");

    Mcp::FreeMCP();
    Mcp::FreeMCP();
    Check(!Mcp::HasPeerName(), "closed");
    Same(McpRealm::EndReason(), 0, "without a reason");
    OpenRealm();
    Check(Mcp::HasPeerName(), "and open again, as after a game");
    OpenRealm();
    Check(Mcp::HasPeerName(), "also without a close before it");
}

void NoRealm() {
    SignIn("delay=1 realm=UNAVAILABLE");
    OpenRealm();
    Same(Mcp::GetD2GSJoinResult(), 2, "refused: no connection");
    Same(McpRealm::EndReason(), XP_REASON_UNAVAILABLE, "its reason");
    Check(!Mcp::HasPeerName() && !Mcp::ReadAndParsePacket(), "not open");

    SignIn("delay=1 limit=200 hang=realm");
    OpenRealm();
    Same(Mcp::GetD2GSJoinResult(), 2, "no answer: no connection");
    Same(McpRealm::EndReason(), XP_REASON_NO_ANSWER, "its reason");

    SignIn("delay=1 mcp01=0x7e");
    OpenRealm();
    Same(Mcp::GetD2GSJoinResult(), 0x7e, "the realm's own no");

    SignIn("delay=1 limit=20000 hang=realm");
    void* p = BnSend::SendLogonRealmEx((char*)"Stub", (char*)"password");
    if (p) Mcp::MCPConnectCreateThread((uint32_t*)((char*)p + 4));
    const DWORD nStart = GetTickCount();
    Sleep(50);
    Mcp::FreeMCP();
    Check(GetTickCount() - nStart < 1000, "a cancel does not wait for the realm");
}

void RealmEnds() {
    auto Ends = [](const char* sz, int nReason, uint32_t nDetail, const std::function<void()>& fnEnd) {
        const std::string s = sz;
        Mcp::SendJoinGame((char*)"nothing", (char*)"", 21);
        Pump([] { return Mcp::GetD2GSRequestId() == 21; });
        Mcp::SetD2GSJoinResult(0);
        nMcpPacketSequence = 22;
        fnEnd();
        Check(Pump([] { return Mcp::GetD2GSRequestId() == 22; }), s + ": the waiting window hears of it");
        Same(Mcp::GetD2GSJoinResult(), 2, s + ": as no connection");
        Check(Mcp::HasPeerName(), s + ": once more, for the loop that looks for it first");
        Check(!Mcp::ReadAndParsePacket() && !Mcp::HasPeerName(), s + ": and then it is gone");
        Mcp::SendJoinGame((char*)"late", (char*)"", 23);
        Check(Pump([] { return Mcp::GetD2GSRequestId() == 23; }) && Mcp::GetD2GSJoinResult() == 2 && Mcp::HasPeerName(), s + ": a later wish fails too");
        Check(!Mcp::ReadAndParsePacket() && !Mcp::HasPeerName(), s + ": once");
        uint32_t nGot = 0;
        Same(McpRealm::EndReason(&nGot), nReason, s + ": the reason");
        Same(nGot, nDetail, s + ": the detail");
        Mcp::FreeMCP();
        Same(McpRealm::EndReason(), nReason, s + ": also after FreeMCP");
    };
    SignIn("delay=1 drop_realm=400:LOST");
    OpenRealm();
    Ends("the realm goes", XP_REASON_LOST, 0, [] {});
    for (uint8_t nId : {(uint8_t)0x0e, (uint8_t)0x04, (uint8_t)0x06, (uint8_t)0x11, (uint8_t)0x19}) {
        SignIn();
        OpenRealm();
        Ends("a broken message", XP_REASON_PROTOCOL, nId, [&] { Give(XP_CHANNEL_REALM, RealmFrame(nId, Out().Fill(5, 0xff))); });
    }
}

// Each message of ToMCP.cpp goes to the realm and none to the socket.
void EverySend() {
    SignIn();
    OpenRealm();
    char szText[64] = "Stubby";
    int anStart[0x148 / 4] = {1};
    mcp0x03data tGame{};
    int32_t nStart = 0;
    const std::pair<uint8_t, std::function<void()>> aSends[] = {
        {0x01, [&] { nStart = Mcp::SendStartUp(anStart); }},
        {0x02, [&] { Mcp::SendCharCreate2(szText, 1, 0x20); }},
        {0x03, [&] { Mcp::SendCreateGame(&tGame, 1); }},
        {0x04, [&] { Mcp::SendJoinGame(szText, szText, 1); }},
        {0x05, [&] { Mcp::SendGameList(szText, 1); }},
        {0x06, [&] { Mcp::SendGameInfo(szText, 1); }},
        {0x07, [&] { Mcp::SendCharLogon(szText); }},
        {0x08, [&] { Mcp::SendUnknown1(szText, 1); }},
        {0x09, [&] { Mcp::SendUnknown2(szText, 1); }},
        {0x0a, [&] { Mcp::SendCharDelete(szText, 1); }},
        {0x0b, [&] { Mcp::SendUnknown3(szText, szText); }},
        {0x0c, [&] { Mcp::SendUnknown4(szText); }},
        {0x0d, [] { Mcp::SendUnknown5(); }},
        {0x0f, [] { Mcp::SendUnknown6(); }},
        {0x10, [] { Mcp::SendUnknown7(); }},
        {0x11, [] { Mcp::SendRequestLadderData(1, 1); }},
        {0x12, [] { Mcp::SendMotd(); }},
        {0x13, [] { Mcp::SendCancelGameCreate(); }},
        {0x16, [&] { Mcp::SendCharRank(szText, 1, 2); }},
        {0x18, [&] { Mcp::SendCharUpgrade(szText); }},
        {0x19, [] { Check(Mcp::SendCharList2(), "the characters are asked for"); }},
    };
    Same(std::size(aSends), 21, "messages");
    for (const auto& [nId, fnSend] : aSends) {
        {
            std::lock_guard<std::mutex> tLock(g_tSent);
            g_aSent.clear();
        }
        fnSend();
        std::lock_guard<std::mutex> tLock(g_tSent);
        const std::string s = "message " + std::to_string(nId);
        Same(g_aSent.size(), 1, s + " is sent once");
        if (g_aSent.size() != 1) continue;
        Same(g_aSent[0].first, XP_CHANNEL_REALM, s + " to the realm");
        Same(g_aSent[0].second[0], nId, s + " as itself");
    }
    Check(nStart > 0x41, "the size of the first message");
    Same(g_nSocketSends.load(), 0, "messages for the socket");
    Mcp::FreeMCP();
    Check(!Mcp::SendCharList2(), "without a connection the characters are not asked for");
    D2Net::SRC::RealmLink::SetActive(false);
    Mcp::SendMotd();
    Same(g_nSocketSends.load(), 1, "without the realm the socket gets it");
}

// Whatever would reach Battle.net. The second time without the realm, to see that the counter works.
void NoNetwork() {
    auto All = [] {
        CloseHandle(BnSend::ConnectingToBattleNet());
        BnDownload::InitiateFileDownload(0, 0, 0, 0, nullptr, (char*)"icons.bni", nullptr);
        BnSend::SendTextLine((char*)"x");
        Sleep(300);
    };
    SignIn();
    All();
    uint8_t aPatch[8] = {1};
    Same(BnDownload::InitiatePatchDownload(aPatch, sizeof(aPatch)), 0, "no patch");
    OpenRealm();
    Same(g_nNetCalls.load(), 0, "calls to the network with the realm");
    Mcp::FreeMCP();
    BnSend::Disconnect();
    D2Net::SRC::RealmLink::SetActive(false);
    uint32_t aState[0x148 / 4] = {1, 0, 1, 0, 0x010012c6, 0xe117};
    Mcp::MCPConnectCreateThread(aState);
    Check(Until([] { return g_nNetCalls > 0; }), "without the realm the counter counts");
}

// What the title calls: the session is over, and what is played after it opens no channel of the realm.
void SessionEnds() {
    namespace RB = D2Launch::Src::RealmBackend;
    namespace Client = D2Net::SRC::Client;
    static D2IniConfigStrc tIni{};
    D2Launch::MainMenus::D2IniData_launcher = &tIni;
    D2Launch::Launcher::gpBNetCallbacks = Bnclient::GetCallbacks();
    RB::SetEngineLink({nullptr, D2Launch::Launcher::DisconnectFromBnet});
    SignIn();
    OpenRealm();
    Check(RB::ActiveBackend().OpenSession(), "the menus' session");
    Same(Info(XP_CHANNEL_REALM).state, XP_STATE_OPEN, "REALM before the end");
    Check(D2Net::SRC::RealmLink::IsActive(), "the flag before the end");
    D2Launch::Src::RealmScreens::EndSession();
    Check(!D2Net::SRC::RealmLink::IsActive(), "the flag is off");
    Check(!BnSend::IsSocketConnected() && !Mcp::HasPeerName(), "the engine let go of both");
    const int32_t aChannels[] = {XP_CHANNEL_BNET, XP_CHANNEL_REALM, XP_CHANNEL_GAME};
    for (int32_t n : aChannels) Same(Info(n).state, XP_STATE_CLOSED, "channel " + std::to_string(n) + " after the end");
    D2Launch::Src::RealmScreens::EndSession();

    // The library open again: a channel that something opens would show.
    OpenLibrary();
    uint32_t aBefore[3];
    for (int i = 0; i < 3; ++i) aBefore[i] = Info(aChannels[i]).opened;
    Same(g_nNetCalls.load(), 0, "calls to the network so far");
    Client::ConnectToServer(CONNECTIONTYPE_SINGLEPLAYER, nullptr);
    Check(!D2Net::SRC::RealmGame::IsOurs(), "single player is not the realm's");
    Client::ShutdownConnection();
    Same(g_nNetCalls.load(), 0, "calls to the network in single player");
    // As a guest of a Wi-Fi game does: a socket, refused here.
    Client::ConnectToServer(CONNECTIONTYPE_SERVER, (char*)"127.0.0.1");
    Check(!D2Net::SRC::RealmGame::IsOurs(), "a game by address is not the realm's");
    Check(Until([] { return g_nNetCalls > 0; }), "it asks for a socket");
    Client::ShutdownConnection();
    for (int i = 0; i < 3; ++i) {
        Same(Info(aChannels[i]).opened, aBefore[i], "openings of channel " + std::to_string(aChannels[i]));
        Same(Info(aChannels[i]).state, XP_STATE_CLOSED, "channel " + std::to_string(aChannels[i]) + " afterwards");
    }
}

// Random numbers of 32 bits.
struct Random {
    std::mt19937 t;
    explicit Random(uint32_t n) : t(n) {}
    uint32_t operator()() { return (uint32_t)t(); }
};

uint32_t Pick(Random& r, uint32_t n) { return n ? r() % n : 0; }

std::string AnyText(Random& r) {
    static const size_t aLengths[] = {0, 1, 4, 14, 15, 16, 30, 31, 32, 33, 48, 49, 50, 51, 254, 255, 256, 270, 1022, 1023, 1024};
    std::string s(Pick(r, 4) ? aLengths[Pick(r, 12)] : aLengths[Pick(r, 21)], 0);
    for (char& c : s) c = Pick(r, 6) ? (char)('a' + Pick(r, 26)) : (char)(1 + Pick(r, 255));
    if (!Pick(r, 4)) s = "PX2D" + s;
    if (!Pick(r, 6)) s = Hero(Pick(r, 34), Pick(r, 18), 30 + Pick(r, 6), (char)(1 + Pick(r, 9)));
    return s;
}

void AnyNumbers(Random& r, Out& o, int n) {
    static const uint32_t aNumbers[] = {0, 1, 2, 3, 7, 8, 16, 17, 64, 127, 128, 255, 256, 511, 512, 28680, 28681, 0x7fff, 0x8000, 0xffff, 0xfffffffe, 0xffffffff};
    while (n-- > 0) {
        const uint32_t nValue = Pick(r, 2) ? aNumbers[Pick(r, 22)] : Pick(r, 9);
        const uint32_t nWide = Pick(r, 3);
        nWide == 0 ? o.U8(nValue) : nWide == 1 ? o.U16(nValue) : o.U32(nValue);
    }
}

Bytes Shake(Random& r, Bytes a, size_t nMost) {
    for (uint32_t n = Pick(r, 3) ? 0 : Pick(r, 6); n && !a.empty(); --n) a[Pick(r, (uint32_t)a.size())] = (uint8_t)r();
    if (!Pick(r, 5) && !a.empty()) a.resize(Pick(r, (uint32_t)a.size() + 1));
    if (a.size() > nMost) a.resize(nMost);
    return a;
}

Bytes AnyBnet(Random& r) {
    static const uint8_t aIds[] = {0x0a, 0x0b, 0x0f, 0x0f, 0x0f, 0x1c, 0x26, 0x3e, 0x40, 0x46, 0x46};
    const uint8_t nId = Pick(r, 12) ? aIds[Pick(r, 11)] : (uint8_t)r();
    Out o;
    uint32_t nTexts = Pick(r, 5);
    switch (nId) {
    case 0x0f: o.U32(Pick(r, 20)).Fill(20, (uint8_t)r()); nTexts = 2; break;
    case 0x26: nTexts = Pick(r, 6); o.U32(1).U32(Pick(r, 6) ? nTexts : r()).U32(Pick(r, 3)); break;
    case 0x3e: o.Fill(Pick(r, 4) ? 0x48 : Pick(r, 0x60), (uint8_t)r()); nTexts = 1; break;
    case 0x40: o.U32(0).U32(Pick(r, 6) ? nTexts : r()); break;
    case 0x46: o.U8(Pick(r, 6) ? nTexts : r()).Fill(12, 1); break;
    case 0x0a: nTexts = 3; break;
    case 0x0b: break;
    default: AnyNumbers(r, o, (int)Pick(r, 4));
    }
    for (uint32_t i = 0; i < nTexts; ++i) {
        if (nId == 0x40 || nId == 0x46) o.U32(i);
        o.Text(AnyText(r));
        if (nId == 0x40) o.Text(AnyText(r));
    }
    if (nId == 0x0b) o.U8(0);
    Bytes a = Bnet(nId, {Shake(r, o.a, XP_MAX_BNET_FRAME - 4)});
    if (!Pick(r, 50)) a[Pick(r, 4)] = (uint8_t)r();
    return a;
}

Bytes AnyRealm(Random& r) {
    const uint8_t nId = Pick(r, 20) ? (uint8_t)(1 + Pick(r, 0x19)) : (uint8_t)r();
    Out o;
    switch (nId) {
    case 0x05:
        o.U16(Pick(r, 2)).U32(r()).U8(r()).U32(Pick(r, 4) ? 4 : 0xfffffffe + Pick(r, 2)).Text(AnyText(r)).Text(AnyText(r));
        break;
    case 0x06: {
        const uint32_t n = Pick(r, 18);
        o.U16(Pick(r, 2)).U32(Pick(r, 4) ? 4 : r()).U32(r()).U8(1).U8(2).U8(3).U8(n).Fill(32, (uint8_t)r()).Text(AnyText(r));
        for (uint32_t i = 0; i < n; ++i) o.Text(X(Pick(r, 60) ? 1 + Pick(r, 15) : 16));
        break;
    }
    case 0x11: {
        const uint32_t nPart = Pick(r, 900), nOffset = Pick(r, 28680);
        o.U8(r()).U16(Pick(r, 4) ? nPart + nOffset : r()).U16(nPart).U16(nOffset).Fill(nPart, Pick(r, 2) ? 0 : (uint8_t)r());
        break;
    }
    case 0x17: case 0x19: {
        const uint32_t n = Pick(r, 9);
        o.U16(8).U16(n).U16(0).U16(Pick(r, 8) ? n : r());
        for (uint32_t i = 0; i < n; ++i) {
            if (nId == 0x19) o.U32(0);
            o.Text(X(Pick(r, 40) ? 1 + Pick(r, 15) : 16)).Text(std::string(Pick(r, 40) ? 33 + Pick(r, 5) : 32, (char)(1 + Pick(r, Pick(r, 9) ? 8 : 9))));
        }
        break;
    }
    case 0x12: o.U8(0).Text(AnyText(r)); break;
    default: AnyNumbers(r, o, (int)Pick(r, 9));
    }
    Bytes a = Shake(r, RealmFrame(nId, o), XP_MAX_REALM_FRAME);
    if (a.empty()) a.push_back(nId);
    return a;
}

void EmptyQueue() {
    int nEvent = 0;
    char aEvent[0x120];
    for (uint32_t n; (n = DequeueMessage(&nEvent, aEvent)) != 0;) {
        if (n > 24) Check(memchr(aEvent + 24, 0, n - 24) && !aEvent[n - 1], "an event's texts end inside it");
    }
}

// Each frame through its check and, if that lets it pass, into the engine's own handler.
void FuzzHandlers(uint32_t nSeed, int nSeconds) {
    Init();
    _net_sid::InitProtocolState();
    Random r(nSeed);
    long aCount[2][3] = {};
    const DWORD nEnd = GetTickCount() + nSeconds * 1000;
    Mcp::SetGameListCallbacks([](uint32_t, uint32_t, uint32_t, uint8_t, void*) {}, [] {});
    Mcp::SetMessageCallback([](uint32_t, uint32_t n, void* p) { Check(!n || memchr(p, 0, n), "the message ends"); });
    while (GetTickCount() < nEnd && !g_nFailed) {
        for (int i = 0; i < 200; ++i) {
            const bool bRealm = i & 1;
            Bytes a = bRealm ? AnyRealm(r) : AnyBnet(r);
            const int e = bRealm ? Judge(McpRealm::CheckFrame, a) : Judge(BnRealm::CheckFrame, a);
            ++aCount[bRealm][e];
            if (e != kUse) continue;
            Bytes aOnce = a;
            Same(bRealm ? Judge(McpRealm::CheckFrame, aOnce) : Judge(BnRealm::CheckFrame, aOnce), kUse, "what passed passes again");
            Check(aOnce == a, "and is not changed again");
            char* p = (char*)malloc(a.size());
            memcpy(p, a.data(), a.size());
            nMcpPacketSequence = (uint16_t)Pick(r, 2);
            if (bRealm) {
                if (a[0] == 0x01) Mcp::SocketCallbackDispatch((uint8_t*)p, (int)a.size(), nullptr);
                else Mcp::HandleIncomingPacket(p, (uint32_t)a.size());
            } else {
                _net_sid::IncomingPacketHandler(a[1], p + 4, (uint32_t)a.size() - 4);
            }
            free(p);
            if (!bRealm && a[1] == 0x26) {
                char aText[6][65];
                char* apTexts[6] = {aText[0], aText[1], aText[2], aText[3], aText[4], aText[5]};
                int anMost[6] = {64, 64, 64, 64, 64, 64};
                for (int nKeys = 0; nKeys < 6; ++nKeys) BnSend::GetStoredReadUserData(nKeys, (int)Pick(r, 3), apTexts, anMost);
            }
        }
        EmptyQueue();
        BnSend::SendNewsInfo(nullptr, nullptr);
        if (!Pick(r, 4)) BnSend::NewsShutdown();
    }
    printf("     seed %u: BNET %ld used, %ld dropped, %ld broken; REALM %ld used, %ld dropped, %ld broken\n", nSeed, aCount[0][0],
           aCount[0][1], aCount[0][2], aCount[1][0], aCount[1][1], aCount[1][2]);
    for (auto& an : aCount) Check(an[kUse] > 1000 && an[kDrop] > 10 && an[kBroken] > 100, "frames of every kind");
}

// The same frames through the open channels, with a new sign-in after each end.
void FuzzChannels(uint32_t nSeed, int nSeconds) {
    Random r(nSeed);
    long nSessions = 0, nFrames = 0;
    const DWORD nEnd = GetTickCount() + nSeconds * 1000;
    while (GetTickCount() < nEnd && !g_nFailed) {
        SignIn();
        OpenRealm();
        ++nSessions;
        for (int i = 0; i < 400 && (BnRealm::IsRunning() || Mcp::HasPeerName()); ++i) {
            const bool bRealm = i & 1;
            const Bytes a = bRealm ? AnyRealm(r) : AnyBnet(r);
            nFrames += xp_stub_receive(bRealm ? XP_CHANNEL_REALM : XP_CHANNEL_BNET, a.data(), (uint32_t)a.size()) == XP_OK;
            Mcp::ReadAndParsePacket();
            if (!Pick(r, 8)) EmptyQueue();
            if (!Pick(r, 8)) BnSend::NewsShutdown(), BnSend::SendNewsInfo(nullptr, nullptr);
        }
        const int nBnet = BnRealm::EndReason(), nRealm = McpRealm::EndReason();
        Check(!nBnet || nBnet == XP_REASON_PROTOCOL || nBnet == XP_REASON_TOO_SLOW, "BNET's reason " + std::to_string(nBnet));
        Check(!nRealm || nRealm == XP_REASON_PROTOCOL || nRealm == XP_REASON_CLOSED || nRealm == nBnet || nRealm == XP_REASON_LOST,
              "REALM's reason " + std::to_string(nRealm));
        Mcp::FreeMCP();
        BnSend::Disconnect();
    }
    printf("     seed %u: %ld sessions, %ld frames\n", nSeed, nSessions, nFrames);
    Check(nSessions > 3, "several sessions");
}

int Refused() {
    ++g_nNetCalls;
    errno = ENETUNREACH;
    return -1;
}

}  // namespace

extern "C" {
int32_t __real_xp_send(int32_t nChannel, const uint8_t* pFrame, uint32_t nSize) noexcept;
int32_t __wrap_xp_send(int32_t nChannel, const uint8_t* pFrame, uint32_t nSize) noexcept {
    {
        std::lock_guard<std::mutex> tLock(g_tSent);
        g_aSent.emplace_back(nChannel, Bytes(pFrame, pFrame + nSize));
    }
    return __real_xp_send(nChannel, pFrame, nSize);
}
int32_t __real__ZN3Fog3Src10D2QSSocket7MCPSendEP14D2QSSocketStrcPct(void*, char*, uint16_t);
int32_t __wrap__ZN3Fog3Src10D2QSSocket7MCPSendEP14D2QSSocketStrcPct(void* pSocket, char* pBytes, uint16_t nSize) {
    ++g_nSocketSends;
    return __real__ZN3Fog3Src10D2QSSocket7MCPSendEP14D2QSSocketStrcPct(pSocket, pBytes, nSize);
}
int __wrap_socket(int, int, int) { return Refused(); }
int __wrap_connect(int, const void*, uint32_t) { return Refused(); }
ssize_t __wrap_sendto(int, const void*, size_t, int, const void*, uint32_t) { return Refused(); }
int __wrap_getaddrinfo(const char*, const char*, const void*, void**) { return Refused(), -2; }
uint16_t* __wrap__ZN6D2Lang8StrTable8strtable15GetLocaleStringEt(uint16_t) {
    static uint16_t wsz[] = {'b', 'a', 'd', 0};
    return wsz;
}
void* __wrap_gethostbyname(const char*) { return Refused(), nullptr; }
void __wrap_D2CRASH_ReportHalt(int nLine, void*) {
    fprintf(stderr, "  the engine halts at line %d in %s\n", nLine, g_szCase);
    void* ap[16];
    backtrace_symbols_fd(ap, backtrace(ap, 16), 2);
    fflush(nullptr);
    _exit(3);
}
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc > 2 && !strcmp(argv[1], "fuzz")) {
        const int nEach = atoi(argv[2]);
        Case("handlers, seed 1", [&] { FuzzHandlers(1, nEach); });
        Case("handlers, seed 2", [&] { FuzzHandlers(2, nEach); });
        Case("channels, seed 3", [&] { FuzzChannels(3, nEach); });
        Case("channels, seed 4", [&] { FuzzChannels(4, nEach); });
    } else {
        Case("the rules for BNET", BnetRules);
        Case("the rules for REALM", RealmRules);
        Case("starting the reader", Starting);
        Case("messages and answers", Talking);
        Case("BNET ends", Ending);
        Case("a list that nobody waits for", Unasked);
        Case("characters and games", Lobby);
        Case("every message to the realm", EverySend);
        Case("no REALM", NoRealm);
        Case("REALM ends", RealmEnds);
        Case("no network", NoNetwork);
        Case("the end of the session", SessionEnds);
    }
    return Results();
}
