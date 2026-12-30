// What takes each optional mod's messages (ModChannels.h). Ours, not reconstructed.
#include "Source/D2Client/Game/ModChannels.h"

#if D2_HOST_CHECKS

#include "xplay/include/d2_xplay_client.h"

namespace D2Client::GAME::ModChannels {

const Handler kHandlers[3] = {
    {XP_DEVMENU_CHANNEL, nullptr, nullptr},
    {XP_VENDOR_REFRESH_CHANNEL, nullptr, nullptr},
    {XP_BELT_REFILL_CHANNEL, nullptr, nullptr},
};

}  // namespace D2Client::GAME::ModChannels

#endif
