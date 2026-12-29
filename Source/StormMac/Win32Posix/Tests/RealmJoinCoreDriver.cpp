// The game without a player: signs in at a test realm on this machine, joins a game and leaves the rest to RealmJoinCoreCommands.cpp.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/Bnclient/BnRealm.h"
#include "Source/Bnclient/BnSend.h"
#include "Source/D2Client/D2IniConfigStrc.h"
#include "Source/D2Client/mcp0x03data.h"
#include "Source/D2Launch/D2Launch.globals.h"
#include "Source/D2Launch/Launcher.h"
#include "Source/D2MCPClient/Src/McpConnect.h"
#include "Source/D2MCPClient/Src/McpRealm.h"
#include "Source/D2Net/Src/RealmGame.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/D2Net/Src/RealmLog.h"
#include "xplay/include/d2_xplay_client.h"

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace RealmJoinCore {

namespace RealmGame = D2Net::SRC::RealmGame;
namespace RealmLog = D2Net::SRC::RealmLog;
namespace Mcp = D2MCPClient::McpConnect;

enum ExitCode { kExitSetup = 1, kExitEnded = 3, kExitStuck = 4 };

constexpr int kOpenWaitMs = 60000, kAnswerWaitMs = 60000, kLoadWaitMs = 120000, kLeaveWaitMs = 30000, kEndWaitMs = 5000, kStepMs = 10;
constexpr uint32_t kExpansion = 0x20, kLooksClass = 13, kLooksFlags = 26;
constexpr int kTestPortFirst = 24000, kTestPortLast = 24999;

std::atomic<uint32_t> g_anGameSent[256];
std::atomic<uint32_t> g_anGameRecv[256];
std::atomic<bool> g_bPartnerOk{false}, g_bSelfOk{false};
std::atomic<uint32_t> g_nTradeOpened{0};
// Also a 0x6C the library refused: the engine must not try to send one.
std::atomic<bool> g_bTried0x6c{false};

namespace {

std::map<std::string, std::string> g_tConfig;
std::string g_sOut;
std::mutex g_tSaying;
std::atomic<int64_t> g_nLoadBy{0}, g_nLeaveBy{0};
std::atomic<bool> g_bDone{false}, g_bEndSaid{false}, g_bStarted{false};
std::mutex g_tWatching, g_tQuitting;
std::condition_variable g_tWatchWake;
std::thread g_tWatcher;

}  // namespace

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string Quoted(const char* szText) {
    std::string s = "\"";
    for (const uint8_t* p = (const uint8_t*)szText; *p; ++p) {
        char szEscape[8];
        if (*p < 0x20 || *p >= 0x7f || *p == '"' || *p == '\\') {
            std::snprintf(szEscape, sizeof(szEscape), "\\u%04x", *p);
            s += szEscape;
        } else {
            s += (char)*p;
        }
    }
    return s + "\"";
}

void Say(const std::string& sLine) {
    std::lock_guard<std::mutex> tLock(g_tSaying);
    if (FILE* pOut = g_sOut.empty() ? nullptr : fopen(g_sOut.c_str(), "a")) {
        std::fprintf(pOut, "%s\n", sLine.c_str());
        fclose(pOut);
    }
    std::fprintf(stderr, "JoinCore: %s\n", sLine.c_str());
}

std::string CommandFile() {
    return g_tConfig["ctl_prefix"] + ".in";
}

void NoteReady() {
    g_nLoadBy = 0;
    Say("{\"event\":\"ready\"}");
}

void NoteLeaving() {
    g_nLeaveBy = NowMs() + kLeaveWaitMs;
}

bool IsLeaving() {
    return g_nLeaveBy != 0;
}

namespace {

// For any thread. The library's last lines come when it closes the game, so sLast follows them.
[[noreturn]] void Quit(ExitCode eCode, const std::string& sLast = {}) {
    g_tQuitting.lock();  // never unlocked: a second thread waits here for _exit
    xp_close();
    RealmLog::Flush();
    if (!sLast.empty()) {
        Say(sLast);
    }
    std::fflush(nullptr);
    _exit(eCode);
}

[[noreturn]] void Fail(const std::string& sWhat) {
    Say("{\"event\":\"error\",\"what\":" + Quoted(sWhat.c_str()) + "}");
    Quit(kExitSetup);
}

}  // namespace

void QuitIfEnded() {
    const RealmGame::End tEnd = RealmGame::GetEnd();
    if (!tEnd.nReason || g_bEndSaid.exchange(true)) {
        return;
    }
    Quit(kExitEnded, "{\"event\":\"ended\",\"reason\":" + std::to_string(tEnd.nReason) + ",\"detail\":" + std::to_string(tEnd.nDetail) + "}");
}

namespace {

// The main thread can stand in the engine's own end screen, which waits for a player.
void Watch() {
    int64_t nEndSince = 0;
    std::unique_lock<std::mutex> tLock(g_tWatching);
    while (!g_tWatchWake.wait_for(tLock, std::chrono::milliseconds(100), [] { return g_bDone.load(); })) {
        const int64_t nNow = NowMs(), nLoadBy = g_nLoadBy, nLeaveBy = g_nLeaveBy;
        nEndSince = !RealmGame::GetEnd().nReason ? 0 : nEndSince ? nEndSince : nNow;
        if (nEndSince && nNow - nEndSince > kEndWaitMs) {
            QuitIfEnded();
        }
        if ((nLoadBy && nNow > nLoadBy) || (nLeaveBy && nNow > nLeaveBy)) {
            Say(nLeaveBy ? "{\"event\":\"error\",\"what\":\"the game was not left in time\"}" : "{\"event\":\"error\",\"what\":\"the world was not loaded in time\"}");
            Quit(kExitStuck);
        }
    }
}

void StopWatch() {
    {
        std::lock_guard<std::mutex> tLock(g_tWatching);
        g_bDone = true;
        g_nLeaveBy = 0;
    }
    g_tWatchWake.notify_all();
    if (g_tWatcher.joinable()) {
        g_tWatcher.join();
    }
}

void StartWatch() {
    g_tWatcher = std::thread(Watch);
    std::atexit(StopWatch);  // an exit() elsewhere must not destroy a joinable thread
}

std::string Text(const char* szKey, size_t nMost) {
    const auto it = g_tConfig.find(szKey);
    if (it == g_tConfig.end() || it->second.empty()) {
        Fail(std::string("the config has no ") + szKey);
    }
    if (it->second.size() > nMost) {
        Fail(std::string("too long in the config: ") + szKey);
    }
    return it->second;
}

int Number(const char* szKey, int nMost) {
    const std::string s = Text(szKey, 4);
    char* pEnd;
    const long n = std::strtol(s.c_str(), &pEnd, 10);
    if (*pEnd || n < 0 || n > nMost) {
        Fail(std::string("wrong in the config: ") + szKey);
    }
    return (int)n;
}

void ReadConfig() {
    const char* szFile = std::getenv("D2_JOIN_CORE_CFG");
    std::ifstream tFile(szFile ? szFile : "");
    if (!tFile) {
        Fail("D2_JOIN_CORE_CFG names no file that can be read");
    }
    for (std::string sLine; std::getline(tFile, sLine);) {
        const size_t nEquals = sLine.find('=');
        if (nEquals != std::string::npos && sLine[0] != '#') {
            g_tConfig[sLine.substr(0, nEquals)] = sLine.substr(nEquals + 1);
        }
    }
    g_sOut = Text("ctl_prefix", 4000) + ".out";
}

// Tests play on this machine alone, and never at the port of a realm with players.
std::string TestHost() {
    const std::string sHost = Text("host", 64);
    const size_t nColon = sHost.rfind(':');
    const std::string sName = sHost.substr(0, nColon);
    char* pEnd = nullptr;
    const long nPort = nColon == std::string::npos ? 0 : std::strtol(sHost.c_str() + nColon + 1, &pEnd, 10);
    if (sName != "127.0.0.1" || !pEnd || *pEnd || nPort < kTestPortFirst || nPort > kTestPortLast) {
        Fail("host has to be 127.0.0.1 with a port from 24000 to 24999");
    }
    return sHost;
}

std::vector<uint8_t> Fingerprint() {
    const std::string s = Text("fingerprint", 64);
    if (s.size() != 64 || s.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
        Fail("fingerprint has to be 64 hexadecimal digits");
    }
    std::vector<uint8_t> a;
    for (size_t i = 0; i < s.size(); i += 2) {
        a.push_back((uint8_t)std::stoul(s.substr(i, 2), nullptr, 16));
    }
    return a;
}

void Open() {
    const std::string sHost = TestHost(), sDataDir = Text("data_dir", 4000);
    const std::vector<uint8_t> aTrust = Fingerprint();
    if ((mkdir(sDataDir.c_str(), 0700) != 0 && errno != EEXIST) || chmod(sDataDir.c_str(), 0700) != 0) {
        Fail("data_dir can't be made");
    }
    xp_config tConfig{};
    tConfig.struct_size = sizeof(tConfig);
    tConfig.abi_version = XP_ABI_VERSION;
    tConfig.host = sHost.c_str();
    tConfig.trust = aTrust.data();
    tConfig.trust_size = (uint32_t)aTrust.size();
    tConfig.trust_kind = XP_TRUST_FINGERPRINT;
    tConfig.data_dir = sDataDir.c_str();
    tConfig.client_version = "0.0.0-dev";
    D2Net::SRC::RealmLink::SetActive(true);
    const int32_t nResult = xp_open(&tConfig);
    if (nResult != XP_OK) {
        Fail("xp_open: " + std::to_string(nResult));
    }
}

void StartSignIn() {
    const std::string sMethod = Text("method", 16);
    std::string sCode, sAccount, sPassword, sMachine, sVolume;
    std::vector<uint8_t> aFile;
    xp_sign_in_request tRequest{};
    tRequest.struct_size = sizeof(tRequest);
    if (sMethod == "saved") {
        tRequest.method = XP_SIGN_IN_SAVED;
    } else if (sMethod == "invite") {
        tRequest.method = XP_SIGN_IN_INVITE;
        sCode = Text("code", 64);
        sAccount = Text("account", 31);
        tRequest.code = sCode.c_str();
        tRequest.account = sAccount.c_str();
    } else if (sMethod == "owner_file") {
        tRequest.method = XP_SIGN_IN_OWNER_FILE;
        sAccount = Text("account", 31);
        sPassword = Text("password", 255);
        // Without them the library would take this computer's own.
        sMachine = Text("owner_machine", 255);
        sVolume = Text("owner_volume", 255);
        std::ifstream tFile(Text("owner_file_path", 4000), std::ios::binary);
        aFile.assign(std::istreambuf_iterator<char>(tFile), {});
        if (aFile.empty()) {
            Fail("owner_file_path can't be read");
        }
        tRequest.account = sAccount.c_str();
        tRequest.password = sPassword.c_str();
        tRequest.owner_file = aFile.data();
        tRequest.owner_file_size = (uint32_t)aFile.size();
        tRequest.owner_machine = sMachine.c_str();
        tRequest.owner_volume = sVolume.c_str();
    } else {
        Fail("method has to be invite, saved or owner_file");
    }
    const int32_t nResult = xp_sign_in(&tRequest);
    if (nResult != XP_OK) {
        Fail("xp_sign_in: " + std::to_string(nResult));
    }
}

std::string SignIn() {
    StartSignIn();
    const int64_t nBy = NowMs() + kOpenWaitMs;
    xp_channel_info tInfo{};
    do {
        Sleep(kStepMs);
        tInfo = {};
        tInfo.struct_size = sizeof(tInfo);
        xp_get_channel(XP_CHANNEL_BNET, &tInfo);
    } while (tInfo.state == XP_STATE_OPENING && NowMs() < nBy);
    if (tInfo.state != XP_STATE_OPEN) {
        Fail("not signed in: state " + std::to_string(tInfo.state) + ", reason " + std::to_string(tInfo.reason) + ", detail " + std::to_string(tInfo.detail));
    }
    xp_login_info tLogin{};
    tLogin.struct_size = sizeof(tLogin);
    if (xp_signed_in(&tLogin) != XP_OK) {
        Fail("nobody is signed in");
    }
    return tLogin.account;
}

template <size_t N>
void Copy(char (&szTo)[N], const std::string& sFrom, const char* szWhat) {
    if (sFrom.size() >= N) {
        Fail(std::string("too long for the engine: ") + szWhat);
    }
    std::memset(szTo, 0, N);
    std::memcpy(szTo, sFrom.data(), sFrom.size());
}

// Reads the realm's answers, as the menus do each frame, until one has set what fnDone asks for.
template <typename Done>
void AwaitRealm(const char* szWhat, Done fnDone) {
    const int64_t nBy = NowMs() + kAnswerWaitMs;
    while (!fnDone()) {
        if (!Mcp::HasPeerName() || NowMs() > nBy) {
            uint32_t nDetail = 0;
            const int32_t nReason = D2MCPClient::McpRealm::EndReason(&nDetail);
            Fail(std::string(Mcp::HasPeerName() ? "no answer in time to " : "the realm was lost before the answer to ") + szWhat + ": reason " + std::to_string(nReason) + ", detail " + std::to_string(nDetail));
        }
        Mcp::ReadAndParsePacket();
        Sleep(kStepMs);
    }
}

void NeedGood(const char* szWhat) {
    if (const int32_t nResult = Mcp::GetD2GSJoinResult()) {
        Fail(std::string(szWhat) + " was refused: " + std::to_string(nResult));
    }
}

void EnterRealm(D2IniConfigStrc* pIni) {
    const uint8_t* pRealms = (const uint8_t*)Bnclient::BnSend::SendQueryRealms2();
    uint32_t nRealms = 0;
    if (pRealms) {
        std::memcpy(&nRealms, pRealms + 4, sizeof(nRealms));
    }
    if (!nRealms) {
        Fail("the chat server names no realm");
    }
    const std::string sRealm = (const char*)pRealms + 12;
    Mcp::FreeMCP();
    D2MCPClient::McpRealm::Forget();
    Mcp::SetD2GSJoinResult(0);
    char szPassword[] = "password";
    uint32_t* pLogon = (uint32_t*)D2Launch::Launcher::gpBNetCallbacks->pfnSendLogonRealmEx(const_cast<char*>(sRealm.c_str()), szPassword);
    if (!pLogon || *pLogon == 8) {
        Fail("the realm did not let us in");
    }
    Copy(pIni->szCharacterRealm, sRealm, "the realm name");
    Copy(pIni->szREALM, sRealm, "the realm name");
    Mcp::MCPConnectCreateThread(pLogon + 1);
    if (!Mcp::GetMCPThread() || WaitForSingleObject(Mcp::GetMCPThread(), kAnswerWaitMs) != WAIT_OBJECT_0) {
        Fail("the realm did not answer");
    }
    NeedGood("the start at the realm");
}

struct Hero {
    bool bFound = false;
    int nClass = 0;
    uint32_t nFlags = 0;
};

Hero FindHero(const std::string& sName) {
    Mcp::CopyCharListToGlobal(nullptr, 0);
    Mcp::SendCharList2();
    AwaitRealm("the list of heroes", [] { return Mcp::GetCharListPacket() != nullptr; });
    const uint8_t* p = (const uint8_t*)Mcp::GetCharListPacket();  // checked by McpRealm::CheckFrame
    const uint32_t nHeroes = p[7] | p[8] << 8;
    p += 9;
    for (uint32_t i = 0; i < nHeroes; ++i) {
        const char* szName = (const char*)p + 4;
        const uint8_t* pLooks = (const uint8_t*)szName + std::strlen(szName) + 1;
        if (!strcasecmp(szName, sName.c_str())) {
            return {true, pLooks[kLooksClass] - 1, pLooks[kLooksFlags] & 0x7fu};
        }
        p = pLooks + std::strlen((const char*)pLooks) + 1;
    }
    return {};
}

void EnterHero(D2IniConfigStrc* pIni) {
    std::string sName = Text("char_name", 15);
    Hero tHero = FindHero(sName);
    if (!tHero.bFound) {
        Mcp::SendCharCreate(sName.data(), (uint32_t)Number("char_class", 6), kExpansion);
        AwaitRealm("a new hero", [] { return Mcp::GetConnectionEstablished() != 0; });
        NeedGood("a new hero");
        tHero = FindHero(sName);
        if (!tHero.bFound) {
            Fail("the new hero is not in the list");
        }
        Say("{\"event\":\"hero_made\",\"name\":" + Quoted(sName.c_str()) + "}");
    }
    Mcp::SetCharLogonSuccess(0);
    Mcp::SendCharLogonThunk(sName.data());
    AwaitRealm("the hero's logon", [] { return Mcp::GetCharLogonSuccess() != 0; });
    NeedGood("the hero's logon");
    Copy(pIni->szNAME, sName, "char_name");
    pIni->eCTEMP_eD2PlayerClassID = (eD2PlayerClassID)tHero.nClass;
    pIni->eCTEMP_eD2PlayerStatus = (eD2PlayerStatus)(tHero.nFlags | kExpansion);
}

void EnterGame(D2IniConfigStrc* pIni) {
    Copy(pIni->szGAMENAME, Text("game_name", 15), "game_name");
    Copy(pIni->szGamePassword, g_tConfig["game_password"], "game_password");
    uint16_t nRequest = 1;
    const auto fnAnswered = [&nRequest] { return (uint16_t)Mcp::GetD2GSRequestId() == nRequest; };
    if (Number("create_game", 1)) {
        mcp0x03data tGame{};
        Copy(tGame.szGameName, pIni->szGAMENAME, "game_name");
        Copy(tGame.szGamePassword, pIni->szGamePassword, "game_password");
        tGame.nGameFlags = Number("difficulty", 2) << 12;
        tGame.nAlways1 = 1;
        tGame.nDifference = (char)0xff;
        tGame.nMaxPlayers = 8;
        Mcp::SetIsMPCJoinSuccesfull(0);
        Mcp::SendCreateGame(&tGame, (int16_t)nRequest);
        AwaitRealm("a new game", fnAnswered);
        NeedGood("a new game");
        ++nRequest;
    }
    Mcp::SendJoinGame(pIni->szGAMENAME, pIni->szGamePassword, nRequest);
    AwaitRealm("the way into the game", fnAnswered);
    NeedGood("the way into the game");
    pIni->nGAMETYPE = GAMETYPE_BNET;
    pIni->nJOINID = (short)Mcp::GetD2GSGameToken();
    pIni->nCOMINT = (int)Mcp::GetD2GSGameHash();
    Copy(pIni->szSERVERIP, Mcp::GetD2GSConnectIp(), "the game server's address");
    D2Launch::Launcher::gpBNetCallbacks->pfnSendNotifyJoin(pIni->szGAMENAME, pIni->szGamePassword);
    Mcp::FreeMCP();
}

void GoIn(D2IniConfigStrc* pIni) {
    ReadConfig();
    Open();
    StartWatch();
    const std::string sAccount = SignIn();
    D2Launch::MainMenus::D2IniData_launcher = pIni;
    D2Launch::Launcher::InitNetworkLobbyQueue(pIni);
    std::snprintf(pIni->szLastBnetAccount, sizeof(pIni->szLastBnetAccount), "%s", sAccount.c_str());  // cut as the menus cut it
    D2MCPClient::McpRealm::Forget();
    if (!Bnclient::BnRealm::SignedIn()) {
        Fail("the chat server's reader did not start");
    }
    Say("{\"event\":\"signed_in\"}");
    EnterRealm(pIni);
    EnterHero(pIni);
    EnterGame(pIni);
    g_nLoadBy = NowMs() + kLoadWaitMs;
    Say("{\"event\":\"joining\"}");
}

// After a game: back to the main loop, which ends the program in its own way.
int32_t GoOut() {
    QuitIfEnded();
    const bool bLeft = IsLeaving();
    StopWatch();
    Bnclient::BnRealm::Stop();
    Mcp::FreeMCP();
    xp_close();
    RealmLog::Flush();
    D2Net::SRC::RealmLink::SetActive(false);
    Say(bLeft ? "{\"event\":\"left\"}" : "{\"event\":\"ended\",\"reason\":0,\"detail\":0}");
    if (!bLeft) {
        Quit(kExitEnded);
    }
    return APPMODE_mode0;
}

void NoteTradeAnswer(uint8_t nCode) {
    switch (nCode) {
        case 5:
            g_bPartnerOk = true;
            break;
        case 6:
            ++g_nTradeOpened;
            [[fallthrough]];
        case 2: case 0xc: case 0xd:
            g_bPartnerOk = false;
            g_bSelfOk = false;
            break;
    }
}

}  // namespace

}  // namespace RealmJoinCore

