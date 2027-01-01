// SPDX-License-Identifier: AGPL-3.0-or-later
// Compiled with D2_RELEASE_BUILD=1 (cmake/wifi/dev-overlay.cmake).
#include "Source/D2Win/Src/DevOverlay.h"

#if !(defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD)
#error "this file is the release half of d2_dev_overlay_test"
#endif

const char* DevOverlayReleasePath() {
    return DevOverlayPath();
}
