// The commands of the game without a player, one line each from <ctl_prefix>.in, with one line of JSON each to <ctl_prefix>.out.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Client/ClientModeInGame.h"
#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/D2ClientRoot.h"
#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/Game/Msg.h"
#include "Source/D2Client/Input/PadGame.h"
#include "Source/D2Client/UI/Dialog.h"
#include "Source/D2Client/UI/Trade.h"
#include "Source/D2Client/UI/ui.h"
#include "Source/D2Client/Unit/CUnit.h"
#include "Source/D2Client/Unit/Item.h"
#include "Source/D2Client/Unit/Player.h"
#include "Source/D2Common/D2RoomStrc.h"
#include "Source/D2Common/D2SkillStrc.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/Drlg/Drlg.h"
#include "Source/D2Common/Dungeon/Dungeon.h"
#include "Source/D2Common/Inventory/Inventory.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/Skills/Skills.h"
#include "Source/D2Common/Stats/StatsEx.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Common/Units/Units.inline.h"
#include "Source/D2Headers/D2UnitAccess.h"
#include "Source/D2Net/Src/RealmGame.h"
#include "xplay/include/d2_xplay_client.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

// RealmJoinCoreDriver.cpp
namespace RealmJoinCore {
extern std::atomic<uint32_t> g_anGameSent[256];
extern std::atomic<bool> g_bTried0x6c;
extern std::atomic<uint32_t> g_anGameRecv[256];
extern std::atomic<bool> g_bPartnerOk, g_bSelfOk;
extern std::atomic<uint32_t> g_nTradeOpened;
int64_t NowMs();
std::string Quoted(const char* szText);
void Say(const std::string& sLine);
std::string CommandFile();
void NoteReady();
void NoteLeaving();
bool IsLeaving();
void QuitIfEnded();
}  // namespace RealmJoinCore

namespace RealmJoinCore {
namespace {

using namespace D2Client::UNIT::Player;
namespace Client = D2Client;
namespace Inv = D2Common::INVENTORY::Inventory;
namespace Items = D2Common::ITEMS::Items;
namespace Trade = D2Client::UI::Trade;
namespace Units = D2Common::Units;

constexpr int kArrived = 2, kLongestStep = 18, kMostStops = 5;  // tiles, tiles, times in one place
constexpr int kWalkMs = 60000, kActMs = 15000, kSettleMs = 200;
constexpr int kTradeAsked = 1, kTradeWasAsked = 2, kTradeOpen = 3, kTradePartnerOk = 5;

struct Point {
    int nX, nY;
};

struct Job {
    int nNumber = 0;
    std::string sVerb;
    std::vector<std::string> aArgs;
    int nPhase = 0;
    int64_t nStart = 0, nPhaseStart = 0;
    bool bPressed = false;
    int nStops = 0;
    Point tLast{0, 0};
    uint32_t nBefore = 0;

