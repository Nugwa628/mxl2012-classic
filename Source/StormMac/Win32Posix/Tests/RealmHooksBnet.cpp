// The engine's chat server and realm server connections over the realm library, against the scripted one. No game files.
//   (no argument)    every rule at and beyond its edge, each phase and its end.
//   fuzz SECONDS     made-up frames for both channels, from fixed seeds.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <dirent.h>
#include <execinfo.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "Source/Bnclient/BnDownload.h"
#include "Source/Bnclient/BnMessQueue.h"
#include "Source/Bnclient/BnRealm.h"
#include "Source/Bnclient/BnSend.h"
#include "Source/Bnclient/BnSend.data.h"
#include "Source/Bnclient/Bnclient.h"
#include "Source/Bnclient/net_sid.h"
#include "Source/D2Client/D2ControlStrc.h"
#include "Source/D2Client/D2IniConfigStrc.h"
#include "Source/D2Client/mcp0x03data.h"
#include "Source/D2Launch/D2Launch.globals.h"
#include "Source/D2Launch/Launcher.h"
#include "Source/D2Launch/Src/RealmBackend.h"
#include "Source/D2Launch/Src/CharSel.h"
#include "Source/D2Launch/Src/MainMenus.h"
#include "Source/D2Launch/Src/RealmScreens.h"
#include "Source/D2Launch/Src/RealmWords.h"
#include "Source/D2Launch/Src/WarlockUnlock.h"
#include "Source/D2Launch/D2Launch.h"
#include "Source/D2Multi/D2Multi.globals.h"
#include "Source/D2Multi/D2Multi.h"
#include "Source/D2Multi/OOGUtilities.data.h"
#include "Source/D2Multi/OOGUtilities.h"
#include "Source/D2Multi/Src/ChatDlg.data.h"
#include "Source/D2Multi/Src/ChatDlg.h"
#include "Source/D2Multi/Src/ComCallback.h"
#include "Source/D2MCPClient/Src/McpConnect.h"
#include "Source/D2MCPClient/Src/McpConnect.data.h"
#include "Source/D2MCPClient/Src/McpRealm.h"
#include "Source/D2Net/Src/Client.h"
#include "Source/D2Net/Src/RealmGame.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/D2Win/D2WinEditBox.h"
#include "Source/D2Win/Src/D2WinMain.h"
#include "Source/Fog/Fog.h"
#include "Source/Fog/Src/Safesock.h"
#include "Source/globals/globals.h"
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
std::map<std::pair<int, int>, std::string> g_aCells;  // the texts of the ladder, by row and column
std::vector<std::pair<int32_t, Bytes>> g_aSent;  // what went to xp_send, with its channel
std::function<void()> g_fnPump;  // what happens while a window waits
std::vector<std::string> g_aShown;  // every text given to a box
std::vector<std::string> g_aAnsi;  // every plain text given to a text box
std::vector<std::pair<uint32_t, int32_t>> g_aFigures;  // figure and mode of every hero picture
std::vector<uint16_t> g_aEngineTexts;  // the engine's own texts that were asked for
std::atomic<int> g_nEndAt{0};  // at which question for REALM's connection it is closed
std::atomic<int> g_nRefuseLogon{0}, g_nNoRealms{0};  // how many answers 0x3E become a refusal, how many 0x40 an empty list
bool g_bRunPumps, g_bLoopLeft;  // windows wait as the engine's loop does, not only in g_fnPump
int g_nEndless, g_nTitles, g_nExpansion = -1;  // waits without an end; ways to the title; -1: as it is
int g_nShownText;  // the length of the text last given to a text box
long g_nCutNames;  // how often there were more names than fit in their line
char g_szFolder[] = "/tmp/realm-hooks-XXXXXX";
// What the test does to the library, by channel: a result in place of the next one, and another opening behind the engine's back.
std::atomic<int32_t> g_anRecv[8], g_anSend[8];
std::atomic<uint32_t> g_anOtherOpening[8], g_anOpenWithNext[8];
std::atomic<int> g_nOpenAfterNext{0};  // BNET: at which question after the next frame another opening is there
std::atomic<bool> g_bWatchHold{false}, g_bHeld{false};
int g_nChecks, g_nFailed;
const char* g_szCase = "";
std::vector<void*> g_aUsers, g_aNameNodes;  // what ComCallback allocates for its two lists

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
    xp_credentials t{};
    t.struct_size = sizeof(t);
    t.reserved = 0;
    t.account = "Tester";
    t.password = "secret123";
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
const char* g_szOnly;  // the one case to run, or null for all

