// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdlib>

// The inline namespace keeps a release and a development copy of the function apart at link time.
#if !(defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD)
inline namespace DevOverlayOn {
#else
inline namespace DevOverlayOff {
#endif

inline const char* DevOverlayPath() {
#if !(defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD)
    const char* szPath = std::getenv("D2_DEV_OVERLAY_MPQ");
    if (!szPath || !*szPath) {
        return nullptr;
    }
#if defined(_WIN32)
    const bool bDrive = ((szPath[0] | 0x20) >= 'a' && (szPath[0] | 0x20) <= 'z') && szPath[1] == ':' &&
                        (szPath[2] == '\\' || szPath[2] == '/');
    const bool bAbsolute = bDrive || (szPath[0] == '\\' && szPath[1] == '\\');
#else
    const bool bAbsolute = szPath[0] == '/';
#endif
    return bAbsolute ? szPath : nullptr;
#else
    return nullptr;
#endif
}

}  // inline namespace
