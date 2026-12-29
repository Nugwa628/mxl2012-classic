// When the realm's answer to a logon is worth another try. No engine and no platform headers.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace D2MCPClient::McpRealm {

constexpr uint32_t kLogonRefusalSize = 8, kLogonUnavailable = 0x80000001, kLogonPauseMs = 100, kLogonLimitMs = 2500;

// An answer to SID_LOGONREALMEX as the engine keeps it: its size, the cookie, the status.
inline bool IsLogonUnavailable(const uint32_t* pAnswer) {
    return pAnswer && pAnswer[0] == kLogonRefusalSize && pAnswer[2] == kLogonUnavailable;
}

// The realm still holds the account's last connection for a moment: asks until it doesn't. fnPause: false when nobody waits any more.
template <class Ask, class Pause, class Now>
uint32_t* RetryLogon(Ask fnAsk, Pause fnPause, Now fnNow) {
    uint32_t* pAnswer = fnAsk();
    const uint32_t nStart = fnNow();
    while (IsLogonUnavailable(pAnswer) && fnNow() - nStart + kLogonPauseMs <= kLogonLimitMs && fnPause(kLogonPauseMs)) {
        pAnswer = fnAsk();
    }
    return pAnswer;
}

}  // namespace D2MCPClient::McpRealm
