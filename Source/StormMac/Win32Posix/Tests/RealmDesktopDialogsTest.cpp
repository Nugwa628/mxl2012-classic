// SPDX-License-Identifier: AGPL-3.0-or-later
// The desktop program's dialogs (DesktopDialogs.h) on SDL's dummy video driver, with a stand-in for the system's dialog.
#if D2_BACKEND_POSIX

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#include "Source/StormMac/Win32Posix/DesktopDialogs.h"
#include "Source/StormMac/Win32Posix/Tests/TestArchive.h"
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"
#include "Source/StormMac/Win32Posix/Win32PosixShell.h"
#include "Source/StormMac/Win32Posix/UserInternal.h"

using namespace Win32Posix;
namespace fs = std::filesystem;

namespace {

int g_nChecks = 0;
int g_nFailures = 0;

void Check(bool bOk, const char* szWhat, int nLine) {
    ++g_nChecks;
    if (!bOk) {
        ++g_nFailures;
        printf("FAIL line %d: %s\n", nLine, szWhat);
    }
}
#define CHECK(x) Check((x), #x, __LINE__)

const DesktopDialogs::System g_tReal = DesktopDialogs::g_tSystem;

void Write(const fs::path& tPath, const std::string& sData) { std::ofstream(tPath, std::ios::binary) << sData; }

std::string Read(const fs::path& tPath) {
    std::ostringstream tOut;
    tOut << std::ifstream(tPath, std::ios::binary).rdbuf();
    return tOut.str();
}

void PushKey(SDL_Keycode nKey, SDL_Scancode nScan, bool bDown) {
    SDL_Event t = {};
    t.type = bDown ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    t.key.windowID = SDL_GetWindowID(Win32Posix_GetSdlWindow(MainWindow()));
    t.key.key = nKey;
    t.key.scancode = nScan;
    t.key.down = bDown;
    SDL_PushEvent(&t);
}

void PushClick(bool bDown) {
    SDL_Event t = {};
    t.type = bDown ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    t.button.windowID = SDL_GetWindowID(Win32Posix_GetSdlWindow(MainWindow()));
    t.button.button = SDL_BUTTON_LEFT;
    t.button.down = bDown;
    t.button.clicks = 1;
    t.button.x = t.button.y = 20;
    SDL_PushEvent(&t);
}

struct Seen {
    int nInput = 0, nOwn = 0, nClose = 0;
};

Seen TakeAll() {
    Seen tSeen;
    MSG t;
    while (PeekMessageA(&t, nullptr, 0, 0, PM_REMOVE)) {
        tSeen.nInput += (t.message >= kWmKeyDown && t.message <= kWmSysChar) || (t.message >= kWmLButtonDown && t.message <= kWmMouseHWheel);
        tSeen.nOwn += t.message == 0x8001;
        tSeen.nClose += t.message == kWmClose;
        if (t.message == kWmPaint) {
            ValidateRect(t.hwnd, nullptr);
        }
    }
    return tSeen;
}

std::thread g_tDialog;
int g_nDialogs;
bool g_bSecondRefused;
DesktopDialogs::Done g_pfnLate;
void* g_pLateUser;

// Answers from a thread of its own after a click and an Escape, whose release comes only after the answer.
void SlowDialog(bool, DesktopDialogs::Done pfnDone, void* pUser, uint32_t) {
    ++g_nDialogs;
    std::string s;
    g_bSecondRefused = !DesktopDialogs::PickFile("again", &s) && g_nDialogs == 1;
    PostMessageA(MainWindow(), 0x8001, 0, 0);
    g_tDialog = std::thread([=] {
        PushClick(true);
        PushClick(false);
        SDL_Delay(150);
        PushKey(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE, true);
        const char* aszPaths[] = {"/made/up/login file", nullptr};
        pfnDone(pUser, aszPaths, -1);
        for (int i = 0; i < 8; ++i) {
            SDL_Delay(100);
            PushKey(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE, true);
        }
        PushKey(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE, false);
    });
}

void CancelledDialog(bool, DesktopDialogs::Done pfnDone, void* pUser, uint32_t) {
    ++g_nDialogs;
    const char* aszPaths[] = {nullptr};
    pfnDone(pUser, aszPaths, -1);
}

// Never answers while the game runs; the game is asked to close.
void LeftOpenDialog(bool, DesktopDialogs::Done pfnDone, void* pUser, uint32_t) {
    ++g_nDialogs;
    g_pfnLate = pfnDone;
    g_pLateUser = pUser;
    SDL_Event t = {};
    t.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&t);
}

