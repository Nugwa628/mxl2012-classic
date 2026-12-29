// The realm's chat server in place of Battle.net's socket: xplay/include/d2_xplay_client.h, XP_CHANNEL_BNET. Ours, not reconstructed.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include "Source/D2Headers/d2_platform.h"
#include "Source/D2Net/Src/RealmLink.h"

namespace Bnclient::BnRealm {

#if D2_BACKEND_POSIX

enum class Verdict { Use, Drop, Broken };

// Main thread, once XP_CHANNEL_BNET is OPEN: starts the reader, state as after the engine's own logon. Again for the same opening: true, no change.
// False before Launcher::InitNetworkLobbyQueue has set up the queue.
bool SignedIn();
// XP_REASON_* of a connection that ended by itself, else 0. It stays until the next SignedIn, also after Disconnect.
int32_t EndReason(uint32_t* pnDetail = nullptr);

bool IsRunning();
// Closes the channel and waits for the reader; nothing without the realm.
void Stop();
// Stop, because an answer did not come in time.
void GiveUp();
// The size with its head, or below 0. What the realm refuses counts as answered, so nobody waits for it.
int32_t Send(uint8_t nId, const char* pBody, uint32_t nBody);
// What the engine's handlers may see of a whole frame; texts that are too long for them are cut in place.
Verdict CheckFrame(uint8_t* pFrame, uint32_t* pnSize);

// Held while a handler runs, and by the main thread while it frees what handlers use.
struct Hold {
    Hold();
    ~Hold();
};

#else

inline bool IsRunning() { return false; }
inline void Stop() {}
inline void GiveUp() {}
inline int32_t Send(uint8_t, const char*, uint32_t) { return -1; }
struct Hold {
    Hold() {}
};

#endif  // D2_BACKEND_POSIX

}  // namespace Bnclient::BnRealm
