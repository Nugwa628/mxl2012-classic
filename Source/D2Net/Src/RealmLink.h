// Whether this session plays on the realm, through the realm library (xplay/include/d2_xplay_client.h). Ours, not reconstructed.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// gbQuicRealmActive has one writer: the realm menu (D2Launch), on the main thread.
//   on    when the player chooses the realm in the title menu, before xp_open.
//   off   when the player is back in the title menu, after xp_close, and before any other kind of play.
// It never changes while a game, a connection or one of the three reader threads runs, so the readers see one value.
// All others only read it: the hooks in Bnclient, D2MCPClient and D2Net choose the library or a socket by it, and page 6 and
// the checks of server messages count only with it. A lost connection does not clear it; the menu does, after its message.
// Off: single player, TCP/IP and Wi-Fi play exactly as without the realm. Never on together with Win32Posix::Wifi::Now().
#pragma once

#include "Source/D2Headers/d2_platform.h"

#if D2_BACKEND_POSIX

#include <atomic>

// Read it with RealmLink::IsActive().
inline std::atomic<bool> gbQuicRealmActive{false};

namespace D2Net::SRC::RealmLink {

inline bool IsActive() { return gbQuicRealmActive.load(std::memory_order_acquire); }
// The realm menu only.
inline void SetActive(bool bActive) { gbQuicRealmActive.store(bActive, std::memory_order_release); }

}  // namespace D2Net::SRC::RealmLink

#else

namespace D2Net::SRC::RealmLink {

inline bool IsActive() { return false; }

}  // namespace D2Net::SRC::RealmLink

#endif  // D2_BACKEND_POSIX
