// The realm library's own lines, in the game's log. Ours, not reconstructed.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "Source/D2Headers/d2_platform.h"

namespace D2Net::SRC::RealmLog {

#if D2_HOST_CHECKS
// Once a frame, from any thread: writes the lines that wait, at most once a second. Nothing without the realm.
void Step();
// The same without the second, for the end of a game or a session; also with the realm switched off.
void Flush();
#else
inline void Step() {}
inline void Flush() {}
#endif

}  // namespace D2Net::SRC::RealmLog
