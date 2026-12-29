// SPDX-License-Identifier: AGPL-3.0-or-later

// The engine's way to a game on the realm: names and passwords as typed, a new hero chosen before the lobby, a realm that is not free yet.
#define main RealmHooksBnetMain
#define __wrap__ZN11D2MCPClient10McpConnect11HasPeerNameEv HarnessHasPeerName
#define __wrap__ZN3Fog3Src10D2QSSocket7MCPSendEP14D2QSSocketStrcPct HarnessSocketSend
#include "RealmHooksBnet.cpp"
#undef __wrap__ZN3Fog3Src10D2QSSocket7MCPSendEP14D2QSSocketStrcPct
#undef __wrap__ZN11D2MCPClient10McpConnect11HasPeerNameEv
#undef main

#include "Source/D2Launch/Src/CharSel.data.h"
#include "Source/D2Launch/Src/MainMenus.data.h"
#include "Source/StormMac/Win32Posix/Win32PosixUser.h"

namespace D2Multi::OOG {
int __stdcall PrintCallbackSetFlag(D2ControlMsg* pControlMsg);
}

namespace {

namespace Menus = D2Launch::MainMenus;
namespace Oog = D2Multi::OOGUtilities;

constexpr uint32_t kUnavailable = 0x80000001, kFailed = 0x80000002;

D2BNetClientCallbacksStrc g_tCallbacks;
std::vector<uint32_t> g_aRefusals;  // the statuses of the next answers to 0x3E; behind them the library answers
uint32_t g_nRefusalSize;
int g_nAsked;
std::function<void()> g_fnAsked;
std::string g_sHosted, g_sHostedPassword;
bool g_bPeerElsewhere;             // a realm server's connection that is a socket
std::vector<uint8_t> g_aElsewhere;  // the ids of what went to it

void* __fastcall AskRealm(char* szRealm, char* szPassword) {
    ++g_nAsked;
    if (g_fnAsked) g_fnAsked();
    if (g_aRefusals.empty()) return BnSend::SendLogonRealmEx(szRealm, szPassword);
    static uint32_t aAnswer[0x150 / 4];
    aAnswer[0] = g_nRefusalSize, aAnswer[1] = 1, aAnswer[2] = g_aRefusals.front();
    g_aRefusals.erase(g_aRefusals.begin());
    return aAnswer;
}

BOOL __fastcall HostGame(char* szName, char* szPassword, char*, int) {
    g_sHosted = szName, g_sHostedPassword = szPassword;
    return 1;
}

BOOL __fastcall NoFlags(uint32_t* pdwFlags) { return *pdwFlags = 0, 1; }

void UseCallbacks() {
    g_tCallbacks = *Bnclient::GetCallbacks();
    g_tCallbacks.pfnSendLogonRealmEx = AskRealm;
    g_tCallbacks.pfnSendStartAdvEx3 = HostGame;
    g_tCallbacks.pfnGetEnterChatResponseFlags = NoFlags;
    g_tIni.pBNetClientCallbacks = &g_tCallbacks;
    D2Launch::Launcher::gpBNetCallbacks = &g_tCallbacks;
    pNetworkUnknown = &g_tCallbacks;
    g_aRefusals.clear();
    g_nRefusalSize = 8;
    g_nAsked = 0;
    g_fnAsked = nullptr;
}

template <size_t N>
void Type(D2WinEditBox* pBox, const char16_t (&wsz)[N]) { memcpy(pBox->wszText, wsz, sizeof(wsz)); }

// The ids of what went to REALM, in their order.
std::string SentToRealm() {
    std::string s;
    std::lock_guard<std::mutex> tLock(g_tSent);
    for (auto& [nChannel, a] : g_aSent) {
        if (nChannel == XP_CHANNEL_REALM && !a.empty()) s += (s.empty() ? "" : " ") + std::to_string(a[0]);
    }
    return s;
}

// Two texts behind each other in the first message with this id.
std::pair<std::string, std::string> TextsOf(uint8_t nId, size_t nFrom) {
    std::lock_guard<std::mutex> tLock(g_tSent);
    for (auto& [nChannel, a] : g_aSent) {
        if (nChannel != XP_CHANNEL_REALM || a.size() <= nFrom || a[0] != nId || a.back()) continue;
        const std::string sFirst = (const char*)a.data() + nFrom;
        const size_t nSecond = nFrom + sFirst.size() + 1;
        return {sFirst, nSecond < a.size() ? (const char*)a.data() + nSecond : ""};
    }
    return {"nothing sent", ""};
}

void SameText(const std::string& sGot, const std::string& sWant, const std::string& sWhat) {
    Check(sGot == sWant, sWhat + ": expected '" + sWant + "', got '" + sGot + "'");
}

// The boxes behind "please wait", whose text is one of the engine's own.
std::vector<std::string> Boxes() {
    std::vector<std::string> a;
    for (const std::string& s : g_aShown) if (s != "bad") a.push_back(s);
    return a;
}

BOOL __stdcall Always() { return 1; }

void CaseKept() {
    InLobby("delay=1", [] {
        Same(PressCreate([] { Type(Oog::gpOogGameNameEditControl, u"mY gAmE"), Type(Oog::gUIGameListGameNameEditBox, u"myPaSs123"); }), 1, "CREATE");
        const auto [sName, sPassword] = TextsOf(0x03, 10);
        SameText(sName, "mY gAmE", "the name in 0x03");
        SameText(sPassword, "myPaSs123", "the password in 0x03");
        SameText(g_tIni.szGamePassword, "myPaSs123", "the password kept for the game");
    });
    InLobby("delay=1", [] {
        Same(PressJoin([] { Type(Oog::gpOogGamePasswordEditControl, u"mY gAmE"), Type(Oog::gpCtlGameListTop, u"gate"); }), 1, "JOIN");
        const auto [sName, sPassword] = TextsOf(0x04, 3);
        SameText(sName, "mY gAmE", "the name in 0x04");
        SameText(sPassword, "gate", "the password in 0x04");
    });
}

void CaseTitledElsewhere() {
    InLobby("delay=1", [] {
        UseCallbacks();
        PressCreate([] {
            Type(Oog::gpOogGameNameEditControl, u"mY gAmE"), Type(Oog::gUIGameListGameNameEditBox, u"gate");
            g_tIni.szCharacterRealm[0] = 0;
            D2Net::SRC::RealmLink::SetActive(false);
        });
        SameText(g_sHosted, "My Game", "the name of a hosted game");
        SameText(g_sHostedPassword, "Gate", "its password");
        SameText(SentToRealm(), "", "nothing for REALM");
        D2Net::SRC::RealmLink::SetActive(true);
    });
    InLobby("delay=1", [] {
        UseCallbacks();
        PressJoin([] {
            Type(Oog::gpOogGamePasswordEditControl, u"mY gAmE"), Type(Oog::gpCtlGameListTop, u"myPaSs123");
            Oog::nGameListDifficultyFilter = 1;
            strcpy(Oog::gbLanGameListEntryNamePadding[0].szName, "My Game");
            g_tIni.szCharacterRealm[0] = 0;
            D2Net::SRC::RealmLink::SetActive(false);
        });
        SameText(g_tIni.szGAMENAME, "My Game", "the name of a joined game");
        SameText(g_tIni.szGamePassword, "Mypass123", "its password");
        D2Net::SRC::RealmLink::SetActive(true);
    });
}

void ReadyToCreate(const char* szName, const char* szScript) {
    MenusUp();
    UseCallbacks();
    strcpy(g_tIni.szNAME, szName);
    strcpy(PreferredClosedRealm, "Stub");
    g_tIni.eCTEMP_eD2PlayerClassID = (decltype(g_tIni.eCTEMP_eD2PlayerClassID))1;
    g_tIni.eCTEMP_eD2PlayerStatus = PLAYERSTATUS_Expansion;
    SignIn(szScript);
    OpenRealm();
    gnSelectedCharGameState = 0;
    g_nEndless = 0;
    ForgetShown();
}

bool ToLobby() { return g_tIni.nScreenToShow == 2 && gnSelectedCharGameState == 3; }

void NewHero() {
    ReadyToCreate("Fresh", "delay=1");
    g_bRunPumps = true;
    Mcp::SetCharLogonSuccess(1);  // of an answer nobody waited for
    Menus::MCPHandleCharCreation();
    SameText(SentToRealm(), "2 7", "created, then chosen");
    SameText(TextsOf(0x07, 1).first, "Fresh", "the new hero");
    Check(ToLobby(), "on to the lobby");
    Same(Mcp::GetD2GSJoinResult(), 0, "without a trouble");
    Check(!Mcp::GetCharLogonSuccess(), "the realm's answer was waited for");
    Mcp::SendJoinGame((char*)"stub", (char*)"", 31);
    Check(Pump([] { return Mcp::GetD2GSRequestId() == 31; }), "an answer to JOIN");
    Same(Mcp::GetD2GSJoinResult(), 0, "the new hero may join");
}

void NewHeroRefused() {
    ReadyToCreate("Barred", "delay=1 mcp07=0x46");
    g_bRunPumps = true;
    Menus::MCPHandleCharCreation();
    SameText(SentToRealm(), "2 7", "refused: created, then chosen");
    Check(!ToLobby(), "refused: no lobby");
    Same(Boxes().size(), 1, "refused: one box, " + AllShown());
    Check(Shown(D2Launch::Src::RealmWords::RefusalWords(0x46)), "refused: " + AllShown());
    Same(Mcp::GetD2GSJoinResult(), 0x46, "refused: the result stays, so the connection isn't used again");
}

// The second window of the way: fnSecond while it waits for the answer to 0x07.
void NewHeroThen(const char* szName, const std::function<void()>& fnSecond) {
    ReadyToCreate(szName, "delay=1");
    int nPumps = 0;
    g_fnPump = [&] {
        g_bLoopLeft = false;
        if (++nPumps == 2) fnSecond();
        Check(Until([&] { return (nPumps == 1 ? Menus::PollMCPConnectionPump : Menus::PollMCPCharLogonPump)(0), g_bLoopLeft; }, 2000), "the window ends");
    };
    Menus::MCPHandleCharCreation();
    g_fnPump = nullptr;
    Same(nPumps, 2, std::string(szName) + ": two waits");
    Check(!ToLobby(), std::string(szName) + ": no lobby");
}

void NewHeroStopped() {
    g_nTitles = 0;
    NewHeroThen("Halted", [] { Menus::SetConnectFlag(); });
    Same(Boxes().size(), 0, "cancelled: no box, " + AllShown());
    Same(g_nTitles, 0, "cancelled: no title");

    NewHeroThen("Lostone", [] { xp_close_channel(XP_CHANNEL_REALM); });
    Same(Boxes().size(), 1, "REALM gone: one box, " + AllShown());
    Same(g_nTitles, 0, "REALM gone: no title");

    NewHeroThen("Alone", [] {
        g_anRecv[XP_CHANNEL_BNET] = XP_E_ENDED;
        Check(Until([] { return !BnSend::IsSocketConnected(); }), "BNET is lost");
    });
    Same(g_nTitles, 1, "BNET gone: to the title");
}

// The same press without the realm, with a realm server behind a socket.
void NewHeroElsewhere() {
    MenusUp();
    UseCallbacks();
    strcpy(g_tIni.szNAME, "Fresh");
    strcpy(PreferredClosedRealm, "Stub");
    g_bPeerElsewhere = true;
    int nPumps = 0;
    g_fnPump = [&] {
        ++nPumps;
        Bytes a = RealmFrame(0x02, Out().U32(0));
        Mcp::HandleIncomingPacket((char*)a.data(), (uint32_t)a.size());
    };
    Menus::MCPHandleCharCreation();
    g_fnPump = nullptr;
    Same(nPumps, 1, "one wait");
    Same(g_aElsewhere.size(), 1, "one message");
    Check(!g_aElsewhere.empty() && g_aElsewhere[0] == 0x02, "the new hero");
    Check(ToLobby(), "and on to the lobby");
    Same(g_nAsked, 0, "no logon to a realm");
    g_bPeerElsewhere = false;
}

DWORD g_nStart;

void ReadyToConnect(std::vector<uint32_t> aRefusals) {
    MenusUp();
    SignIn();
    UseCallbacks();
    g_aRefusals = std::move(aRefusals);
    g_bRunPumps = true;
    g_nEndless = 0;
    ForgetShown();
    g_nStart = GetTickCount();
}

void WaitForThread() {
    if (Mcp::GetMCPThread()) Same(WaitForSingleObject(Mcp::GetMCPThread(), 5000), WAIT_OBJECT_0, "the realm's thread ends");
}

void NotFreeYet() {
    for (const int bSilent : {1, 0}) {
        const std::string s = bSilent ? "the list: " : "a hero: ";
        ReadyToConnect({kUnavailable, kUnavailable});
        Menus::SetConnectFlag();  // an old Cancel doesn't stop the list, and the window's own begins without it
        Same(Menus::ConnectToRealm((uint8_t*)"Stub", bSilent), bSilent ? 3 : 0, s + "connects");
        WaitForThread();
        Same(g_nAsked, 3, s + "asked");
        Same(Mcp::GetD2GSJoinResult(), 0, s + "no trouble");
        Check(Mcp::HasPeerName(), s + "connected");
        Check(GetTickCount() - g_nStart >= 200, s + "with a pause between");

        ReadyToConnect({kFailed, kUnavailable});
        Same(Menus::ConnectToRealm((uint8_t*)"Stub", bSilent), 2, s + "FAILED is a no");
        Same(g_nAsked, 1, s + "FAILED is not asked again");
        Same(Mcp::GetD2GSJoinResult(), D2Launch::Src::RealmWords::kNotLetIn, s + "FAILED is told");

        ReadyToConnect({kUnavailable, kFailed, kUnavailable});
        Same(Menus::ConnectToRealm((uint8_t*)"Stub", bSilent), 2, s + "FAILED behind UNAVAILABLE");
        Same(g_nAsked, 2, s + "FAILED ends the tries");

        ReadyToConnect({kUnavailable, kUnavailable, kUnavailable, kUnavailable});
        g_fnAsked = [] { if (g_nAsked == 2) BnSend::Disconnect(); };
        Same(Menus::ConnectToRealm((uint8_t*)"Stub", bSilent), 2, s + "BNET is lost");
        Same(g_nAsked, 2, s + "without BNET nothing is asked");
        Check(GetTickCount() - g_nStart < 1500, s + "without BNET at once");
    }
}

void NeverFree() {
    ReadyToConnect(std::vector<uint32_t>(100, kUnavailable));
    Same(Menus::ConnectToRealm((uint8_t*)"Stub", 0), 2, "it gives up");
    const DWORD nWaited = GetTickCount() - g_nStart;
    Check(nWaited >= 2000 && nWaited < 3500, "after 2.5 seconds: " + std::to_string(nWaited) + " ms");
    Check(g_nAsked > 10 && g_nAsked <= 26, "tries: " + std::to_string(g_nAsked));
    Same(Mcp::GetD2GSJoinResult(), D2Launch::Src::RealmWords::kNotLetIn, "and says so");
    Same(g_nEndless, 0, "no wait without an end");
}

void StoppedTries() {
    ReadyToConnect(std::vector<uint32_t>(100, kUnavailable));
    g_fnAsked = [] { if (g_nAsked == 3) Menus::SetConnectFlag(); };
    Same(Menus::ConnectToRealm((uint8_t*)"Stub", 0), 1, "Cancel is no refusal");
    Same(g_nAsked, 3, "Cancel ends the tries");
    Same(Mcp::GetD2GSJoinResult(), 0, "Cancel leaves no result");

    for (const int bSilent : {1, 0}) {
        ReadyToConnect(std::vector<uint32_t>(100, kUnavailable));
        g_fnAsked = [] { if (g_nAsked == 2) PostQuitMessage(0); };
        Same(Menus::ConnectToRealm((uint8_t*)"Stub", bSilent), 2, "the program is closed");
        Same(g_nAsked, 2, "closing ends the tries");
        MSG tMsg;
        while (PeekMessageA(&tMsg, nullptr, 0, 0, PM_REMOVE)) {}
    }

    ReadyToConnect(std::vector<uint32_t>(100, kUnavailable));
    D2Net::SRC::RealmLink::SetActive(false);
    Same(Menus::ConnectToRealm((uint8_t*)"Stub", 1), 2, "without the realm a refusal is a refusal");
    Same(g_nAsked, 1, "without the realm it is asked once");
    ReadyToConnect(std::vector<uint32_t>(100, kUnavailable));
    D2Net::SRC::RealmLink::SetActive(false);
    g_tCallbacks.pfnIsSocketConnected = Always;
    Same(Oog::RestoreMCPConnection(), 0, "also after a game");
    Same(g_nAsked, 1, "and once there too");
}

void AfterAGame() {
    ReadyToConnect({kUnavailable, kUnavailable, kUnavailable});
    Mcp::SetCharLogonSuccess(0);
    Same(Oog::RestoreMCPConnection(), 1, "back in the lobby");
    Same(g_nAsked, 4, "asked");
    SameText(SentToRealm(), "1 7", "the hero is chosen again");
    Mcp::FreeMCP();

    ReadyToConnect({kFailed, kUnavailable});
    Same(Oog::RestoreMCPConnection(), 0, "FAILED is a no");
    Same(g_nAsked, 1, "FAILED is not asked again");
    Same(Mcp::GetD2GSJoinResult(), D2Launch::Src::RealmWords::kNotLetIn, "FAILED is told");

    ReadyToConnect(std::vector<uint32_t>(100, kUnavailable));
    g_fnAsked = [] { if (g_nAsked == 2) D2Multi::OOG::PrintCallbackSetFlag(nullptr); };
    Same(Oog::RestoreMCPConnection(), 0, "Cancel");
    Same(g_nAsked, 2, "Cancel ends the tries");

    ReadyToConnect(std::vector<uint32_t>(100, kUnavailable));
    g_fnAsked = [] { if (g_nAsked == 2) BnSend::Disconnect(); };
    Same(Oog::RestoreMCPConnection(), 0, "BNET is lost");
    Same(g_nAsked, 2, "without BNET nothing is asked");
}

// A list's end is no refusal: the lobby's connection serves the next hero too.
void ConnectionKept() {
    for (const int nResult : {0x33, 0x32}) {
        const std::string s = "result " + std::to_string(nResult);
        ReadyToConnect({});
        OpenRealm();
        const uint32_t nOpened = Info(XP_CHANNEL_REALM).opened;
        Mcp::SetD2GSJoinResult(nResult);
        Same(Menus::ConnectToRealm((uint8_t*)"Stub", 1), 0, s + ": connected already");
        Same(g_nAsked, 0, s + ": no logon");
        Same(Info(XP_CHANNEL_REALM).opened, nOpened, s + ": the same connection");
        Same(Mcp::GetD2GSJoinResult(), 0, s + ": the callers see no refusal");
        Same(Menus::PollMCPThreadStatus(), 0, s + ": the list of heroes goes on");
        Mcp::CopyCharListToGlobal(nullptr, 0);
        Check(Mcp::SendCharList2() && Pump([] { return Mcp::GetCharListPacket() != nullptr; }), s + ": the heroes arrive");
    }
    for (const int nResult : {0x46, 0x7a, 2}) {
        ReadyToConnect({});
        OpenRealm();
        Mcp::SetD2GSJoinResult(nResult);
        Same(Menus::ConnectToRealm((uint8_t*)"Stub", 1), 3, "after a refusal: a new connection");
        WaitForThread();
        Same(g_nAsked, 1, "after a refusal: a new logon");
    }
}

}  // namespace

extern "C" {
int32_t __wrap__ZN11D2MCPClient10McpConnect11HasPeerNameEv() { return g_bPeerElsewhere || HarnessHasPeerName(); }
int32_t __wrap__ZN3Fog3Src10D2QSSocket7MCPSendEP14D2QSSocketStrcPct(void* pSocket, char* pBytes, uint16_t nSize) {
    g_aElsewhere.push_back((uint8_t)*pBytes);
    return HarnessSocketSend(pSocket, pBytes, nSize);
}
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc > 1) g_szOnly = argv[1];
    Case("names and passwords as typed", CaseKept);
    Case("names and passwords without the realm", CaseTitledElsewhere);
    Case("a new hero", NewHero);
    Case("a new hero refused", NewHeroRefused);
    Case("a new hero, stopped", NewHeroStopped);
    Case("a new hero without the realm", NewHeroElsewhere);
    Case("a realm not free yet", NotFreeYet);
    Case("a realm never free", NeverFree);
    Case("tries that are stopped", StoppedTries);
    Case("back from a game", AfterAGame);
    Case("a connection kept", ConnectionKept);
    return Results();
}
