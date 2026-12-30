// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Client/UI/StashSend.h"

#include <cstdio>
#include <iterator>

#include "Source/D2Client/Game/ModChannels.h"
#include "Source/D2Client/UI/ModWire.Rules.h"
#include "Source/D2Client/UI/Text.h"
#include "Source/D2Lang/D2Lang.h"
#include "xplay/include/d2_xplay_client.h"

namespace D2Client::UI::StashSend {

namespace {

constexpr uint32_t kFirstSyntheticGuid = 0xFF000000u;

}  // namespace

bool IsOffered() {
#if D2_HOST_CHECKS
    return D2Client::GAME::ModChannels::Has(XP_STASHSEND_CHANNEL) && xp_has_shared_stash() == 1;
#else
    return false;
#endif
}

bool Send(uint32_t nItemGuid, uint8_t nTab) {
    if (!IsOffered() || nItemGuid >= kFirstSyntheticGuid || !ModWire::IsStashSendTab(nTab)) {
        return false;
    }
#if D2_HOST_CHECKS
    const ModWire::Frame t = ModWire::EncodeStashSendRequest(nItemGuid, nTab);
    return D2Client::GAME::ModChannels::Send(XP_STASHSEND_CHANNEL, t.aData, t.nLen);
#else
    return false;
#endif
}

// Nothing is kept between games.
void Reset() {}

// Only the text is shown: the items change with the server's packets and snapshot.
void HandleMessage(const uint8_t* pPayload, int nBytes) {
    ModWire::StashSendReply t;
    if (!ModWire::DecodeStashSendReply(pPayload, nBytes, &t)) {
        static bool bLogged = false;
        if (!bLogged) {
            std::fprintf(stderr, "stash send: malformed reply of %d bytes\n", nBytes);
            bLogged = true;
        }
        return;
    }
    if (t.sMessage.empty()) {
        return;
    }
    uint16_t awText[256];
    D2Lang::toUnicode(awText, const_cast<char*>(t.sMessage.c_str()), static_cast<int32_t>(std::size(awText)));
    Text::PrintGameString(awText, 1);
}

}  // namespace D2Client::UI::StashSend