bool g_bSawFolder = false;
bool g_bSawAcceptLabel = false;
std::string g_sPickAnswer;

void FolderSpyDialog(bool bFolder, DesktopDialogs::Done pfnDone, void* pUser, uint32_t hProps) {
    ++g_nDialogs;
    g_bSawFolder = bFolder;
    g_bSawAcceptLabel = SDL_GetStringProperty(hProps, SDL_PROP_FILE_DIALOG_ACCEPT_STRING, nullptr) != nullptr;
    const char* aszPaths[] = {g_sPickAnswer.empty() ? nullptr : g_sPickAnswer.c_str(), nullptr};
    pfnDone(pUser, aszPaths, -1);
}

void TestFileUrl() {
    using DesktopDialogs::FileUrl;
    CHECK(FileUrl("/srv/a/.local/share/x-y_z~1") == "file:///srv/a/.local/share/x-y_z~1");
    CHECK(FileUrl("/a b/#1?/100%/\xC3\xA9") == "file:///a%20b/%231%3F/100%25/%C3%A9");
    CHECK(FileUrl("C:/Games/J\xC3\xB6rg/App Data") == "file:///C:/Games/J%C3%B6rg/App%20Data");
    CHECK(FileUrl("//server/share/a:b") == "file://server/share/a%3Ab");
}

void TestWaiting() {
    std::string sPath;
    TakeAll();

    DesktopDialogs::g_tSystem.pfnShowDialog = SlowDialog;
    CHECK(DesktopDialogs::PickFile("q", &sPath));
    CHECK(sPath == "/made/up/login file");
    CHECK(g_bSecondRefused);
    CHECK(g_nDialogs == 1);
    const Seen tSeen = TakeAll();
    CHECK(tSeen.nInput == 0);
    CHECK(tSeen.nOwn == 1);
    CHECK((GetAsyncKeyState(kVkEscape) & 1) == 0);
    CHECK(GetKeyState(kVkEscape) >= 0);
    g_tDialog.join();

    DesktopDialogs::g_tSystem.pfnShowDialog = CancelledDialog;
    sPath.clear();
    CHECK(!DesktopDialogs::PickFile("q", &sPath));
    CHECK(g_nDialogs == 2);  // it was really shown: the one before has let go
    CHECK(sPath.empty());

    // No dialog without a display: false, and at once.
    DesktopDialogs::g_tSystem = g_tReal;
    const Uint64 nStart = SDL_GetTicks();
    CHECK(!DesktopDialogs::PickFile("q", &sPath));
    Phone::Open(Phone::Page::Files);
    CHECK(SDL_GetTicks() - nStart < 5000);

    // Its answer comes after the wait has ended, and until then there is no other dialog.
    DesktopDialogs::g_tSystem.pfnShowDialog = LeftOpenDialog;
    g_nDialogs = 0;
    CHECK(!DesktopDialogs::PickFile("q", &sPath));
    CHECK(TakeAll().nClose == 1);
    CHECK(!DesktopDialogs::PickFile("q", &sPath));
    CHECK(g_nDialogs == 1);
    const char* aszPaths[] = {"/late", nullptr};
    g_pfnLate(g_pLateUser, aszPaths, -1);
    CHECK(sPath.empty());
    DesktopDialogs::g_tSystem.pfnShowDialog = CancelledDialog;
    CHECK(!DesktopDialogs::PickFile("q", &sPath));
    CHECK(g_nDialogs == 2);  // and after it there is one again
}

