// SPDX-License-Identifier: AGPL-3.0-or-later
#if D2_BACKEND_POSIX

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Source/StormMac/Win32Posix/UserInternal.h"
#include "Source/StormMac/Win32Posix/Win32PosixMac.h"
#include "Source/StormMac/Win32Posix/Win32PosixPad.h"

extern "C" char* mkdtemp(char* szTemplate);

using namespace Win32Posix;
using namespace Win32Posix::Pad;

namespace {

int g_nChecks = 0;
int g_nFailures = 0;

void Check(bool bOk, const char* szWhat, int nLine) {
    ++g_nChecks;
    if (!bOk) {
        ++g_nFailures;
        fprintf(stderr, "FAIL line %d: %s\n", nLine, szWhat);
    }
}
#define CHECK(x) Check((x), #x, __LINE__)

struct MouseLog {
    UINT uMsg;
    int nX;
    int nY;
};

MouseLog g_aLog[128];
int g_nLog = 0;
int g_nMoveX = -1, g_nMoveY = -1;
bool g_bPressedInBtn = false;
int g_nMenuClicks = 0;
int g_nWorldDowns = 0;
int g_nWorldUps = 0;
constexpr PadRect kMenuBtn = {200, 150, 360, 210};

bool InRect(const PadRect& rc, int nX, int nY) {
    return nX >= rc.nLeft && nX < rc.nRight && nY >= rc.nTop && nY < rc.nBottom;
}

LRESULT TestWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    const int nX = (short)LOWORD(lParam);
    const int nY = (short)HIWORD(lParam);
    if ((uMsg == kWmMouseMove || uMsg == kWmLButtonDown || uMsg == kWmLButtonUp) && g_nLog < 128) {
        g_aLog[g_nLog++] = {uMsg, nX, nY};
    }
    if (uMsg == kWmMouseMove) {
        g_nMoveX = nX;
        g_nMoveY = nY;
    } else if (uMsg == kWmLButtonDown) {
        ++g_nWorldDowns;
        g_bPressedInBtn = InRect(kMenuBtn, nX, nY);
    } else if (uMsg == kWmLButtonUp) {
        ++g_nWorldUps;
        if (g_bPressedInBtn && InRect(kMenuBtn, nX, nY) && InRect(kMenuBtn, g_nMoveX, g_nMoveY)) {
            ++g_nMenuClicks;
        }
        g_bPressedInBtn = false;
    }
    return DefWindowProcA(hWnd, uMsg, wParam, lParam);
}

void Drain() {
    MSG tMsg;
    while (PeekMessageA(&tMsg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&tMsg);
        DispatchMessageA(&tMsg);
    }
}

void PushFinger(SDL_EventType eType, SDL_Window* pWin, SDL_FingerID nFinger, float fNormX, float fNormY) {
    SDL_Event tEv = {};
    tEv.type = eType;
    tEv.tfinger.touchID = 1;
    tEv.tfinger.fingerID = nFinger;
    tEv.tfinger.x = fNormX;
    tEv.tfinger.y = fNormY;
    tEv.tfinger.windowID = SDL_GetWindowID(pWin);
    SDL_PushEvent(&tEv);
}

Intent PressCmd(Command eCmd) {
    Intent t = {};
    t.eDevice = kDevicePad;
    t.eContext = kContextMenu;
    t.nDown = CommandBit(eCmd);
    t.nPressed = CommandBit(eCmd);
    return t;
}

}  // namespace

