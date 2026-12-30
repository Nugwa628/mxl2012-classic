// SPDX-License-Identifier: AGPL-3.0-or-later
// The belt refill switch and its indicator, on a server with the belt-refill mod (BeltRefill.h).
#include "Source/D2Client/UI/BeltRefill.h"

#include <iterator>

#include "Source/D2Client/Game/ModChannels.h"
#include "Source/D2Client/UI/ModWire.Rules.h"
#include "xplay/include/d2_xplay_client.h"

#if D2_BACKEND_POSIX
#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/Input/PadGame.h"
#include "Source/D2Client/UI/Path.h"
#include "Source/D2Lang/D2Lang.h"
#include "Source/D2Win/D2Win.h"
#include "Source/D2Win/Src/D2WinFont.h"
#include "Source/StormMac/Win32Posix/Win32PosixPad.h"
#endif

namespace D2Client::UI::BeltRefill {

namespace {

ModWire::BeltSync gSync;

}  // namespace

bool IsAvailable() {
#if D2_HOST_CHECKS
    return D2Client::GAME::ModChannels::Has(XP_BELT_REFILL_CHANNEL);
#else
    return false;
#endif
}

bool IsOn() {
    return IsAvailable() && gSync.bServerKnown && gSync.bServerOn;
}

void Toggle() {
#if D2_BACKEND_POSIX
    namespace Pad = Win32Posix::Pad;
    Pad::Settings tSettings = Pad::GetSettings();
    tSettings.bBeltRefill = !tSettings.bBeltRefill;
    Pad::SaveSettings(tSettings);  // a failed write is logged there; the choice holds for this run
#endif
}

void Frame(bool bPlaying) {
#if D2_BACKEND_POSIX
    namespace Pad = Win32Posix::Pad;
    const bool bOffered = bPlaying && IsAvailable();
    Pad::SetBeltRefillOffered(bOffered);
#if D2_HOST_CHECKS
    if (!bOffered) {
        return;
    }
    ModWire::BeltSync tNext = gSync;
    ModWire::Frame t;
    if (tNext.Step(Pad::GetSettings().bBeltRefill, GetTickCount(), &t) &&
        D2Client::GAME::ModChannels::Send(XP_BELT_REFILL_CHANNEL, t.aData, t.nLen)) {
        gSync = tNext;
    }
#endif
#else
    (void)bPlaying;
#endif
}

void DrawIndicator() {
#if D2_BACKEND_POSIX
    if (!IsOn() || Path::DrawGetTypeOfBorder() == 3) {
        return;
    }
    Win32Posix::Pad::SnapItem aBoxes[16];
    const int nBoxes = Panel::PadListBeltBoxes(aBoxes, static_cast<int>(std::size(aBoxes)));
    if (nBoxes <= 0) {
        return;
    }
    int nLeft = aBoxes[0].rc.nLeft, nTop = aBoxes[0].rc.nTop;
    for (int i = 1; i < nBoxes; i++) {
        nLeft = aBoxes[i].rc.nLeft < nLeft ? aBoxes[i].rc.nLeft : nLeft;
        nTop = aBoxes[i].rc.nTop < nTop ? aBoxes[i].rc.nTop : nTop;
    }
    char szText[] = "Auto-Refill";
    uint16_t awText[16];
    D2Lang::toUnicode(awText, szText, static_cast<int32_t>(std::size(awText)));
    const int nPrevFont = D2Win::Src::D2WinFont::SetAndReturnLastFont(6);
    D2Win::Src::D2WinFont::D2WinFontDrawText(awText, nLeft, nTop - 2, 4, 0);
    D2Win::Src::D2WinFont::SetAndReturnLastFont(nPrevFont);
#endif
}

void Reset() {
    gSync.Reset();
#if D2_BACKEND_POSIX
    Win32Posix::Pad::SetBeltRefillOffered(false);
#endif
}

void HandleMessage(const uint8_t* pPayload, int nBytes) {
    bool bOn;
    if (ModWire::DecodeBeltStatus(pPayload, nBytes, &bOn)) {
        gSync.OnStatus(bOn);
    }
}

}  // namespace D2Client::UI::BeltRefill
