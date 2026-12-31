// The bigger stash on a realm that shares it and "Send to Stash", in the made-up world without game files.
// SPDX-License-Identifier: AGPL-3.0-or-later
#define main ServerMessagesMain
#include "Source/StormMac/Win32Posix/Tests/ServerMessagesTest.cpp"
#undef main

#include <algorithm>

#include "Source/D2Win/D2Win.h"
#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/UI/Dialog.h"
#include "Source/D2Client/UI/EscMenu.h"
#include "Source/D2Client/UI/Inv.data.h"
#include "Source/D2Client/UI/Inv.h"
#include "Source/D2Client/UI/StashTabs.h"
#include "Source/D2Common/D2DynamicPathStrc.h"
#include "Source/D2Common/DataTbls/TokTbls.h"
#include "Source/D2Common/Path/DynamicPath.h"
#include "Source/D2Game/Player/SharedStacks.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/StormMac/Win32Posix/StashFile.h"
#include "xplay/include/d2_xplay_client.h"

#ifndef D2_REALM_TEST_NO_WIFI
#define D2_REALM_TEST_NO_WIFI 0
#endif

#if D2_REALM_TEST_NO_WIFI
namespace Win32Posix::Wifi {
Role Now() { return Role::None; }
void ClientFault(const char*) {}
}  // namespace Win32Posix::Wifi
#endif

namespace {

namespace Pad = ::Win32Posix::Pad;
namespace Stash = D2Client::UI::StashTabs;

int32_t g_nShared, g_nSend;  // what the realm library says
std::vector<std::vector<uint8_t>> g_aSent;
std::vector<uint16_t> g_aCommands;  // of 0x4F
D2UnitStrc* g_pBagItem;
constexpr int kStackClass = 5;
constexpr int kBagX = 400, kBagY = 300;  // outside the panel
bool g_bCtrl, g_bBelt;
D2UnitStrc* g_pCursorItem;
int g_nUses;         // how often the game's own right click got as far as asking whether the item is used
int g_nStackHeight;  // of every stack item's picture; 0: the made-up tables as they are

DC6* FakePicture() {
    constexpr int kFrames = 5;
    auto* p = (DC6*)calloc(1, sizeof(DC6) + kFrames * sizeof(DC6Block*));
    p->nFrames = kFrames;
    for (int i = 0; i < kFrames; i++) {
        p->pBlocks[i] = Zeroed<DC6Block>();
    }
    return p;
}

}  // namespace

extern "C" {
int32_t XP_CALL __wrap_xp_has_shared_stash() { return g_nShared; }
int32_t XP_CALL __wrap_xp_has_stash_send() { return g_nSend; }
void __stdcall __wrap__ZN8D2Client4GAME3Msg27NET_D2GS_CLIENT_Send_ExternEPhi(uint8_t* pBytes, int32_t nSize) { g_aSent.emplace_back(pBytes, pBytes + nSize); }
}

