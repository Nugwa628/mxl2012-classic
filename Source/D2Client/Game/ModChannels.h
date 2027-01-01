// The 0xEC channels of a realm server's optional mods, which the charm page is not one of. Ours, not reconstructed.
#pragma once

#include "Source/D2Headers/d2_platform.h"

#if D2_HOST_CHECKS

#include <cstddef>
#include <cstdint>

#include "xplay/include/d2_xplay_client.h"

namespace D2Client::GAME::ModChannels {

struct Handler {
    uint16_t nChannel;
    void (*pfnMessage)(const uint8_t* pPayload, int nPayload);  // null: nothing takes it yet
    void (*pfnReset)();
};
extern const Handler kHandlers[5];

inline size_t MaxPayload(uint16_t nChannel) {
    return nChannel == XP_WARLOCK_CHANNEL ? XP_WARLOCK_MAX_PAYLOAD : XP_PAGES_MAX_PAYLOAD;
}

// The channels of the dev menu, the vendor refresh, the belt refill, stash-send and warlock wire.
bool IsOptional(uint16_t nChannel);
// The open game of a realm has the mod of this channel.
bool Has(uint16_t nChannel);
// False: not sent, because the game has no such mod or the payload doesn't fit.
bool Send(uint16_t nChannel, const uint8_t* pPayload, int nPayload);
void Dispatch(uint16_t nChannel, const uint8_t* pPayload, int nPayload);
// A new connection.
void Reset();

}  // namespace D2Client::GAME::ModChannels

#endif
