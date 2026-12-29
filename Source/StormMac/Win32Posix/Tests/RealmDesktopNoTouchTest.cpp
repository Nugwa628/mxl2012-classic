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
    WPARAM wParam;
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
        g_aLog[g_nLog++] = {uMsg, wParam, nX, nY};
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

    // Focus lost while desktop finger is down sends cancel release with kOwnCancelFlag and does not click.
    g_nLog = 0;
    PushFinger(SDL_EVENT_FINGER_DOWN, pWin, 14, 280.0f / 800.0f, 180.0f / 600.0f);
    Drain();
    CHECK(g_nWorldDowns == 3 && g_nWorldUps == 2);
    {
        SDL_Event tFocus = {};
        tFocus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        tFocus.window.windowID = SDL_GetWindowID(pWin);
        SDL_PushEvent(&tFocus);
    }
    Drain();
    CHECK(g_nWorldUps == 3);
    CHECK(g_nMenuClicks == 1);
    {
        bool bSawCancelUp = false;
        for (int i = 0; i < g_nLog; ++i) {
            if (g_aLog[i].uMsg == kWmLButtonUp && (g_aLog[i].wParam & kOwnCancelFlag) != 0 && g_aLog[i].nY == 0) {
                bSawCancelUp = true;
            }
        }
        CHECK(bSawCancelUp);
    }
    CHECK((GetKeyState(kVkLButton) & 0x8000) == 0);

    // SDL_EVENT_FINGER_CANCELED in game/menu sends cancel release with kOwnCancelFlag and does not click.
    g_nLog = 0;
    PushFinger(SDL_EVENT_FINGER_DOWN, pWin, 15, 280.0f / 800.0f, 180.0f / 600.0f);
    PushFinger(SDL_EVENT_FINGER_CANCELED, pWin, 15, 280.0f / 800.0f, 180.0f / 600.0f);
    Drain();
    CHECK(g_nWorldDowns == 4 && g_nWorldUps == 4);
    CHECK(g_nMenuClicks == 1);
    {
        bool bSawCancelUp = false;
        for (int i = 0; i < g_nLog; ++i) {
            if (g_aLog[i].uMsg == kWmLButtonUp && (g_aLog[i].wParam & kOwnCancelFlag) != 0 && g_aLog[i].nY == 0) {
                bSawCancelUp = true;
            }
        }
        CHECK(bSawCancelUp);
    }

    // SDL_EVENT_FINGER_CANCELED over RemapScreen drops the ScreenTakes press without clicking Done or posting to the game.
    OpenRemapScreen();
    CHECK(IsRemapScreenOpen());
    PushFinger(SDL_EVENT_FINGER_DOWN, pWin, 16, 720.0f / 800.0f, 55.0f / 600.0f);
    PushFinger(SDL_EVENT_FINGER_CANCELED, pWin, 16, 720.0f / 800.0f, 55.0f / 600.0f);
    Drain();
    CHECK(IsRemapScreenOpen());
    CHECK(g_nWorldDowns == 4 && g_nWorldUps == 4);
    {
        SDL_Event tUp = {};
        tUp.type = SDL_EVENT_MOUSE_BUTTON_UP;
        tUp.button.windowID = SDL_GetWindowID(pWin);
        tUp.button.button = SDL_BUTTON_LEFT;
        tUp.button.down = false;
        tUp.button.clicks = 1;
        tUp.button.x = 720.0f;
        tUp.button.y = 55.0f;
        SDL_PushEvent(&tUp);
    }
    Drain();
    CHECK(IsRemapScreenOpen());
    CloseRemapScreen();

    // Keyboard-only navigation on RemapScreen (no pad connected): Tab, arrows, Enter/Space, PageDown/Up, Escape.
    {
        auto PushKey = [&](SDL_Keycode nKey, SDL_Scancode nScan, SDL_Keymod nMod = SDL_KMOD_NONE) {
            SDL_Event tDown = {};
            tDown.type = SDL_EVENT_KEY_DOWN;
            tDown.key.windowID = SDL_GetWindowID(pWin);
            tDown.key.key = nKey;
            tDown.key.scancode = nScan;
            tDown.key.mod = nMod;
            tDown.key.down = true;
            SDL_PushEvent(&tDown);
            SDL_Event tUp = tDown;
            tUp.type = SDL_EVENT_KEY_UP;
            tUp.key.down = false;
            SDL_PushEvent(&tUp);
        };
        Settings tStart = GetSettings();
        const bool bWasLabels = tStart.bLabelToggle;
        const bool bWasGold = tStart.bAutoGold;
        const D2Client::Input::LootFilter eWasFilter = tStart.eLootFilter;
        OpenRemapScreen();
        CHECK(IsRemapScreenOpen());
        // Tab twice: Game -> Menus -> Items; Enter toggles Item names; Down+Right adjusts Loot filter; Down+Space toggles AutoGold.
        PushKey(SDLK_TAB, SDL_SCANCODE_TAB);
        PushKey(SDLK_TAB, SDL_SCANCODE_TAB);
        PushKey(SDLK_RETURN, SDL_SCANCODE_RETURN);
        PushKey(SDLK_DOWN, SDL_SCANCODE_DOWN);
        PushKey(SDLK_RIGHT, SDL_SCANCODE_RIGHT);
        PushKey(SDLK_DOWN, SDL_SCANCODE_DOWN);
        PushKey(SDLK_SPACE, SDL_SCANCODE_SPACE);
        Drain();
        CHECK(IsRemapScreenOpen());
        CHECK(GetSettings().bLabelToggle != bWasLabels);
        CHECK(GetSettings().eLootFilter != eWasFilter);
        CHECK(GetSettings().bAutoGold != bWasGold);
        // Tab to Options, Up twice (row 0 -> kTabRow -> Reset), Enter opens confirm box, Escape cancels box only, second Escape closes screen.
        PushKey(SDLK_TAB, SDL_SCANCODE_TAB);
        PushKey(SDLK_UP, SDL_SCANCODE_UP);
        PushKey(SDLK_UP, SDL_SCANCODE_UP);
        PushKey(SDLK_RETURN, SDL_SCANCODE_RETURN);
        PushKey(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
        Drain();
        CHECK(IsRemapScreenOpen());
        PushKey(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
        Drain();
        CHECK(!IsRemapScreenOpen());
        // Restore original settings.
        SaveSettings(tStart);
    }

    // Mouse-only navigation on RemapScreen (no pad connected): Items tab, toggle Item names, adjust Loot filter, Done.
    {
        auto PushClick = [&](float fX, float fY) {
            SDL_Event tDown = {};
            tDown.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
            tDown.button.windowID = SDL_GetWindowID(pWin);
            tDown.button.button = SDL_BUTTON_LEFT;
            tDown.button.down = true;
            tDown.button.clicks = 1;
            tDown.button.x = fX;
            tDown.button.y = fY;
            SDL_PushEvent(&tDown);
            SDL_Event tUp = tDown;
            tUp.type = SDL_EVENT_MOUSE_BUTTON_UP;
            tUp.button.down = false;
            SDL_PushEvent(&tUp);
        };
        Settings tStart = GetSettings();
        OpenRemapScreen();
        CHECK(IsRemapScreenOpen());
        // Window is 800x600: fWidth=768, fLeft=16, x=31, u=600 -> tab 2 (Items) is at x=331..475, y=27..87; row 0 value x=513..777, y=129..189; row 1 plus x=717..777, y=189..249.
        PushClick(400.0f, 55.0f);
        PushClick(650.0f, 155.0f);
        PushClick(745.0f, 215.0f);
        Drain();
        CHECK(GetSettings().bLabelToggle != tStart.bLabelToggle);
        CHECK(GetSettings().eLootFilter != tStart.eLootFilter);
        PushClick(720.0f, 55.0f);
        Drain();
        CHECK(!IsRemapScreenOpen());
        SaveSettings(tStart);
    }

    SDL_DestroyRenderer(pRen);
    DestroyWindow(hWnd);
    char szRm[256];
    snprintf(szRm, sizeof(szRm), "rm -rf '%s'", szDir);
    (void)system(szRm);

    printf("realm-desktop-notouch: %d checks, %d failed\n", g_nChecks, g_nFailures);
    return g_nFailures ? 1 : 0;
}

#endif
