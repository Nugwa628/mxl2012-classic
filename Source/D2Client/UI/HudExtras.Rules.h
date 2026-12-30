// SPDX-License-Identifier: AGPL-3.0-or-later
// The pure parts of HudExtras.h: no game types, so the unit tests build them alone.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

namespace D2Client::UI::HudExtras::Rules {

struct Rect {
    int nLeft;
    int nTop;
    int nRight;  // one past the last pixel
    int nBottom;
};

// "HH:MM" on 24 hours, "--:--" for a time out of range.
inline void FormatClock(int nHour, int nMinute, char* szOut, size_t nSize) {
    if (nHour < 0 || nHour > 23 || nMinute < 0 || nMinute > 59) {
        snprintf(szOut, nSize, "--:--");
        return;
    }
    snprintf(szOut, nSize, "%02d:%02d", nHour, nMinute);
}

// wszName and, for nAreaLevel over 0, " (Level N)", cut off to fit nOut with its zero.
inline void FormatAreaName(const uint16_t* wszName, int nAreaLevel, uint16_t* wszOut, size_t nOut) {
    if (!wszOut || nOut == 0) {
        return;
    }
    size_t nLength = 0;
    while (wszName && wszName[nLength] && nLength + 1 < nOut) {
        wszOut[nLength] = wszName[nLength];
        ++nLength;
    }
    if (nAreaLevel > 0) {
        char szSuffix[24];
        snprintf(szSuffix, sizeof(szSuffix), " (Level %d)", nAreaLevel);
        for (const char* p = szSuffix; *p && nLength + 1 < nOut; ++p) {
            wszOut[nLength++] = static_cast<uint16_t>(*p);
        }
    }
    wszOut[nLength] = 0;
}

// How far down tBlock has to move to overlap none of the obstacles; 0 when it is clear where it is.
inline int PlaceBelowObstacles(const Rect& tBlock, const Rect* pObstacles, int nObstacles) {
    int nShift = 0;
    for (int i = 0; i < nObstacles; ++i) {
        const Rect& t = pObstacles[i];
        if (tBlock.nLeft < t.nRight && tBlock.nRight > t.nLeft && tBlock.nTop + nShift < t.nBottom && tBlock.nBottom + nShift > t.nTop) {
            nShift = t.nBottom - tBlock.nTop;
            i = -1;  // the new place may meet one passed already; nShift only grows
        }
    }
    return nShift;
}

}  // namespace D2Client::UI::HudExtras::Rules