using namespace RealmJoinCore;

extern "C" {

int32_t XP_CALL __real_xp_send(int32_t channel, const uint8_t* frame, uint32_t size) noexcept;
int32_t XP_CALL __real_xp_recv(int32_t channel, uint8_t* buffer, uint32_t capacity, uint32_t* size, uint32_t timeout_ms) noexcept;
int32_t XP_CALL __real_xp_next_log(char* buffer, uint32_t capacity, uint32_t* size) noexcept;

int32_t XP_CALL __wrap_xp_send(int32_t channel, const uint8_t* frame, uint32_t size) noexcept {
    const int32_t nResult = __real_xp_send(channel, frame, size);
    if (channel == XP_CHANNEL_GAME && frame && size > 0) {
        if (frame[0] == 0x6c) {
            g_bTried0x6c = true;
        }
        if (nResult == XP_OK) {
            ++g_anGameSent[frame[0]];
            if (frame[0] == 0x4f && size >= 3 && !frame[2] && (frame[1] == 2 || frame[1] == 4 || frame[1] == 7)) {
                g_bSelfOk = frame[1] == 4;
            }
        }
    }
    return nResult;
}

int32_t XP_CALL __wrap_xp_recv(int32_t channel, uint8_t* buffer, uint32_t capacity, uint32_t* size, uint32_t timeout_ms) noexcept {
    const int32_t nResult = __real_xp_recv(channel, buffer, capacity, size, timeout_ms);
    if (nResult == XP_OK && channel == XP_CHANNEL_GAME && *size) {
        ++g_anGameRecv[buffer[0]];
        if (buffer[0] == 0x77 && *size >= 2) {
            NoteTradeAnswer(buffer[1]);
        }
    }
    return nResult;
}

int32_t XP_CALL __wrap_xp_next_log(char* buffer, uint32_t capacity, uint32_t* size) noexcept {
    const int32_t nResult = __real_xp_next_log(buffer, capacity, size);
    if (nResult == XP_OK) {
        Say("{\"event\":\"log\",\"line\":" + Quoted(buffer) + "}");
    }
    return nResult;
}

// In place of the menus: once before the game.
int32_t __wrap__ZN8D2Launch9MainMenus34AppModeLauncherReturnAppModeCallerEP15D2IniConfigStrc(D2IniConfigStrc* pIni) {
    if (g_bStarted.exchange(true)) {
        return GoOut();
    }
    GoIn(pIni);
    return APPMODE_client;
}

// In place of the lobby, where the engine goes after a realm game.
int32_t __wrap__ZN7D2Multi12OOGUtilities37AppModeMultiplayerReturnAppModeCallerEP15D2IniConfigStrc(D2IniConfigStrc*) {
    return GoOut();
}

}  // extern "C"