// While a game loads nobody can act on a close: it waits, and comes once.
void TestKeptClose() {
    SDL_Event t = {};
    t.type = SDL_EVENT_QUIT;
    TakeAll();
    Win32Posix_KeepClose(true);
    SDL_PushEvent(&t);
    SDL_PushEvent(&t);
    CHECK(TakeAll().nClose == 0);
    PostMessageA(MainWindow(), 0x0112, 0xF060, 0);  // Alt+F4 as the game sees it
    CHECK(TakeAll().nClose == 0);
    CHECK(Win32Posix_QuitPending());
    Win32Posix_KeepClose(false);
    CHECK(TakeAll().nClose == 1);
    CHECK(!Win32Posix_QuitPending());
    Win32Posix_KeepClose(true);
    Win32Posix_KeepClose(false);
    CHECK(TakeAll().nClose == 0);
    PostMessageA(MainWindow(), 0x0010, 0, 0);  // already waiting when the game begins to load
    Win32Posix_KeepClose(true);
    CHECK(TakeAll().nClose == 0 && Win32Posix_QuitPending());
    Win32Posix_KeepClose(false);
    CHECK(TakeAll().nClose == 1);
}

std::string g_sUrl;
int g_nUrls;
bool TakeUrl(const char* szUrl) {
    g_sUrl = szUrl;
    if (++g_nUrls < 3) {
        Phone::Open(Phone::Page::Files);
    }
    return true;
}

void TestPages(const fs::path& tRoot) {
    DesktopDialogs::g_tSystem.pfnOpenUrl = TakeUrl;
    Phone::Open(Phone::Page::Files);
    CHECK(g_sUrl == DesktopDialogs::FileUrl(InstallDir()));
    CHECK(g_nUrls == 1);
    CHECK(g_sUrl.find("data%20dir") != std::string::npos);

    const fs::path tMod = tRoot / "Median Next";
    const fs::path tEmpty = tRoot / "empty";
    fs::create_directories(tMod);
    fs::create_directories(tEmpty);
    Write(tMod / "Patch_D2.mpq", TestArchive::Make(3000, 3));
    const fs::path tIni = tRoot / "data dir" / "Win32Posix.ini";
    Write(tIni, "[Paths]\nModDir=/old\nModId=old-mod\n");
    const std::string sBefore = Read(tIni);
    const std::string sInstall = InstallDir(), sModMpq = ModMpqDir(), sId = ModId();

    setenv("D2_PICK_FOLDERS", (tEmpty.string() + "||" + tMod.string()).c_str(), 1);
    Phone::Open(Phone::Page::Mods);  // refused
    CHECK(Read(tIni) == sBefore);
    Phone::Open(Phone::Page::Mods);  // cancelled
    CHECK(Read(tIni) == sBefore);
    Phone::Open(Phone::Page::Mods);
    const std::string sAfter = Read(tIni);
    CHECK(sAfter.find("ModDir=" + fs::canonical(tMod).string() + "\r\n") != std::string::npos);
    CHECK(sAfter.find("ModId=median-next\r\n") != std::string::npos);
    CHECK(InstallDir() == sInstall && ModMpqDir() == sModMpq && ModId() == sId);
    unsetenv("D2_PICK_FOLDERS");

    // MODS never takes the characters away unasked: the same folder keeps them, a new one is asked about, one played before has its own.
    const auto Pick = [&](const fs::path& tFolder, const char* szSame) {
        std::string sSay;
        setenv("D2_PICK_SAME_MOD", szSame, 1);
        const bool bKept = DesktopDialogs::KeepModForNextStart(tFolder.string(), &sSay);
        unsetenv("D2_PICK_SAME_MOD");
        CHECK(bKept != sSay.empty());
        const std::string s = Read(tIni);
        const size_t n = s.find("ModId=") + 6;
        return bKept ? s.substr(n, s.find_first_of("\r\n", n) - n) : std::string();
    };
    const fs::path tNewer = tRoot / "Median Newer";
    fs::create_directories(tNewer);
    Write(tNewer / "Patch_D2.mpq", TestArchive::Make(3000, 4));
    Write(tIni, "[Paths]\nModDir=" + fs::canonical(tMod).string() + "\nModId=kept-id\n");
    CHECK(Pick(tMod, "new") == "kept-id");
    const std::string sKept = Read(tIni);
    CHECK(Pick(tNewer, "").empty() && Read(tIni) == sKept);
    CHECK(Pick(tNewer, "same") == "kept-id");
    Write(tIni, sKept);
    CHECK(Pick(tNewer, "new") == "median-newer");
    CHECK(Pick(tMod, "new") == "kept-id");
    // Another spelling of the same folder in the settings is not another folder.
    Write(tIni, "[Paths]\nModDir=" + fs::canonical(tRoot).string() + "/./Median Next/\nModId=kept-id\n");
    CHECK(Pick(tMod, "new") == "kept-id");
    CHECK(Pick(tNewer, "new") == "median-newer" && Pick(tMod, "new") == "kept-id");
    // D2_MOD names the characters of the folder it is picked with, and not those of the one before.
    setenv("D2_MOD", "given-id", 1);
    CHECK(Pick(tNewer, "") == "given-id");
    unsetenv("D2_MOD");
    CHECK(Pick(tMod, "") == "kept-id" && Pick(tNewer, "") == "given-id");

    std::string sPath;
    setenv("D2_PICK_FILES", "/x/one||/x/two", 1);
    CHECK(DesktopDialogs::PickFile("q", &sPath) && sPath == "/x/one");
    CHECK(!DesktopDialogs::PickFile("q", &sPath));
    CHECK(DesktopDialogs::PickFile("q", &sPath) && sPath == "/x/two");
    unsetenv("D2_PICK_FILES");
}

}  // namespace

