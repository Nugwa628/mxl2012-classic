// Every way out of a realm game: the engine's own start, checks and shutdown on the scripted library, without a world or game files.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Headers/d2_platform.h"

#include "Source/D2Client/ClientModeInGame.h"
#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/Game/Game.data.h"
#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/Game/Msg.h"
#include "Source/D2Client/Game/SCmd.h"
#include "Source/D2Client/Input/PadGame.h"
#include "Source/D2Client/Message.h"
#include "Source/D2Client/UI/EscMenu.h"
#include "Source/D2Client/UI/RealmBoxes.h"
#include "Source/D2Client/UI/ui.h"
#include "Source/D2Net/D2Net.globals.h"
#include "Source/D2Net/Src/Client.data.h"
#include "Source/D2Net/Src/Client.h"
#include "Source/D2Net/Src/RealmGame.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/StormMac/Win32Posix/Win32PosixPad.h"
#include "xplay/stub/d2_xplay_stub.h"

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace Game = D2Client::GAME::Game;
namespace Mode = D2Client::ClientModeInGame;
namespace Boxes = D2Client::UI::RealmBoxes;
namespace Client = D2Net::SRC::Client;
namespace RealmGame = D2Net::SRC::RealmGame;
namespace Pad = Win32Posix::Pad;
namespace RW = D2Launch::Src::RealmWords;
using namespace std::chrono_literals;

