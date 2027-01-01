// Local loopback Rust d2-server-classic single-player session state (desktop only). Ours, not reconstructed.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "Source/D2Headers/d2_platform.h"

#if D2_HOST_CHECKS && !defined(__ANDROID__)

#include <atomic>

#include "xplay/include/d2_xplay_client.h"

namespace D2Net::SRC::ClassicSp {

inline std::atomic<bool> gbActive{false};

inline bool IsAvailable() { return xp_sp_server_available(); }
inline bool IsActive() { return gbActive.load(std::memory_order_acquire); }
inline void SetActive(bool bActive) { gbActive.store(bActive, std::memory_order_release); }

}  // namespace D2Net::SRC::ClassicSp

#else

namespace D2Net::SRC::ClassicSp {

inline bool IsAvailable() { return false; }
inline bool IsActive() { return false; }
inline void SetActive(bool) {}

}  // namespace D2Net::SRC::ClassicSp

#endif  // D2_HOST_CHECKS && !defined(__ANDROID__)
