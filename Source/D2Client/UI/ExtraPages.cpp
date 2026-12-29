// Page 6 of the player's inventory (ExtraPages.h): its messages and its moves. Ours, not reconstructed.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Client/UI/ExtraPages.h"

#if D2_BACKEND_POSIX

#include <stdio.h>
#include <string.h>

#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/Engine/Cursor.h"
#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/Game/HostMessages.h"
#include "Source/D2Client/Game/Msg.h"
#include "Source/D2Client/Sound/Sound.h"
#include "Source/D2Client/UI/Dialog.h"
#include "Source/D2Client/UI/ExtraPages.Rules.h"
#include "Source/D2Client/UI/Inv.h"
#include "Source/D2Client/UI/MoveRules.h"
#include "Source/D2Client/UI/QuickMove.h"
#include "Source/D2Client/UI/ui.h"
#include "Source/D2Client/Unit/CUnit.h"
#include "Source/D2Client/Unit/Item.h"
#include "Source/D2Client/Unit/Player.h"
#include "Source/D2Client/Unit/UnitSnd.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/TokTbls.h"
#include "Source/D2Common/Inventory/CharmPage.h"
#include "Source/D2Common/Inventory/Inventory.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/Stats/StatsEx.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Common/Units/Units.inline.h"
#include "Source/D2Headers/D2UnitAccess.h"
#include "Source/D2Headers/d2_enums.h"
#include "xplay/include/d2_xplay_client.h"