namespace {

int s_nChecks = 0, s_nFailures = 0;
std::string s_sCase;
std::atomic<uint32_t> s_nTickBase{0};
std::atomic<bool> s_bSlowLeave{false};  // see __wrap_xp_send
std::atomic<bool> s_bNoStart{false};  // the server never says AF 00
int s_nPanelsClosed = 0, s_nEndScreens = 0;
void* s_pRoom = nullptr;
std::vector<D2UIFlagInitStrc> s_aHandlers;
uint64_t s_nTouchScreen = 0;
std::function<void()> s_fnEachTurn;

struct Drawn {
    int nFont, nLeft, nRight, nTop, nBottom;
    std::string sText;
};
std::vector<Drawn> s_aDrawn;
int s_nFont = 0;
int s_nWords = 0;  // the reason whose words the box is to show, 0: its own
RW::Platform s_ePlatform = RW::Platform::Desktop;
int FontHeight() { return s_nFont == 2 ? 18 : 16; }

void Check(bool bOk, const char* szWhat) {
    s_nChecks++;
    if (!bOk) {
        s_nFailures++;
        fprintf(stderr, "FAIL: %s: %s\n", s_sCase.c_str(), szWhat);
    }
}

double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

template <typename F>
bool Wait(const F& fnDone, double fSeconds = 3) {
    for (const double fEnd = Now() + fSeconds; !fnDone();) {
        if (Now() > fEnd) return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

}  // namespace

extern "C" {
uint32_t __real_GetTickCount();
uint32_t __wrap_GetTickCount() { return __real_GetTickCount() - s_nTickBase; }

void __wrap__ZN8D2Client8_Message15MessageGameLoopEPFjjE(uint32_t (*pfn)(uint32_t)) {
    for (const double fEnd = Now() + 20; !pfn(0);) {
        if (s_fnEachTurn) s_fnEachTurn();
        if (Now() > fEnd) {
            fprintf(stderr, "FAIL: %s: a loop does not end\n", s_sCase.c_str());
            _exit(3);
        }
        std::this_thread::sleep_for(1ms);
    }
}
void __wrap__ZN8D2Client8_Message25RegisterEventHandlerBatchEPvP16D2UIFlagInitStrci(void*, D2UIFlagInitStrc* p, int32_t n) { s_aHandlers.insert(s_aHandlers.end(), p, p + n); }
void __wrap__ZN8D2Client8_Message27UnregisterEventHandlerBatchEPvP16D2UIFlagInitStrci(void*, D2UIFlagInitStrc*, int32_t n) { s_aHandlers.resize(s_aHandlers.size() - (size_t)n); }
void __wrap_D2CRASH_ReportHalt(int nLine, void*) {
    fprintf(stderr, "FAIL: %s: halt at line %d\n", s_sCase.c_str(), nLine);
    _exit(2);
}
void __wrap__ZN10Win32Posix3Pad14SetTouchScreenEm(uint64_t n) { s_nTouchScreen = n; }
const uint16_t* __wrap__ZN6D2Lang8StrTable8strtable15GetLocaleStringEt(uint16_t) {
    static const uint16_t aText[] = {'x', 0};
    return aText;
}
void* __wrap__ZN5D2gfx5D2GFX7GetHwndEv() { return (void*)1; }
void __wrap__ZN8D2Client2UI2ui17CloseActivePanelsEii(int32_t, int32_t) { s_nPanelsClosed++; }
void* __wrap__ZN8D2Client4UNIT5CUnit14GetCurrentRoomEv() { return s_pRoom; }
BOOL __wrap__ZN5D2gfx5D2GFX10BeginSceneEijjj(BOOL, uint32_t, uint32_t, uint32_t) { return FALSE; }
BOOL __wrap__ZN5Storm21SMsgBreakHandlerChainEPv(void*) { return TRUE; }

// No game files, so no fonts: about as wide as the original's are at their widest.
int32_t __wrap__ZN5D2Win3Src9D2WinFont20SetAndReturnLastFontEi(int32_t nFont) { return std::exchange(s_nFont, nFont); }
int32_t __wrap__ZN5D2Win3Src9D2WinFont9DrawText0EPt(uint16_t* p) {
    int32_t n = 0;
    while (p[n]) n++;
    return n * (s_nFont == 2 ? 16 : 9);
}
uint32_t __wrap__ZN5D2Win3Src9D2WinFont20GetCurrentFontHeightEv() { return (uint32_t)FontHeight(); }
void __wrap__ZN5D2Win3Src9D2WinFont17D2WinFontDrawTextEPtiiii(uint16_t* p, int32_t nX, int32_t nY, int32_t, BOOL) {
    const int32_t nWidth = __wrap__ZN5D2Win3Src9D2WinFont9DrawText0EPt(p);
    s_aDrawn.push_back({s_nFont, nX, nX + nWidth, nY - FontHeight(), nY, std::string(p, p + std::char_traits<char16_t>::length((const char16_t*)p))});
}
uint8_t __wrap__ZN5D2Win3Src12D2WinPalette26GetColorFromCurrentPalleteEhhh(uint8_t, uint8_t, uint8_t) { return 0; }
void __wrap__ZN5D2gfx5D2GFX18DrawSolidRectAlphaEiiiijj(int32_t, int32_t, int32_t, int32_t, DWORD, DWORD) {}
RW::Message __real__ZN8D2Launch3Src10RealmWords22ErrorWordsFromXpReasonEijNS1_8PlatformE(int32_t, uint32_t, RW::Platform);
RW::Message __wrap__ZN8D2Launch3Src10RealmWords22ErrorWordsFromXpReasonEijNS1_8PlatformE(int32_t nReason, uint32_t nDetail, RW::Platform ePlatform) {
    const int nWords = std::exchange(s_nWords, 0);  // it calls itself
    const RW::Message tMsg = __real__ZN8D2Launch3Src10RealmWords22ErrorWordsFromXpReasonEijNS1_8PlatformE(nWords ? nWords : nReason, nDetail, nWords ? s_ePlatform : ePlatform);
    s_nWords = nWords;
    return tMsg;
}

// No game files, so no tables: RealmHooksTables.cpp is about them.
bool __wrap__ZN8D2Client4GAME11RealmTables4SendEv() { return true; }

int32_t __real_xp_send(int32_t, const uint8_t*, uint32_t);
// The reading thread hears the realm's answer to the message that leaves before the sender goes on.
int32_t __wrap_xp_send(int32_t nChannel, const uint8_t* p, uint32_t n) {
    const int32_t nResult = __real_xp_send(nChannel, p, n);
    if (s_bSlowLeave && nChannel == XP_CHANNEL_GAME && n && p[0] == 0x69) std::this_thread::sleep_for(100ms);
    return nResult;
}
int32_t __real_xp_recv(int32_t, uint8_t*, uint32_t, uint32_t*, uint32_t);
int32_t __wrap_xp_recv(int32_t nChannel, uint8_t* p, uint32_t nCapacity, uint32_t* pn, uint32_t nMs) {
    const int32_t nResult = __real_xp_recv(nChannel, p, nCapacity, pn, nMs);
    return nResult == XP_OK && nChannel == XP_CHANNEL_GAME && s_bNoStart ? XP_E_EMPTY : nResult;
}
}

namespace {

int32_t State(int32_t nChannel) {
    xp_channel_info t = {};
    t.struct_size = sizeof(t);
    xp_get_channel(nChannel, &t);
    return t.state;
}

// What the menus do before a game: signed in, a hero chosen, a game joined.
void Join() {
    if (State(XP_CHANNEL_BNET) != XP_STATE_OPEN) {
        xp_credentials t = {};
        t.struct_size = sizeof(t);
        t.reserved = 0;
        t.account = "Tester";
        t.password = "secret123";
        Check(xp_sign_in(&t) == XP_OK && Wait([] { return State(XP_CHANNEL_BNET) == XP_STATE_OPEN; }), "signs in");
    }
    xp_close_channel(XP_CHANNEL_REALM);
    Check(xp_open_channel(XP_CHANNEL_REALM) == XP_OK && Wait([] { return State(XP_CHANNEL_REALM) == XP_STATE_OPEN; }), "opens the realm channel");
    const std::vector<uint8_t> aFrames[] = {{1, 0, 0, 0, 0}, {7, 'S', 't', 'u', 'b', 'b', 'y', 0}, {4, 1, 0, 's', 't', 'u', 'b', 0, 0}};
    for (const auto& t : aFrames) {
        uint8_t aAnswer[XP_MAX_REALM_FRAME];
        uint32_t n = 0;
        Check(xp_send(XP_CHANNEL_REALM, t.data(), (uint32_t)t.size()) == XP_OK && xp_recv(XP_CHANNEL_REALM, aAnswer, sizeof(aAnswer), &n, 1000) == XP_OK, "talks to the realm");
    }
}

void Feed(const std::vector<uint8_t>& t) { Check(xp_stub_receive(XP_CHANNEL_GAME, t.data(), (uint32_t)t.size()) == XP_OK, "the server sends"); }

void Begin(const char* szCase, const char* szScript) {
    s_sCase = szCase;
    Check(xp_stub_script(szScript) == XP_OK, "the script is good");
    Join();
    s_bNoStart = false;
    s_nPanelsClosed = 0;
    s_pRoom = nullptr;
    geGameType = GAMETYPE_BNET;
    Mode::ClientAppModeQueue(APPMODE_ENTERGAME);
    Mode::QServerStartServer();
}

// As InitClientSide does.
bool Enter() {
    D2CLIENT_ExitVar3 = Mode::InitCallback() != 0;
    Game::ServerLoadingComplete = 0;
    gLevelLoadInProgress = 0;
    gConnectLongTimeoutStartTick = 0;
    s_nTickBase = __real_GetTickCount();  // both limits count from 0
    return !D2CLIENT_ExitVar3;
}

void Playing() {
    static int nRoom;
    s_pRoom = &nRoom;
    Game::ServerLoadingComplete = 1;
}

// The part of GameLoopFrame that ends games.
void Frame() {
    Boxes::Frame();
    uint8_t aBytes[0x204];
    Client::ExtractPacketSizeFrom0xAE((char*)aBytes, sizeof(aBytes));
    for (uint32_t n; (n = Client::ExtractPacketSizeTo0xAE((char*)aBytes, sizeof(aBytes))) != (uint32_t)-1;) {
        if (aBytes[0] == 0x06 && Game::ServerLoadingComplete) {
            Game::ConnectionRefused(7);  // SCmdEndGame
        }
    }
    Game::CheckConnectionTimeouts();
}

bool FramesUntilOut(double fSeconds = 3) {
    return Wait([] { return Frame(), D2CLIENT_ExitVar3 != 0; }, fSeconds);
}

bool FramesUntilBox(double fSeconds = 3) {
    return Wait([] { return Frame(), Boxes::IsOpen() || D2CLIENT_ExitVar3; }, fSeconds) && Boxes::IsOpen() && !D2CLIENT_ExitVar3;
}

// True: one of the box's handlers took it.
bool Send(int nType, uint32_t nMessage, uintptr_t nParam = 0) {
    bool bTaken = false;
    for (const D2UIFlagInitStrc& t : std::vector<D2UIFlagInitStrc>(s_aHandlers)) {
        if (t.eEventType == nType && (uint32_t)t.nMessageOrKeyCode == nMessage) {
            D2UIMouseMsgStrc tMsg = {};
            tMsg.uMsg = nMessage;
            tMsg.nWParam = nParam;
            ((void(__stdcall*)(D2UIMouseMsgStrc*))t.pfHandler)(&tMsg);
            bTaken |= tMsg.bHandled != 0;
        }
    }
    return bTaken;
}

// As Storm's SMsgDispatchMessage: the message, then the key. True: the game got nothing of it.
bool KeyDown(uint32_t nKey) {
    const bool bMessage = Send(0, 0x100, nKey);
    return Send(3, nKey, nKey) && bMessage;
}
bool KeyUp(uint32_t nKey) {
    const bool bMessage = Send(0, 0x101, nKey);
    return Send(2, nKey, nKey) && bMessage;
}

void Later(uint32_t nMs) { s_nTickBase = s_nTickBase - nMs; }

// PfModesEnterGame's end, then the next mode's shutdown. nReason 0: nothing is to be told.
void Leave(int32_t nReason) {
    Check(RealmGame::GetEnd().nReason == nReason, "the kept reason");
    if (RealmGame::GetEnd().nReason != nReason) {
        fprintf(stderr, "      %d, not %d\n", RealmGame::GetEnd().nReason, nReason);
    }
    int nTurns = 0;
    s_fnEachTurn = [&nTurns] {
        Check(Boxes::IsOpen() == (nTurns < 5), "the end screen stays until it is put away");
        if (++nTurns == 5) {
            Later(501);
            Check(KeyDown('A') && KeyUp('A') && Send(0, 0x102, 'a') && Send(0, 0x204) && Send(0, 0x205) && Boxes::IsOpen(), "the end screen keeps the rest");
            Check(KeyDown(0xd), "the end screen takes the key");
        }
    };
    const bool bUnread = Boxes::HasUnreadEnd();
    s_nEndScreens += bUnread;
    Mode::SetExitVar1(1);  // as when the game starts
    D2CLIENT_ExitVar3 = 1;
    Game::TellRealmEnd();
    s_fnEachTurn = nullptr;
    Check(nTurns == (bUnread ? 5 : 0), "the end screen comes when there is something to read");
    Check(Mode::GetQuitGame() == (nReason == XP_REASON_NONE), "an end that is told leads to the menu");
    Check(!Boxes::IsOpen() && !Boxes::HasUnreadEnd() && s_aHandlers.empty(), "no box is left");
    const double fStart = Now();
    Mode::ClientAppModeQueue(APPMODE_CONTINUE);
    Mode::QServerShutdownServer();
    Check(Now() - fStart < 1.5, "a quick shutdown");
    Check(!SERVER_THREAD && !hClientConnectionThread && State(XP_CHANNEL_GAME) == XP_STATE_CLOSED && !RealmGame::IsOurs(), "all of it is gone");
    Boxes::Frame();
    Check(!Boxes::IsOpen(), "no box in the menu");
}

void GoodGame(const char* szCase) {
    Begin(szCase, "delay=5");
    Check(D2GS_Connected && Enter(), "starts");
    Frame();
    Playing();
    for (int i = 0; i < 20; i++, std::this_thread::sleep_for(1ms)) {
        Frame();
    }
    Check(!D2CLIENT_ExitVar3 && !Boxes::IsOpen() && Boxes::IsOurs(), "plays on");
    Check(D2Client::Input::GetContext() == Pad::kContextGame, "the pad plays");
    Boxes::OpenPanel();
    Frame();
    Check(Boxes::IsOpen() && KeyDown(0x1b), "the panel");
    D2Client::GAME::Msg::SendLeaveGame();  // with the panel open
    Check(D2CLIENT_ExitVar3 && !Boxes::HasUnreadEnd(), "leaves without a word");
    const int nScreens = s_nEndScreens;
    Leave(XP_REASON_NONE);
    Check(nScreens == s_nEndScreens, "no end screen after a game that was left");
}

// Ended before the first frame: at once, with the reason.
void Early(const char* szCase, const char* szScript, int32_t nReason) {
    const double fStart = Now();
    Begin(szCase, szScript);
    Check(!Enter() && s_nPanelsClosed == 1, "no frame of a game that is over");
    const int nScreens = s_nEndScreens;
    Leave(nReason);
    Check(s_nEndScreens == nScreens + 1 && Now() - fStart < 3, "one end screen, soon");
}

// The box that is up, with the words of every reason: all of them are there, inside the frame, one below the other.
void WordsFit() {
    const int nOldX = D2Client::UI::ui::ScreenSizeX, nOldY = D2Client::UI::Inv::ScreenSizeY;
    const int aSizes[][2] = {{640, 480}, {800, 600}, {1068, 600}};
    int nLongTitles = 0;
    for (const auto& t : aSizes) {
        D2Client::UI::ui::ScreenSizeX = t[0];
        D2Client::UI::Inv::ScreenSizeY = t[1];
        const RW::Rect rc = Boxes::ComputeBoxRect(t[0], t[1]);
        for (int i = 1; i <= XP_REASON_PAGE * 2; i++) {
            s_nWords = (i + 1) / 2;
            s_ePlatform = i % 2 ? RW::Platform::Desktop : RW::Platform::Phone;
            const RW::Message tMsg = RW::ErrorWordsFromXpReason(s_nWords, 0, s_ePlatform);
            s_aDrawn.clear();
            Boxes::Draw();
            std::string sTitle, sBody, sWant;
            int nEnd = rc.nY + 2;
            for (size_t n = 0; n < s_aDrawn.size(); n++) {
                const Drawn& d = s_aDrawn[n];
                const bool bFits = d.nLeft >= rc.nX + 20 && d.nRight <= rc.nX + rc.nWidth - 20 && d.nTop >= nEnd && d.nBottom <= rc.nY + rc.nHeight - 2;
                Check(bFits, "the line fits into the box");
                if (!bFits) fprintf(stderr, "      reason %d at %dx%d: %s\n", s_nWords, t[0], t[1], d.sText.c_str());
                nEnd = d.nBottom;
                if (n + 1 < s_aDrawn.size()) (d.nFont == 2 ? sTitle : sBody) += d.sText + " ";
            }
            for (const std::string& s : tMsg.aParagraphs) sWant += s + " ";
            Check(!tMsg.sTitle.empty() && sTitle == tMsg.sTitle + " ", "the whole title");
            Check(sBody == sWant, "all of the words");
            if (sBody != sWant) fprintf(stderr, "      reason %d at %dx%d: %s\n", s_nWords, t[0], t[1], sBody.c_str());
            nLongTitles += tMsg.sTitle.size() * 16 > (size_t)rc.nWidth - 40;
        }
    }
    Check(nLongTitles > 0, "one of the titles needs two lines");
    s_nWords = 0;
    D2Client::UI::ui::ScreenSizeX = nOldX;
    D2Client::UI::Inv::ScreenSizeY = nOldY;
}

void Tests() {
    GoodGame("a good game");
    s_bSlowLeave = true;
    GoodGame("the answer to leaving comes at once");
    s_bSlowLeave = false;

    Early("no ticket", "delay=5 game=TICKET", XP_REASON_TICKET);
    Early("full", "delay=5 game=GAME_FULL", XP_REASON_GAME_FULL);
    Early("a hero for D2R", "delay=5 game=WARLOCK", XP_REASON_WARLOCK);
    Early("no answer", "delay=5 hang=game limit=300", XP_REASON_NO_ANSWER);
    GoodGame("after the early ends");

    // Open, but no AF 00.
    s_sCase = "waits for the start";
    for (const bool bLost : {false, true}) {
        std::thread tClock([bLost] {
            Wait([] { return RealmGame::IsOpen(); });
            std::this_thread::sleep_for(150ms);
            if (!bLost) Later(10001);
        });
        xp_stub_script(bLost ? "delay=5 drop_game=250:LOST" : "delay=5");
        Join();
        s_bNoStart = true;
        const double fStart = Now();
        geGameType = GAMETYPE_BNET;
        Mode::ClientAppModeQueue(APPMODE_ENTERGAME);
        Mode::QServerStartServer();
        tClock.join();
        Check(!Enter() && Now() - fStart < 3, "ends");
        Leave(bLost ? XP_REASON_LOST : XP_REASON_NO_ANSWER);
        s_bNoStart = false;
    }
    // 1.14d's own refusals.
    const struct { uint32_t nCode; int32_t nReason; } aRefusals[] = {{0x10, XP_REASON_GAME_FULL}, {4, XP_REASON_NOT_ALLOWED}, {0x1a, XP_REASON_NOT_ALLOWED}, {0x7fffffff, XP_REASON_NOT_ALLOWED}};
    for (const auto& t : aRefusals) {
        Begin("refused in 1.14d's way", "delay=5");
        Check(Enter(), "starts");
        uint8_t aRefused[5] = {0xb4};
        memcpy(aRefused + 1, &t.nCode, 4);
        D2Client::GAME::SCmd::SCmdConnectionState(aRefused, sizeof(aRefused));
        if (D2CLIENT_ExitVar3) {
            Leave(t.nReason);
        } else {
            D2Client::GAME::Msg::SendLeaveGame();  // a number that 1.14d leaves alone
            Leave(XP_REASON_NONE);
        }
    }

    // Loading.
    Begin("lost while loading", "delay=5 drop_game=100:LOST");
    Check(Enter() && FramesUntilOut() && !Boxes::HasUnreadEnd() == false, "ends without a world");
    Leave(XP_REASON_LOST);
    Begin("loads for ever", "delay=5");
    Check(Enter(), "starts");
    Later(29000);
    Frame();
    Check(!D2CLIENT_ExitVar3, "30 seconds are allowed");
    Later(1100);
    Frame();
    Check(D2CLIENT_ExitVar3, "and no more");
    Leave(XP_REASON_NO_ANSWER);
    Begin("an act loads for ever", "delay=5");
    Check(Enter(), "starts");
    gLevelLoadInProgress = 1;
    Later(299000);
    Frame();
    Check(!D2CLIENT_ExitVar3, "300 seconds are allowed");
    Later(1100);
    Frame();
    Check(D2CLIENT_ExitVar3, "and no more");
    Leave(XP_REASON_NO_ANSWER);
    GoodGame("after the loading ends");

    // Playing: the box stays over the world until it is put away, in each way.
    struct Way {
        const char* szName;
        std::function<bool()> fnDo;
    };
    const auto PadWay = [](Pad::Command eCommand) {
        return [eCommand] {
            Pad::Intent t = {};
            t.nPressed = Pad::CommandBit(eCommand);
            return Boxes::StepPad(t, 0);
        };
    };
    const Way aWays[] = {
        {"Escape", [] { return KeyDown(0x1b); }},
        {"Return", [] { return KeyDown(0xd); }},
        {"a tap", [] { return Send(0, 0x201) && Send(0, 0x202); }},
        {"the pad's select", PadWay(Pad::kCmdMenuSelect)},
        {"the pad's back", PadWay(Pad::kCmdMenuBack)},
    };
    for (const Way& tWay : aWays) {
        Begin(tWay.szName, "delay=5 drop_game=80:LOST");
        Check(Enter(), "starts");
        Playing();
        Check(FramesUntilBox(), "the box comes over the world");
        Check(D2Client::Input::GetContext() == Pad::kContextMenu, "the pad is in a menu");
        Check(!Send(0, 0x202), "a finger from before the box is not the box's");
        Check(tWay.fnDo() && Boxes::IsOpen(), "a hand that was already moving puts nothing away");
        Check(!KeyUp('Q') && !Send(0, 0x105, 0x12) && !Send(0, 0x205), "what was held before the box is let go in the game");
        for (uint32_t nKey = 0; nKey < 256; nKey++) {
            if (nKey != 0x1b && nKey != 0xd) Check(KeyDown(nKey) && KeyUp(nKey), "no key reaches the game");
        }
        Check(Send(0, 0x104, 0x79) && Send(0, 0x105, 0x79) && Send(0, 0x102, 'a'), "nor an Alt key or a letter");
        Check(Send(0, 0x204) && Send(0, 0x205) && !Send(0, 0x205), "nor the right button, and its release once");
        Check(Send(0, 0x207) && Send(0, 0x208) && Send(0, 0x20a) && Send(0, 0x20b, 0x10000) && Send(0, 0x20c, 0x10000), "nor the others");
        for (int i = 0; i < 20; i++) Frame();
        Check(!D2CLIENT_ExitVar3 && Boxes::IsOpen(), "the game waits for the player");
        Later(501);
        Check(KeyDown('A') && Send(0, 0x204) && Boxes::IsOpen(), "only its own keys put it away");
        Check(Send(0, 0x201) && Send(0, 0x202, Pad::kOwnReleaseFlag | Pad::kOwnCancelFlag) && Boxes::IsOpen(), "a finger that was taken away does not");
        D2Client::Input::PublishTouch(true);
        const uint64_t nUnderBox = s_nTouchScreen;
        Check(tWay.fnDo() && !Boxes::IsOpen(), "put away");
        D2Client::Input::PublishTouch(true);
        Check(s_nTouchScreen != nUnderBox, "touch hears of another screen");
        Frame();
        Check(D2CLIENT_ExitVar3 && !Boxes::HasUnreadEnd(), "then the game ends");
        const int nScreens = s_nEndScreens;
        Leave(XP_REASON_LOST);
        Check(nScreens == s_nEndScreens, "and nothing is said twice");
    }
    for (const char* szReason : {"INTERNAL", "PROTOCOL", "CLOSED", "NO_NETWORK", "REVOKED", "NOT_TRANSLATABLE", "TOO_SLOW", "PAGE", "GAME_OVER"}) {
        Begin(szReason, (std::string("delay=5 drop_game=50:") + szReason).c_str());
        Check(Enter(), "starts");
        Playing();
        Check(FramesUntilBox(), "the box comes over the world");
        s_pRoom = nullptr;  // the world goes first
        Frame();
        Check(D2CLIENT_ExitVar3 && Boxes::HasUnreadEnd(), "without a world it is read after the game");
        Leave(RealmGame::GetEnd().nReason);
    }
    // The box is still open when the player leaves by the menu.
    Begin("left under the box", "delay=5 drop_game=50:LOST");
    Check(Enter(), "starts");
    Playing();
    Check(FramesUntilBox(), "the box comes");
    D2Client::GAME::Msg::SendLeaveGame();
    Leave(XP_REASON_LOST);

    // Broken frames.
    const std::vector<uint8_t> aBroken[] = {{0xaf, 0}, {0xff}, {0xec, 7, 0, 0, 0}, {0x26, 1, 2, 3}, {0x5b, 5, 0, 1, 1}, {0xb3, 1, 1, 1, 1, 1, 1, 1}, {0x05, 0}};
    for (const auto& tFrame : aBroken) {
        Begin("a broken frame", "delay=5");
        Check(Enter(), "starts");
        Playing();
        Feed(tFrame);
        Check(FramesUntilBox(), "the box comes");
        Leave(XP_REASON_PROTOCOL);
    }
    // The server's goodbye, then its reason.
    Begin("the world is over", "delay=5 seconds=1");
    Check(Enter(), "starts");
    Playing();
    Check(FramesUntilOut(4), "ends by the server's 0x06");
    Check(Wait([] { return RealmGame::GetEnd().nReason == XP_REASON_GAME_OVER; }), "the channel's reason comes after it");
    Leave(XP_REASON_GAME_OVER);
    // 0x05 and 0x06: the loop ends without ConnectionRefused, and before the channel says why.
    Begin("goodbye alone", "delay=5 drop_game=250:REVOKED");
    Check(Enter(), "starts");
    Playing();
    D2CLIENT_ExitVar3 = 1;
    s_fnEachTurn = [] {
        if (RealmGame::GetEnd().nReason == XP_REASON_REVOKED) {
            Later(501);
            KeyDown(0xd);
        }
    };
    Mode::SetExitVar1(1);
    Game::TellRealmEnd();
    s_fnEachTurn = nullptr;
    Check(!Mode::GetQuitGame(), "to the menu");
    Leave(XP_REASON_REVOKED);
    // The window is closed in a game that is over: no screen holds it up.
    Begin("closed window", "delay=5 drop_game=50:LOST");
    Check(Enter(), "starts");
    Playing();
    Check(FramesUntilBox(), "the box comes");
    Mode::SetExitVar1(1);
    Game::TellRealmEnd();
    Check(Mode::GetQuitGame() && Boxes::HasUnreadEnd(), "it goes on to the desktop");
    Leave(XP_REASON_LOST);
    Begin("goodbye first", "delay=5 drop_game=250:REVOKED");
    Check(Enter(), "starts");
    Playing();
    Feed({0x06});
    Check(FramesUntilOut() && RealmGame::GetEnd().nReason == XP_REASON_CLOSED, "ends by the server's 0x06");
    Check(Boxes::StepEndScreen(0) == 0, "the end screen");
    const uint64_t nScreen = Boxes::ScreenNumber();
    Check(Wait([] { return RealmGame::GetEnd().nReason == XP_REASON_REVOKED; }) && Boxes::StepEndScreen(0) == 0 && Boxes::ScreenNumber() != nScreen, "the better reason is shown");
    WordsFit();
    Leave(XP_REASON_REVOKED);
    // Nothing that is sent gets taken.
    Begin("a full queue", "delay=5");
    Check(Enter(), "starts");
    Playing();
    Check(xp_stub_script("delay=5 stall=1") == XP_OK, "the script is good");
    char aSpeak[200] = {0x15};
    for (int i = 0; i < 20000 && RealmGame::GetEnd().nReason == XP_REASON_NONE; i++) {
        Client::SendPacketAfterChecks(sizeof(aSpeak), 0, aSpeak);
    }
    Check(FramesUntilBox(), "the box comes");
    Leave(XP_REASON_LOST);

    // Leaving waits for nothing on a dead channel.
    Begin("shut down with the server gone", "delay=5 drop_game=50:LOST");
    Check(Enter() && Wait([] { return !Client::IsConnected(); }), "gone");
    D2GS_Connected = 1;
    Leave(XP_REASON_LOST);
    GoodGame("after all of them");
    GoodGame("and again");

    // The realm is off: none of it.
    s_sCase = "the realm is off";
    D2Net::SRC::RealmLink::SetActive(false);
    s_nPanelsClosed = 0;
    D2CLIENT_ExitVar3 = 0;
    Game::ConnectionRefused(7);
    Boxes::Frame();
    Check(s_nPanelsClosed == 1 && D2CLIENT_ExitVar3 && !Boxes::IsOurs() && !Boxes::IsOpen() && !Boxes::HasUnreadEnd(), "1.14d's own message");
    Boxes::OpenPanel();
    Check(!Boxes::IsOpen(), "no panel");
}

}  // namespace

int main() {
    char szDir[] = "/tmp/realm_hooks_ends_XXXXXX";
    uint8_t aTrust[32] = {};
    xp_config t = {};
    t.struct_size = sizeof(t);
    t.abi_version = XP_ABI_VERSION;
    t.host = "127.0.0.1:24111";
    t.trust = aTrust;
    t.trust_size = sizeof(aTrust);
    t.trust_kind = XP_TRUST_FINGERPRINT;
    t.data_dir = mkdtemp(szDir);
    t.client_version = "1.14d";
    Check(xp_open(&t) == XP_OK, "the library opens");
    D2Net::SRC::RealmLink::SetActive(true);
    Tests();
    xp_close();
    fprintf(stderr, "realm_hooks_game_ends: %d checks, %d failed\n", s_nChecks, s_nFailures);
    fflush(nullptr);
    std::string sRemove = szDir;
    rmdir(sRemove.c_str());
    _exit(s_nFailures ? 1 : 0);
}
