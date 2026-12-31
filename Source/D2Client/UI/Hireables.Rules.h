// SPDX-License-Identifier: AGPL-3.0-or-later
// The pure parts of the portrait names in Hireables.cpp: no game types, so the unit tests build them alone.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace D2Client::UI::Hireables::Rules {

inline constexpr int32_t kPortraitStartX = 0x0f;
inline constexpr int32_t kPortraitStepX = 0x38;
inline constexpr int32_t kPortraitNameCenterOffset = 0x16;
inline constexpr int32_t kDefaultNameMaxWidth = 0x42;
// Names alternate two rows, so same-row neighbours are two steps apart: 0x60 is clear even with slot 0 clamped to x = 0.
inline constexpr int32_t kPartyNameMaxWidth = 0x60;

// Cuts wszName in place until it measures at most nMaxWidth, and returns the measured width of what is left.
template <typename MeasureFn>
int32_t TruncateNameToWidth(uint16_t* wszName, size_t nCapacity, int32_t nMaxWidth, MeasureFn fnMeasure) {
    if (!wszName || nCapacity == 0) {
        return 0;
    }
    size_t nLen = 0;
    while (nLen < nCapacity - 1 && wszName[nLen]) {
        ++nLen;
    }
    wszName[nLen] = 0;
    int32_t nWidth = fnMeasure(wszName);
    while (nLen > 0 && nWidth > nMaxWidth) {
        wszName[--nLen] = 0;
        nWidth = fnMeasure(wszName);
    }
    return nWidth;
}

inline int32_t PlaceCenteredPortraitNameX(int32_t nPortraitX, int32_t nTextWidth) {
    const int32_t nX = nPortraitX + kPortraitNameCenterOffset - nTextWidth / 2;
    return nX < 0 ? 0 : nX;
}

}  // namespace D2Client::UI::Hireables::Rules
