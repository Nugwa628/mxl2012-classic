// What takes each optional mod's messages (ModChannels.h). Ours, not reconstructed.
#include "Source/D2Client/Game/ModChannels.h"

#if D2_HOST_CHECKS

#include "Source/D2Client/Game/WarlockWire.h"
#include "Source/D2Client/UI/BeltRefill.h"
#include "Source/D2Client/UI/DevMenu.h"
#include "Source/D2Client/UI/StashSend.h"
#include "Source/D2Client/UI/VendorRefresh.h"
#include "xplay/include/d2_xplay_client.h"

namespace D2Client::GAME::ModChannels {

const Handler kHandlers[5] = {
    {XP_DEVMENU_CHANNEL, UI::DevMenu::HandleMessage, UI::DevMenu::Reset},
    {XP_VENDOR_REFRESH_CHANNEL, UI::VendorRefresh::HandleMessage, UI::VendorRefresh::Reset},
    {XP_BELT_REFILL_CHANNEL, UI::BeltRefill::HandleMessage, UI::BeltRefill::Reset},
    {XP_STASHSEND_CHANNEL, UI::StashSend::HandleMessage, UI::StashSend::Reset},
    {XP_WARLOCK_CHANNEL, WarlockWire::Handle, WarlockWire::ResetGame},
};

}  // namespace D2Client::GAME::ModChannels

#endif
