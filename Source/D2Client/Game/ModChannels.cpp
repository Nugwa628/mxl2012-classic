// Routes the optional mods' messages (ModChannels.h). Ours, not reconstructed.
#include "Source/D2Client/Game/ModChannels.h"

#if D2_HOST_CHECKS

#include <cstring>

#include "Source/D2Client/Game/HostMessages.h"
#include "Source/D2Client/Game/Msg.h"
#include "xplay/include/d2_xplay_client.h"

namespace D2Client::GAME::ModChannels {

bool IsOptional(uint16_t nChannel) {
    return nChannel == XP_DEVMENU_CHANNEL || nChannel == XP_VENDOR_REFRESH_CHANNEL || nChannel == XP_BELT_REFILL_CHANNEL ||
           nChannel == XP_STASHSEND_CHANNEL || nChannel == XP_WARLOCK_CHANNEL;
}

bool Has(uint16_t nChannel) {
    if (!HostMessages::IsRealm()) {
        return false;
    }
    switch (nChannel) {
        case XP_DEVMENU_CHANNEL:
            return xp_has_dev_menu() == 1;
        case XP_VENDOR_REFRESH_CHANNEL:
            return xp_has_vendor_refresh() == 1;
        case XP_BELT_REFILL_CHANNEL:
            return xp_has_belt_refill() == 1;
        case XP_STASHSEND_CHANNEL:
            return xp_has_stash_send() == 1;
    }
    return false;
}

bool Send(uint16_t nChannel, const uint8_t* pPayload, int nPayload) {
    if (!Has(nChannel) || nPayload < 1 || nPayload > XP_PAGES_MAX_PAYLOAD) {
        return false;
    }
    uint8_t aFrame[XP_PAGES_HEADER + XP_PAGES_MAX_PAYLOAD] = {HostMessages::kModMessage};
    aFrame[1] = (uint8_t)nChannel;
    aFrame[2] = (uint8_t)(nChannel >> 8);
    aFrame[3] = (uint8_t)nPayload;
    memcpy(aFrame + XP_PAGES_HEADER, pPayload, (size_t)nPayload);
    Msg::NET_D2GS_CLIENT_Send_Extern(aFrame, XP_PAGES_HEADER + nPayload);
    return true;
}

void Dispatch(uint16_t nChannel, const uint8_t* pPayload, int nPayload) {
    for (const Handler& t : kHandlers) {
        if (t.nChannel == nChannel && t.pfnMessage) {
            t.pfnMessage(pPayload, nPayload);
        }
    }
}

void Reset() {
    for (const Handler& t : kHandlers) {
        if (t.pfnReset) {
            t.pfnReset();
        }
    }
}

}  // namespace D2Client::GAME::ModChannels

#endif