// Side by side, each in a process of its own.
void Case(const char* szName, const std::function<void()>& fn) {
    if (g_szOnly && strcmp(g_szOnly, szName)) return;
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
    BnetRule("0F text of 255", Bnet(0x0f, Event(5, "abc", X(255))), kUse);
    BnetRule("0F text of 256", Bnet(0x0f, Event(5, "abc", X(256))), kUse, 4 + 24 + 4 + 256);
    BnetRule("0F longest name and text", Bnet(0x0f, Event(5, X(49), X(256))), kUse, 4 + 0x120);
    BnetRule("0F whisper sent", Bnet(0x0f, Event(4, "a", "hi")), kUse);
    BnetRule("0F whisper sent to nobody", Bnet(0x0f, Event(4, "", "hi")), kDrop);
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
        BnetRule("0F hero, class 1", Bnet(0x0f, Event(nEvent, "a", Hero(4, 4, 33, 1))), kUse);
        BnetRule("0F hero, class 0", Bnet(0x0f, Event(nEvent, "a", Hero(4, 4, 33, 0))), kUse, nCut);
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
    g_nNewsMaxCacheSize.nCount = 0xff - 5;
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
    RealmRule("11", Ladder(28672, 100, 28572, 100), kUse);
    RealmRule("11 shorter than a head", Ladder(11, 11, 0, 11), kBroken);
    RealmRule("11 a head", Ladder(12, 12, 0, 12), kUse);
    RealmRule("11 none", Ladder(0, 0, 0, 0), kUse);
    RealmRule("11 total 28673", Ladder(28673, 100, 0, 100), kBroken);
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
        RealmRule("class 0", Heroes(1, 1, 5, 33, 0), kBroken);
        RealmRule("class 0 and enough behind it", Heroes(1, 1, 5, 80, 0), kBroken);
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

void EmptyQueue() {
    int nEvent = 0;
    char aEvent[0x120];
    for (uint32_t n; (n = DequeueMessage(&nEvent, aEvent)) != 0;) {
        if (n > 24) Check(memchr(aEvent + 24, 0, n - 24) && !aEvent[n - 1], "an event's texts end inside it");
    }
}

// Groups of a ladder as the realm sends them.
struct Ladder : Out {
    Ladder& Group(uint32_t nRank, uint32_t nEntries, uint32_t nName) { return U32(nRank).U32(nEntries).U32(nName), *this; }
    Ladder& Hero(uint32_t nStats, const std::string& sName, uint32_t nName) {
        Fill(8, 9).U32(nStats);
        a.insert(a.end(), sName.begin(), sName.end());
        return Fill(nName - sName.size()), *this;
    }
};

struct Shown {
    int nCalls, nEntries, nLast;
    std::string sNames;
} g_tShown;

// Reads what ChatDlg's HandleChatListClick reads.
void __fastcall ShowLadder(uint32_t nRank, uint32_t nEntries, uint32_t nName, uint8_t, void* p) {
    static const char* const aszClasses[8] = {"ama", "sor", "nec", "pal", "bar", "dru", "asn", "war"};
    ++g_tShown.nCalls;
    Check((int32_t)nRank >= 0, "a rank is a row");
    for (const char* pEntry = (const char*)p; nEntries--; pEntry += nName + 12) {
        ++g_tShown.nEntries;
        const uint32_t nClass = *(const uint32_t*)(pEntry + 8) & 0xf;
        Check(nClass < 8, "a class with a name");
        Check(strnlen(pEntry + 12, nName) < nName, "a name with an end");
        if (nClass < 8) g_tShown.nLast = aszClasses[nClass][0];
        if (g_tShown.sNames.size() < 99) g_tShown.sNames += std::string(pEntry + 12, strnlen(pEntry + 12, nName)) + ",";
    }
}

struct Part {
    uint32_t nOffset, nSize;
};

// The parts of a list to the realm's channel, up to what the engine makes of them.
void GiveLadder(const Out& t, std::vector<Part> aParts = {}, uint8_t nFlag = 1) {
    if (aParts.empty()) {
        for (uint32_t n = 0; n < t.a.size(); n += 1000) aParts.push_back({n, std::min<uint32_t>(1000, (uint32_t)t.a.size() - n)});
    }
    for (const Part& tPart : aParts) {
        Out o;
        o.U8(nFlag).U16((uint32_t)t.a.size()).U16(tPart.nSize).U16(tPart.nOffset);
        o.a.insert(o.a.end(), t.a.begin() + tPart.nOffset, t.a.begin() + tPart.nOffset + tPart.nSize);
        Give(XP_CHANNEL_REALM, RealmFrame(0x11, o));
    }
}

void LadderLists() {
    SignIn();
    Mcp::SetGameListCallbacks(ShowLadder, nullptr);
    auto Shows = [](const char* sz, const Out& t, int nCalls, int nEntries, const std::vector<Part>& aParts = {}) {
        if (!Mcp::HasPeerName()) OpenRealm();
        g_tShown = {};
        GiveLadder(t, aParts);
        Check(Pump([&] { return g_tShown.nCalls >= nCalls || !Mcp::HasPeerName(); }), sz);
        Same(g_tShown.nCalls, nCalls, std::string(sz) + ": groups");
        Same(g_tShown.nEntries, nEntries, std::string(sz) + ": entries");
        Check(Mcp::HasPeerName(), std::string(sz) + ": the connection goes on");
    };
    auto Refuses = [](const char* sz, const Out& t, const std::vector<Part>& aParts = {}) {
        if (!Mcp::HasPeerName()) OpenRealm();
        g_tShown = {};
        GiveLadder(t, aParts);
        Check(Pump([] { return !Mcp::HasPeerName() || g_tShown.nCalls; }), std::string(sz) + " ends the connection");
        uint32_t nDetail = 0;
        Same(McpRealm::EndReason(&nDetail), XP_REASON_PROTOCOL, std::string(sz) + ": the reason");
        Same(nDetail, 0x11, std::string(sz) + ": the message");
        Same(g_tShown.nCalls, 0, std::string(sz) + ": the engine sees nothing");
        Mcp::FreeMCP();
    };
    Shows("one hero", Ladder().Group(0, 1, 16).Hero(0x630006, X(15), 16), 1, 1);
    Same(g_tShown.nLast, 'a', "an Assassin");
    Check(g_tShown.sNames == X(15) + ",", "with the whole name");
    Shows("a Warlock", Ladder().Group(0, 2, 16).Hero(6, "a", 16).Hero(0x630067, "b", 16), 1, 2);
    Same(g_tShown.nLast, 'w', "the Warlock");
    Shows("the last rank", Ladder().Group(2000, 1, 1).Hero(0, "", 1), 1, 1);
    Shows("not on the ladder", Ladder().Group(0, 0, 0), 1, 0);
    Shows("bytes behind the last group", Out(Ladder().Group(0, 1, 2).Hero(1, "a", 2).Fill(11)), 1, 1);
    Ladder tMost;
    for (int i = 0; i < 3; ++i) {
        tMost.Group(0, 256, 16);
        for (int n = 0; n < 256; ++n) tMost.Hero(6, X(15), 16);
    }
    const uint32_t nLast = (28672 - (uint32_t)tMost.a.size() - 12) / 28;
    tMost.Group(768, nLast, 16);
    for (uint32_t n = 0; n < nLast; ++n) tMost.Hero(6, X(15), 16);
    tMost.Fill(28672 - tMost.a.size());
    static const uint8_t aModule[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    memcpy(gMCPGameListBuffer + 28672, aModule, 8);
    Shows("a full ladder", tMost, 4, 768 + (int)nLast);
    Check(!memcmp(gMCPGameListBuffer + 28672, aModule, 8), "the client's module handle behind it stays");
    Shows("an empty ladder", Out(), 0, 0);

    const Out tTwo = Ladder().Group(0, 2, 4).Hero(1, "abc", 4).Hero(2, "def", 4);  // 44 bytes
    Shows("in parts", tTwo, 1, 2, {{0, 12}, {12, 20}, {32, 12}});
    Shows("begun anew", tTwo, 1, 2, {{0, 12}, {12, 10}, {0, 40}, {40, 4}});
    Refuses("the last part alone", tTwo, {{12, 32}});
    Refuses("a hole", tTwo, {{0, 12}, {13, 31}});
    Refuses("a part twice", tTwo, {{0, 12}, {12, 10}, {12, 32}});
    if (!Mcp::HasPeerName()) OpenRealm();
    g_tShown = {};
    GiveLadder(tTwo, {{0, 12}});
    GiveLadder(tTwo, {{12, 32}}, 2);
    Check(Pump([] { return !Mcp::HasPeerName(); }) && !g_tShown.nCalls, "parts of two lists");
    Mcp::FreeMCP();

    Refuses("a class of 8", Ladder().Group(0, 1, 16).Hero(8, "a", 16));
    Refuses("a class of 15 in the second", Ladder().Group(0, 2, 2).Hero(6, "a", 2).Hero(15, "a", 2));
    Refuses("a name of 16", Ladder().Group(0, 1, 16).Hero(1, X(16), 16));
    Refuses("no room for a name", Ladder().Group(0, 1, 0).Hero(1, "", 0));
    Refuses("a rank of -1", Ladder().Group(0xffffffff, 1, 16).Hero(1, "a", 16));
    Refuses("a rank of 2001", Ladder().Group(2001, 1, 16).Hero(1, "a", 16));
    Refuses("257 entries", Ladder().Group(0, 257, 1).Fill(257 * 13));
    Refuses("a name's room of 17", Ladder().Group(0, 1, 17).Hero(1, "a", 17));
    Refuses("an entry missing", Ladder().Group(0, 2, 16).Hero(1, "a", 16));
    Refuses("a second box", Ladder().Group(0, 0, 0).Group(0, 0, 0));
    Refuses("a bad second group", Ladder().Group(0, 1, 2).Hero(1, "a", 2).Group(0, 1, 2).Hero(9, "a", 2));
    Mcp::SetGameListCallbacks(nullptr, nullptr);
}

// The ladder's own window, from the realm's message to the cells.
void LadderWindow() {
    namespace Dlg = D2Multi::ChatDlg;
    SignIn();
    OpenRealm();
    Dlg::UIMenuLadderBoardPrintClassesAndTableHeaders();
    Dlg::SetLadderFilterAndRank(3, 0);
    Dlg::OnPressLadderOverall(nullptr);
    Mcp::SetGameListCallbacks((pfnMCPGameListEntry)Dlg::HandleChatListClick, nullptr);
    Ladder t;
    t.Group(0, 8, 16);
    for (uint32_t n = 0; n < 8; ++n) t.Hero(0x630060 + n, "hero", 16);
    g_aCells.clear();
    GiveLadder(t, {}, 0);
    Check(Pump([] { return g_aCells.size() >= 32 || !Mcp::HasPeerName(); }), "the ladder is shown");
    Check(Mcp::HasPeerName(), "and the connection goes on");
    static const char* const aszClasses[8] = {"ama", "sor", "nec", "pal", "bar", "dru", "asn", "war"};
    for (int n = 0; n < 8; ++n) Check(g_aCells[{n, 2}] == aszClasses[n], "row " + std::to_string(n) + ": " + g_aCells[{n, 2}]);
    for (uint32_t nClass = 8; nClass < 16; ++nClass) {
        Ladder tOne;
        tOne.Hero(nClass, "hero", 16);
        g_aCells.clear();
        g_aCells[{0, 2}] = "?";
        Dlg::HandleChatListClick(0, 1, 16, 0, tOne.a.data());
        Check(g_aCells[{0, 1}] == "hero" && g_aCells[{0, 2}].empty(), "class " + std::to_string(nClass) + " has no name");
    }
    Mcp::SetGameListCallbacks(nullptr, nullptr);
}

// The lobby's own handlers behind the queue, without its windows.
void OpenChat() {
    static D2IniConfigStrc tIni{};
    static D2ControlStrc tList{};
    static D2WinEditBox tInput{};
    D2Multi::OOGUtilities::D2IniData_multiplayer = &tIni;
    pNetworkUnknown = Bnclient::GetCallbacks();
    gpCtlLobbyAccountList = &tList;
    tInput.sControl.neD2FormType = FORM_EditBox;
    gpChatDlgInputEditBox = &tInput;
    static D2WinButton aButtons[4]{};
    for (D2WinButton& t : aButtons) t.sControl.neD2FormType = FORM_Button;
    gpLobbyForm0.pCtlLobbyChannelButton = &aButtons[0];
    gpLobbyForm0.pCtlLobbyCreateButton = &aButtons[1];
    gpLobbyForm0.pCtlLobbyJoinButton = &aButtons[2];
    gpLobbyForm0.pCtlLobbyLadderButton = &aButtons[3];
}

void ChatHandlers() {
    while (D2Multi::ComCallback::CheckGameJoinability()) {}
}

void Say(uint32_t nEvent, const std::string& sName, const std::string& sText, uint32_t nFlags = 0) {
    Out o = Event(nEvent, sName, sText);
    memcpy(o.a.data() + 4, &nFlags, 4);
    Give(XP_CHANNEL_BNET, Bnet(0x0f, o));
}

// The newest entry of a name in a list; both lists are ComCallback's own.
template <class T>
const T* Entry(const std::vector<void*>& a, const std::string& sName) {
    for (size_t i = a.size(); i--;) {
        if (sName == ((const T*)a[i])->szUsername) return (const T*)a[i];
    }
    return nullptr;
}

const D2ChannelUserStrc* User(const std::string& s) { return Entry<D2ChannelUserStrc>(g_aUsers, s); }
const D2ChannelUserNameNodeStrc* NameNode(const std::string& s) { return Entry<D2ChannelUserNameNodeStrc>(g_aNameNodes, s); }

void ShownNames() {
    SignIn();
    EmptyQueue();
    OpenChat();
    auto Arrives = [](const std::string& s) {
        return Until([&] {
            ChatHandlers();
            return User(s) != nullptr;
        });
    };
    Say(7, "", "Diablo II");
    int nUser = 0;
    for (const char* szStats : {"PX2D", "VD2D", "RATS", "?", "NOPE", "PX2D-hero"}) {
        for (size_t n : {1, 15, 16, 17, 18, 24, 31, 47, 48, 49}) {
            const std::string s = std::string(1, (char)('a' + nUser++ % 26)) + (n > 1 ? std::string(n - 1, (char)('A' + nUser % 23)) : "");
            const std::string sStats = !strcmp(szStats, "PX2D-hero") ? Hero(31, 15, 33, 7) : szStats, sWhat = szStats + std::string(" ") + std::to_string(n);
            Say(nUser % 2 ? 1 : 2, s, sStats);
            Check(Arrives(s), sWhat + ": the user is in the list under the whole name");
            const D2ChannelUserStrc* p = User(s);
            const D2ChannelUserNameNodeStrc* pNode = NameNode(s);
            if (!p || !pNode) {
                Check(false, sWhat + ": both lists have it");
                continue;
            }
            const bool bOwn = !strcmp(szStats, "PX2D") || !strcmp(szStats, "VD2D") || !strcmp(szStats, "NOPE");
            const std::string sShown = bOwn ? s.substr(0, 15) : sStats.size() > 40 ? X(15) : "";
            Check(sShown == std::string(p->szFormattedName, strnlen(p->szFormattedName, 48)), sWhat + ": the shown name");
            Check(sShown == std::string(pNode->szFormattedName, strnlen(pNode->szFormattedName, 18)), sWhat + ": the same in the list of names");
            Check(p->pbCharData[0] == (sStats.size() > 40 ? 1 : 0), sWhat + ": what lies behind the name");
        }
    }
    // The same user with a hero and then without: nothing of the hero's realm stays.
    const std::string sLong = "z" + std::string(40, 'q');
    Say(1, sLong, Hero(31, 15, 33, 7));
    Check(Arrives(sLong) && User(sLong)->szFormattedName[0x10] == 'x', "the hero's realm");
    Say(9, sLong, "PX2D");
    Check(Until([&] { return ChatHandlers(), User(sLong)->szFormattedName[0] == 'z'; }), "without a hero");
    Same(User(sLong)->szFormattedName[0x10], 0, "without its realm");
    const std::string sHalf = X(14) + "\xc3\xa4" + "y";
    Say(1, sHalf, "PX2D");
    Check(Arrives(sHalf) && X(14) == User(sHalf)->szFormattedName, "no half character");
    D2Net::SRC::RealmLink::SetActive(false);
    uint32_t aStats[] = {0x44325850, 0};
    D2Multi::ComCallback::AddChannelUser(0, 0, (uint32_t*)"OldBattleNet16ch", aStats);
    Check(!strcmp(User("OldBattleNet16ch")->szFormattedName, "OldBattleNet16ch"), "without the realm as 1.14d does");
    D2Net::SRC::RealmLink::SetActive(true);
    D2Multi::ComCallback::ClearAllChannelUsers();
}

void ChatEdges() {
    SignIn();
    EmptyQueue();
    OpenChat();
    Say(7, "", X(31));
    Say(4, "", "to nobody");
    for (uint32_t nEvent = 0; nEvent < 26; ++nEvent) {
        for (const std::string& sName : {std::string(""), std::string("a"), "h*" + X(47), X(49)}) {
            for (size_t n : {0, 1, 254, 255, 256, 261}) {
                Say(nEvent, sName, X(n));
            }
        }
        Until([] { return ChatHandlers(), Info(XP_CHANNEL_BNET).waiting == 0; });
    }
    Check(BnRealm::IsRunning(), "every event at its longest leaves the lobby standing");
    // 14 closes the windows and asks for the channel in its text.
    for (const std::string& sText : {std::string(""), std::string("a"), X(255)}) {
        gpLobbyForm0.pCtlLobbyJoinButton->bPressed = 1;
        {
            std::lock_guard<std::mutex> tLock(g_tSent);
            g_aSent.clear();
        }
        Say(14, sText.empty() ? "" : "a", sText);
        Check(Until([] { return ChatHandlers(), !gpLobbyForm0.pCtlLobbyJoinButton->bPressed; }), "14 closes the windows");
        const std::string sWant = sText.empty() ? "Diablo II" : sText;
        std::lock_guard<std::mutex> tLock(g_tSent);
        Same(g_aSent.size(), 1, "14 asks once");
        if (g_aSent.size() != 1) continue;
        const Bytes& a = g_aSent[0].second;
        Same(a.size(), 9 + sWant.size(), "14 with the whole channel");
        Check(a[1] == 0x0c && a.back() == 0 && sWant == (const char*)a.data() + 8, "for the channel " + sWant);
    }
}

// The whole lobby, whose windows are nothing but their kind: news and names in it, a channel, the way out, and news behind it.
void Leaving() {
    namespace Dlg = D2Multi::ChatDlg;
    static D2IniConfigStrc tIni{};
    SignIn();
    EmptyQueue();
    tIni.pBNetClientCallbacks = Bnclient::GetCallbacks();
    D2Multi::OOGUtilities::D2IniData_multiplayer = &tIni;
    auto News = [](uint32_t nId) { Give(XP_CHANNEL_BNET, Bnet(0x46, Out().U8(1).Fill(12).U32(nId).Text("news"))); };
    static int nPumps;
    g_fnPump = [&] {
        if (nPumps++) return;
        Check(Dlg::gChatDlgCritSect.LockSemaphore != nullptr, "the news use the lobby's lock");
        while (Dlg::PopChatMessage()) {}
        News(1);
        Check(Until([] { return Dlg::PopChatMessage() != nullptr; }), "news in the lobby");
        auto Name = [](uint8_t nId, size_t nLength) {
            Bytes a = RealmFrame(0x12, Out().U8(nId).Text(X(nLength)));
            Same(Judge(McpRealm::CheckFrame, a), kUse, "a name passes");
            Mcp::HandleIncomingPacket((char*)a.data(), (uint32_t)a.size());
            return g_nShownText;
        };
        Same(Name(1, 511), 511, "a name of 511");
        Same(Name(2, 1), 511, "and one more");
        Same(Name(1, 510), 511, "510 and one");
        Same(Name(2, 2), 511, "510 and two");
        Same(Name(1, 1021), 511, "the longest there is");
        for (int nId = 0; nId < 256; ++nId) Name((uint8_t)nId, 3);
        Same(g_nShownText, 511, "every number there is");
        Say(7, "", "Diablo II");
        Check(Until([] { return ChatHandlers(), tIni.szChannel[0] != 0; }), "a channel is joined");
    };
    Dlg::RunChatLobbyScreen(&tIni);
    g_fnPump = nullptr;
    Check(nPumps > 0, "the lobby ran");
    Check(BnRealm::IsRunning(), "BNET goes on behind the lobby");
    Check(!Dlg::gChatDlgCritSect.LockSemaphore, "the lobby's lock is gone");
    EmptyQueue();
    News(2);
    Give(XP_CHANNEL_BNET, Bnet(0x0f, Event(5, "a", "behind it")));
    int nEvent = 0;
    char aEvent[0x120];
    Check(Until([&] { return DequeueMessage(&nEvent, aEvent) != 0; }), "the reader is past the news");
    Check(!Dlg::gChatDlgCritSect.LockSemaphore, "and nobody took the lobby's lock");
    Bytes a = RealmFrame(0x12, Out().U8(1).Text(X(511)));
    Mcp::HandleIncomingPacket((char*)a.data(), (uint32_t)a.size());
    BnSend::Disconnect();
}

// The words that are on the screen since the list was last emptied.
bool Shown(const std::string& sWords) {
    for (const std::string& t : g_aShown) if (t.find(sWords) != t.npos) return true;
    return false;
}

std::string AllShown() {
    std::string s;
    for (const std::string& t : g_aShown) s += (s.empty() ? "" : " | ") + t;
    return s;
}

bool AskedFor(uint16_t nText) { return std::find(g_aEngineTexts.begin(), g_aEngineTexts.end(), nText) != g_aEngineTexts.end(); }

void ForgetShown() {
    g_aShown.clear();
    g_aEngineTexts.clear();
    std::lock_guard<std::mutex> tLock(g_tSent);
    g_aSent.clear();
}

D2IniConfigStrc g_tIni;

void MenusUp() {
    g_tIni = {};
    strcpy(g_tIni.szCharacterRealm, "Stub");
    strcpy(g_tIni.szNAME, "Stubby");
    g_tIni.pBNetClientCallbacks = Bnclient::GetCallbacks();
    D2Launch::MainMenus::D2IniData_launcher = &g_tIni;
    D2Launch::Launcher::gpBNetCallbacks = g_tIni.pBNetClientCallbacks;
    D2Launch::MainMenus::OogCurrentCharSelectionMode = CHAR_SELECTION_BNET;
    D2Multi::OOGUtilities::D2IniData_multiplayer = &g_tIni;
}

// The whole lobby with both connections and a hero, and fn in its loop.
void InLobby(const char* szScript, const std::function<void()>& fn) {
    MenusUp();
    SignIn(szScript);
    OpenRealm();
    Mcp::SetCharLogonSuccess(0);
    Mcp::SendCharLogonThunk((char*)"Stubby");
    Check(Pump([] { return Mcp::GetCharLogonSuccess(); }), "a hero for the lobby");
    int nPumps = 0;
    g_fnPump = [&] {
        if (nPumps++) return;
        g_bRunPumps = true;
        fn();
        g_bRunPumps = false;
    };
    D2Multi::ChatDlg::RunChatLobbyScreen(&g_tIni);
    g_fnPump = nullptr;
    Check(nPumps > 0, "the lobby ran");
    Mcp::FreeMCP();
    BnSend::Disconnect();
}

// One frame of the lobby after the other, until fn.
bool Frames(const std::function<bool()>& fn, int nMs = 3000) {
    return Until([&] { return D2Multi::OOGUtilities::JoinOrCreateGame(0), fn(); }, nMs);
}

// fnBefore: what happens between the opened dialog and the press.
int PressCreate(const std::function<void()>& fnBefore = [] {}) {
    namespace Oog = D2Multi::OOGUtilities;
    Oog::OpenCreateGameDialog();
    Oog::gUIGameListCreateButton->dwState |= 1;
    memcpy(Oog::gpOogGameNameEditControl->wszText, u"walk", sizeof(u"walk"));
    memcpy(Oog::gUIGameListMaxPlayersEditBox->wszText, u"4", sizeof(u"4"));
    ForgetShown();
    fnBefore();
    return Oog::MCPPrepareGameCreatePacket(nullptr);
}

int PressJoin(const std::function<void()>& fnBefore = [] {}) {
    namespace Oog = D2Multi::OOGUtilities;
    Oog::UIMenuJoinGame();
    Oog::gpCtlGameListStatus->dwState |= 1;
    memcpy(Oog::gpOogGamePasswordEditControl->wszText, u"walk", sizeof(u"walk"));
    ForgetShown();
    fnBefore();
    return Oog::ProcessGameListEntry(nullptr);
}

// CREATE or JOIN pressed as REALM ends, before each question for it and before the press: nothing goes to BNET's own games, nothing
// waits for them, and the lobby says why.
void PressAtTheEnd() {
    for (const bool bCreate : {true, false}) {
        bool bEnded = true;
        int n = 0;
        for (; bEnded && n < 20; ++n) {
            const std::string sWhat = std::string(bCreate ? "CREATE" : "JOIN") + ", the end " + (n ? "at question " + std::to_string(n) : "before it");
            InLobby("delay=1", [&] {
                g_nEndless = 0;
                DWORD nStart = 0;
                auto Before = [&] {
                    if (!n) {
                        Give(XP_CHANNEL_REALM, RealmFrame(0x0e, Out().Fill(5)));
                        Check(Pump([] { return !Mcp::HasPeerName(); }), "REALM has ended");
                    }
                    g_nEndAt = n;
                    nStart = GetTickCount();
                };
                Same(bCreate ? PressCreate(Before) : PressJoin(Before), 1, sWhat + ": the press is taken");
                bEnded = !n || g_nEndAt == 0;
                g_nEndAt = 0;
                Same(g_nEndless, 0, sWhat + ": no wait without an end");
                Check(GetTickCount() - nStart < 1500, sWhat + ": at once");
                for (uint16_t nText : {0x1411, 0x1412, 0x1413, 0x2b0c}) Check(!AskedFor(nText), sWhat + ": the engine's text " + std::to_string(nText));
                {
                    bool bWished = false;
                    std::lock_guard<std::mutex> tLock(g_tSent);
                    for (auto& [nChannel, a] : g_aSent) {
                        bWished |= nChannel == XP_CHANNEL_REALM && !a.empty() && (a[0] == 0x03 || a[0] == 0x04);
                        Check(nChannel != XP_CHANNEL_BNET || a.size() < 2 || (a[1] != 0x1c && a[1] != 0x09), sWhat + ": no game of BNET's own");
                        if (nChannel == XP_CHANNEL_REALM && !a.empty() && a[0] == 0x03) Check(a.size() > 9 && a[7] == 1 && a[9] == 4, sWhat + ": a whole wish");
                    }
                    Check(bWished || !AskedFor(0x147b), sWhat + ": please wait, for nothing");
                }
                Check(BnRealm::IsRunning(), sWhat + ": BNET goes on");
                if (bEnded) Check(Frames([] { return Shown("choose your character again"); }), sWhat + ": the lobby says why, not " + AllShown());
            });
        }
        Check(n > 2 && n < 20, std::string(bCreate ? "CREATE" : "JOIN") + ": every question had its turn");
    }
}

// What the realm refuses, in the words of the box; and a join that nobody answers.
void RefusedInTheLobby() {
    using D2Launch::Src::RealmWords::RefusalWords;
    InLobby("delay=1 mcp03=31", [] {
        Same(PressCreate(), 1, "CREATE");
        Check(Frames([] { return Shown("A game with that name already exists."); }), "CREATE refused: " + AllShown());
    });
    InLobby("delay=1 mcp04=43", [] {
        Same(PressJoin(), 1, "JOIN");
        Check(Frames([] { return Shown("That game is full."); }), "JOIN refused: " + AllShown());
    });
    InLobby("delay=1", [] {
        ForgetShown();
        D2Multi::OOGUtilities::gpChatFormList = 2;
        gdwGameJoinRequestTick = GetTickCount() - 30001;
        D2Multi::OOGUtilities::JoinOrCreateGame(0);
        Check(Shown(RefusalWords(2)), "no answer to JOIN: " + AllShown());
        Check(!AskedFor(0x1415), "and not the engine's text too");
    });
}

void LoseRealm() {
    SignIn("delay=1 drop_realm=200:LOST");
    OpenRealm();
    Check(Pump([] { return !Mcp::HasPeerName(); }), "REALM is lost");
    Same(McpRealm::EndReason(), XP_REASON_LOST, "for its reason");
}

// The end of one session is not the reason of the next one's trouble.
void OldReasons() {
    namespace Menus = D2Launch::MainMenus;
    namespace Screens = D2Launch::Src::RealmScreens;
    namespace Words = D2Launch::Src::RealmWords;
    MenusUp();
    g_bRunPumps = true;
    const std::string sNotLetIn = Words::RefusalWords(0x100), sNoRealms = Words::RefusalWords(0x101), sNotTaken = Words::RefusalWords(0x7a00);
    Check(sNotLetIn != sNotTaken && sNoRealms != sNotTaken && sNotLetIn != sNoRealms, "words of their own");

    LoseRealm();
    SignIn();
    g_nRefuseLogon = 1;
    Same(Menus::ConnectToRealm((uint8_t*)"Stub", 1), 2, "the logon is refused");
    const std::string sFirst = Screens::TroubleWords(Mcp::GetD2GSJoinResult());
    Check(sFirst == sNotLetIn, "after a refused logon: " + sFirst);

    LoseRealm();
    SignIn();
    for (const int nExpansion : {1, 0}) {
        const std::string sWhat = nExpansion ? "no realm, Expansion" : "no realm, Classic";
        SignIn();
        g_nExpansion = nExpansion;
        g_nNoRealms = 1;
        g_nTitles = 0;
        ForgetShown();
        if (nExpansion) D2Launch::CharSel::InitRealmSelection();
        else D2Launch::CharSel::UIMenuCharacterSelectAllGameTypes();
        Same(g_nTitles, 1, sWhat + ": to the title");
        Check(Shown(sNoRealms), sWhat + ": " + AllShown());
        Check(!BnSend::IsSocketConnected(), sWhat + ": BNET is closed");
    }
    g_nExpansion = -1;

    // The way back from a game.
    LoseRealm();
    g_nRefuseLogon = 1;
    D2Multi::ChatDlg::RunChatLobbyScreen(&g_tIni);
    ForgetShown();
    Screens::LeaveToTitle();
    Check(Shown(sNotLetIn), "after a game: " + AllShown());

    LoseRealm();
    Check(Mcp::GetD2GSJoinResult() != 0, "and a result");
    D2Launch::Src::RealmBackend::SetEngineLink({nullptr, D2Launch::Launcher::DisconnectFromBnet});
    Check(D2Launch::Src::RealmBackend::ActiveBackend().OpenSession(), "the menus' session");
    Screens::EndSession();
    Same(McpRealm::EndReason(), XP_REASON_NONE, "no reason behind the session");
    Same(Mcp::GetD2GSJoinResult(), 0, "and no result");
}

// REALM is gone between its answer to the logon and the question for the characters.
void EndsBeforeTheList() {
    MenusUp();
    SignIn("delay=1 drop_realm=200:LOST");
    OpenRealm();
    Check(Until([] { return Info(XP_CHANNEL_REALM).state == XP_STATE_ENDED; }), "REALM has ended");
    Same(McpRealm::EndReason(), XP_REASON_NONE, "and nobody has read it");
    Same(Mcp::SendCharList2(), 0, "the list can't be asked for");
    Same(McpRealm::EndReason(), XP_REASON_LOST, "the reason is known at once");
    const std::string s = D2Launch::Src::RealmScreens::TroubleWords(Mcp::GetD2GSJoinResult());
    Check(s == D2Launch::Src::RealmScreens::EndWords(XP_REASON_LOST, 0), "and said: " + s);
}

// BNET is gone, REALM is open and silent: no window waits on, and the reason is said once, at the title.
void WaitsWithoutBnet() {
    namespace Menus = D2Launch::MainMenus;
    MenusUp();
    SignIn();
    OpenRealm();
    pNetworkUnknown = g_tIni.pBNetClientCallbacks;
    g_anRecv[XP_CHANNEL_BNET] = XP_E_ENDED;  // the scripted one ends REALM with it
    Check(Until([] { return !BnSend::IsSocketConnected(); }), "BNET is lost");
    Mcp::SetD2GSJoinResult(0);
    g_bRunPumps = true;
    const std::pair<const char*, int (*)(int)> aPumps[] = {
        {"a game to open", D2Multi::OOGUtilities::PollMCPJoinD2GSPump}, {"the hero after a game", D2Multi::OOGUtilities::PollMCPCharLogonPump},
        {"a new hero", Menus::PollMCPConnectionPump}, {"the chosen hero", Menus::PollMCPCharLogonPump},
        {"a hero to delete", Menus::PollMCPJoinGamePump}, {"a hero to convert", Menus::PollMCPCreateGamePump}};
    for (auto [sz, pfn] : aPumps) {
        g_nEndless = 0;
        D2Win::Src::D2WinMain::MessagePump(pfn);
        Same(g_nEndless, 0, std::string("the wait for ") + sz);
        Check(Mcp::HasPeerName(), "REALM is still open");
    }
    static D2CharSelStrc tHero{};
    strcpy(tHero.szCharname, "Stubby");
    Same(Menus::UpgradeCharacterToExpansion(&tHero, (uint8_t*)"Stub"), 0, "nothing was converted");
    g_nTitles = 0;
    ForgetShown();
    Menus::ShowRealmTrouble(0x145b, Menus::FormsFreeList);
    Same(g_nTitles, 1, "to the title");
    Same(g_aShown.size(), 1, "with one box: " + AllShown());
    Check(Shown(D2Launch::Src::RealmScreens::EndWords(XP_REASON_CLOSED, 0)), "that says why: " + AllShown());
}

// A hero the realm doesn't delete, and an answer that never comes: neither counts as deleted or converted.
void DeleteRefused() {
    namespace Menus = D2Launch::MainMenus;
    MenusUp();
    g_bRunPumps = true;
    static D2CharSelStrc tHero{};
    strcpy(tHero.szCharname, "Stubby");
    SignIn();
    OpenRealm();
    Give(XP_CHANNEL_REALM, RealmFrame(0x0a, Out().U16(0).U32(0x7a)));
    Same(Menus::DeleteCharacterOnRealm(&tHero, (uint8_t*)"Stub"), 0, "refused");
    Same(Mcp::GetD2GSJoinResult(), 0x7a, "with the realm's result");
    Give(XP_CHANNEL_REALM, RealmFrame(0x0a, Out().U16(0).U32(0)));
    Same(Menus::DeleteCharacterOnRealm(&tHero, (uint8_t*)"Stub"), 1, "deleted");
    for (const bool bDelete : {true, false}) {
        SignIn();
        OpenRealm();
        g_anRecv[XP_CHANNEL_REALM] = XP_E_ENDED;
        const uint32_t nDone = bDelete ? Menus::DeleteCharacterOnRealm(&tHero, (uint8_t*)"Stub") : Menus::UpgradeCharacterToExpansion(&tHero, (uint8_t*)"Stub");
        Same(nDone, 0, bDelete ? "REALM ends instead of the deletion" : "REALM ends instead of the conversion");
        g_anRecv[XP_CHANNEL_REALM] = 0;
    }
}

// A save of class 7, chosen by the menus themselves (no message) and by a button.
void WarlockChosen() {
    namespace CS = D2Launch::CharSel;
    MenusUp();
    D2Net::SRC::RealmLink::SetActive(false);
    D2Launch::MainMenus::OogCurrentCharSelectionMode = CHAR_SELECTION_SP;
    g_nExpansion = 1;
    CS::UIMenuCharacterSelectAllGameTypes();
    static D2CharSelStrc tHero{};
    strcpy(tHero.szCharname, "Hexer");
    tHero.ePlayerClassID = (decltype(tHero.ePlayerClassID))7;
    CS::D2CharSelStrcFirst = &tHero;
    static D2WinButton tButton{};
    tButton.sControl.neD2FormType = FORM_Button;
    D2ControlMsg tMsg{};
    tMsg.pControl = &tButton.sControl;
    for (const bool bRealm : {false, true}) {
        D2Net::SRC::RealmLink::SetActive(bRealm);
        for (D2ControlMsg* p : {(D2ControlMsg*)nullptr, &tMsg}) {
            const std::string sWhat = std::string(bRealm ? "on the realm" : "offline") + (p ? ", with a button" : ", without a message");
            ForgetShown();
            tButton.nClickAnimState = 1;
            Same(CS::SelectCharHandler(p), 1, sWhat);
            Check(Shown("Hexer"), sWhat + ": the box: " + AllShown());
            Same(tButton.nClickAnimState, bRealm && p ? 0 : 1, sWhat + ": the button");
        }
    }
    D2Net::SRC::RealmLink::SetActive(false);
}

// The character screen offline with one realm hero; returns the figure and mode of every picture made for it.
std::vector<std::pair<uint32_t, int32_t>> Figures(uint32_t nFlags) {
    namespace CS = D2Launch::CharSel;
    MenusUp();
    D2Net::SRC::RealmLink::SetActive(false);
    D2Launch::MainMenus::OogCurrentCharSelectionMode = CHAR_SELECTION_SP;
    g_nExpansion = 0;  // the classic screen also draws the chosen hero's own picture
    CS::UIMenuCharacterSelectAllGameTypes();
    auto U14 = [](Out& o, uint32_t n) { o.U8(0x80 | (n & 0x7f)).U8(0x80 | (n >> 7 & 0x7f)); };
    Out tLooks;
    U14(tLooks, 1);
    for (int i = 0; i < 11; ++i) tLooks.U8(0xff);
    tLooks.U8(8);
    for (int i = 0; i < 11; ++i) tLooks.U8(0xff);
    tLooks.U8(42);
    U14(tLooks, nFlags);
    U14(tLooks, 0);
    tLooks.U8(0xff).U8(0xff).U8(0xff);
    Out tList;
    tList.U8(0x19).U16(1).U32(1).U16(1).U32(0xffffffff).Text("Hexer").Text(std::string(tLooks.a.begin(), tLooks.a.end()));
    g_aFigures.clear();
    ForgetShown();
    g_aAnsi.clear();
    CS::ParseRealmCharList((char*)"Stub", (char*)tList.a.data(), 0);
    // Past the classic screen's "create new" entry, so that the hero is the chosen one.
    while (CS::D2CharSelStrcFirst && strcmp(CS::D2CharSelStrcFirst->szCharname, "Hexer")) CS::D2CharSelStrcFirst = CS::D2CharSelStrcFirst->pNext;
    CS::UpdateSelectedCharDisplay();
    g_aFigures.erase(std::remove_if(g_aFigures.begin(), g_aFigures.end(), [](const auto& t) { return t.first == 12; }), g_aFigures.end());  // the "create new" picture
    return g_aFigures;
}

bool Subtitled() {
    return std::find(g_aAnsi.begin(), g_aAnsi.end(), D2Launch::Src::RealmWords::WarlockSlotSubtitle()) != g_aAnsi.end();
}

void locked_warlock_is_cloaked_24() {
    for (const uint32_t nFlags : {0x20u, 0x24u, 0x2cu}) {
        WarlockUnlocked() = false;
        const auto a = Figures(nFlags);
        Same(a.size(), 2, "the row's picture and the chosen one");
        for (const auto& t : a) Check(t.first == 24 && t.second == 5, "cloaked figure " + std::to_string(t.first));
        Check(Subtitled(), "Resurrected Only");
        Check(Shown("Hexer cannot be played here"), "selection refused: " + AllShown());
    }
}

void UnlockedWarlockFigure() {
    WarlockUnlocked() = true;
    const auto a = Figures(0x20);
    Same(a.size(), 2, "the row's picture and the chosen one");
    for (const auto& t : a) Same(t.first, 7, "the Warlock's own figure");
    Check(!Subtitled() && !Shown("cannot be played"), "no lock: " + AllShown());
    WarlockUnlocked() = false;
}

void dead_unlocked_warlock_is_9() {
    WarlockUnlocked() = true;
    const auto a = Figures(0x2c);
    Same(a.size(), 2, "the row's picture and the chosen one");
    for (const auto& t : a) Same(t.first, 9, "dead hardcore Warlock");
    WarlockUnlocked() = false;
}

void LostConnectionLocks() {
    MenusUp();
    SignIn();
    BnSend::Disconnect();
    WarlockUnlocked() = true;
    D2Launch::Src::RealmScreens::LeaveToTitle();
    Check(!WarlockUnlocked(), "a lost connection locks the Warlock");
}

void GameCache() {
    D2Net::SRC::RealmLink::SetActive(true);
    D2McpGameInfoStrc t{};
    strcpy(t.szGameName, "game");
    int* const pnGames = &D2Multi::OOGUtilities::nGameListDifficultyFilter;
    for (uint32_t i = 1; i <= 1200; ++i) {
        t.dwGameId = i;
        D2Multi::OOGUtilities::AddGameToCache(&t);
        Same(*pnGames, std::min(i, 1000u), "games kept");
    }
    Same(D2Multi::OOGUtilities::gbLanGameListEntryNamePadding2[999].nJoinId, 1000, "the last one");
    // The end of the list still arrives.
    SignIn();
    OpenRealm();
    nMcpPacketSequence = 9;
    Give(XP_CHANNEL_REALM, RealmFrame(0x05, Out().U16(9).U32(1).U8(1).U32(0xfffffffe)));
    Check(Pump([] { return Mcp::GetD2GSJoinResult() == 0x33; }), "the end behind too many games");
}

void NewsTable() {
    Init();
    D2Net::SRC::RealmLink::SetActive(true);
    static int nShown;
    BnSend::SendNewsInfo([](uint32_t, char* sz) { nShown += strlen(sz) == 1023; }, nullptr);
    uint32_t nId = 1;
    auto Take = [&](uint32_t n, int eWant) {
        Out o;
        o.U8(n).Fill(12);
        for (uint32_t i = 0; i < n; ++i) o.U32(nId++).Text(X(1024 - (i & 1)));
        Bytes a = Bnet(0x46, o);
        const int e = Judge(BnRealm::CheckFrame, a);
        Same(e, eWant, "news " + std::to_string(n));
        if (e == kUse) _net_sid::IncomingPacketHandler(0x46, (char*)a.data() + 4, (uint32_t)a.size() - 4);
    };
    for (int i = 0; i < 36; ++i) Take(7, kUse);
    Take(4, kDrop);
    Take(3, kUse);
    Same(g_nNewsMaxCacheSize.nCount, 255, "a full table");
    Take(1, kDrop);
    Check(nShown > 0, "the news are shown");
    BnSend::NewsShutdown();
}

// Everything after an end that nobody here asked for.
void Reasons() {
    auto BnetEnds = [](const char* sz, int nReason, const std::function<void()>& fn, bool bClosed) {
        SignIn();
        const uint32_t nBefore = g_anOtherOpening[XP_CHANNEL_BNET];
        fn();
        Check(Until([] { return !BnRealm::IsRunning(); }), std::string(sz) + ": BNET's reader ends");
        Same(BnRealm::EndReason(), nReason, std::string(sz) + ": BNET's reason");
        g_anOtherOpening[XP_CHANNEL_BNET] = nBefore;
        Same(Info(XP_CHANNEL_BNET).state, bClosed ? XP_STATE_CLOSED : XP_STATE_OPEN, std::string(sz) + ": the channel");
        EmptyQueue();
    };
    BnetEnds("a frame too long", XP_REASON_PROTOCOL, [] { g_anRecv[XP_CHANNEL_BNET] = XP_E_SPACE; }, true);
    BnetEnds("a fault inside", XP_REASON_INTERNAL, [] { g_anRecv[XP_CHANNEL_BNET] = XP_E_INTERNAL; }, false);
    BnetEnds("closed by others", XP_REASON_CLOSED, [] { xp_close_channel(XP_CHANNEL_BNET); }, true);
    BnetEnds("another opening", XP_REASON_CLOSED, [] { ++g_anOtherOpening[XP_CHANNEL_BNET]; }, false);
    int nEvent = 0;
    char aEvent[0x120];
    BnetEnds("another opening during the wait", XP_REASON_CLOSED, [&] {
        while (DequeueMessage(&nEvent, aEvent)) {}
        g_anOpenWithNext[XP_CHANNEL_BNET] = 1;
        Give(XP_CHANNEL_BNET, Bnet(0x0f, Event(5, "a", "not ours")));
        Until([] { return !BnRealm::IsRunning(); });
        Check(!DequeueMessage(&nEvent, aEvent), "a frame of another opening goes nowhere");
    }, false);

    auto RealmEndsBy = [](const char* sz, int nReason, const std::function<void()>& fn, bool bClosed) {
        SignIn();
        OpenRealm();
        fn();
        Check(Pump([] { return !Mcp::HasPeerName(); }), std::string(sz) + ": REALM ends");
        Same(McpRealm::EndReason(), nReason, std::string(sz) + ": REALM's reason");
        {
            std::lock_guard<std::mutex> tLock(g_tSent);
            g_aSent.clear();
        }
        Mcp::SendMotd();
        if (!bClosed) Same(g_aSent.size(), 0, std::string(sz) + ": nothing goes out any more");  // a closed channel refuses it
        Mcp::FreeMCP();
        Same(Info(XP_CHANNEL_REALM).state, bClosed ? XP_STATE_CLOSED : XP_STATE_OPEN, std::string(sz) + ": the channel");
        g_anOtherOpening[XP_CHANNEL_REALM] = 0;
        xp_close_channel(XP_CHANNEL_REALM);
    };
    RealmEndsBy("a frame too long", XP_REASON_PROTOCOL, [] { g_anRecv[XP_CHANNEL_REALM] = XP_E_SPACE; }, true);
    RealmEndsBy("closed by others", XP_REASON_CLOSED, [] { xp_close_channel(XP_CHANNEL_REALM); }, true);
    RealmEndsBy("another opening", XP_REASON_CLOSED, [] { ++g_anOtherOpening[XP_CHANNEL_REALM]; }, false);
    static int nShown;
    Mcp::SetMessageCallback([](uint32_t, uint32_t, void*) { ++nShown; });
    RealmEndsBy("another opening during the wait", XP_REASON_CLOSED, [] {
        g_anOpenWithNext[XP_CHANNEL_REALM] = 1;
        Give(XP_CHANNEL_REALM, RealmFrame(0x12, Out().U8(0).Text("not ours")));
        Mcp::ReadAndParsePacket();
    }, false);
    Same(nShown, 0, "a message of another opening is not shown");
    Mcp::SetMessageCallback(nullptr);

    auto Refused = [](const char* sz, int nReason, const std::function<void()>& fn) {
        SignIn();
        fn();
        OpenRealm();
        Same(Mcp::GetD2GSJoinResult(), 2, std::string(sz) + ": no connection");
        Same(McpRealm::EndReason(), nReason, std::string(sz) + ": the reason");
        Check(!Mcp::HasPeerName(), std::string(sz) + ": not connected");
    };
    Refused("not to be opened", XP_REASON_INTERNAL, [] { Same(xp_open_channel(XP_CHANNEL_REALM), XP_OK, "somebody else opens it"); });
    Check(Until([] { return Info(XP_CHANNEL_REALM).state == XP_STATE_OPEN; }), "and keeps it");
    xp_close_channel(XP_CHANNEL_REALM);
    Refused("the first message is not sent", XP_REASON_INTERNAL, [] { g_anSend[XP_CHANNEL_REALM] = XP_E_FULL; });
    Refused("an answer too long", XP_REASON_PROTOCOL, [] { g_anRecv[XP_CHANNEL_REALM] = XP_E_SPACE; });
    Refused("a fault while it waits", XP_REASON_INTERNAL, [] { g_anRecv[XP_CHANNEL_REALM] = XP_E_INTERNAL; });
}

// The main thread waits for an answer for as long as Android lets it stand still, and no longer.
void Patience() {
    SignIn();
    _net_sid::ResetRequireResponse(0x26);
    const DWORD nStart = GetTickCount();
    Check(!_net_sid::WaitForPacketId(0x26), "no answer comes");
    const DWORD nWaited = GetTickCount() - nStart;
    Check(nWaited >= 4000 && nWaited < 4500, "after 4 seconds: " + std::to_string(nWaited) + " ms");
    printf("     waited %u ms\n", (unsigned)nWaited);
    Same(BnRealm::EndReason(), XP_REASON_NO_ANSWER, "the reason");
    Check(!BnSend::IsSocketConnected() && Info(XP_CHANNEL_BNET).state == XP_STATE_CLOSED, "and the connection is closed");
    const DWORD nAgain = GetTickCount();
    _net_sid::ResetRequireResponse(0x0b);
    Check(!_net_sid::WaitForPacketId(0x0b) && GetTickCount() - nAgain < 100, "the next wait is none");
}

// Another opening of BNET is not the engine's: neither its reader's end nor Stop closes it, and nothing is sent on it.
void OthersOpening() {
    auto Survives = [](const std::string& s) { Same(Info(XP_CHANNEL_BNET).state, XP_STATE_OPEN, s + ": the other opening goes on"); };
    SignIn();
    g_nOpenAfterNext = 2;  // after the reader's own question behind the frame
    Give(XP_CHANNEL_BNET, Bnet(0x0a, Out().Text(X(50)).Text("").Text("")));
    Check(Until([] { return !BnRealm::IsRunning(); }), "a broken message ends the reader");
    Same(g_nOpenAfterNext.load(), 0, "the other opening came in between");
    Same(BnRealm::EndReason(), XP_REASON_PROTOCOL, "its reason");
    Survives("EndBroken");
    BnRealm::Stop();
    Survives("Stop after the reader's end");
    Check(BnRealm::SignedIn(), "the engine takes the other one over");
    ++g_anOtherOpening[XP_CHANNEL_BNET];
    {
        std::lock_guard<std::mutex> tLock(g_tSent);
        g_aSent.clear();
    }
    BnSend::SendJoinChannel((char*)"Diablo II", 1, 0);
    {
        std::lock_guard<std::mutex> tLock(g_tSent);
        Same(g_aSent.size(), 0, "nothing is sent on the other opening");
    }
    BnRealm::Stop();
    Survives("Stop");
    xp_close_channel(XP_CHANNEL_BNET);
    // One that nobody took over yet stays for the menus, which close it themselves.
    OpenBnet();
    BnSend::Disconnect();
    Survives("Disconnect before SignedIn");
    Check(BnRealm::SignedIn(), "taken over");
    BnSend::Disconnect();
    Same(Info(XP_CHANNEL_BNET).state, XP_STATE_CLOSED, "Disconnect closes the engine's own");
}

// The library may wait for a reader inside xp_close_channel: nobody holds the engine's lock there.
void ClosingFree() {
    SignIn();
    g_bWatchHold = true;
    Give(XP_CHANNEL_BNET, Bnet(0x0a, Out().Text(X(50)).Text("").Text("")));
    Check(Until([] { return !BnRealm::IsRunning(); }), "a broken message ends it");
    Check(!g_bHeld, "the lock is free while the channel closes");
    Same(BnRealm::EndReason(), XP_REASON_PROTOCOL, "as broken");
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
    Check(!strcmp(Fog::Src::Safesock::GetLocalIp(), "127.0.0.1"), "our own address without asking");
    Same(BnDownload::InitiatePatchDownload(aPatch, sizeof(aPatch)), 0, "no patch");
    OpenRealm();
    Same(g_nNetCalls.load(), 0, "calls to the network with the realm");
    Mcp::FreeMCP();
    BnSend::Disconnect();
    D2Net::SRC::RealmLink::SetActive(false);
    Fog::Src::Safesock::GetLocalIp();
    Check(g_nNetCalls > 0, "without the realm the address is looked up");
    g_nNetCalls = 0;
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
    static const uint32_t aNumbers[] = {0, 1, 2, 3, 7, 8, 16, 17, 64, 127, 128, 255, 256, 511, 512, 28672, 28673, 0x7fff, 0x8000, 0xffff, 0xfffffffe, 0xffffffff};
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
    case 0x0f: o.U32(Pick(r, 26)).Fill(20, Pick(r, 3) ? 0 : (uint8_t)r()); nTexts = 2; break;
    case 0x26: nTexts = Pick(r, 6); o.U32(1).U32(Pick(r, 6) ? nTexts : r()).U32(Pick(r, 3)); break;
    case 0x3e: o.Fill(Pick(r, 4) ? 0x48 : Pick(r, 0x60), (uint8_t)r()); nTexts = 1; break;
    case 0x40: o.U32(0).U32(Pick(r, 6) ? nTexts : r()); break;
    case 0x46: o.U8(Pick(r, 6) ? nTexts : r()).Fill(12, 1); break;
    case 0x0a: nTexts = 3; break;
    case 0x0b: break;
    default: AnyNumbers(r, o, (int)Pick(r, 4));
    }
    for (uint32_t i = 0; i < nTexts; ++i) {
        if (nId == 0x40) o.U32(i);
        if (nId == 0x46) o.U32(Pick(r, 5000));  // news of the same number replace each other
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
        const uint32_t nPart = Pick(r, 900), nOffset = Pick(r, 28672);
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
    case 0x12: o.U8(r()).Text(AnyText(r)); break;
    default: AnyNumbers(r, o, (int)Pick(r, 9));
    }
    Bytes a = Shake(r, RealmFrame(nId, o), XP_MAX_REALM_FRAME);
    if (a.empty()) a.push_back(nId);
    return a;
}

// A ladder in parts that follow each other, now and then with something wrong in it.
void GiveAnyLadder(Random& r) {
    Ladder t;
    for (uint32_t n = Pick(r, 4); n--;) {
        const uint32_t nName = 1 + Pick(r, 16), nEntries = Pick(r, 20) ? 1 + Pick(r, 60) : 0;
        t.Group(Pick(r, 40) ? Pick(r, 2001) : r(), nEntries, nName);
        for (uint32_t i = 0; i < nEntries; ++i) t.Hero((r() & ~0xfu) | Pick(r, Pick(r, 200) ? 7 : 16), X(Pick(r, nName + !Pick(r, 200))), nName);
    }
    if (!Pick(r, 8) && !t.a.empty()) t.a[Pick(r, (uint32_t)t.a.size())] = (uint8_t)r();
    std::vector<Part> aParts;
    for (uint32_t nAt = 0; nAt < t.a.size();) {
        const uint32_t n = std::min<uint32_t>(1 + Pick(r, 1000), (uint32_t)t.a.size() - nAt);
        if (Pick(r, 60)) aParts.push_back({nAt, n});
        nAt += n;
    }
    for (const Part& tPart : aParts) {
        Out o;
        o.U8(1).U16((uint32_t)t.a.size()).U16(tPart.nSize).U16(tPart.nOffset);
        o.a.insert(o.a.end(), t.a.begin() + tPart.nOffset, t.a.begin() + tPart.nOffset + tPart.nSize);
        const Bytes a = RealmFrame(0x11, o);
        xp_stub_receive(XP_CHANNEL_REALM, a.data(), (uint32_t)a.size());
        Mcp::ReadAndParsePacket();
    }
}

long g_nNewsShown;
void __fastcall ShowNews(uint32_t, char* sz) {
    char aLine[1024];
    strcpy(aLine, sz);
    ++g_nNewsShown;
}

// Each frame through its check and, if that lets it pass, into the engine's own handler. What that only stores goes on to who reads
// it: the lobby's handlers behind the queue, the list of games and the news. The end of the queue is not the end of the way.
void FuzzHandlers(uint32_t nSeed, int nSeconds) {
    D2Net::SRC::RealmLink::SetActive(true);
    Init();
    _net_sid::InitProtocolState();
    OpenChat();
    Random r(nSeed);
    int nMostGames = 0;
    long nAnswers14 = 0;
    uint32_t nMostNews = 0;
    long aCount[2][3] = {};
    const DWORD nEnd = GetTickCount() + nSeconds * 1000;
    Mcp::SetGameListCallbacks([](uint32_t, uint32_t, uint32_t, uint8_t, void*) {}, [] {});
    pGameListCache = (D2WinTextBox*)calloc(1, 0x1000);  // for the line of names
    Mcp::SetMessageCallback([](uint32_t nId, uint32_t n, void* p) {
        Check(!n || memchr(p, 0, n), "the message ends");
        D2Multi::ChatDlg::StorePlayerName(nId, n, p);
        static std::map<uint32_t, size_t> aLengths;
        aLengths[nId] = std::min<size_t>(n ? strlen((char*)p) : 0, 511);
        size_t nNames = 0;
        for (auto [nAny, nLength] : aLengths) nNames += nLength;
        g_nCutNames += nNames > 511;
        if (nId == 0xff && nNames > 511) D2Multi::ChatDlg::FreePlayerNameList(), aLengths.clear();
    });
    while (GetTickCount() < nEnd && !g_nFailed) {
        for (int i = 0; i < 200; ++i) {
            const bool bRealm = i & 1;
            Bytes a = bRealm ? AnyRealm(r) : AnyBnet(r);
            const int e = bRealm ? Judge(McpRealm::CheckFrame, a) : Judge(BnRealm::CheckFrame, a);
            ++aCount[bRealm][e];
            if (e != kUse || (bRealm && a[0] == 0x11)) continue;  // ladders go only through ReadOne: FuzzChannels
            nAnswers14 += !bRealm && a[1] == 0x0f && a[4] == 14;
            Bytes aOnce = a;
            Same(bRealm ? Judge(McpRealm::CheckFrame, aOnce) : Judge(BnRealm::CheckFrame, aOnce), kUse, "what passed passes again");
            Check(aOnce == a, "and is not changed again");
            char* p = (char*)malloc(a.size());
            memcpy(p, a.data(), a.size());
            nMcpPacketSequence = (uint16_t)Pick(r, 2);
            if (bRealm) {
                if (a[0] == 0x01) Mcp::SocketCallbackDispatch((uint8_t*)p, (int)a.size(), nullptr);
                else Mcp::HandleIncomingPacket(p, (uint32_t)a.size());
                if (a[0] == 0x05 && Mcp::GetCharSelectBuffer()->wRequestId) {
                    D2Multi::OOGUtilities::AddGameToCache(Mcp::GetCharSelectBuffer());
                    Mcp::ClearCharSelectBuffer();
                    nMostGames = std::max(nMostGames, D2Multi::OOGUtilities::nGameListDifficultyFilter);
                }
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
        ChatHandlers();
        // Asking for the news empties the table and loads what is stored.
        nMostNews = std::max(nMostNews, g_nNewsMaxCacheSize.nCount);
        if (g_nNewsMaxCacheSize.nCount >= 255) BnSend::NewsShutdown();
        if (!Pick(r, 64)) BnSend::SendNewsInfo(ShowNews, nullptr);
    }
    printf("     seed %u: BNET %ld used, %ld dropped, %ld broken; REALM %ld used, %ld dropped, %ld broken\n", nSeed, aCount[0][0],
           aCount[0][1], aCount[0][2], aCount[1][0], aCount[1][1], aCount[1][2]);
    printf("     %zu users, %ld news shown, at most %d games and %u news, %ld of 14\n", g_aUsers.size(), g_nNewsShown, nMostGames, nMostNews, nAnswers14);
    Check(g_aUsers.size() > 100 && g_nNewsShown > 1000 && nMostGames == 1000 && nAnswers14 > 100, "every handler was reached");
    Same(nMostNews, 255, "the table of news was full");
    Check(g_nCutNames > 100, "the line of names was full");
    for (auto& an : aCount) Check(an[kUse] > 1000 && an[kDrop] > 10 && an[kBroken] > 100, "frames of every kind");
}

// The same frames through the open channels, with a new sign-in after each end.
void FuzzChannels(uint32_t nSeed, int nSeconds) {
    Random r(nSeed);
    long nSessions = 0, nFrames = 0;
    g_tShown = {};
    Mcp::SetGameListCallbacks(ShowLadder, nullptr);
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
            if (!Pick(r, 16)) GiveAnyLadder(r);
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
    printf("     seed %u: %ld sessions, %ld frames, %d ladder entries\n", nSeed, nSessions, nFrames, g_tShown.nEntries);
    Check(g_tShown.nEntries > 100, "ladders were shown");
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
    if (const int32_t nResult = g_anSend[nChannel & 7].exchange(XP_OK)) return nResult;
    return __real_xp_send(nChannel, pFrame, nSize);
}
static std::atomic<bool> g_bCounting{false};
int32_t __real_xp_recv(int32_t nChannel, uint8_t* p, uint32_t nCapacity, uint32_t* pn, uint32_t nMs) noexcept;
int32_t __wrap_xp_recv(int32_t nChannel, uint8_t* p, uint32_t nCapacity, uint32_t* pn, uint32_t nMs) noexcept {
    if (const int32_t nResult = g_anRecv[nChannel & 7].exchange(XP_OK)) return nResult;
    const int32_t nResult = __real_xp_recv(nChannel, p, nCapacity, pn, nMs);
    if (nResult == XP_OK && nChannel == XP_CHANNEL_BNET && *pn >= 12) {
        std::atomic<int>* pnLeft = p[1] == 0x3e ? &g_nRefuseLogon : p[1] == 0x40 ? &g_nNoRealms : nullptr;
        if (pnLeft && *pnLeft > 0) {
            --*pnLeft;
            memset(p + 4, 0, 8);
            p[2] = 12, p[3] = 0, *pn = 12;
        }
    }
    if (nResult == XP_OK && nChannel == XP_CHANNEL_BNET && g_nOpenAfterNext) g_bCounting = true;
    if (nResult == XP_OK) g_anOtherOpening[nChannel & 7] += g_anOpenWithNext[nChannel & 7].exchange(0);
    return nResult;
}
int32_t __real_xp_get_channel(int32_t nChannel, xp_channel_info* p) noexcept;
int32_t __wrap_xp_get_channel(int32_t nChannel, xp_channel_info* p) noexcept {
    const int32_t nResult = __real_xp_get_channel(nChannel, p);
    if (nChannel == XP_CHANNEL_BNET && g_bCounting && g_nOpenAfterNext && !--g_nOpenAfterNext) {
        g_bCounting = false;
        ++g_anOtherOpening[nChannel];
    }
    if (nResult == XP_OK) p->opened += g_anOtherOpening[nChannel & 7];
    return nResult;
}
int32_t __real_xp_close_channel(int32_t nChannel) noexcept;
int32_t __wrap_xp_close_channel(int32_t nChannel) noexcept {
    if (g_bWatchHold.exchange(false)) {
        static std::atomic<bool> bGot;
        std::thread([] {
            BnRealm::Hold tHold;
            bGot = true;
        }).detach();
        g_bHeld = !Until([] { return bGot.load(); }, 1000);
    }
    return __real_xp_close_channel(nChannel);
}
int32_t __real__ZN11D2MCPClient10McpConnect11HasPeerNameEv();
int32_t __wrap__ZN11D2MCPClient10McpConnect11HasPeerNameEv() {
    if (g_nEndAt > 0 && !--g_nEndAt) __real_xp_close_channel(XP_CHANNEL_REALM);
    return __real__ZN11D2MCPClient10McpConnect11HasPeerNameEv();
}
BOOL __real__ZN3Fog20D2CheckExpansionGameEv();
BOOL __wrap__ZN3Fog20D2CheckExpansionGameEv() { return g_nExpansion < 0 ? __real__ZN3Fog20D2CheckExpansionGameEv() : g_nExpansion; }
BOOL __real__ZN5D2Win3Src9D2WinMain20ClearMessageLoopFlagEv();
BOOL __wrap__ZN5D2Win3Src9D2WinMain20ClearMessageLoopFlagEv() {
    g_bLoopLeft = true;
    return __real__ZN5D2Win3Src9D2WinMain20ClearMessageLoopFlagEv();
}
static void Show(const uint16_t* wsz) {
    std::string s;
    for (; wsz && *wsz; ++wsz) s += (char)*wsz;
    g_aShown.push_back(s);
}
void __wrap__ZN8D2Launch9MainMenus11ShowTextBoxEPKcPFvvE(const char* sz, void (*)()) { g_aShown.push_back(sz); }
void __wrap__ZN8D2Launch9MainMenus14UIMenuMainMenuEv() {
    ++g_nTitles;
    D2Launch::Launcher::DisconnectFromBnet();
}
BOOL __wrap__ZN5D2Win3Src9D2WinMain17SetFocusedControlEP13D2ControlStrc(D2ControlStrc*) { return 1; }
void __wrap__ZN5D2Win3Src12D2WinTextBox25SetScrollbarLinkedTextBoxEP12D2WinTextBoxS3_(D2WinTextBox*, D2WinTextBox*) {}
void __wrap__ZN5D2Win3Src12D2WinTextBox21SetScrollbarCallbackBEP12D2WinTextBoxPFvP16D2UIMouseMsgStrcE(D2WinTextBox*, void*) {}
void __wrap__ZN5D2Win3Src12D2WinTextBox21SetTextFromAnsiSimpleEP12D2WinTextBoxPc(D2WinTextBox*, char*) {}
int __wrap__ZN5D2Win3Src9D2WinFont9DrawText0EPt(uint16_t*) { return 0; }
void __wrap__ZN5D2Win3Src6D2Comp16SetAnimationModeEP17D2CharSelCompStrci(D2CharSelCompStrc*, int32_t) {}
void __wrap__ZN8D2Launch9MainMenus17SetPaletteForDrawEPcS1_(char*, char*) {}
int32_t __real__ZN3Fog3Src10D2QSSocket7MCPSendEP14D2QSSocketStrcPct(void*, char*, uint16_t);
int32_t __wrap__ZN3Fog3Src10D2QSSocket7MCPSendEP14D2QSSocketStrcPct(void* pSocket, char* pBytes, uint16_t nSize) {
    ++g_nSocketSends;
    return __real__ZN3Fog3Src10D2QSSocket7MCPSendEP14D2QSSocketStrcPct(pSocket, pBytes, nSize);
}
void* __real__ZN3Fog6Memory17AllocClientMemoryEmPcii(size_t nSize, char* szFile, int32_t nLine, int32_t n);
void* __wrap__ZN3Fog6Memory17AllocClientMemoryEmPcii(size_t nSize, char* szFile, int32_t nLine, int32_t n) {
    void* p = __real__ZN3Fog6Memory17AllocClientMemoryEmPcii(nSize, szFile, nLine, n);
    if (szFile && !strcmp(szFile, ".\\Src\\ComCallback.cpp")) {
        if (nLine == 0x6d4) g_aUsers.push_back(p);
        if (nLine == 0x93a) g_aNameNodes.push_back(p);
    }
    return p;
}
// The lobby's heroes without their pictures.
D2CharSelCompStrc* __wrap__ZN5D2Win3Src6D2Comp24AllocCharSelectComponentEjiPhPc(uint32_t nFigure, int32_t nMode, uint8_t*, char*) {
    g_aFigures.emplace_back(nFigure, nMode);
    auto* p = (D2CharSelCompStrc*)calloc(1, sizeof(D2CharSelCompStrc));
    p->nNumFrames = 8;
    return p;
}
void __wrap__ZN5D2Win3Src6D2Comp19CreateCompositeUnitEP17D2CharSelCompStrcjjPhPc(D2CharSelCompStrc*, uint32_t, uint32_t, uint8_t*, char*) {}
void __wrap__ZN5D2Win3Src6D2Comp20DestroyCompositeUnitEP17D2CharSelCompStrci(D2CharSelCompStrc* p, int32_t) { free(p); }
// Windows of nothing but their kind: the lists' contents are what counts.
D2ControlStrc* __wrap__ZN5D2Win3Src9D2WinMain18FormsCreateAnyFormEP24FORMS_PredefinedFormStrc(FORMS_PredefinedFormStrc* p) {
    auto* pForm = (D2ControlStrc*)calloc(1, 0x1000);
    pForm->neD2FormType = p->neD2FormType;
    return pForm;
}
void __wrap__ZN5D2Win3Src9D2WinMain16FormsFreeAnyFormEPP13D2ControlStrc(D2ControlStrc** pp) { free(*pp), *pp = nullptr; }
void __wrap__ZN5D2Win3Src9D2WinMain22ControlSetEscapeButtonEP13D2ControlStrc(D2ControlStrc*) {}
void __real__ZN5D2Win3Src9D2WinMain16SetControlActiveEP13D2ControlStrci(D2ControlStrc*, BOOL);
void __wrap__ZN5D2Win3Src9D2WinMain16SetControlActiveEP13D2ControlStrci(D2ControlStrc* p, BOOL bActive) {
    if (p) __real__ZN5D2Win3Src9D2WinMain16SetControlActiveEP13D2ControlStrci(p, bActive);
}
void __wrap__ZN5D2Win3Src6D2Comp25SetSelectionAndAuraImagesEP3DC6S3_(DC6*, DC6*) {}
void __wrap__ZN5D2Win3Src10D2WinImage8SetTextWEP12D2WinTextBoxPt(D2WinTextBox*, uint16_t* wsz) { Show(wsz); }
BOOL __wrap__ZN5D2Win3Src12D2WinTextBox13ClearAllLinesEP12D2WinTextBox(D2WinTextBox*) { return 1; }
void __wrap__ZN5D2Win3Src12D2WinTextBox8AddLinesEP12D2WinTextBoxPtiib(D2WinTextBox*, uint16_t*, int32_t, int32_t, bool) {}
void __wrap__ZN5D2Win3Src12D2WinTextBox12ScrollToLineEP12D2WinTextBoxi(D2WinTextBox*, int32_t) {}
void __wrap__ZN5D2Win3Src12D2WinTextBox17SetScrollbarStyleEP12D2WinTextBoxi(D2WinTextBox*, int32_t) {}
void __wrap__ZN5D2Win3Src12D2WinTextBox12ClearLineRowEP12D2WinTextBoxi(D2WinTextBox*, int32_t) {}
BOOL __wrap__ZN5D2Win3Src12D2WinTextBox12SetLineColorEP12D2WinTextBoxii(D2WinTextBox*, int32_t, int32_t) { return 1; }
void __wrap__ZN5D2Win3Src12D2WinTextBox16SetLineCellTextAEP12D2WinTextBoxPcii(D2WinTextBox*, char* sz, int32_t nRow, int32_t nColumn) { g_aCells[{nRow, nColumn}] = sz; }
void __wrap__ZN5D2Win3Src12D2WinTextBox22SetLineCellTextWDirectEP12D2WinTextBoxPtii(D2WinTextBox*, uint16_t*, int32_t, int32_t) {}
BOOL __wrap__ZN5D2Win3Src12D2WinTextBox7SetTextEP12D2WinTextBoxPtibi(D2WinTextBox*, uint16_t* wsz, int32_t, bool, int) {
    for (g_nShownText = 0; wsz[g_nShownText]; ++g_nShownText) {}
    Show(wsz);
    return 1;
}
void __wrap__ZN5D2Win3Src12D2WinTextBox15SetTextFromAnsiEP12D2WinTextBoxPci(D2WinTextBox*, char* sz, int32_t) { g_aAnsi.push_back(sz); }
void __wrap__ZN5D2Win3Src9D2WinMain11MessagePumpEPFiiE(int (*pfn)(int)) {
    if (g_bRunPumps) {
        g_bLoopLeft = false;
        if (!Until([&] { return pfn(0), g_bLoopLeft; }, 2000)) ++g_nEndless;
    } else if (g_fnPump) {
        g_fnPump();
    }
}
DC6* __wrap__ZN5D2Win3Src12D2WinArchive12ImageLoadDC6EPci(char*, BOOL) { return nullptr; }
int __wrap__ZN6D2Lang8StrTable8strtable17TablesLoadStringsEP17D2PoolManagerStrcPci(D2PoolManagerStrc*, char*, int32_t) { return 1; }
void __wrap__ZN6D2Lang8StrTable8strtable27StringTableFreeStringTablesEv() {}
void __wrap__ZN7D2Sound3Src11D2SoundFast22InitSoundEffectBuffersEv() {}
void __wrap__ZN7D2Sound3Src11D2SoundFast22FreeSoundEffectBuffersEv() {}
void __wrap__ZN7D2Sound3Src11D2SoundFast11LoadWavFileEPc(char*) {}
void __wrap__ZN7D2Sound3Src11D2SoundFast15SetMusicEnabledEi(int32_t) {}
int __wrap_socket(int, int, int) { return Refused(); }
int __wrap_connect(int, const void*, uint32_t) { return Refused(); }
ssize_t __wrap_sendto(int, const void*, size_t, int, const void*, uint32_t) { return Refused(); }
int __wrap_getaddrinfo(const char*, const char*, const void*, void**) { return Refused(), -2; }
uint16_t* __wrap__ZN6D2Lang8StrTable8strtable15GetLocaleStringEt(uint16_t nText) {
    g_aEngineTexts.push_back(nText);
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
        if (argc > 1) g_szOnly = argv[1];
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
        Case("reasons", Reasons);
        Case("patience", Patience);
        Case("closing without the lock", ClosingFree);
        Case("ladders", LadderLists);
        Case("the window of the ladder", LadderWindow);
        Case("shown names", ShownNames);
        Case("every chat event", ChatEdges);
        Case("another opening of BNET", OthersOpening);
        Case("leaving the lobby", Leaving);
        Case("a press as REALM ends", PressAtTheEnd);
        Case("refused in the lobby", RefusedInTheLobby);
        Case("reasons of an old session", OldReasons);
        Case("REALM ends before the list", EndsBeforeTheList);
        Case("waits without BNET", WaitsWithoutBnet);
        Case("a deletion refused", DeleteRefused);
        Case("a Warlock chosen", WarlockChosen);
        Case("locked_warlock_is_cloaked_24", locked_warlock_is_cloaked_24);
        Case("unlocked Warlock figure", UnlockedWarlockFigure);
        Case("dead_unlocked_warlock_is_9", dead_unlocked_warlock_is_9);
        Case("a lost connection locks", LostConnectionLocks);
        Case("a thousand games", GameCache);
        Case("a full table of news", NewsTable);
        Case("no network", NoNetwork);
        Case("the end of the session", SessionEnds);
    }
    return Results();
}