    int Arg(size_t n) const { return n < aArgs.size() ? std::atoi(aArgs[n].c_str()) : 0; }
    void Next() {
        ++nPhase;
        nPhaseStart = NowMs();
    }
    int PhaseMs() const { return (int)(NowMs() - nPhaseStart); }
};

struct Result {
    bool bDone, bOk;
    std::string sMore;  // further members, each with a comma before it
};

const Result kRunning{false, false, ""};

Result Good(const std::string& sMore = "") {
    return {true, true, sMore};
}

Result Bad(const std::string& sWhy) {
    return {true, false, ",\"error\":" + Quoted(sWhy.c_str())};
}

std::string Member(const char* szName, int64_t n) {
    return std::string("\"") + szName + "\":" + std::to_string(n);
}

std::string Flag(const char* szName, bool b) {
    return std::string("\"") + szName + "\":" + (b ? "true" : "false");
}

D2UnitStrc* Player() {
    return GetPlayerUnitUI();
}

Point PlaceOf(D2UnitStrc* pUnit) {
    return {Units::GetXPosFromDynamicPathUnit(pUnit), Units::GetYPosFromDynamicPathUnit(pUnit)};
}

int Distance(Point a, Point b) {
    return std::max(std::abs(a.nX - b.nX), std::abs(a.nY - b.nY));
}

std::string Where(D2UnitStrc* pUnit) {
    const Point t = PlaceOf(pUnit);
    return Member("x", t.nX) + "," + Member("y", t.nY);
}

int Stat(D2UnitStrc* pUnit, eD2UnitStat eStat) {
    return D2Common::Stats::StatsEx::GetUnitStat(pUnit, eStat, 0);
}

int SkillId(D2SkillStrc* pSkill) {
    static char s_szFile[] = "RealmJoinCoreCommands.cpp";
    return pSkill ? (int)D2Common::Skills::GetSkillId(pSkill, s_szFile, __LINE__) : -1;
}

bool InWorld() {
    return Player() && Client::GAME::Game::ServerLoadingComplete && !Client::GAME::Game::GetExitFlag3() && Units::UnitGetRoom(Player());
}

template <typename Take>
void EachNear(Take fnTake) {
    D2RoomStrc** ppRooms = nullptr;
    int nRooms = 0;
    D2Common::DUNGEON::Dungeon::DrlgRoomGetAdjacentRoomsList(Units::UnitGetRoom(Player()), &ppRooms, &nRooms);
    for (int i = 0; i < nRooms; ++i) {
        for (D2UnitStrc* pUnit = ppRooms[i]->pUnitList; pUnit; pUnit = pUnit->pRoomNext) {
            fnTake(pUnit);
        }
    }
}

template <typename Take>
void EachCarried(Take fnTake) {
    for (D2UnitStrc* pNode = Inv::GetFirstItem(Player()->pInventory); pNode; pNode = Inv::GetNextItem(pNode)) {
        if (D2UnitStrc* pItem = Inv::GetCarriedItem(pNode)) {
            fnTake(pItem);
        }
    }
}

D2UnitStrc* HandItem() {
    return Inv::INVENTORYGetHandItem(Player()->pInventory);
}

D2UnitStrc* Carried(int nId) {
    D2UnitStrc* pFound = nullptr;
    EachCarried([&](D2UnitStrc* pItem) { pFound = (int)UnitGetId(pItem) == nId ? pItem : pFound; });
    return pFound;
}

bool OnGround(D2UnitStrc* pUnit) {
    return UnitGetType(pUnit) == UNIT_ITEM && ((int)UnitGetMode(pUnit) == (int)Ground || (int)UnitGetMode(pUnit) == (int)Dropped);
}

D2UnitStrc* OnGround(int nId) {
    D2UnitStrc* pFound = nullptr;
    EachNear([&](D2UnitStrc* pUnit) { pFound = OnGround(pUnit) && (int)UnitGetId(pUnit) == nId ? pUnit : pFound; });
    return pFound;
}

int PageOf(D2UnitStrc* pItem) {
    return (int)UnitGetMode(pItem) == (int)Container ? (int)(uint8_t)Items::GetContainingInventoryPage(pItem) : -1;
}

std::string PlaceName(D2UnitStrc* pItem) {
    switch ((int)UnitGetMode(pItem)) {
        case (int)Equipment: return "body";
        case (int)Belt: return "belt";
        case (int)Cursor: return "cursor";
    }
    switch (PageOf(pItem)) {
        case INVPAGE_INVENTORY: return "inventory";
        case INVPAGE_TRADEGRID1: return "offer";  // the partner's side
        case INVPAGE_TRADEGRID2: return "trade";
        case INVPAGE_CUBE: return "cube";
        case INVPAGE_STASH: return "stash";
    }
    return "page:" + std::to_string(PageOf(pItem));
}

std::string Code(D2UnitStrc* pItem) {
    const uint32_t nCode = Items::GetItemsTxtCode(pItem);
    std::string s;
    for (int i = 0; i < 4; ++i) {
        const char c = (char)(nCode >> 8 * i);
        if (c && c != ' ') {
            s += c;
        }
    }
    return Quoted(s.c_str());
}

// ---- state ----

class List {
public:
    void Add(const std::string& s) { m_s += (m_s.empty() ? "" : ",") + s; }
    std::string Text() const { return "[" + m_s + "]"; }

private:
    std::string m_s;
};

std::string Me() {
    D2UnitStrc* pMe = Player();
    List tSkills;
    for (D2SkillStrc* p = Units::GetFirstSkill(pMe); p; p = p->pNext) {
        tSkills.Add("[" + std::to_string(SkillId(p)) + "," + std::to_string(p->nLevel) + "]");
    }
    return "{" + Member("unit", UnitGetId(pMe)) + ",\"name\":" + Quoted(Units::GetPlayerName(pMe)) + "," + Member("class", UnitGetClass(pMe)) + "," +
           Member("level", Stat(pMe, UNITSTAT_level)) + "," + Where(pMe) + "," + Member("life", Stat(pMe, UNITSTAT_hitpoints) >> 8) + "," +
           Member("mana", Stat(pMe, UNITSTAT_mana) >> 8) + "," + Member("gold", Stat(pMe, UNITSTAT_gold)) + "," +
           Member("gold_stash", Stat(pMe, UNITSTAT_goldbank)) + "," + Flag("dead", IsPlayerDead() != 0) + ",\"skills\":" + tSkills.Text() + "}";
}

std::string World() {
    List tPlayers, tMonsters, tGround, tItems;
    EachNear([&](D2UnitStrc* p) {
        const std::string sHead = "{" + Member("unit", UnitGetId(p)) + ",";
        if (UnitGetType(p) == UNIT_PLAYER && p != Player()) {
            tPlayers.Add(sHead + "\"name\":" + Quoted(Units::GetPlayerName(p)) + "," + Member("class", UnitGetClass(p)) + "," + Where(p) + "," +
                         Member("mode", UnitGetMode(p)) + "," + Member("skill", SkillId(Units::GetCurrentSkill(p))) + "}");
        } else if (UnitGetType(p) == UNIT_MONSTER) {
            tMonsters.Add(sHead + Member("class", UnitGetClass(p)) + "," + Where(p) + "," + Member("hp", Stat(p, UNITSTAT_hitpoints) >> 8) + "," +
                          Member("mode", UnitGetMode(p)) + "," + Flag("dead", Client::UNIT::CUnit::IsActive(p) != 0) + "}");
        } else if (OnGround(p)) {
            tGround.Add(sHead + "\"code\":" + Code(p) + "," + Where(p) + "}");
        }
    });
    static char s_szFile[] = "RealmJoinCoreCommands.cpp";
    const auto fnItem = [&](D2UnitStrc* p) {
        tItems.Add("{" + Member("unit", UnitGetId(p)) + ",\"code\":" + Code(p) + ",\"place\":" + Quoted(PlaceName(p).c_str()) + "," + Where(p) + "," +
                   Member("quality", Items::GetItemQuality(p)) + "," + Flag("identified", Items::CheckItemFlag(p, ITEMFLAG_IDENTIFIED, __LINE__, s_szFile) != 0) + "}");
    };
    EachCarried(fnItem);
    if (HandItem() && !Carried((int)UnitGetId(HandItem()))) {
        fnItem(HandItem());
    }
    return "\"me\":" + Me() + ",\"players\":" + tPlayers.Text() + ",\"monsters\":" + tMonsters.Text() + ",\"items\":" + tItems.Text() + ",\"ground\":" + tGround.Text();
}

std::string Ops(const std::atomic<uint32_t> (&an)[256]) {
    std::string s;
    for (int i = 0; i < 256; ++i) {
        if (const uint32_t n = an[i]) {
            char szName[8];
            std::snprintf(szName, sizeof(szName), "0x%02x", i);
            s += (s.empty() ? "" : ",") + Member(szName, n);
        }
    }
    return "{" + s + "}";
}

std::string State() {
    const bool bIn = InWorld();
    int nArea = 0, nAct = 0;
    if (bIn) {
        const eD2LevelId eLevel = D2Common::DUNGEON::Dungeon::DrlgRoomGetLevelIdFromRoom(Units::UnitGetRoom(Player()));
        nArea = (int)eLevel;
        nAct = (int)D2Common::Drlg::GetActNoFromLevelNumber(eLevel) + 1;
    }
    const D2Net::SRC::RealmGame::End tEnd = D2Net::SRC::RealmGame::GetEnd();
    return "," + Flag("in_game", bIn) + "," + Member("act", nAct) + "," + Member("area", nArea) + (bIn ? "," + World() : "") + ",\"trade\":{" +
           Member("state", Trade::g_nTradeWindowState) + "," + Flag("partner_ok", g_bPartnerOk) + "," + Flag("self_ok", g_bSelfOk) + "},\"counters\":{\"sent_ops\":" +
           Ops(g_anGameSent) + ",\"recv_ops\":" + Ops(g_anGameRecv) + "," + Flag("saw_0xb3", g_anGameRecv[0xb3] != 0) + "," +
           Flag("saw_0x2b", g_anGameRecv[0x2b] != 0) + "," + Flag("saw_0x6c", g_bTried0x6c) + "," + Member("has_player_pages", xp_has_player_pages()) + "," +
           Member("end_reason", tEnd.nReason) + "," + Member("end_detail", tEnd.nDetail) + "}";
}

// ---- commands: called every frame until done ----

Result Walk(Job& j) {
    const Point tGoal{j.Arg(0), j.Arg(1)}, tAt = PlaceOf(Player());
    const std::string sAt = "," + Where(Player());
    if (Distance(tAt, tGoal) <= kArrived) {
        return Good(sAt);
    }
    if (NowMs() - j.nStart > kWalkMs || j.nStops > kMostStops) {
        Result t = Bad(j.nStops > kMostStops ? "stopped on the way" : "too long on the way");
        t.sMore += sAt;
        return t;
    }
    const int nMode = (int)UnitGetMode(Player());
    const bool bMoving = nMode == (int)eD2PlayerAnimMode_ns::Walk || nMode == (int)eD2PlayerAnimMode_ns::Run || nMode == (int)eD2PlayerAnimMode_ns::TownWalk;
    if (j.nPhase && (bMoving || j.PhaseMs() < 2 * kSettleMs)) {
        return kRunning;
    }
    const int nFar = Distance(tAt, tGoal), nStep = std::min(nFar, kLongestStep);
    const Point tTo{tAt.nX + (tGoal.nX - tAt.nX) * nStep / nFar, tAt.nY + (tGoal.nY - tAt.nY) * nStep / nFar};
    if (j.nPhase) {
        j.nStops = Distance(tAt, j.tLast) == 0 ? j.nStops + 1 : 0;
    }
    j.tLast = tAt;
    PadMove(tTo.nX, tTo.nY, j.aArgs.size() > 2 && j.aArgs[2] == "run");
    j.Next();
    return kRunning;
}

uint32_t SkillsSent() {
    uint32_t n = 0;
    for (int i = 0x05; i <= 0x11; ++i) {
        n += g_anGameSent[i];
    }
    return n;
}

Result Cast(Job& j) {
    const bool bUnit = j.sVerb == "cast_unit", bLeft = j.aArgs[1] == "left";
    const int nSkill = j.Arg(0);
    if (!bLeft && j.aArgs[1] != "right") {
        return Bad("HAND is left or right");
    }
    D2UnitStrc* pTarget = bUnit ? Client::UNIT::CUnit::UnitGetFromId(j.Arg(3), (eD2UnitType)j.Arg(2)) : nullptr;
    if (bUnit && !pTarget && j.nPhase < 2) {
        if (j.bPressed) {
            PadSkill(bLeft, PAD_UP, nullptr, 0, 0, FALSE, FALSE);
            j.bPressed = false;
        }
        return Bad("there is no such unit");
    }
    const Point tTo = pTarget ? PlaceOf(pTarget) : Point{j.Arg(2), j.Arg(3)};
    switch (j.nPhase) {
        case 0:
            if (!D2Common::Skills::GetSkillByIdAndOwner(Player(), (eD2Skills)nSkill, -1)) {
                return Bad("the hero has no such skill");
            }
            Client::GAME::Msg::D2GSSendIntInt(0x3c, (int32_t)((uint32_t)nSkill | (bLeft ? 0x80000000u : 0)), -1);
            if (bLeft) {
                D2Common::Skills::SelectSkillLeft(Player(), (eD2Skills)nSkill, -1);
            } else {
                D2Common::Skills::SelectSkillRight(Player(), nSkill, -1);
            }
            j.Next();
            break;
        case 1: {
            if (j.PhaseMs() < kSettleMs) {
                break;
            }
            if (!j.bPressed) {
                j.nBefore = SkillsSent();
            }
            const PadPressResult eResult = PadSkill(bLeft, j.bPressed ? PAD_HOLD : PAD_DOWN, pTarget, tTo.nX, tTo.nY, FALSE, bLeft);
            j.bPressed |= eResult != PAD_PRESS_NONE;
            if (eResult == PAD_PRESS_DONE || j.PhaseMs() > kActMs) {
                PadSkill(bLeft, PAD_UP, nullptr, 0, 0, FALSE, FALSE);
                j.Next();
            }
            break;
        }
        default:
            if (SkillsSent() != j.nBefore) {
                return Good();
            }
            if (j.PhaseMs() > 1000) {
                return Bad("the game sent no cast");
            }
    }
    return kRunning;
}

// Takes an item of the bag or of our side of the trade into the hand. Done with bOk once it is there.
Result Lift(Job& j) {
    const int nId = j.Arg(0);
    if (HandItem()) {
        return (int)UnitGetId(HandItem()) == nId ? Good() : Bad("something else is in the hand");
    }
    if (j.nPhase == 0) {
        D2UnitStrc* pItem = Carried(nId);
        if (!pItem || PageOf(pItem) < 0) {
            return Bad("the hero carries no such item on a page");
        }
        if (Client::UI::Inv::PadLiftItem(pItem)) {
            j.Next();
        }
    }
    return NowMs() - j.nStart > kActMs ? Bad("the item did not come to the hand") : kRunning;
}

Result Drop(Job& j) {
    if (j.nPhase < 2) {
        const Result t = Lift(j);
        if (!t.bDone || !t.bOk) {
            return t;
        }
        Client::UI::Inv::PadDropItem(HandItem());
        j.nPhase = 1;
        j.Next();
        return kRunning;
    }
    D2UnitStrc* pItem = OnGround(j.Arg(0));
    if (pItem && !HandItem()) {
        return Good("," + Member("unit", j.Arg(0)) + "," + Where(pItem));
    }
    return j.PhaseMs() > kActMs ? Bad("the item did not come to the ground") : kRunning;
}

// One press on a unit; true once it is over.
bool PressOn(D2UnitStrc* pTarget) {
    const PadPressResult eResult = PadInteract(PAD_DOWN, pTarget, TRUE);
    if (eResult != PAD_PRESS_NONE) {
        PadInteract(PAD_UP, nullptr, FALSE);
    }
    return eResult == PAD_PRESS_DONE;
}

Result PickUp(Job& j) {
    if (Carried(j.Arg(0))) {
        return Good("," + Member("unit", j.Arg(0)) + ",\"place\":" + Quoted(PlaceName(Carried(j.Arg(0))).c_str()));
    }
    if (j.nPhase == 0) {
        D2UnitStrc* pItem = OnGround(j.Arg(0));
        if (!pItem) {
            return Bad("no such item is on the ground near");
        }
        // A dropped item is not targetable until its drop animation lands in Ground mode (Item.cpp:834,928).
        if (Units::CheckFlags(pItem, UNITFLAG_TARGETABLE) && PressOn(pItem)) {
            j.Next();
        }
    }
    return NowMs() - j.nStart > kActMs ? Bad("the item was not picked up") : kRunning;
}

std::string TradeState() {
    return "," + Member("state", Trade::g_nTradeWindowState);
}

Result TradeAsk(Job& j) {
    if (Trade::g_nTradeWindowState >= kTradeAsked) {
        return j.nPhase ? Good(TradeState()) : Bad("a trade is under way");
    }
    if (j.nPhase == 0) {
        D2UnitStrc* pPartner = Client::UNIT::CUnit::UnitGetFromId(j.Arg(0), UNIT_PLAYER);
        if (!pPartner || pPartner == Player()) {
            return Bad("there is no such player near");
        }
        if (PressOn(pPartner)) {
            j.Next();
        }
    }
    return NowMs() - j.nStart > kActMs ? Bad("the server did not confirm the question") : kRunning;
}

Result TradeAccept(Job& j) {
    if (j.nPhase == 0) {
        if (Trade::g_nTradeWindowState != kTradeWasAsked) {
            return Bad("nobody asks for a trade");
        }
        j.nBefore = g_nTradeOpened;
        Trade::ConfirmExchange();
        j.Next();
    }
    if (g_nTradeOpened != j.nBefore && Trade::g_nTradeWindowState >= kTradeOpen) {
        return Good(TradeState());
    }
    return j.PhaseMs() > kActMs ? Bad("the trade did not open") : kRunning;
}

bool IsTradeOpen() {
    return Trade::g_nTradeWindowState >= kTradeOpen && Client::UI::ui::GetUIFlag(UI_MPTRADE);
}

Result TradePut(Job& j) {
    const int nId = j.Arg(0);
    if (!IsTradeOpen()) {
        return Bad("no trade is open");
    }
    if (j.nPhase < 2) {
        const Result t = Lift(j);
        if (!t.bDone || !t.bOk) {
            return t;
        }
        Client::GAME::Msg::D2GSSendIntIntIntInt(0x18, nId, j.Arg(1), j.Arg(2), INVPAGE_TRADEGRID2);
        Client::UNIT::RemoveClientSide(HandItem());
        j.nPhase = 1;
        j.Next();
        return kRunning;
    }
    D2UnitStrc* pItem = Carried(nId);
    if (pItem && PageOf(pItem) == INVPAGE_TRADEGRID2) {
        return Good("," + Member("unit", nId) + "," + Where(pItem));
    }
    return j.PhaseMs() > kActMs ? Bad("the item did not come to our side of the trade") : kRunning;
}

Result TradeGold(Job& j) {
    if (!IsTradeOpen()) {
        return Bad("no trade is open");
    }
    if (Trade::g_nTradeWindowState != kTradeOpen) {
        return Bad("gold can't change after an OK; trade_cancel takes it back");
    }
    Client::TradeSendGoldToPartner((uint32_t)std::max(0, j.Arg(0)));
    return Good();
}

Result TradeOk(Job&) {
    if (Trade::g_nTradeWindowState != kTradeOpen && Trade::g_nTradeWindowState != kTradePartnerOk) {
        return Bad("no trade waits for our OK");
    }
    Trade::AcceptTrade(0);
    return Good(TradeState());
}

Result TradeCancel(Job&) {
    if (!IsTradeOpen()) {
        return Bad("no trade is open");
    }
    Trade::CancelTrade();
    return Good(TradeState());
}

Result TradeClose(Job&) {
    if (!Trade::g_nTradeWindowState) {
        return Bad("there is no trade");
    }
    Trade::g_nTradeWindowState = kTradeOpen;  // in state 7 the engine leaves its window open
    Client::UI::ui::CloseTradeWindow(0);
    return Good();
}

Result Leave(Job&) {
    NoteLeaving();
    Client::GAME::Msg::SendLeaveGame();
    Client::ClientModeInGame::SetExitVar1(0);
    Client::GAME::Game::SetExitVar2(1);
    Client::GAME::Game::SetExitVar3ToTrue();
    return Good();
}

struct Verb {
    const char* szName;
    size_t nArgs;
    Result (*pfn)(Job&);
};

const Verb kVerbs[] = {
    {"state", 0, [](Job&) { return Good(State()); }},
    {"walk", 2, Walk},
    {"cast", 4, Cast},
    {"cast_unit", 4, Cast},
    {"drop", 1, Drop},
    {"pickup", 1, PickUp},
    {"trade_ask", 1, TradeAsk},
    {"trade_accept", 0, TradeAccept},
    {"trade_put", 3, TradePut},
    {"trade_gold", 1, TradeGold},
    {"trade_ok", 0, TradeOk},
    {"trade_cancel", 0, TradeCancel},
    {"trade_close", 0, TradeClose},
    {"leave", 0, Leave},
};

Result Step(Job& j) {
    for (const Verb& t : kVerbs) {
        if (j.sVerb == t.szName) {
            return j.aArgs.size() < t.nArgs ? Bad("too few arguments") : j.sVerb != "state" && !InWorld() ? Bad("not in a game") : t.pfn(j);
        }
    }
    return Bad("no such command");
}

// ---- the command file ----

// The next whole line that has been written to it; empty without one.
std::string NextLine() {
    static int s_nFile = -1;
    static std::string s_sRead;
    if (s_nFile < 0) {
        s_nFile = open(CommandFile().c_str(), O_RDONLY | O_CLOEXEC);
    }
    char aBytes[4096];
    for (ssize_t n; s_nFile >= 0 && (n = read(s_nFile, aBytes, sizeof(aBytes))) > 0;) {
        s_sRead.append(aBytes, (size_t)n);
    }
    const size_t nEnd = s_sRead.find('\n');
    if (nEnd == std::string::npos) {
        return "";
    }
    const std::string sLine = s_sRead.substr(0, nEnd);
    s_sRead.erase(0, nEnd + 1);
    return sLine;
}

void StepCommands() {
    static Job s_tJob;
    static int s_nNumber = 0;
    if (s_tJob.sVerb.empty()) {
        std::istringstream tLine(NextLine());
        s_tJob = Job();
        if (!(tLine >> s_tJob.sVerb)) {
            return;
        }
        for (std::string s; tLine >> s;) {
            s_tJob.aArgs.push_back(s);
        }
        s_tJob.nNumber = ++s_nNumber;
        s_tJob.nStart = s_tJob.nPhaseStart = NowMs();
    }
    const Result t = Step(s_tJob);
    if (t.bDone) {
        Say("{" + Member("reply", s_tJob.nNumber) + ",\"cmd\":" + Quoted(s_tJob.sVerb.c_str()) + "," + Flag("ok", t.bOk) + t.sMore + "}");
        s_tJob = Job();
    }
}

}  // namespace
}  // namespace RealmJoinCore

// In place of the pad's own test, on the engine's main thread in every frame.
extern "C" void __wrap__ZN8D2Client5Input11PadTestCallEv() {
    using namespace RealmJoinCore;
    static bool s_bReady = false;
    QuitIfEnded();
    if (IsLeaving()) {
        return;
    }
    if (!s_bReady && InWorld()) {
        s_bReady = true;
        NoteReady();
    }
    if (s_bReady) {
        StepCommands();
    }
}