int main() {
    std::string sRoot = (fs::temp_directory_path() / "d2-desktop-dialogs-XXXXXX").string();
    if (!mkdtemp(&sRoot[0])) {
        return 2;
    }
    const fs::path tRoot = sRoot;
    fs::create_directories(tRoot / "data dir");
    Write(tRoot / "d2data.mpq", TestArchive::Make(2000, 1));
    setenv("SDL_VIDEO_DRIVER", "dummy", 1);
    setenv("D2_INSTALL_DIR", (tRoot / "data dir").c_str(), 1);
    setenv("D2_MPQ_DIR", tRoot.c_str(), 1);
    for (const char* szName : {"D2_MOD", "D2_MOD_DIR", "D2_PICK_FOLDERS", "D2_PICK_FILES", "D2_POSIX_SCRIPT"}) {
        unsetenv(szName);
    }

    WNDCLASSA tClass = {};
    tClass.lpfnWndProc = DefWindowProcA;
    tClass.lpszClassName = "DialogTest";
    RegisterClassA(&tClass);
    CHECK(CreateWindowExA(0, "DialogTest", "t", kWsPopup | kWsVisible, 0, 0, 200, 100, nullptr, nullptr, nullptr, nullptr) != nullptr);
    CHECK(MainWindow() != nullptr);

    TestFileUrl();
    TestWaiting();
    TestKeptClose();
    TestPages(tRoot);

    // First-start folder picker uses DesktopDialogs (no zenity-breaking accept label; safe late answer on quit).
    {
        const fs::path tMod = tRoot / "Median First";
        fs::create_directories(tMod);
        Write(tMod / "Patch_D2.mpq", TestArchive::Make(3100, 9));
        const fs::path tIni = tRoot / "data dir" / "Win32Posix.ini";
        Write(tIni, "[Paths]\nModDir=/does-not-exist\nModId=old-mod\n");
        DesktopDialogs::g_tSystem.pfnShowDialog = LeftOpenDialog;
        g_nDialogs = 0;
        g_pfnLate = nullptr;
        g_pLateUser = nullptr;
        CHECK(POSIX_LocateGameData() == 0);
        CHECK(g_nDialogs == 1);
        TakeAll();
        const char* aszLate[] = {"/late/folder", nullptr};
        CHECK(g_pfnLate != nullptr);
        if (g_pfnLate) {
            g_pfnLate(g_pLateUser, aszLate, -1);
            g_pfnLate = nullptr;
        }
        DesktopDialogs::g_tSystem.pfnShowDialog = FolderSpyDialog;
        g_nDialogs = 0;
        g_bSawFolder = false;
        g_bSawAcceptLabel = true;
        g_sPickAnswer = tMod.string();
        CHECK(POSIX_LocateGameData() == 1);
        CHECK(g_nDialogs == 1);
        CHECK(g_bSawFolder);
        CHECK(!g_bSawAcceptLabel);
    }

    printf("realm-desktop-dialogs: %d checks, %d failed\n", g_nChecks, g_nFailures);
    std::error_code ec;
    fs::remove_all(tRoot, ec);
    return g_nFailures ? 1 : 0;
}

#endif