// The stand-ins for what needs the game's files or a screen; realm-stash.cmake wraps each name.
#define D2_WRAP(name) __asm__("__wrap_" name)
#define D2_WRAP_REAL(name) __asm__("__real_" name)
void WrapGrid(int32_t, int32_t, D2GridScreenCoordinates*) D2_WRAP("_ZN8D2Common8DATATBLS7TokTbls17GetGridDimensionsEiiP23D2GridScreenCoordinates");
void WrapGrid(int32_t nRecord, int32_t, D2GridScreenCoordinates* p) {
    *p = {};
    p->nGridCols = p->nGridRows = 10;
    if (nRecord == 0) {  // the player's bag
        p->nGridRows = 4;
        p->nPixelLeft = kBagX, p->nRight = kBagX + 290, p->nTop = kBagY, p->nBottom = kBagY + 116;
        p->nCellWidth = p->nCellHeight = 29;
    }
}
void __stdcall WrapPanel(int32_t, int32_t, D2InventoryScreenCoordinates*) D2_WRAP("_ZN8D2Common8DATATBLS7TokTbls16GetInvDimensionsEiiP28D2InventoryScreenCoordinates");
void __stdcall WrapPanel(int32_t nRecord, int32_t, D2InventoryScreenCoordinates* p) {
    *p = {};
    if (nRecord == 0) {
        p->nLeft = kBagX - 40, p->nRight = kBagX + 300, p->nTop = kBagY - 200, p->nBottom = kBagY + 130;
    }
}
void __stdcall WrapBody(int32_t, int32_t, D2InventoryEntryStrc*, uint32_t) D2_WRAP("_ZN8D2Common8DATATBLS7TokTbls17GetBodyDimensionsEiiP20D2InventoryEntryStrcj");
void __stdcall WrapBody(int32_t, int32_t, D2InventoryEntryStrc*, uint32_t) {}
BOOL __stdcall WrapExpansion() D2_WRAP("_ZN8D2Client4GAME4Game14CheckExpansionEv");
BOOL __stdcall WrapExpansion() { return TRUE; }
eD2GSGameType __stdcall WrapGameType() D2_WRAP("_ZN8D2Client4GAME4Game15GetD2GSGameTypeEv");
eD2GSGameType __stdcall WrapGameType() { return GAMETYPE_SINGLEPLAYER; }
void __fastcall WrapCommand(uint8_t, int16_t, int16_t, int16_t) D2_WRAP("_ZN8D2Client4GAME3Msg23D2GSSendShortShortShortEhsss");
void __fastcall WrapCommand(uint8_t, int16_t nCommand, int16_t, int16_t) { g_aCommands.push_back((uint16_t)nCommand); }
bool WrapIsOn(const std::string&) D2_WRAP("_ZN9StashFile4IsOnERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE");
bool WrapIsOn(const std::string&) { return true; }