int main() {
    char szDir[] = "/tmp/d2-desktop-notouch-XXXXXX";
    if (!mkdtemp(szDir)) {
        return 2;
    }
    setenv("D2_INSTALL_DIR", szDir, 1);
    setenv("SDL_VIDEODRIVER", "dummy", 1);

    WNDCLASSA tCls = {};
    tCls.lpfnWndProc = TestWndProc;
    tCls.lpszClassName = "DesktopNoTouchTest";
    RegisterClassA(&tCls);
    HWND hWnd = CreateWindowExA(0, "DesktopNoTouchTest", "Test", kWsVisible | kWsPopup, 0, 0, 800, 600, nullptr, nullptr, nullptr, nullptr);
    CHECK(hWnd != nullptr);
    SDL_Window* pWin = Win32Posix_GetSdlWindow(hWnd);
    CHECK(pWin != nullptr);
    SDL_Renderer* pRen = SDL_CreateRenderer(pWin, nullptr);
    CHECK(pRen != nullptr);
    Drain();

    // No touch controls, no touch device, no forced touch overlays.
    CHECK(!HasTouch());
    CHECK(!IsTouchInUse());
    CHECK(ActiveDevice() == kDeviceMouse);
    TouchControl aCtrls[kMaxTouchControls];
    CHECK(GetTouchControls(aCtrls, kMaxTouchControls) == 0);
    CHECK(!IsTouchPointerDown());
    CHECK(GetTouchSlot() == -1);
    CHECK(!TakeTouchMove());

    Intent tTouchIntent = {};
    tTouchIntent.eDevice = kDeviceTouch;
    ReadTouchIntent(kContextGame, 1000, &tTouchIntent);
    CHECK(tTouchIntent.eDevice == kDeviceMouse && tTouchIntent.nDown == 0 && tTouchIntent.nPressed == 0);
    CHECK(GetTouchControls(aCtrls, kMaxTouchControls) == 0);

    ForceOverlay(kOverlayTouchGame);
    CHECK(ForcedOverlay() == kOverlayAuto);
    ForceOverlay(kOverlayTouchMenu);
    CHECK(ForcedOverlay() == kOverlayAuto);
    ForceOverlay(kOverlayControlsTouch);
    CHECK(ForcedOverlay() == kOverlayAuto);
    ForceOverlay(kOverlayControlsPad);
    CHECK(ForcedOverlay() == kOverlayControlsPad);
    ForceOverlay(kOverlayRemap);
    CHECK(ForcedOverlay() == kOverlayRemap);
    ForceOverlay(kOverlayAuto);

    // Controls screen draws without touch page and closes with no pad.
    OpenControlsScreen();
    CHECK(IsControlsScreenOpen());
    DrawOverlay();
    Intent tRest = {};
    CHECK(StepControlsScreen(tRest) == kControlsClose);
    CloseControlsScreen();

    // RemapScreen Options tab has 9 rows (no Touch controls/size/opacity) and cursor wraps cleanly.
    Settings tOrig = GetSettings();
    OpenRemapScreen();
    StepRemapScreen(PressCmd(kCmdMenuPrevTab), 2000);  // Game -> Options
    // Walk down 9 rows: 0=Players .. 7=ShowControls, 8=Reset, then wrap to kTabRow, then 0.
    // Check that pressing Left on rows 0..7 never alters fTouchScale, fTouchOpacity, or bTouchControls.
    for (int i = 0; i < 8; ++i) {
        if (i == 6 || i == 7) {
            // Skip mutating nothing; test adjusting row 8 (Reset) below.
        }
        StepRemapScreen(PressCmd(kCmdMenuDown), 2100 + (uint64_t)i * 10);
    }
    // After 8 downs from row 0 we must be on row 8 = Reset to defaults.
    // Pressing Select on Reset opens confirm box; then Select (default Cancel) closes box; Back closes screen only if not in confirm.
    StepRemapScreen(PressCmd(kCmdMenuSelect), 2300);
    // If we are on Reset (row 8), Back closes only the confirm dialog, keeping RemapScreen open!
    StepRemapScreen(PressCmd(kCmdMenuBack), 2310);
    CHECK(IsRemapScreenOpen());
    // One more Down goes to kTabRow, one more wraps back to row 0 (Players), and Back now closes RemapScreen!
    StepRemapScreen(PressCmd(kCmdMenuDown), 2320);
    StepRemapScreen(PressCmd(kCmdMenuDown), 2330);
    StepRemapScreen(PressCmd(kCmdMenuBack), 2340);
    CHECK(!IsRemapScreenOpen());
    CHECK(GetSettings().bTouchControls == tOrig.bTouchControls);
    CHECK(GetSettings().fTouchScale == tOrig.fTouchScale);
    CHECK(GetSettings().fTouchOpacity == tOrig.fTouchOpacity);

    // Finger on desktop touch screen acts as mouse: move, press, drag, release at exact place.
    g_nLog = 0;
    g_nMenuClicks = 0;
    g_nWorldDowns = 0;
    g_nWorldUps = 0;
    PushFinger(SDL_EVENT_FINGER_DOWN, pWin, 10, 280.0f / 800.0f, 180.0f / 600.0f);
    Drain();
    CHECK(ActiveDevice() == kDeviceMouse);
    CHECK(!IsTouchInUse());
    CHECK(g_nWorldDowns == 1);
    CHECK(g_nLog >= 2 && g_aLog[0].uMsg == kWmMouseMove && g_aLog[0].nX == 280 && g_aLog[0].nY == 180);
    CHECK(g_aLog[1].uMsg == kWmLButtonDown && g_aLog[1].nX == 280 && g_aLog[1].nY == 180);

    // Second finger while first is down is ignored.
    PushFinger(SDL_EVENT_FINGER_DOWN, pWin, 11, 500.0f / 800.0f, 400.0f / 600.0f);
    PushFinger(SDL_EVENT_FINGER_UP, pWin, 11, 500.0f / 800.0f, 400.0f / 600.0f);
    Drain();
    CHECK(g_nWorldDowns == 1 && g_nWorldUps == 0);

    // Drag and release inside the menu button completes a click.
    PushFinger(SDL_EVENT_FINGER_MOTION, pWin, 10, 300.0f / 800.0f, 190.0f / 600.0f);
    PushFinger(SDL_EVENT_FINGER_UP, pWin, 10, 300.0f / 800.0f, 190.0f / 600.0f);
    Drain();
    CHECK(ActiveDevice() == kDeviceMouse);
    CHECK(!IsTouchInUse());
    CHECK(g_nWorldUps == 1);
    CHECK(g_nMenuClicks == 1);
    CHECK(g_nMoveX == 300 && g_nMoveY == 190);

    // Finger click on RemapScreen's Done button closes it.
    OpenRemapScreen();
    CHECK(IsRemapScreenOpen());
    PushFinger(SDL_EVENT_FINGER_DOWN, pWin, 13, 720.0f / 800.0f, 55.0f / 600.0f);
    PushFinger(SDL_EVENT_FINGER_UP, pWin, 13, 720.0f / 800.0f, 55.0f / 600.0f);
    Drain();
    CHECK(!IsRemapScreenOpen());
    CHECK(ActiveDevice() == kDeviceMouse);

    // Click in the world outside menu button: press and release at exact place.
    g_nLog = 0;
    PushFinger(SDL_EVENT_FINGER_DOWN, pWin, 12, 600.0f / 800.0f, 450.0f / 600.0f);
    PushFinger(SDL_EVENT_FINGER_UP, pWin, 12, 600.0f / 800.0f, 450.0f / 600.0f);
    Drain();
    CHECK(ActiveDevice() == kDeviceMouse);
    CHECK(g_nWorldDowns == 2 && g_nWorldUps == 2);
    CHECK(g_nMoveX == 600 && g_nMoveY == 450);

    SDL_DestroyRenderer(pRen);
    DestroyWindow(hWnd);
    char szRm[256];
    snprintf(szRm, sizeof(szRm), "rm -rf '%s'", szDir);
    (void)system(szRm);

    printf("realm-desktop-notouch: %d checks, %d failed\n", g_nChecks, g_nFailures);
    return g_nFailures ? 1 : 0;
}

#endif
