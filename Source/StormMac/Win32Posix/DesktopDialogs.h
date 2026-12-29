// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#if D2_BACKEND_POSIX && !defined(__ANDROID__)

#include <stdint.h>

#include <string>

#include "Source/StormMac/Win32Posix/Phone.h"

namespace DesktopDialogs {

// Filled in by DesktopDialogs.cpp; null in the server library and the small tests, which link without it.
struct Calls {
    void (*pfnOpenPage)(Phone::Page ePage) = nullptr;
    bool (*pfnPickFile)(const char* szQuestion, std::string* psPath) = nullptr;
    bool (*pfnPickFolder)(const char* szQuestion, std::string* psPath) = nullptr;
};
inline Calls g_tCalls;

// For the main thread. False when cancelled, when no dialog can be shown (a message says so) and while another one is open.
bool PickFile(const char* szQuestion, std::string* psPath);
bool PickFolder(const char* szQuestion, std::string* psPath);
void OpenPage(Phone::Page ePage);

// "file://" and the UTF-8 path, percent-encoded; sPath is absolute with forward slashes, with or without a drive.
std::string FileUrl(const std::string& sPath);

// What shows a dialog and opens a URL: SDL's, and stand-ins in tests. No SDL types, as Phone.cpp is built without SDL too.
using Done = void (*)(void* pUser, const char* const* pszPaths, int nFilter);
struct System {
    void (*pfnShowDialog)(bool bFolder, Done pfnDone, void* pUser, uint32_t hProps);
    bool (*pfnOpenUrl)(const char* szUrl);
};
extern System g_tSystem;

// ---- GameData.cpp ----

extern const char kModFolderQuestion[];
// The next answer in szEnv ("path1|path2", for tests), empty after the last; false when szEnv is not set.
bool PopScriptedPick(const char* szEnv, std::string* psPath);
// The first start's checks and its question whether it is the same mod. Writes only the settings, as this run keeps the folders it
// began with. *psSay is what to tell the player, empty when they closed the question.
bool KeepModForNextStart(const std::string& sFolder, std::string* psSay);

}  // namespace DesktopDialogs

#endif  // D2_BACKEND_POSIX && !__ANDROID__
