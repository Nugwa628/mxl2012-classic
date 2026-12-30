// InGameSize.h - the size of the picture in a game: resolution mode 2. The mode keeps its number;
// the 1.14d size is 800x600, and the Win32Posix builds' software and OpenGL renderers can also draw
// it at 1068x600 (16:9 at the same zoom). The menus (mode 1) stay 800x600.
//
// Ours, not reconstructed. This is the one definition of the size: D2gfx's
// GetWindowSizeByResolutionMode(2, ...) answers with it, and D2Uni's SDL back end makes its surface
// from it. The game code asks GetWindowSizeByResolutionMode, or reads ScreenSizeX in a game.
//
// Wide is the default except on Apple. "-wide" on the command line turns it on; "-nowide" and "-4:3"
// turn it off and win over "-wide".
#pragma once

#include "Source/D2Headers/d2_platform.h"

#if D2_BACKEND_POSIX

#include <string.h>
#include <strings.h>

namespace D2gfx::InGameSize {

constexpr int kNarrowWidth = 800;
constexpr int kWideWidth = 1068;
constexpr int kHeight = 600;

#if defined(__APPLE__)
constexpr bool kWideByDefault = false; // Mac OpenGL does not yet restore the wide surface after a movie.
#else
constexpr bool kWideByDefault = true;
#endif

// Whether p starts with the whole word szWord, in any case.
inline bool StartsWithWord(const char * p, const char * szWord) {
    const size_t nWord = strlen(szWord);
    return strncasecmp(p, szWord, nWord) == 0 &&
           (p[nWord] == '\0' || p[nWord] == ' ' || p[nWord] == '\t' || p[nWord] == '"');
}

// Whether szLine holds szArg as a word of its own, in any case.
inline bool HasArg(const char * szLine, const char * szArg) {
    for (const char * p = szLine; p && *p; p++) {
        const bool bStart = p == szLine || p[-1] == ' ' || p[-1] == '\t' || p[-1] == '"';
        if (bStart && StartsWithWord(p, szArg)) {
            return true;
        }
    }
    return false;
}

// Whether the text after a '-' is one of the size switches, which the game's parser must skip ("wide" reads as "w").
inline bool IsSizeWord(const char * szWord) {
    return szWord && (StartsWithWord(szWord, "wide") || StartsWithWord(szWord, "nowide") ||
                      StartsWithWord(szWord, "4:3"));
}

inline bool IsWideCommandLine(const char * szLine) {
    if (HasArg(szLine, "-nowide") || HasArg(szLine, "-4:3")) {
        return false;
    }
    return HasArg(szLine, "-wide") || kWideByDefault;
}

// Whether this video mode's renderer can draw the wide size: D2Uni (2) and D2OpenGL (5).
inline bool RendererDrawsWide(int eRendererMode) {
    return eRendererMode == 2 || eRendererMode == 5;
}

// Read each time, not kept: Android can run main again in the same process with other arguments.
inline bool IsWide() {
    return IsWideCommandLine(GetCommandLineA());
}

inline void Get(int * pnWidth, int * pnHeight) {
    *pnWidth = IsWide() ? kWideWidth : kNarrowWidth;
    *pnHeight = kHeight;
}

} // namespace D2gfx::InGameSize

#endif // D2_BACKEND_POSIX