namespace {

enum Where { kOffline, kRealm };

void In(Where eWhere, const char* szName, const std::function<void()>& fn) {
    Case(szName, Role::None, [&] {
        D2Net::SRC::RealmLink::SetActive(eWhere == kRealm);
        fn();
    });
}

void MakeHero() {
    D2UnitStrc* p = MakeMonster(77);
    p->eUnitType = UNIT_PLAYER;
    p->pInventory = D2Common::INVENTORY::Inventory::CreatePlayerInventory(nullptr, p);
    CUnit::pPlayerUnit = p;
    g_pBagItem = MakeItem();
    D2Client::UI::Inv::pInventoryGridScreenCoordinated = {};
    auto& t = D2Client::UI::Inv::pInventoryGridScreenCoordinated;
    t.nPixelLeft = kBagX, t.nRight = kBagX + 290, t.nTop = kBagY, t.nBottom = kBagY + 116;
    t.nGridCols = 10, t.nGridRows = 4, t.nCellWidth = 29, t.nCellHeight = 29;
    D2Client::UI::Inv::pInventoryScreenCoordinates = {};
    auto& tPanel = D2Client::UI::Inv::pInventoryScreenCoordinates;
    tPanel.nLeft = kBagX - 40, tPanel.nRight = kBagX + 300, tPanel.nTop = kBagY - 200, tPanel.nBottom = kBagY + 130;
}

void Open() {
    MakeHero();
    Stash::NoteOpen(true);
    Check(Stash::IsShown(), "the bigger stash did not open");
}

void Say(StashWire::PacketKind eKind, uint32_t nValue, StashWire::Tab eTab = StashWire::kTabPersonal, int nPage = 0,
         StashWire::Text eText = StashWire::kTextNone) {
    StashWire::Packet t = {};
    t.eKind = eKind;
    t.nValue = nValue;
    t.ePlace = eTab;
    t.nPage = (uint8_t)nPage;
    t.nText = eText;
    uint8_t a[StashWire::kPacketSize];
    StashWire::Encode(t, a);
    Stash::HandlePacket(a);
}

std::vector<Stash::Target> Targets() {
    Stash::Target a[Stash::kMaxTargets];
    const int n = Stash::ListTargets(a, Stash::kMaxTargets);
    return {a, a + n};
}

const Stash::Target* Button(const std::vector<Stash::Target>& a) {
    const auto it = std::find_if(a.begin(), a.end(), [](const Stash::Target& t) { return t.eKind == Stash::kTargetSend; });
    return it == a.end() ? nullptr : &*it;
}

bool Overlap(const Pad::PadRect& a, const Pad::PadRect& b) {
    return a.nLeft < b.nRight && b.nLeft < a.nRight && a.nTop < b.nBottom && b.nTop < a.nBottom;
}

void ButtonStandsAlone(const char* szWhere) {
    const std::vector<Stash::Target> a = Targets();
    const Stash::Target* p = Button(a);
    Check(p, std::string(szWhere) + ": no button");
    for (const Stash::Target& t : a) {
        Check(!p || &t == p || !Overlap(t.rc, p->rc), std::string(szWhere) + ": the button lies on target " + std::to_string(t.eKind));
    }
}

void Tap(int nX, int nY) {
    Stash::Click(nX, nY, Pad::kPointerLeft, true);
    Stash::Click(nX, nY, Pad::kPointerLeft, false);
}

void TapButton() {
    const std::vector<Stash::Target> a = Targets();
    const Stash::Target* p = Button(a);
    Check(p, "no button to tap");
    if (p) {
        Tap((p->rc.nLeft + p->rc.nRight) / 2, (p->rc.nTop + p->rc.nBottom) / 2);
    }
}

void Sent(uint8_t nTab) {
    const std::vector<uint8_t> aWanted = {0xec, XP_STASHSEND_CHANNEL, 0, 6, 0, 1, 100, 0, 0, 0, nTab};
    std::string sGot;
    for (const auto& a : g_aSent) {
        for (uint8_t n : a) {
            sGot += std::to_string(n) + " ";
        }
        sGot += "| ";
    }
    Check(g_aSent.size() == 1 && g_aSent[0] == aWanted, "the request is not the one for tab " + std::to_string(nTab) + ", sent: " + sGot);
    g_aSent.clear();
}

// The screen's size, and the grids where the game has them on it.
void SetScreen(int nHeight) {
    D2Client::UI::Inv::ScreenSizeY = nHeight;
    auto& t = D2Client::UI::Inv::pBigBankPageGridScreenCoordinates;
    t = {};
    t.nPixelLeft = D2Client::UI::Inv::gnPanelOffsetX + 16;
    t.nTop = nHeight + D2Client::UI::Inv::gnPanelOffsetY - 479 + 63;
    t.nGridCols = t.nGridRows = 10;
}

void ButtonClearOfEverything(const std::string& sWhere) {
    ButtonStandsAlone(sWhere.c_str());
    const std::vector<Stash::Target> a = Targets();
    const Stash::Target* p = Button(a);
    if (!p || D2Client::UI::Inv::ScreenSizeY >= 600) {
        return;
    }
    const int x = p->rc.nLeft - D2Client::UI::Inv::gnPanelOffsetX;
    const int nBottom = p->rc.nBottom - (D2Client::UI::Inv::ScreenSizeY + D2Client::UI::Inv::gnPanelOffsetY - 479);
    Check(x >= 116 || nBottom <= 380, sWhere + ": the button is under the life globe");
}

void PlacementCases() {
    for (int nHeight : {600, 480}) {
        // 0: empty stack tabs, a low grid; 7: ten rows, with the row of a chosen stack
        for (int nStackHeight : {0, 7}) {
            In(kRealm, "the button lies on nothing", [=] {
                g_nShared = g_nSend = 1;
                g_nStackHeight = nStackHeight;
                const int nOld = D2Client::UI::Inv::ScreenSizeY;
                SetScreen(nHeight);
                Open();
                StashWire::Tab aeTabs[StashWire::kTabCount];
                const int nTabs = Stash::ListTabs(aeTabs);
                int nChosen = 0;
                for (int i = 0; i < nTabs; i++) {
                    const std::string sWhere = std::to_string(nHeight) + " high, stacks " + std::to_string(nStackHeight) + ", tab " + std::to_string(aeTabs[i]);
                    Say(StashWire::kState, 0, aeTabs[i]);
                    Check(Stash::CurrentTab() == aeTabs[i], sWhere + ": not open");
                    ButtonClearOfEverything(sWhere);
                    for (const Stash::Target& t : Targets()) {
                        if (t.eKind == Stash::kTargetStack) {
                            Stash::Press(t);
                            nChosen++;
                            ButtonClearOfEverything(sWhere + ", chosen");
                            break;
                        }
                    }
                }
                Check(!nStackHeight || nChosen, "no stack was chosen");
                Say(StashWire::kState, 0, StashWire::kTabShared, 0, StashWire::kTextOtherTables);
                ButtonClearOfEverything(std::to_string(nHeight) + " high, closed shared tab");
                Stash::NoteOpen(false);
                g_nStackHeight = 0;
                D2Client::UI::Inv::ScreenSizeY = nOld;
            });
        }
    }
}

enum Spot { kBagItem, kEmptySquare, kEquipped, kOutside, kBelt, kSpots };

void RightClickCases() {
    for (bool bOpen : {false, true}) {
        for (int nFlags = 0; nFlags < 4; nFlags++) {
            for (int nKeys = 0; nKeys < 4; nKeys++) {
                for (int nSpot = 0; nSpot < kSpots; nSpot++) {
                    In(kRealm, "the right click on the inventory", [=] {
                        g_nShared = nFlags & 1;
                        g_nSend = nFlags >> 1;
                        MakeHero();
                        if (bOpen) {
                            Stash::NoteOpen(true);
                        }
                        g_bCtrl = nKeys & 1;
                        D2UnitStrc tHeld = {};
                        g_pCursorItem = nKeys & 2 ? &tHeld : nullptr;
                        g_bBelt = nSpot == kBelt;
                        if (nSpot == kEmptySquare) {
                            g_pBagItem = nullptr;
                        }
                        D2UIMouseMsgStrc tMsg = {};
                        tMsg.uLParam.sMousePos.nMouseX = nSpot == kOutside ? 5 : kBagX + 1;
                        tMsg.uLParam.sMousePos.nMouseY = nSpot == kEquipped ? kBagY - 100 : kBagY + 1;
                        g_nUses = 0;
                        g_aSent.clear();
                        D2Client::UI::Inv::InputInventoryRightClick(&tMsg);

                        const std::string sCase = "stash " + std::to_string(bOpen) + " flags " + std::to_string(nFlags) + " keys " + std::to_string(nKeys) +
                                                  " spot " + std::to_string(nSpot);
                        const bool bSends = nFlags == 3 && nKeys == 1 && nSpot == kBagItem;
                        Check(g_aSent.size() == (bSends ? 1u : 0u), sCase + ": sent " + std::to_string(g_aSent.size()));
                        Check(g_nUses == (nSpot == kBagItem && !bSends ? 1 : 0), sCase + ": used " + std::to_string(g_nUses));
                        Check(!bSends || tMsg.bHandled == 1, sCase + ": the click goes on");
                        g_bCtrl = g_bBelt = false;
                        g_pCursorItem = nullptr;
                        g_aSent.clear();
                        Stash::NoteOpen(false);
                    });
                }
            }
        }
    }
}

void Cases() {
    PlacementCases();
    RightClickCases();
    for (int nShared : {0, 1}) {
        In(kRealm, "why not here: a realm", [&] {
            g_nShared = nShared;
            const char* sz = Stash::WhyNotHere();
            Check(nShared ? !sz : sz && std::string(sz) == "Not in games with others", "the wrong answer for the flag " + std::to_string(nShared));
        });
        In(kOffline, "why not here: not a realm, whatever the library says", [&] {
            g_nShared = nShared;
            Check(!Stash::WhyNotHere(), "single player is refused");
        });
        In(kRealm, "0x2B on a realm only with the shared stash", [&] {
            g_nShared = nShared;
            const std::vector<uint8_t> a = {0x2b, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
            Check(HostMessages::Accepts(a.data()) == (nShared == 1), "0x2B with the flag " + std::to_string(nShared));
        });
        In(kRealm, "a shared page's item on a realm only with the shared stash", [&] {
            g_nShared = nShared;
            for (int nPage : {5, 6}) {
                uint32_t nCode;
                memcpy(&nCode, "cha ", 4);
                Bits t({});
                t.Put(ITEMFLAG_IDENTIFIED | ITEMFLAG_COMPACT, 32).Put(100, 10).Put(0, 3).Put(0, 4).Put(1, 4).Put(2, 4).Put((uint32_t)nPage + 1, 3).Put(nCode, 32);
                const std::vector<uint8_t> a = t.Bytes();
                HostMessages::HostItem tItem = {};
                const char* sz = HostMessages::WrongItem(a.data(), (int)a.size(), &tItem);
                const bool bWanted = nPage == 6 || nShared == 1;
                Check(bWanted ? !sz : sz && std::string(sz) == "item.place", "page " + std::to_string(nPage) + " with the flag " + std::to_string(nShared));
            }
        });
    }
    for (Where eWhere : {kOffline, kRealm}) {
        In(eWhere, "the shared gold's limit", [&] {
            g_nShared = 1;
            Open();
            const uint32_t nMax = eWhere == kRealm ? 2500000 : StashFile::kMaxGold;
            Check(Stash::SharedGoldMax() == nMax && (eWhere == kRealm || nMax == 12500000), "the limit is " + std::to_string(Stash::SharedGoldMax()));
            Say(StashWire::kGold, nMax);
            Check(Stash::SharedGold() == nMax, "the full page is not taken");
            Say(StashWire::kGold, nMax + 1);
            Check(Stash::SharedGold() == nMax, "more than the limit is taken");
        });
    }
    for (int nFlags = 0; nFlags < 3; nFlags++) {
        In(kRealm, "no button and no sending without both flags", [&] {
            g_nShared = 1;
            Open();
            g_nSend = nFlags & 1;
            g_nShared = nFlags >> 1;
            Check(!Button(Targets()), "there is a button");
            Stash::SetSendMode(true);
            Check(!Stash::IsSendMode() && !Stash::SendAt(kBagX + 1, kBagY + 1), "it sends");
            Check(!Stash::Click(kBagX + 1, kBagY + 1, Pad::kPointerLeft, true) && g_aSent.empty(), "the bag's click is taken");
        });
    }
    In(kRealm, "the button, the send mode and Move", [] {
        g_nShared = g_nSend = 1;
        Open();
        ButtonStandsAlone("Personal");
        Check(!Stash::IsSendMode(), "on from the start");
        TapButton();
        Check(Stash::IsSendMode() && !Stash::IsMoveOn(), "a tap does not turn it on");
        Stash::SetMove(true);
        Check(Stash::IsMoveOn() && !Stash::IsSendMode(), "Move leaves it on");
        TapButton();
        Check(Stash::IsSendMode() && !Stash::IsMoveOn(), "it leaves Move on");
        TapButton();
        Check(!Stash::IsSendMode(), "a second tap leaves it on");
        const std::vector<Stash::Target> a = Targets();
        Stash::Press(*Button(a));
        Check(Stash::IsSendMode(), "the pad's A does not turn it on");
        Stash::NoteOpen(false);
        Check(!Stash::IsSendMode() && Targets().empty(), "it outlives the stash");
        Stash::NoteOpen(true);
        Check(!Stash::IsSendMode(), "on again");
    });
    In(kRealm, "a bag item goes to the last shared page, a stackable one to the stacks", [] {
        g_nShared = g_nSend = 1;
        Open();
        Check(Stash::LastSharedPage() == 0, "another first page");
        Stash::SetSendMode(true);
        Tap(kBagX + 1, kBagY + 1);
        Sent(0);
        Say(StashWire::kState, 0, StashWire::kTabShared, 3);
        Check(Stash::CurrentTab() == StashWire::kTabShared, "no shared tab");
        ButtonStandsAlone("Shared");
        Tap(kBagX + 1, kBagY + 1);
        Sent(3);
        Say(StashWire::kState, 0, StashWire::kTabGems);
        ButtonStandsAlone("Gems");
        Check(Stash::LastSharedPage() == 3, "the page is forgotten");
        Tap(kBagX + 1, kBagY + 1);
        Sent(3);
        g_pBagItem->nClassId = kStackClass;
        Tap(kBagX + 1, kBagY + 1);
        Sent(255);
        g_pBagItem->nUnitGUID = 100;
        Check(Stash::SendAt(kBagX + 1, kBagY + 1), "not without the mode");
        Sent(255);
        g_pBagItem = nullptr;
        Check(!Stash::SendAt(kBagX + 1, kBagY + 1) && g_aSent.empty(), "an empty square sends");
    });
    In(kRealm, "a bag item is sent with the stash closed", [] {
        g_nShared = g_nSend = 1;
        MakeHero();
        Check(!Stash::IsShown(), "the stash is open");
        Check(Stash::SendAt(kBagX + 1, kBagY + 1), "not sent");
        Sent(static_cast<uint8_t>(Stash::LastSharedPage()));
        g_nSend = 0;
        Check(!Stash::SendAt(kBagX + 1, kBagY + 1) && g_aSent.empty(), "sent without the flag");
    });
    In(kRealm, "gold withdraw is disabled at 0 and enabled above 0", [] {
        g_nShared = g_nSend = 1;
        Open();
        const auto HasGoldTarget = [] {
            const std::vector<Stash::Target> a = Targets();
            return std::any_of(a.begin(), a.end(), [](const Stash::Target& t) { return t.eKind == Stash::kTargetGold; });
        };
        Check(!Stash::CanWithdrawGold(), "personal 0 gold should disable withdraw");
        Check(!HasGoldTarget(), "personal 0 gold should omit gold target");
        Stash::Press({{}, Stash::kTargetGold, 0});
        Check(D2Client::UI::Dialog::GetDialogCounter() == 0, "0 gold press opened dialog");
        Say(StashWire::kState, 0, StashWire::kTabShared, 0);
        Check(!Stash::CanWithdrawGold() && !HasGoldTarget(), "shared 0 gold should disable withdraw");
        Say(StashWire::kGold, 500);
        Check(Stash::CanWithdrawGold() && HasGoldTarget(), "shared 500 gold should enable withdraw");
        Say(StashWire::kGold, 0);
        Check(!Stash::CanWithdrawGold() && !HasGoldTarget(), "shared gold back to 0 should disable withdraw");
        Stash::NoteOpen(false);
    });
    In(kRealm, "walk-away distance threshold and live check", [] {
        g_nShared = g_nSend = 1;
        Check(Stash::StashDistance(100, 100, 100, 100) == 0, "zero distance");
        Check(Stash::StashDistance(100, 100, 150, 100) == 50, "50 subtile distance");
        Check(Stash::StashDistance(100, 100, 151, 100) == 51, "51 subtile distance");
        Check(!Stash::ShouldCloseForWalkAway(100, 100, 150, 100, true, true), "<= 50 should stay open");
        Check(Stash::ShouldCloseForWalkAway(100, 100, 151, 100, true, true), ">= 51 should close");
        Check(Stash::ShouldCloseForWalkAway(100, 100, 100, 100, false, true), "non-adjacent room should close");
        Check(Stash::ShouldCloseForWalkAway(100, 100, 100, 100, true, false), "leaving town level should close");
        MakeHero();
        D2DynamicPathStrc tPath = {};
        D2Common::PATH::DynamicPath::SetPrecisionX(&tPath, 100 << 16);
        D2Common::PATH::DynamicPath::SetPrecisionY(&tPath, 100 << 16);
        CUnit::pPlayerUnit->pPath.pDynamicPath = &tPath;
        Stash::NoteOpen(true);
        Check(Stash::IsShown(), "stash did not open with path");
        D2Common::PATH::DynamicPath::SetPrecisionX(&tPath, 150 << 16);
        Check(!Stash::CheckWalkAway() && Stash::IsShown(), "50 subtiles closed prematurely");
        g_aCommands.clear();
        D2Common::PATH::DynamicPath::SetPrecisionX(&tPath, 151 << 16);
        Check(Stash::CheckWalkAway() && !Stash::IsShown(), "51 subtiles did not close stash");
        Check(std::count(g_aCommands.begin(), g_aCommands.end(), 0x12) == 1, "walk-away did not send single 0x12");
        CUnit::pPlayerUnit->pPath.pDynamicPath = nullptr;
    });
    In(kRealm, "CloseStash resets StashTabs and sends 0x12 once", [] {
        g_nShared = g_nSend = 1;
        Open();
        D2Client::UI::Inv::g_nCurrentInventoryPage = 0xc;
        g_aCommands.clear();
        D2Client::UI::Inv::CloseStash();
        Check(!Stash::IsShown(), "CloseStash left StashTabs open");
        Check(D2Client::UI::Inv::g_nCurrentInventoryPage == 0, "CloseStash left inventory page at 0xc");
        Check(std::count(g_aCommands.begin(), g_aCommands.end(), 0x12) == 1, "CloseStash did not send 0x12 once");
        D2Client::UI::Inv::FreeStashImages();
        D2Client::UI::Inv::CloseStash();
        Check(std::count(g_aCommands.begin(), g_aCommands.end(), 0x12) == 1, "repeated close double-sent 0x12");
    });
    for (Where eWhere : {kRealm, kOffline}) {
        In(eWhere, "To Cube button is hidden on realm and shown offline", [eWhere] {
            g_nShared = g_nSend = 1;
            g_nStackHeight = 4;
            Open();
            Say(StashWire::kState, 0, StashWire::kTabGems);
            StashWire::Packet tStack = {};
            tStack.eKind = StashWire::kStack;
            tStack.nItemNumber = kStackClass;
            tStack.nCount = 5;
            uint8_t aStack[StashWire::kPacketSize];
            StashWire::Encode(tStack, aStack);
            Stash::HandlePacket(aStack);
            for (const Stash::Target& t : Targets()) {
                if (t.eKind == Stash::kTargetStack) {
                    Stash::Press(t);
                    break;
                }
            }
            const std::vector<Stash::Target> a = Targets();
            const bool bHasCube = std::any_of(a.begin(), a.end(), [](const Stash::Target& t) { return t.eKind == Stash::kTargetToCube; });
            const bool bHasBag = std::any_of(a.begin(), a.end(), [](const Stash::Target& t) { return t.eKind == Stash::kTargetToBag; });
            Check(bHasBag, "To Bag missing");
            Check(bHasCube == (eWhere == kOffline), eWhere == kRealm ? "To Cube shown on realm" : "To Cube hidden offline");
            if (eWhere == kRealm) {
                g_aCommands.clear();
                Stash::TakeFrom(kStackClass, 1, StashWire::kToCube);
                Check(g_aCommands.empty(), "TakeFrom(kToCube) sent command on realm");
            }
            Stash::NoteOpen(false);
            g_nStackHeight = 0;
        });
    }
}

}  // namespace

// The bag holds one item, on every square; nothing else is looked for.
D2UnitStrc* __fastcall WrapItemAt(D2InventoryStrc*, int, int, int*, int*, int32_t, uint8_t)
    D2_WRAP("_ZN8D2Common9INVENTORY9Inventory15GetUnitAndXAndYEP15D2InventoryStrciiPiS4_ih");
D2UnitStrc* __fastcall WrapItemAt(D2InventoryStrc*, int, int, int*, int*, int32_t, uint8_t nPage) { return nPage == INVPAGE_INVENTORY ? g_pBagItem : nullptr; }
int32_t __stdcall WrapRecord(D2UnitStrc*, uint8_t, BOOL) D2_WRAP("_ZN8D2Common5Units20GetInventoryRecordIdEP10D2UnitStrchi");
int32_t __stdcall WrapRecord(D2UnitStrc*, uint8_t, BOOL) { return 0; }
bool WrapFindPlace(uint16_t, StashWire::Tab*, int*) D2_WRAP("_ZN6D2Game6PLAYER12SharedStacks9FindPlaceEtPN9StashWire3TabEPi");
bool WrapFindPlace(uint16_t nItemNumber, StashWire::Tab*, int*) { return nItemNumber == kStackClass; }
void __stdcall WrapInventoryPages() D2_WRAP("_ZN8D2Client2UI3Inv25InitializeiInventoryPagesEv");
void __stdcall WrapInventoryPages() {}
BOOL __fastcall WrapOpenFile(char*, D2MPQFileStrc**) D2_WRAP("_ZN3Fog6Source5SFile18SFileOpenFileThunkEPcPP13D2MPQFileStrc");
BOOL __fastcall WrapOpenFile(char*, D2MPQFileStrc**) { return TRUE; }
BOOL __stdcall WrapCloseFile(D2MPQFileStrc*) D2_WRAP("_ZN3Fog6Source5SFile22ErrorManagerFCloseFileEP13D2MPQFileStrc");
BOOL __stdcall WrapCloseFile(D2MPQFileStrc*) { return TRUE; }
DC6* __fastcall WrapLoad(char*, BOOL) D2_WRAP("_ZN8D2Client4Core7Archive14ImageLoadDC6ExEPci");
DC6* __fastcall WrapLoad(char*, BOOL) { return FakePicture(); }
void __fastcall WrapFree(DC6*) D2_WRAP("_ZN8D2Client4Core7Archive16DC6FreeAndDeleteEP3DC6");
void __fastcall WrapFree(DC6*) {}
SHORT WrapKeyState(int) D2_WRAP("_Z16GetAsyncKeyStatei");
SHORT WrapKeyState(int nKey) { return nKey == 0x11 && g_bCtrl ? static_cast<SHORT>(0x8000) : 0; }
D2UnitStrc* __stdcall WrapCursorItem() D2_WRAP("_ZN8D2Client6Cursor13GetCursorItemEv");
D2UnitStrc* __stdcall WrapCursorItem() { return g_pCursorItem; }
BOOL __fastcall WrapBeltSlot(D2UIMouseMsgStrc*) D2_WRAP("_ZN8D2Client2UI5Panel17CalcBeltSlotIndexEP16D2UIMouseMsgStrc");
BOOL __fastcall WrapBeltSlot(D2UIMouseMsgStrc*) { return g_bBelt; }
int32_t __stdcall WrapTransmogrify(D2UnitStrc*) D2_WRAP("_ZN8D2Common5ITEMS5Items25CheckItemsTxtTransmogrifyEP10D2UnitStrc");
int32_t __stdcall WrapTransmogrify(D2UnitStrc*) { return 0; }
int32_t __stdcall WrapUseable(D2UnitStrc*) D2_WRAP("_ZN8D2Common5ITEMS5Items9IsUseableEP10D2UnitStrc");
int32_t __stdcall WrapUseable(D2UnitStrc*) { g_nUses++; return 0; }
int32_t __stdcall WrapUnique(D2UnitStrc*) D2_WRAP("_ZN8D2Common5ITEMS5Items8IsUniqueEP10D2UnitStrc");
int32_t __stdcall WrapUnique(D2UnitStrc*) { return 0; }
const std::vector<D2Game::PLAYER::SharedStacks::Place>& RealListOf(StashWire::Tab) D2_WRAP_REAL("_ZN6D2Game6PLAYER12SharedStacks6ListOfEN9StashWire3TabE");
const std::vector<D2Game::PLAYER::SharedStacks::Place>& WrapListOf(StashWire::Tab) D2_WRAP("_ZN6D2Game6PLAYER12SharedStacks6ListOfEN9StashWire3TabE");
const std::vector<D2Game::PLAYER::SharedStacks::Place>& WrapListOf(StashWire::Tab eTab) {
    if (!g_nStackHeight || !StashWire::IsStackTab(eTab)) {
        return RealListOf(eTab);
    }
    static const std::vector<D2Game::PLAYER::SharedStacks::Place> a = {{{}, kStackClass, StashFile::kMaxStack}};
    return a;
}
D2ItemsTxt* __stdcall RealItemsLine(uint32_t) D2_WRAP_REAL("_ZN8D2Common8DATATBLS8ItemTbls12ItemsGetLineEj");
D2ItemsTxt* __stdcall WrapItemsLine(uint32_t) D2_WRAP("_ZN8D2Common8DATATBLS8ItemTbls12ItemsGetLineEj");
D2ItemsTxt* __stdcall WrapItemsLine(uint32_t nClass) {
    if (!g_nStackHeight) {
        return RealItemsLine(nClass);
    }
    static D2ItemsTxt t;
    t.bInvWidth = 10;
    t.bInvHeight = static_cast<uint8_t>(g_nStackHeight);
    return &t;
}

int main() {
    Fog::Memory::InitMemoryManagers(nullptr);
    Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);
    MakeTables();
    g_pMonster = MakeMonster(kGuid);
    Cases();
    printf("%d failed\n", g_nFailures);
    fflush(nullptr);
    _exit(g_nFailures ? 1 : 0);
}
