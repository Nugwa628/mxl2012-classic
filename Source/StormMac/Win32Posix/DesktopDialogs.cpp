// SPDX-License-Identifier: AGPL-3.0-or-later
// The system's own dialogs for the desktop program's buttons: MODS, FILES AND CHARACTERS and the login file.
#if D2_BACKEND_POSIX && !defined(__ANDROID__) && !D2_WIN32POSIX_HEADLESS

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>

#include "Source/StormMac/Win32Posix/DesktopDialogs.h"
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"
#include "Source/StormMac/Win32Posix/UserInternal.h"

using namespace Win32Posix;

namespace DesktopDialogs {

namespace {

constexpr const char* kTitle = "Diablo II";
constexpr const char* kFoldersEnv = "D2_PICK_FOLDERS";
constexpr const char* kFilesEnv = "D2_PICK_FILES";
constexpr Uint64 kQuietMs = 500;  // a held key repeats within this time
constexpr Uint64 kMostQuietMs = 3000;

bool HasDisplay() {
    const char* szDriver = SDL_GetCurrentVideoDriver();
    return szDriver && strcmp(szDriver, "dummy") != 0 && strcmp(szDriver, "offscreen") != 0;
}

void ShowSystemDialog(bool bFolder, Done pfnDone, void* pUser, SDL_PropertiesID hProps) {
    if (!HasDisplay()) {
        SDL_SetError("no display");
        pfnDone(pUser, nullptr, -1);
        return;
    }
    SDL_ShowFileDialogWithProperties(bFolder ? SDL_FILEDIALOG_OPENFOLDER : SDL_FILEDIALOG_OPENFILE, pfnDone, pUser, hProps);
}

bool OpenSystemUrl(const char* szUrl) {
    return HasDisplay() ? SDL_OpenURL(szUrl) : SDL_SetError("no display");
}

SDL_Window* GameWindow() { return Win32Posix_GetSdlWindow(MainWindow()); }

void Say(SDL_MessageBoxFlags nFlags, const std::string& sText) {
    fprintf(stderr, "Win32Posix: %s\n", sText.c_str());
    if (HasDisplay() && !getenv(kFoldersEnv) && !getenv(kFilesEnv) &&
        !SDL_ShowSimpleMessageBox(nFlags, kTitle, sText.c_str(), GameWindow())) {
        fprintf(stderr, "Win32Posix: SDL_ShowSimpleMessageBox failed (%s)\n", SDL_GetError());
    }
}

bool IsQuitting() {
    if (GameWindow()) {
        MSG tMsg;
        return PeekMessageA(&tMsg, nullptr, kWmClose, kWmClose, PM_NOREMOVE) != 0;
    }
    SDL_Event tEvent;
    while (SDL_PollEvent(&tEvent)) {
        if (tEvent.type == SDL_EVENT_QUIT) {
            return true;
        }
    }
    return false;
}

// Pumps, and drops the clicks, keys and text; all other messages wait for the game. True when there was input.
bool PumpWithoutInput() {
    bool bInput = false;
    MSG tMsg;
    while (PeekMessageA(&tMsg, nullptr, kWmKeyDown, kWmSysChar, PM_REMOVE) ||
           PeekMessageA(&tMsg, nullptr, kWmLButtonDown, kWmMouseHWheel, PM_REMOVE)) {
        if (tMsg.message == kWmQuit) {  // comes whatever is asked for
            PostQuitMessage(static_cast<int>(tMsg.wParam));
            break;
        }
        bInput = true;
    }
    return bInput;
}

// Until the click, key or pad button that ended the dialog is let go.
void DropLastInput() {
    const Uint64 nStart = SDL_GetTicks();
    Uint64 nLastInput = nStart;
    for (Uint64 nNow = nStart; nNow - nLastInput < kQuietMs && nNow - nStart < kMostQuietMs && !IsQuitting(); nNow = SDL_GetTicks()) {
        Pad::PadRaw tPad = {};
        Pad::GetPadRaw(&tPad);
        if (PumpWithoutInput() || tPad.nButtons != 0) {
            nLastInput = nNow;
        }
        SDL_WaitEventTimeout(nullptr, 20);
    }
    PumpWithoutInput();
    for (int nKey = 1; nKey < 256; ++nKey) {
        GetAsyncKeyState(nKey);  // forgets that it was pressed
    }
}

// One button's work at a time.
class Turn {
public:
    Turn() : m_bMine(!s_bTaken) { s_bTaken = true; }
    ~Turn() {
        if (m_bMine) {
            if (GameWindow()) {
                DropLastInput();
            }
            s_bTaken = false;
        }
    }
    Turn(const Turn&) = delete;
    Turn& operator=(const Turn&) = delete;
    bool IsMine() const { return m_bMine; }

private:
    static inline bool s_bTaken = false;
    const bool m_bMine;
};

// Outlives the wait: a dialog that is still open when the game quits answers later, from SDL's thread.
struct Answer {
    std::string sPath;
    std::string sError;
    std::atomic<bool> bDone{false};
};
std::atomic<bool> g_bDialogOpen{false};

void SDLCALL OnAnswer(void* pUser, const char* const* pszPaths, int) {
    const std::unique_ptr<std::shared_ptr<Answer>> ptAnswer(static_cast<std::shared_ptr<Answer>*>(pUser));
    Answer& tAnswer = **ptAnswer;
    if (!pszPaths) {
        tAnswer.sError = SDL_GetError();
        if (tAnswer.sError.empty()) {
            tAnswer.sError = "unknown error";
        }
    } else if (pszPaths[0]) {
        tAnswer.sPath = pszPaths[0];
    }
    g_bDialogOpen = false;
    tAnswer.bDone = true;
}

bool Ask(bool bFolder, const char* szQuestion, std::string* psPath) {
    if (PopScriptedPick(bFolder ? kFoldersEnv : kFilesEnv, psPath)) {
        return !psPath->empty();
    }
    if (g_bDialogOpen.exchange(true)) {
        return false;
    }
    const SDL_PropertiesID hProps = SDL_CreateProperties();
    SDL_SetStringProperty(hProps, SDL_PROP_FILE_DIALOG_TITLE_STRING, szQuestion);
    if (SDL_Window* pWindow = GameWindow()) {
        SDL_SetPointerProperty(hProps, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, pWindow);
    }
    if (bFolder) {
        SDL_SetStringProperty(hProps, SDL_PROP_FILE_DIALOG_LOCATION_STRING, HomeDir().c_str());
    }
    const auto ptAnswer = std::make_shared<Answer>();
    g_tSystem.pfnShowDialog(bFolder, OnAnswer, new std::shared_ptr<Answer>(ptAnswer), hProps);
    while (!ptAnswer->bDone && !IsQuitting()) {
        if (GameWindow()) {
            PumpWithoutInput();
        }
        SDL_WaitEventTimeout(nullptr, 50);
    }
    SDL_DestroyProperties(hProps);
    if (!ptAnswer->bDone) {
        return false;
    }
    if (!ptAnswer->sError.empty()) {
        fprintf(stderr, "Win32Posix: no dialog (%s)\n", ptAnswer->sError.c_str());
        Say(SDL_MESSAGEBOX_WARNING, bFolder ? "The dialog for choosing a folder could not be opened."
                                            : "The dialog for choosing a file could not be opened.");
        return false;
    }
    *psPath = ptAnswer->sPath;
    return !psPath->empty();
}

void ChooseMod() {
    std::string sFolder, sWhyNot;
    if (!Ask(true, kModFolderQuestion, &sFolder)) {
        return;
    }
    if (!KeepModForNextStart(sFolder, &sWhyNot)) {
        Say(SDL_MESSAGEBOX_WARNING, sWhyNot);
        return;
    }
    Say(SDL_MESSAGEBOX_INFORMATION, "This mod folder is used from the next start of the game:\n" + sFolder);
}

void OpenDataFolder() {
    std::string sFolder = InstallDir();
    if (g_tSystem.pfnOpenUrl(FileUrl(sFolder).c_str())) {
        return;
    }
    fprintf(stderr, "Win32Posix: the data folder was not opened (%s)\n", SDL_GetError());
#if defined(_WIN32)
    std::replace(sFolder.begin(), sFolder.end(), '/', '\\');
#endif
    Say(SDL_MESSAGEBOX_INFORMATION, "The game's files and characters are in this folder:\n" + sFolder);
}

[[maybe_unused]] const bool g_bCallsSet = [] {
    g_tCalls = {OpenPage, PickFile, PickFolder};
    return true;
}();

}  // namespace

System g_tSystem = {ShowSystemDialog, OpenSystemUrl};

std::string FileUrl(const std::string& sPath) {
    static const char kHex[] = "0123456789ABCDEF";
    const bool bDrive = sPath.size() > 1 && sPath[1] == ':';
    const bool bServer = sPath.compare(0, 2, "//") == 0;
    std::string sUrl = bServer ? "file:" : bDrive ? "file:///" : "file://";
    for (size_t i = 0; i < sPath.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(sPath[i]);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c && strchr("/-._~", c)) || (bDrive && i == 1)) {
            sUrl += static_cast<char>(c);
        } else {
            sUrl += {'%', kHex[c >> 4], kHex[c & 15]};
        }
    }
    return sUrl;
}

bool PickFile(const char* szQuestion, std::string* psPath) {
    const Turn tTurn;
    return tTurn.IsMine() && Ask(false, szQuestion, psPath);
}

bool PickFolder(const char* szQuestion, std::string* psPath) {
    const Turn tTurn;
    return tTurn.IsMine() && Ask(true, szQuestion, psPath);
}

void OpenPage(Phone::Page ePage) {
    const Turn tTurn;
    if (tTurn.IsMine()) {
        ePage == Phone::Page::Mods ? ChooseMod() : OpenDataFolder();
    }
}

}  // namespace DesktopDialogs

#endif  // D2_BACKEND_POSIX && !__ANDROID__ && !D2_WIN32POSIX_HEADLESS