namespace D2Client::UI::ExtraPages {

namespace {

namespace CharmPage = D2Common::INVENTORY::CharmPage;
namespace Inventory = D2Common::INVENTORY::Inventory;
namespace Items = D2Common::ITEMS::Items;

static_assert(kPage == CharmPage::kPage && kColumns == CharmPage::kColumns && kRows == CharmPage::kRows && kCharmColumns == CharmPage::kCharmColumns &&
              kCharmRows == CharmPage::kCharmRows);

constexpr uint16_t kSoundCannot = 0x13;
constexpr uint32_t kTickMs = 40;

TestServer s_pfnTestServer;
Rules::Session s_tSession;
Rules::OpenMoves s_tMoves;
Rules::Pace s_tPace;
Rules::Hop s_tHop;
int s_nHopItem = -1;
int s_nHopUnder = -1;  // the one a swap lifts
Rules::Square s_tHopTo;

bool HasPages() { return s_pfnTestServer || xp_has_player_pages() == 1; }

uint32_t Tick() { return static_cast<uint32_t>(GAME::Game::GetEntryIndex()); }
uint32_t LagTicks() { return static_cast<uint32_t>(GAME::Game::GetPing()) / kTickMs; }

D2UnitStrc* Player() { return UNIT::Player::GetPlayerUnitUI(); }
bool IsPlaying() { return Player() && Player()->pInventory && !GAME::Game::GetExitFlag3() && !UNIT::Player::IsPlayerDead(); }
D2UnitStrc* HandItem() { return Inventory::INVENTORYGetHandItem(Player()->pInventory); }

// The server moves nothing while one of these holds the inventory.
bool IsHeld() {
    for (const auto e : {UI_NPCMENU, UI_NPCSHOP, UI_MPTRADE, UI_STASH, UI_CUBE, UI_ANVIL, UI_WAYPOINT, UI_MERCINV}) {
        if (ui::GetUIFlag(e)) {
            return true;
        }
    }
    return Dialog::GetDialogCounter() != 0;
}

// The page is only seen beside the inventory. The panel's IsShown() takes this place once there is one.
bool IsSeen() { return ui::GetUIFlag(UI_INVENTORY) != 0; }

bool MayMove() { return IsPlaying() && IsReady() && !IsHeld(); }

bool Cannot() {
    if (Player()) {
        UNIT::UnitSnd::PlayPlayerSound(Player(), kSoundCannot);
    }
    return false;
}

struct Size {
    int nWidth, nHeight;
};
Size SizeOf(D2UnitStrc* pItem) {
    char nWidth, nHeight;
    Items::GetItemsTxtWidthAndHeight(pItem, &nWidth, &nHeight, __FILE__, __LINE__);
    return {nWidth, nHeight};
}

bool LiesOn(D2UnitStrc* pItem, int nPage) {
    return Inventory::ItemGetItemDataD2InventoryGridType(pItem) == INVENTORY_GRID_TYPE_INVENTORY && static_cast<int>(Items::GetContainingInventoryPage(pItem)) == nPage;
}

Rules::Square PlaceOf(D2UnitStrc* pItem) { return {D2Common::Units::GetXPosFromDynamicPathUnit(pItem), D2Common::Units::GetYPosFromDynamicPathUnit(pItem)}; }

Rules::Spot SpotOf(D2UnitStrc* pItem) {
    if (!pItem || Inventory::ItemGetItemDataD2InventoryGridType(pItem) != INVENTORY_GRID_TYPE_INVENTORY) {
        return {};
    }
    const Rules::Square t = PlaceOf(pItem);
    return {static_cast<int>(Items::GetContainingInventoryPage(pItem)), t.nX, t.nY};
}
Rules::Spot SpotOfId(uint32_t nGuid) { return SpotOf(UNIT::CUnit::UnitGetFromId(static_cast<int>(nGuid), UNIT_ITEM)); }

template <class Fn>
void EachOn(int nPage, Fn fn) {
    for (D2UnitStrc* p = Inventory::GetFirstItem(Player()->pInventory); p; p = Inventory::GetNextItem(p)) {
        if (LiesOn(p, nPage)) {
            fn(p);
        }
    }
}

// What is taken on a page, now and by the moves on their way. Of page 6 only the gold part: nothing is sent past it.
Rules::Board BoardOf(int nPage) {
    int nColumns = kCharmColumns, nRows = kCharmRows;
    if (nPage != kPage) {
        D2GridScreenCoordinates t;
        D2Common::DATATBLS::TokTbls::GetGridDimensions(D2Common::Units::GetInventoryRecordId(Player(), static_cast<uint8_t>(nPage), GAME::Game::CheckExpansion()), 0, &t);
        nColumns = t.nGridCols, nRows = t.nGridRows;
    }
    Rules::Board tBoard(nColumns, nRows);
    EachOn(nPage, [&](D2UnitStrc* p) {
        const Rules::Square tAt = PlaceOf(p);
        const Size t = SizeOf(p);
        tBoard.Take(tAt.nX, tAt.nY, t.nWidth, t.nHeight);
    });
    s_tMoves.TakeSquares(nPage, &tBoard);
    return tBoard;
}

bool FindRoom(D2UnitStrc* pItem, int nPage, Rules::Square* pt) {
    const Size t = SizeOf(pItem);
    return BoardOf(nPage).FindRoom(t.nWidth, t.nHeight, pt);
}

bool IsCharm(D2UnitStrc* pItem) { return Items::ITEMSIsA(pItem, ITEMTYPE_Charm); }

void Send(const uint8_t* pBytes, int nBytes) {
    if (s_pfnTestServer) {
        s_pfnTestServer(pBytes, nBytes);
    } else {
        GAME::Msg::NET_D2GS_CLIENT_Send_Extern(const_cast<uint8_t*>(pBytes), nBytes);
    }
}

// 0x18, 0x19 and 0x1F, which the game's own server takes too.
void SendCommand(uint8_t nId, int nNumbers, int32_t n1, int32_t n2 = 0, int32_t n3 = 0, int32_t n4 = 0) {
    const int32_t an[] = {n1, n2, n3, n4};
    uint8_t a[17] = {nId};
    memcpy(a + 1, an, static_cast<size_t>(nNumbers) * 4);
    Send(a, 1 + nNumbers * 4);
}

bool MaySendMove() { return s_tMoves.HasRoom() && s_tPace.May(Tick()); }

void SendMove(D2UnitStrc* pItem, int nPage, Rules::Square tTo) {
    const Size tSize = SizeOf(pItem);
    Rules::MoveMessage t;
    t.nGuid = UnitGetId(pItem);
    t.nPage = static_cast<uint8_t>(nPage), t.nX = static_cast<uint8_t>(tTo.nX), t.nY = static_cast<uint8_t>(tTo.nY);
    t.nSeq = s_tMoves.Add(t.nGuid, nPage, tTo, tSize.nWidth, tSize.nHeight, Tick(), SpotOf(pItem));
    const auto a = Rules::WriteMove(t);
    s_tPace.Sent();
    Send(a.data(), static_cast<int>(a.size()));
}

// Straight from one page to the other.
bool Move(D2UnitStrc* pItem, int nPage) {
    Rules::Square tTo;
    if (!FindRoom(pItem, nPage, &tTo) || !MaySendMove()) {
        return Cannot();
    }
    SendMove(pItem, nPage, tTo);
    return true;
}

// Neither the item nor the pointer has something on its way, and no other command is about to be aimed.
bool IsAtRest(D2UnitStrc* pItem) {
    return !QuickMove::IsPending() && !UNIT::PlayerIsUnInterruptable(pItem) && Cursor::GetItemType() != 6 && Cursor::GetItemType() != 8;
}

D2UnitStrc* ItemOn(int nColumn, int nRow) {
    D2UnitStrc* pFound = nullptr;
    EachOn(kPage, [&](D2UnitStrc* p) {
        const Rules::Square tAt = PlaceOf(p);
        const Size t = SizeOf(p);
        if (nColumn >= tAt.nX && nColumn < tAt.nX + t.nWidth && nRow >= tAt.nY && nRow < tAt.nY + t.nHeight) {
            pFound = p;
        }
    });
    return pFound;
}

// The items a new one of this size would cover: none, one or more. *pp: the last of them.
int CountUnder(D2UnitStrc* pItem, int nColumn, int nRow, D2UnitStrc** pp) {
    const Size tNew = SizeOf(pItem);
    int nUnder = 0;
    EachOn(kPage, [&](D2UnitStrc* p) {
        const Rules::Square tAt = PlaceOf(p);
        const Size t = SizeOf(p);
        if (p != pItem && nColumn < tAt.nX + t.nWidth && tAt.nX < nColumn + tNew.nWidth && nRow < tAt.nY + t.nHeight && tAt.nY < nRow + tNew.nHeight) {
            nUnder++;
            *pp = p;
        }
    });
    return nUnder;
}

bool Lift(D2UnitStrc* pItem) {
    Rules::Square tBag;
    if (!IsAtRest(pItem) || !FindRoom(pItem, kMoveBag, &tBag) || !MaySendMove()) {
        return Cannot();
    }
    SendMove(pItem, kMoveBag, tBag);
    s_nHopItem = static_cast<int>(UnitGetId(pItem));
    s_tHop.ToPointer(Tick());
    return true;
}

bool PutDown(D2UnitStrc* pHand, int nColumn, int nRow) {
    const Place ePlace = WhatFits(pHand, nColumn, nRow);
    Rules::Square tBag;
    if (ePlace == kPlaceNo || !IsAtRest(pHand) || (ePlace == kPlaceFree && !FindRoom(pHand, kMoveBag, &tBag))) {
        return Cannot();
    }
    if (!Inv::CheckActionThrottle()) {
        return false;  // two clicks at once: as silent as in the bag
    }
    const int nHand = static_cast<int>(UnitGetId(pHand));
    if (ePlace == kPlaceSwap) {
        D2UnitStrc* pUnder = nullptr;
        CountUnder(pHand, nColumn, nRow, &pUnder);
        SendCommand(0x1f, 4, nHand, static_cast<int32_t>(UnitGetId(pUnder)), nColumn, nRow);
        s_nHopItem = nHand;
        s_nHopUnder = static_cast<int>(UnitGetId(pUnder));
        s_tHop.ToSwap(Tick());
    } else {
        SendCommand(0x18, 4, nHand, tBag.nX, tBag.nY, kMoveBag);
        s_nHopItem = nHand;
        s_tHopTo = {nColumn, nRow};
        s_tHop.ToPage(Tick());
    }
    Sound::SoundPlaySound(UNIT::SoundGetIdFromUnit(pHand), nullptr, 0, 0, 0);
    return true;
}

Rules::Lies WhereLies(D2UnitStrc* pItem) {
    return pItem == HandItem() ? Rules::kOnPointer : LiesOn(pItem, kMoveBag) ? Rules::kInBag : LiesOn(pItem, kPage) ? Rules::kOnPage : Rules::kElsewhere;
}

void EndHop() {
    s_tHop.End();
    s_nHopItem = s_nHopUnder = -1;
}

void StepHop() {
    if (s_tHop.IsIdle()) {
        return;
    }
    D2UnitStrc* pItem = UNIT::CUnit::UnitGetFromId(s_nHopItem, UNIT_ITEM);
    const bool bMay = pItem && MayMove();
    D2UnitStrc* pHand = bMay ? HandItem() : nullptr;
    switch (s_tHop.Step(bMay, IsSeen(), bMay ? WhereLies(pItem) : Rules::kElsewhere, pHand && pHand != pItem, Tick(), LagTicks())) {
        case Rules::kHopSendMove:
            // The place was free when it was chosen, and may be another item's by now.
            if (WhatFits(pItem, s_tHopTo.nX, s_tHopTo.nY) != kPlaceFree) {
                EndHop();
                Cannot();
            } else if (MaySendMove()) {
                SendMove(pItem, kPage, s_tHopTo);
                s_tHop.Moved(Tick());
            }
            break;
        case Rules::kHopSendLift:
            if (Inv::CheckActionThrottle()) {
                SendCommand(0x19, 1, s_nHopItem);
                s_tHop.Lifted(Tick());
            }
            break;
        case Rules::kHopOver:
            EndHop();
            Cannot();
            break;
        case Rules::kHopLeft:
        case Rules::kHopDone:
            EndHop();
            break;
        case Rules::kHopWait:
        case Rules::kHopIdle:
            break;
    }
}

}  // namespace

bool IsReady() { return HasPages() && s_tSession.IsReady(); }

void HandleMessage(const uint8_t* pBytes, int nBytes) {
    Rules::Reader t(pBytes, nBytes);
    const uint32_t nHead = t.Read(1), nChannel = t.Read(2), nPayload = t.Read(2), nId = t.Read(2);
    if (t.IsCut() || nHead != Rules::kMessage || nChannel != Rules::kChannel || nPayload + Rules::kHead != static_cast<uint32_t>(nBytes)) {
        fprintf(stderr, "Charm page: a message that is not its own is left out\n");
        return;
    }
    if (nId == Rules::kIdWelcome || nId == Rules::kIdLayout) {
        const bool bWas = s_tSession.IsReady();
        s_tSession.Take(pBytes + Rules::kHead, nBytes - Rules::kHead);
        if (s_tSession.IsReady() != bWas) {
            fprintf(stderr, "Charm page: %s\n", s_tSession.IsReady() ? "ready" : s_tSession.WhyNot());
        } else if (!s_tSession.IsReady() && s_tSession.IsSettled()) {
            fprintf(stderr, "Charm page: none, %s\n", s_tSession.WhyNot());
        }
        return;
    }
    const uint32_t nSeq = t.Read(4), nGuid = t.Read(4);
    const uint8_t nResult = static_cast<uint8_t>(t.Read(1));
    t.Skip(3);
    if (nId != Rules::kIdMoveDone || !t.IsWhole() || !Rules::IsResult(nResult)) {
        fprintf(stderr, "Charm page: message %u of %d bytes is left out\n", nId, nBytes);
        return;
    }
    if (Rules::IsDone(nResult)) {
        s_tMoves.Done(nSeq, nGuid, SpotOfId(nGuid));
    } else if (s_tMoves.Answered(nSeq, nGuid)) {
        fprintf(stderr, "Charm page: the server refuses move %u, %d\n", nSeq, nResult);
        if (!s_tHop.IsIdle() && static_cast<uint32_t>(s_nHopItem) == nGuid) {
            s_tHop.Refused();
        } else {
            Cannot();
        }
    }
}

void Step(bool bPlaying) {
    if (!HasPages()) {
        // A move under way would keep the pointer and its item for ever.
        EndHop();
        s_tMoves = {};
        return;
    }
    s_tMoves.Arrived(SpotOfId);
    s_tMoves.Step(Tick(), LagTicks());
    if (!bPlaying && !s_tHop.IsIdle()) {
        EndHop();
    }
    StepHop();
}

void Reset() {
    s_tSession = {};
    s_tMoves = {};
    s_tPace = {};
    s_tHop = {};
    s_nHopItem = s_nHopUnder = -1;
    if (s_pfnTestServer) {
        s_pfnTestServer = nullptr;
        CharmPage::SetOn(false);
    }
}

void SwitchOff() {
    if (CharmPage::IsOn()) {
        fprintf(stderr, "Charm page: off\n");
    }
    Reset();
    CharmPage::SetOn(false);
}

Place WhatFits(D2UnitStrc* pItem, int nColumn, int nRow) {
    if (!pItem || !IsPlaying() || !IsReady() || !IsCharm(pItem)) {
        return kPlaceNo;
    }
    const Size t = SizeOf(pItem);
    Rules::Board tOnTheirWay(kCharmColumns, kCharmRows);  // past the gold part nothing is free
    s_tMoves.TakeSquares(kPage, &tOnTheirWay);
    if (!tOnTheirWay.IsFree(nColumn, nRow, t.nWidth, t.nHeight)) {
        return kPlaceNo;
    }
    D2UnitStrc* pUnder = nullptr;
    const int nUnder = CountUnder(pItem, nColumn, nRow, &pUnder);
    return !nUnder ? kPlaceFree : nUnder == 1 && !IsWaiting(pUnder) ? kPlaceSwap : kPlaceNo;
}

bool ClickSquare(int nColumn, int nRow) {
    if (!IsPlaying() || !CharmPage::IsInCharmPart(nColumn, nRow, 1, 1)) {
        return false;
    }
    if (!MayMove()) {
        return Cannot();
    }
    if (D2UnitStrc* pHand = HandItem()) {
        return PutDown(pHand, nColumn, nRow);
    }
    D2UnitStrc* pItem = ItemOn(nColumn, nRow);
    return pItem && Lift(pItem);
}

bool QuickMove(D2UnitStrc* pItem) {
    if (!pItem || !IsPlaying()) {
        return false;
    }
    if (!MayMove() || HandItem() || !IsAtRest(pItem)) {
        return Cannot();
    }
    if (LiesOn(pItem, kPage)) {
        return Move(pItem, kMoveBag);
    }
    return LiesOn(pItem, kMoveBag) && IsCharm(pItem) ? Move(pItem, kPage) : Cannot();
}

namespace {
template <class Fn>
void EachHidden(Fn fn) {
    EachOn(kPage, [&](D2UnitStrc* p) {
        const Rules::Square tAt = PlaceOf(p);
        const Size t = SizeOf(p);
        if (!CharmPage::IsInCharmPart(tAt.nX, tAt.nY, t.nWidth, t.nHeight)) {
            fn(p, tAt);
        }
    });
}
}  // namespace

int CountHidden() {
    int nHidden = 0;
    if (IsPlaying() && IsReady()) {
        EachHidden([&](D2UnitStrc*, Rules::Square) { nHidden++; });
    }
    return nHidden;
}

bool TakeHidden() {
    D2UnitStrc* pFirst = nullptr;
    int nFirst = 0;
    if (IsPlaying() && IsReady()) {
        EachHidden([&](D2UnitStrc* p, Rules::Square t) {
            if (!IsWaiting(p) && (!pFirst || t.nY * kColumns + t.nX < nFirst)) {
                pFirst = p;
                nFirst = t.nY * kColumns + t.nX;
            }
        });
    }
    return pFirst && QuickMove(pFirst);
}

bool IsCounting(D2UnitStrc* pItem) {
    return CharmPage::IsOn() && pItem && Player() && UnitGetType(pItem) == UNIT_ITEM && IsCharm(pItem) &&
           D2Common::Stats::StatsEx::SeverItemGetOwner(pItem, nullptr) == Player();
}

bool IsUnderWay() { return !s_tHop.IsIdle(); }

bool IsWaiting(D2UnitStrc* pItem) {
    if (!pItem || UnitGetType(pItem) != UNIT_ITEM) {
        return false;
    }
    const uint32_t nGuid = UnitGetId(pItem);
    return s_tMoves.Has(nGuid) || (!s_tHop.IsIdle() && (static_cast<uint32_t>(s_nHopItem) == nGuid || static_cast<uint32_t>(s_nHopUnder) == nGuid));
}

bool SetTestServer(TestServer pfn) {
    if (GAME::HostMessages::HasForeignHost()) {
        return false;
    }
    SwitchOff();
    s_pfnTestServer = pfn;
    CharmPage::SetOn(pfn != nullptr);
    return true;
}

}  // namespace D2Client::UI::ExtraPages

#endif  // D2_BACKEND_POSIX
