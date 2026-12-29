// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>

#include "Source/D2Headers/d2_platform.h"

namespace D2Client::GAME::RealmTables {

#if D2_HOST_CHECKS
bool Send();
int32_t SoundCount();
int32_t CountSoundTxtRows(const uint8_t* pData, size_t nSize);
#else
inline bool Send() { return false; }
inline int32_t SoundCount() { return 0; }
inline int32_t CountSoundTxtRows(const uint8_t*, size_t) { return 0; }
#endif

}  // namespace D2Client::GAME::RealmTables
