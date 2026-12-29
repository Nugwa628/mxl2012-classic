// SPDX-License-Identifier: AGPL-3.0-or-later
// The commands of the end-to-end player, one line each from <ctl_prefix>.in, with one line of JSON each to <ctl_prefix>.out.
#include "Source/D2Client/ClientModeInGame.h"
#include "Source/D2Client/D2Client.h"
#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/D2ClientRoot.h"
#include "Source/D2Client/D2RosterStrc.h"
#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/Game/Msg.h"
#include "Source/D2Client/Game/Roster.h"
#include "Source/D2Client/Input/PadGame.h"
#include "Source/D2Client/UI/Dialog.h"
#include "Source/D2Client/UI/ExtraPages.h"
#include "Source/D2Client/UI/Text.h"
#include "Source/D2Client/UI/Trade.h"
#include "Source/D2Client/UI/npcmenu.data.h"
#include "Source/D2Client/UI/npcmenu.h"
#include "Source/D2Client/UI/ui.h"
#include "Source/D2Client/Unit/CUnit.h"
#include "Source/D2Client/Unit/Item.h"
#include "Source/D2Client/Unit/Monster.h"
#include "Source/D2Client/Unit/Player.h"
#include "Source/D2Common/D2RoomStrc.h"
#include "Source/D2Common/D2SkillStrc.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/D2WaypointStrc.h"
#include "Source/D2Common/Drlg/Drlg.h"
#include "Source/D2Common/Dungeon/Dungeon.h"
#include "Source/D2Common/Inventory/Inventory.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/QuestRecord/QuestRecord.h"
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
#include <cstring>
#include <functional>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

// RealmE2ePlayDriver.cpp
namespace RealmE2ePlay {
extern std::atomic<uint32_t> g_anGameSent[256];
extern std::atomic<uint32_t> g_anGameRecv[256];
extern std::atomic<bool> g_bTried0x6c, g_bPartnerOk, g_bSelfOk;
extern std::atomic<uint32_t> g_nTradeOpened;
int64_t NowMs();
std::string Quoted(const char* szText);
std::string Hex(const uint8_t* pBytes, size_t nBytes);
void Say(const std::string& sLine);
std::string CommandFile();
void NoteReady();
void NoteLeaving();
bool IsLeaving();
void QuitIfEnded();
void NoteFrame();
std::string LogsJson();
std::string PingJson();
std::string QueueJson();
uint64_t PingsSent();
uint64_t PingsAnswered();
int64_t LastPingUs();
std::string LastFrame(uint8_t nOpcode);
std::optional<bool> PutAfterLift(int nInHandMs, const std::function<bool()>& fnClick);
void AddOwnCorpse(std::vector<int>& aCorpses, int nId, const char* szName, bool bDead, int nMyId, const char* szMyName);
extern const int kShopWait, kShopOpened, kShopAgain, kShopFailed;
int OpenShopStep(int& nRetries, bool bScrolling, bool bTalking, const std::function<void()>& fnDismiss, const std::function<bool()>& fnOpen,
                 const std::function<void()>& fnClose);
}  // namespace RealmE2ePlay

namespace RealmE2ePlay {
namespace {

using namespace D2Client::UNIT::Player;
namespace Client = D2Client;
namespace Msg = D2Client::GAME::Msg;
namespace Roster = D2Client::GAME::Roster;
namespace Ui = D2Client::UI::ui;
namespace Npc = D2Client::UI::npcmenu;
namespace Pages = D2Client::UI::ExtraPages;
namespace Trade = D2Client::UI::Trade;
namespace Text = D2Client::UI::Text;
namespace Monster = D2Client::UNIT::Monster;
namespace Inv = D2Common::INVENTORY::Inventory;
namespace Items = D2Common::ITEMS::Items;
namespace Stats = D2Common::Stats::StatsEx;
namespace Units = D2Common::Units;

constexpr int kArrived = 2, kLongestStep = 18, kMostStops = 5;  // tiles, tiles, times in one place
constexpr int kWalkMs = 60000, kActMs = 15000, kTravelMs = 45000, kSettleMs = 200, kShopMs = 500;
constexpr int kTradeAsked = 1, kTradeWasAsked = 2, kTradeOpen = 3, kTradePartnerOk = 5;
constexpr int kStates = 255;
constexpr int kPartyInvite = 6, kPartyAccept = 8, kPartyLeave = 9, kRelationHostile = 4;
constexpr uint32_t kRepairAll = 0x80000000u;
constexpr uint32_t kGambleTransaction = 2;

struct Point {
    int nX, nY;
};

struct Job {
    int nNumber = 0;
    std::string sVerb;
    std::vector<std::string> aArgs;
    int nPhase = 0;
    int64_t nStart = 0, nPhaseStart = 0;
    bool bPressed = false, bCubeAsked = false;
    int nStops = 0;
    Point tLast{0, 0}, tSpot{0, 0};
    uint64_t nBefore = 0, nBefore2 = 0;
    std::vector<int> aBefore;

    int Arg(size_t n) const { return n < aArgs.size() ? std::atoi(aArgs[n].c_str()) : 0; }
    bool Is(size_t n, const char* sz) const { return n < aArgs.size() && aArgs[n] == sz; }
    void Next() {
        ++nPhase;
        nPhaseStart = NowMs();
    }
    int PhaseMs() const { return (int)(NowMs() - nPhaseStart); }
    int Ms() const { return (int)(NowMs() - nStart); }
};

struct Result {
    bool bDone, bOk;
    std::string sMore;  // further members, each with a comma before it
};

const Result kRunning{false, false, ""};

Result Good(const std::string& sMore = "") {
    return {true, true, sMore};
}

Result Bad(const std::string& sWhy, const std::string& sMore = "") {
    return {true, false, ",\"error\":" + Quoted(sWhy.c_str()) + sMore};
}

std::string Member(const char* szName, int64_t n) {
    return std::string("\"") + szName + "\":" + std::to_string(n);
}

std::string Flag(const char* szName, bool b) {
    return std::string("\"") + szName + "\":" + (b ? "true" : "false");
}

std::string Str(const char* szName, const std::string& s) {
    return std::string("\"") + szName + "\":" + Quoted(s.c_str());
}

class List {
public:
    void Add(const std::string& s) { m_s += (m_s.empty() ? "" : ",") + s; }
    std::string Text() const { return "[" + m_s + "]"; }

private:
    std::string m_s;
};

std::string Ids(const std::vector<int>& a) {
    List t;
    for (int n : a) {
        t.Add(std::to_string(n));
    }
    return t.Text();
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
    return Stats::GetUnitStat(pUnit, eStat, 0);
}

int Gold() {
    return Stat(Player(), UNITSTAT_gold) + Stat(Player(), UNITSTAT_goldbank);
}

int SkillId(D2SkillStrc* pSkill) {
    static char s_szFile[] = "RealmE2ePlayCommands.cpp";
    return pSkill ? (int)D2Common::Skills::GetSkillId(pSkill, s_szFile, __LINE__) : -1;
}

bool InWorld() {
    return Player() && Client::GAME::Game::ServerLoadingComplete && !Client::GAME::Game::GetExitFlag3() && Units::UnitGetRoom(Player());
}

int Area() {
    return (int)D2Common::DUNGEON::Dungeon::DrlgRoomGetLevelIdFromRoom(Units::UnitGetRoom(Player()));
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
void EachItemIn(D2InventoryStrc* pInventory, Take fnTake) {
    if (!pInventory) {
        return;
    }
    for (D2UnitStrc* pNode = Inv::GetFirstItem(pInventory); pNode; pNode = Inv::GetNextItem(pNode)) {
        if (D2UnitStrc* pItem = Inv::GetCarriedItem(pNode)) {
            fnTake(pItem);
        }
    }
}

template <typename Take>
void EachCarried(Take fnTake) {
    EachItemIn(Player()->pInventory, fnTake);
}

D2UnitStrc* HandItem() {
    return Inv::INVENTORYGetHandItem(Player()->pInventory);
}

int HandId() {
    return HandItem() ? (int)UnitGetId(HandItem()) : -1;
}

D2UnitStrc* Carried(int nId) {
    D2UnitStrc* pFound = nullptr;
    EachCarried([&](D2UnitStrc* pItem) { pFound = (int)UnitGetId(pItem) == nId ? pItem : pFound; });
    return pFound;
}

std::vector<int> CarriedIds() {
    std::vector<int> a;
    EachCarried([&](D2UnitStrc* pItem) { a.push_back((int)UnitGetId(pItem)); });
    if (HandItem() && !Carried(HandId())) {
        a.push_back(HandId());
    }
    std::sort(a.begin(), a.end());
    return a;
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

std::vector<int> OnPage(int nPage) {
    std::vector<int> a;
    EachCarried([&](D2UnitStrc* p) {
        if (PageOf(p) == nPage) {
            a.push_back((int)UnitGetId(p));
        }
    });
    std::sort(a.begin(), a.end());
    return a;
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
        case Pages::kPage: return "page6";
    }
    return "page:" + std::to_string(PageOf(pItem));
}

std::string CodeText(D2UnitStrc* pItem) {
    const uint32_t nCode = Items::GetItemsTxtCode(pItem);
    std::string s;
    for (int i = 0; i < 4; ++i) {
        const char c = (char)(nCode >> 8 * i);
        if (c && c != ' ') {
            s += c;
        }
    }
    return s;
}

bool HasItemFlag(D2UnitStrc* p, eD2ItemFlag eFlag) {
    static char s_szFile[] = "RealmE2ePlayCommands.cpp";
    return Items::CheckItemFlag(p, eFlag, __LINE__, s_szFile) != 0;
}

int SocketedCount(D2UnitStrc* pItem) {
    int n = 0;
    EachItemIn(pItem->pInventory, [&](D2UnitStrc*) { ++n; });
    return n;
}

std::string Item(D2UnitStrc* p, const std::string& sPlace) {
    return "{" + Member("unit", UnitGetId(p)) + "," + Str("code", CodeText(p)) + "," + Str("place", sPlace) + "," + Where(p) + "," +
           Member("quality", Items::GetItemQuality(p)) + "," + Flag("identified", HasItemFlag(p, ITEMFLAG_IDENTIFIED)) + "," +
           Flag("runeword", HasItemFlag(p, ITEMFLAG_RUNEWORD)) + "," + Member("sockets", Items::GetSocketsCount(p)) + "," +
           Member("socketed", SocketedCount(p)) + "," + Member("durability", Stat(p, UNITSTAT_durability)) + "," +
           Member("max_durability", Stat(p, UNITSTAT_maxdurability)) + "," + Flag("counting", Pages::IsCounting(p)) + "}";
}

// ---- state ----

std::string States(D2UnitStrc* pUnit) {
    const int nMost = std::min(kStates, (int)Items::sgptDataTable->nTxtStatesSize);
    List t;
    for (int i = 0; i < nMost; ++i) {
        if (Stats::GetStateBitFlag(pUnit, (eD2States)i)) {
            t.Add(std::to_string(i));
        }
    }
    return t.Text();
}

std::vector<int> Corpses() {
    std::vector<int> a;
    for (D2CorpseStrc* p = Inv::GetCorpse(Player()->pInventory); p; p = Inv::GetNextCorpse(p)) {
        a.push_back(Inv::RoomCorpseGetGUID(p));
    }
    // A shared realm leaves the inventory's list empty: the corpse is only a unit near.
    EachNear([&](D2UnitStrc* p) {
        if (UnitGetType(p) == UNIT_PLAYER) {
            const int nMode = (int)UnitGetMode(p);
            AddOwnCorpse(a, UnitGetId(p), Units::GetPlayerName(p), nMode == (int)eD2PlayerAnimMode_ns::Dead || nMode == (int)eD2PlayerAnimMode_ns::Death,
                         UnitGetId(Player()), Units::GetPlayerName(Player()));
        }
    });
    return a;
}

std::string Waypoints() {
    const D2WaypointStrc* p = D2Client::Waypoint::pWaypoint;
    if (!p || !g_anGameRecv[0x63]) {
        return "null";  // the client learns them when a waypoint is opened
    }
    return Quoted(Hex((const uint8_t*)p->aWaypointBits, sizeof(p->aWaypointBits)).c_str());
}

std::string QuestBits(D2BitBufferStrc* pBits) {
    if (!pBits) {
        return "\"\"";
    }
    uint8_t a[0x60];
    D2Common::QuestRecord::CopyQuestBitBuffer(pBits, a, sizeof(a), 0);
    return Quoted(Hex(a, sizeof(a)).c_str());
}

std::string Quests() {
    return "{\"player\":" + QuestBits(Npc::gNpcMenuState.pBitBuffer) + ",\"game\":" + QuestBits(Npc::gNpcMenuState.pGameQuestRecord) + "," +
           Str("frame_0x28", LastFrame(0x28)) + "," + Str("frame_0x29", LastFrame(0x29)) + "," + Str("frame_0x52", LastFrame(0x52)) + "}";
}

std::string Me() {
    D2UnitStrc* pMe = Player();
    List tSkills;
    for (D2SkillStrc* p = Units::GetFirstSkill(pMe); p; p = p->pNext) {
        tSkills.Add("[" + std::to_string(SkillId(p)) + "," + std::to_string(p->nLevel) + "]");
    }
    const std::vector<int> aCorpses = Corpses();
    const int nArea = Area();
    return "{" + Member("unit", UnitGetId(pMe)) + "," + Str("name", Units::GetPlayerName(pMe)) + "," + Member("class", UnitGetClass(pMe)) + "," +
           Member("level", Stat(pMe, UNITSTAT_level)) + "," + Member("act", (int)D2Common::Drlg::GetActNoFromLevelNumber((eD2LevelId)nArea) + 1) + "," +
           Member("area", nArea) + "," + Where(pMe) + "," + Member("mode", UnitGetMode(pMe)) + "," + Member("life", Stat(pMe, UNITSTAT_hitpoints) >> 8) + "," +
           Member("maxlife", Stat(pMe, UNITSTAT_maxhp) >> 8) + "," + Member("mana", Stat(pMe, UNITSTAT_mana) >> 8) + "," +
           Member("maxmana", Stat(pMe, UNITSTAT_maxmana) >> 8) + "," + Member("str", Stat(pMe, UNITSTAT_strength)) + "," +
           Member("dex", Stat(pMe, UNITSTAT_dexterity)) + "," + Member("vit", Stat(pMe, UNITSTAT_vitality)) + "," +
           Member("eng", Stat(pMe, UNITSTAT_energy)) + "," + Member("gold", Stat(pMe, UNITSTAT_gold)) + "," +
           Member("gold_stash", Stat(pMe, UNITSTAT_goldbank)) + "," + Flag("dead", IsPlayerDead() != 0) + "," +
           Member("corpse_unit", aCorpses.empty() ? -1 : aCorpses[0]) + ",\"corpses\":" + Ids(aCorpses) + ",\"states\":" + States(pMe) +
           ",\"skills\":" + tSkills.Text() + "," + Member("left_skill", SkillId(Units::GetLeftSkill(pMe))) + "," +
           Member("right_skill", SkillId(Units::GetRightSkill(pMe))) + ",\"waypoints\":" + Waypoints() + ",\"quests\":" + Quests() + "}";
}

std::string RosterEntry(D2RosterStrc* p) {
    return "{" + Member("unit", p->nRosterGUID) + "," + Str("name", std::string(p->szRosterName, strnlen(p->szRosterName, sizeof(p->szRosterName)))) + "," +
           Member("class", p->nCharType) + "," + Member("level", p->nUnitLevel) + "," + Member("party_id", p->nPartyId == 0xffff ? -1 : p->nPartyId) + "," +
           Member("party_state", p->nPartyState) + "," + Flag("hostile", Roster::GetHostileFlag(p) != 0) + "}";
}

std::string RosterList() {
    List t;
    for (D2RosterStrc* p = Roster::GetNextRosterPlayer(nullptr); p; p = Roster::GetNextRosterPlayer(p)) {
        t.Add(RosterEntry(p));
    }
    return t.Text();
}

bool IsShopOpen() {
    return Ui::GetUIFlag(UI_NPCSHOP);
}

std::string VendorItems(D2UnitStrc* pNpc) {
    List t;
    if (pNpc) {
        EachItemIn(pNpc->pInventory, [&](D2UnitStrc* p) { t.Add(Item(p, "vendor")); });
    }
    return t.Text();
}

std::string Vendor() {
    if (!IsShopOpen()) {
        return "null";
    }
    const int nNpc = Npc::gNpcMenuState.nCurrentInteractedNpcGUID;
    return "{" + Member("npc", nNpc) + ",\"items\":" + VendorItems(Client::UNIT::CUnit::UnitGetFromId(nNpc, UNIT_MONSTER)) + "}";
}

std::string Page6() {
    const Pages::BonusLine* pLines = nullptr;
    int nLines = Pages::ListBonuses(false, &pLines);
    List tSum;
    for (int i = 0; i < nLines; ++i) {
        std::string s = "\"";
        for (const uint16_t* p = pLines[i].wsz; *p; ++p) {
            char sz[8];
            std::snprintf(sz, sizeof(sz), *p < 0x20 || *p >= 0x7f || *p == '"' || *p == '\\' ? "\\u%04x" : "%c", *p);
            s += sz;
        }
        tSum.Add("{" + Member("kind", pLines[i].eKind) + ",\"text\":" + s + "\"}");
    }
    const Pages::BonusLine* pByCharm = nullptr;
    return "{" + Flag("shown", Pages::IsShown()) + "," + Flag("ready", Pages::IsReady()) + ",\"bonuses_sum\":" + tSum.Text() + "," +
           Member("bonuses_by_charm_count", Pages::ListBonuses(true, &pByCharm)) + "}";
}

std::string World() {
    List tPlayers, tMonsters, tObjects, tGround, tItems;
    EachNear([&](D2UnitStrc* p) {
        const std::string sHead = "{" + Member("unit", UnitGetId(p)) + ",";
        if (UnitGetType(p) == UNIT_PLAYER && p != Player()) {
            D2RosterStrc* pRoster = Roster::GetRosterByGUID(UnitGetId(p));
            tPlayers.Add(sHead + Str("name", Units::GetPlayerName(p)) + "," + Member("class", UnitGetClass(p)) + "," + Where(p) + "," +
                         Member("mode", UnitGetMode(p)) + "," + Member("skill", SkillId(Units::GetCurrentSkill(p))) + ",\"states\":" + States(p) + "," +
                         Member("party_id", !pRoster || pRoster->nPartyId == 0xffff ? -1 : pRoster->nPartyId) + "," +
                         Flag("hostile", pRoster && Roster::GetHostileFlag(pRoster) != 0) + "}");
        } else if (UnitGetType(p) == UNIT_MONSTER) {
            tMonsters.Add(sHead + Member("class", UnitGetClass(p)) + "," + Where(p) + "," + Member("hp", Stat(p, UNITSTAT_hitpoints) >> 8) + "," +
                          Member("mode", UnitGetMode(p)) + "," + Flag("dead", Client::UNIT::CUnit::IsActive(p) != 0) + ",\"states\":" + States(p) +
                          ",\"boss\":{" + Flag("unique", Monster::IsMonsterUnique(p)) + "," + Flag("superunique", Monster::IsMonsterSuperUnique(p)) + "," +
                          Flag("champion", Monster::IsMonsterChampion(p)) + "," + Flag("minion", Monster::IsMonsterMinion(p)) + "}}");
        } else if (UnitGetType(p) == UNIT_OBJECT) {
            tObjects.Add(sHead + Member("class", UnitGetClass(p)) + "," + Where(p) + "," + Member("mode", UnitGetMode(p)) + "}");
        } else if (OnGround(p)) {
            tGround.Add(sHead + Str("code", CodeText(p)) + "," + Where(p) + "," + Member("quality", Items::GetItemQuality(p)) + "," +
                        Flag("identified", HasItemFlag(p, ITEMFLAG_IDENTIFIED)) + "}");
        }
    });
    EachCarried([&](D2UnitStrc* p) { tItems.Add(Item(p, PlaceName(p))); });
    if (HandItem() && !Carried(HandId())) {
        tItems.Add(Item(HandItem(), "cursor"));
    }
    return "\"me\":" + Me() + ",\"players\":" + tPlayers.Text() + ",\"roster\":" + RosterList() + ",\"monsters\":" + tMonsters.Text() +
           ",\"objects\":" + tObjects.Text() + ",\"items\":" + tItems.Text() + ",\"page6\":" + Page6() + ",\"ground\":" + tGround.Text() +
           ",\"vendor\":" + Vendor();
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
    const D2Net::SRC::RealmGame::End tEnd = D2Net::SRC::RealmGame::GetEnd();
    return "," + Flag("in_game", bIn) + (bIn ? "," + World() : "") + ",\"trade\":{" + Member("state", Trade::g_nTradeWindowState) + "," +
           Flag("partner_ok", g_bPartnerOk) + "," + Flag("self_ok", g_bSelfOk) + "},\"counters\":{\"sent_ops\":" + Ops(g_anGameSent) +
           ",\"recv_ops\":" + Ops(g_anGameRecv) + "," + Flag("saw_0xb3", g_anGameRecv[0xb3] != 0) + "," + Flag("saw_0x2b", g_anGameRecv[0x2b] != 0) + "," +
           Flag("saw_0x6c", g_bTried0x6c) + "," + Member("has_player_pages", xp_has_player_pages()) + "," + Member("end_reason", tEnd.nReason) + "," +
           Member("end_detail", tEnd.nDetail) + ",\"ping_rtt_us\":" + PingJson() + ",\"recv_queue\":" + QueueJson() + ",\"xplay_logs\":" + LogsJson() + "}";
}

// ---- movement and combat ----

Result Walk(Job& j) {
    const Point tGoal{j.Arg(0), j.Arg(1)}, tAt = PlaceOf(Player());
    const std::string sAt = "," + Where(Player());
    if (Distance(tAt, tGoal) <= kArrived) {
        return Good(sAt);
    }
    if (j.Ms() > kWalkMs || j.nStops > kMostStops) {
        return Bad(j.nStops > kMostStops ? "stopped on the way" : "too long on the way", sAt);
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
    PadMove(tTo.nX, tTo.nY, j.Is(2, "run"));
    j.Next();
    return kRunning;
}

uint64_t SkillsSent() {
    uint64_t n = 0;
    for (int i = 0x05; i <= 0x11; ++i) {
        n += g_anGameSent[i];
    }
    return n;
}

bool SelectSkill(int nSkill, bool bLeft) {
    if (!D2Common::Skills::GetSkillByIdAndOwner(Player(), (eD2Skills)nSkill, -1)) {
        return false;
    }
    Msg::D2GSSendIntInt(0x3c, (int32_t)((uint32_t)nSkill | (bLeft ? 0x80000000u : 0)), -1);
    if (bLeft) {
        D2Common::Skills::SelectSkillLeft(Player(), (eD2Skills)nSkill, -1);
    } else {
        D2Common::Skills::SelectSkillRight(Player(), nSkill, -1);
    }
    return true;
}

Result SkillSelect(Job& j) {
    if (!j.Is(1, "left") && !j.Is(1, "right")) {
        return Bad("HAND is left or right");
    }
    return SelectSkill(j.Arg(0), j.Is(1, "left")) ? Good() : Bad("the hero has no such skill");
}

Result Cast(Job& j) {
    const bool bUnit = j.sVerb == "cast_unit", bLeft = j.Is(1, "left");
    if (!bLeft && !j.Is(1, "right")) {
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
            if (!SelectSkill(j.Arg(0), bLeft)) {
                return Bad("the hero has no such skill");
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

// ---- items ----

// Takes a carried item into the hand. Done with bOk once it is there.
Result Lift(Job& j) {
    const int nId = j.Arg(0);
    if (HandItem()) {
        return HandId() == nId ? Good() : Bad("something else is in the hand");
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
    return j.Ms() > kActMs ? Bad("the item did not come to the hand") : kRunning;
}

// Lifts item Arg(0) and puts it on a page; phases 0 to 2 of the job.
Result PutOnPage(Job& j, int nPage, Point tSpot) {
    const int nId = j.Arg(0);
    D2UnitStrc* pItem = Carried(nId);
    if (pItem && !HandItem() && PageOf(pItem) == nPage && Distance(PlaceOf(pItem), tSpot) == 0) {
        return Good("," + Member("unit", nId) + "," + Where(pItem));
    }
    if (j.nPhase < 2) {
        const Result t = Lift(j);
        if (!t.bDone || !t.bOk) {
            return t;
        }
        Msg::D2GSSendIntIntIntInt(0x18, nId, tSpot.nX, tSpot.nY, nPage);
        Client::UNIT::RemoveClientSide(HandItem());
        j.nPhase = 1;
        j.Next();
        return kRunning;
    }
    return j.PhaseMs() > kActMs ? Bad("the item did not come to its place") : kRunning;
}

// A free place for a carried item on a page of the player's own; decided once, before anything is lifted.
bool FindSpot(Job& j, int nPage) {
    D2UnitStrc* pItem = Carried(j.Arg(0));
    if (!pItem && HandId() == j.Arg(0)) {
        pItem = HandItem();
    }
    if (!pItem) {
        return false;
    }
    const int32_t nRecord = Units::GetInventoryRecordId(Player(), (uint8_t)nPage, Client::GAME::Game::CheckExpansion());
    return Inv::FindItemGridPosition(Player()->pInventory, pItem, nRecord, &j.tSpot.nX, &j.tSpot.nY, (uint8_t)nPage) != 0;
}

Result TakeFrom(Job& j, int nFrom) {
    if (j.nPhase == 0 && !j.bPressed) {
        D2UnitStrc* pItem = Carried(j.Arg(0));
        if (!pItem || PageOf(pItem) != nFrom) {
            return Bad("there is no such item there");
        }
        if (!FindSpot(j, INVPAGE_INVENTORY)) {
            return Bad("no room in the bag");
        }
        j.bPressed = true;
    }
    return PutOnPage(j, INVPAGE_INVENTORY, j.tSpot);
}

D2UnitStrc* CarriedCube() {
    D2UnitStrc* pFound = nullptr;
    EachCarried([&](D2UnitStrc* p) { pFound = CodeText(p) == "box" ? p : pFound; });
    return pFound;
}

// Opens the cube as a right click on it does. kRunning until its panel is open.
Result OpenCube(Job& j) {
    if (Ui::GetUIFlag(UI_CUBE)) {
        return Good();
    }
    if (!j.bCubeAsked) {
        D2UnitStrc* pCube = CarriedCube();
        if (!pCube) {
            return Bad("the hero has no cube");
        }
        Msg::D2GSSendIntIntInt(0x20, UnitGetId(pCube), Units::GetXPosFromDynamicPathUnit(Player()), Units::GetYPosFromDynamicPathUnit(Player()));
        j.bCubeAsked = true;
        j.nStart = NowMs();
    }
    return j.Ms() > kActMs ? Bad("the cube did not open") : kRunning;
}

Result StashPut(Job& j) {
    if (!Ui::GetUIFlag(UI_STASH)) {
        return Bad("the stash is not open; obj_use it first");
    }
    return PutOnPage(j, INVPAGE_STASH, {j.Arg(1), j.Arg(2)});
}

Result StashTake(Job& j) {
    if (!Ui::GetUIFlag(UI_STASH)) {
        return Bad("the stash is not open; obj_use it first");
    }
    return TakeFrom(j, INVPAGE_STASH);
}

Result StashGold(Job& j) {
    if (!Ui::GetUIFlag(UI_STASH)) {
        return Bad("the stash is not open; obj_use it first");
    }
    const bool bDeposit = j.Is(0, "DEPOSIT") || j.Is(0, "deposit");
    if (!bDeposit && !j.Is(0, "WITHDRAW") && !j.Is(0, "withdraw")) {
        return Bad("the first word is DEPOSIT or WITHDRAW");
    }
    if (j.nPhase == 0) {
        const uint32_t nAmount = (uint32_t)std::max(0, j.Arg(1));
        j.nBefore = (uint64_t)Stat(Player(), UNITSTAT_goldbank);
        Msg::D2GSSendShortShortShort(0x4f, bDeposit ? 0x14 : 0x13, (int16_t)(nAmount >> 16), (int16_t)nAmount);
        j.Next();
    }
    const std::string sNow = "," + Member("gold", Stat(Player(), UNITSTAT_gold)) + "," + Member("gold_stash", Stat(Player(), UNITSTAT_goldbank));
    if ((uint64_t)Stat(Player(), UNITSTAT_goldbank) != j.nBefore) {
        return Good(sNow);
    }
    return j.PhaseMs() > kActMs ? Bad("the gold did not move", sNow) : kRunning;
}

Result CubePut(Job& j) {
    if (j.nPhase == 0 && !j.bPressed) {
        const Result t = OpenCube(j);
        if (!t.bDone || !t.bOk) {
            return t;
        }
        j.bPressed = true;
        j.nStart = NowMs();
    }
    return PutOnPage(j, INVPAGE_CUBE, {j.Arg(1), j.Arg(2)});
}

Result CubeTake(Job& j) {
    if (j.nPhase == 0 && !j.bPressed) {
        const Result t = OpenCube(j);
        if (!t.bDone || !t.bOk) {
            return t;
        }
        j.nStart = NowMs();
    }
    return TakeFrom(j, INVPAGE_CUBE);
}

Result CubeTransmute(Job& j) {
    if (j.nPhase == 0) {
        const Result t = OpenCube(j);
        if (!t.bDone || !t.bOk) {
            return t;
        }
        j.aBefore = OnPage(INVPAGE_CUBE);
        Msg::D2GSSendShortShortShort(0x4f, 0x18, 0, 0);
        j.Next();
        return kRunning;
    }
    const std::vector<int> aNow = OnPage(INVPAGE_CUBE);
    const std::string sBoth = ",\"before\":" + Ids(j.aBefore) + ",\"after\":" + Ids(aNow);
    if (aNow != j.aBefore && j.PhaseMs() > kShopMs) {
        return Good(sBoth);
    }
    return j.PhaseMs() > kActMs ? Bad("nothing was transmuted", sBoth) : kRunning;
}

Result SocketItem(Job& j) {
    D2UnitStrc* pBase = Carried(j.Arg(1));
    if (!pBase) {
        return Bad("the hero carries no such base item");
    }
    if (j.nPhase < 2) {
        D2UnitStrc* pRune = HandId() == j.Arg(0) ? HandItem() : Carried(j.Arg(0));
        if (!pRune || !Client::UI::Inv::PadGoesIntoSocket(pRune, pBase)) {
            return Bad("that item does not go into a socket of that base");
        }
        const Result t = Lift(j);
        if (!t.bDone || !t.bOk) {
            return t;
        }
        j.nBefore = (uint64_t)SocketedCount(pBase);
        Msg::D2GSSendIntInt(0x28, j.Arg(0), j.Arg(1));
        Client::UNIT::RemoveClientSide(HandItem());
        j.nPhase = 1;
        j.Next();
        return kRunning;
    }
    if (!HandItem() && (uint64_t)SocketedCount(pBase) > j.nBefore) {
        return Good(",\"base\":" + Item(pBase, PlaceName(pBase)));
    }
    return j.PhaseMs() > kActMs ? Bad("the server did not confirm the socketing") : kRunning;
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
        return Good("," + Member("unit", j.Arg(0)) + "," + Str("place", PlaceName(Carried(j.Arg(0)))));
    }
    if (j.nPhase == 0) {
        D2UnitStrc* pItem = OnGround(j.Arg(0));
        if (!pItem) {
            return Bad("no such item is on the ground near");
        }
        // A dropped item is not targetable until its drop animation lands in Ground mode.
        if (Units::CheckFlags(pItem, UNITFLAG_TARGETABLE) && PressOn(pItem)) {
            j.Next();
        }
    }
    return j.Ms() > kActMs ? Bad("the item was not picked up") : kRunning;
}

// ---- page 6 ----

Result Page6Open(Job& j) {
    if (Pages::IsShown()) {
        return Good();
    }
    if (j.nPhase == 0) {
        if (!Pages::IsReady()) {
            return Bad("the server has no charm page for us");
        }
        Ui::SetUIFlag(UI_INVENTORY, UI_SET, 0);
        j.Next();
        return kRunning;
    }
    if (Pages::CanOpen()) {
        Pages::SetOpen(true);
    }
    return j.PhaseMs() > kActMs ? Bad("another panel has the left side") : kRunning;
}

Result Page6Close(Job&) {
    Pages::SetOpen(false);
    Ui::SetUIFlag(UI_INVENTORY, UI_RESET, 0);
    return Good();
}

Result Page6Quick(Job& j) {
    D2UnitStrc* pItem = Carried(j.Arg(0));
    if (j.nPhase == 0) {
        if (!pItem) {
            return Bad("the hero carries no such item");
        }
        j.nBefore = (uint64_t)PageOf(pItem);
        if (!Pages::QuickMove(pItem)) {
            return Bad("the game refuses that move");
        }
        j.Next();
        return kRunning;
    }
    if (pItem && !Pages::IsUnderWay() && !Pages::IsWaiting(pItem) && !HandItem() && (uint64_t)PageOf(pItem) != j.nBefore) {
        return Good("," + Member("unit", j.Arg(0)) + "," + Str("place", PlaceName(pItem)) + "," + Where(pItem));
    }
    return j.PhaseMs() > kActMs ? Bad("the item did not change sides") : kRunning;
}

// page6_move and page6_swap: item Arg(0) with its first square at Arg(1), Arg(2).
Result Page6Move(Job& j) {
    const bool bSwap = j.sVerb == "page6_swap";
    const int nId = j.Arg(0);
    const Point tTo{j.Arg(1), j.Arg(2)};
    D2UnitStrc* pItem = Carried(nId);
    if (j.nPhase == 0 && HandId() != nId) {
        if (!pItem || PageOf(pItem) < 0) {
            return Bad("the hero carries no such item on a page");
        }
        const Point tAt = PlaceOf(pItem);
        if (PageOf(pItem) == Pages::kPage) {
            if (!Pages::ClickSquare(tAt.nX, tAt.nY)) {
                return Bad("the game refuses to lift it");
            }
        } else if (!Client::UI::Inv::PadLiftItem(pItem)) {
            return j.Ms() > kActMs ? Bad("the item did not come to the hand") : kRunning;
        }
        j.Next();
        return kRunning;
    }
    if (j.nPhase < 2) {
        if (HandId() != nId || Pages::IsUnderWay()) {
            return j.Ms() > kActMs ? Bad("the item did not come to the hand") : kRunning;
        }
        if (!j.bPressed) {
            j.bPressed = true;
            j.nPhaseStart = NowMs();  // in the hand: the click waits from here
        }
        const Pages::Place ePlace = Pages::WhatFits(HandItem(), tTo.nX, tTo.nY);
        if (ePlace != (bSwap ? Pages::kPlaceSwap : Pages::kPlaceFree)) {
            return Bad(bSwap ? "there is not exactly one item to swap with; the item stays on the pointer"
                             : "that place is not free; the item stays on the pointer");
        }
        const std::optional<bool> bPut = PutAfterLift(j.PhaseMs(), [&] { return Pages::ClickSquare(tTo.nX, tTo.nY); });
        if (!bPut) {
            return kRunning;
        }
        if (!*bPut) {
            return Bad("the game refuses to put it there");
        }
        j.nPhase = 1;
        j.Next();
        return kRunning;
    }
    if (pItem && HandId() != nId && !Pages::IsUnderWay() && !Pages::IsWaiting(pItem) && PageOf(pItem) == Pages::kPage &&
        Distance(PlaceOf(pItem), tTo) == 0 && (bSwap == (HandItem() != nullptr))) {
        return Good("," + Member("unit", nId) + "," + Where(pItem) + "," + Member("hand", HandId()));
    }
    return j.PhaseMs() > kActMs ? Bad("the item did not come to the page") : kRunning;
}

// ---- NPCs ----

bool IsTalkingTo(int nNpc) {
    return Npc::gNpcMenuState.bInteractingWithNpc && (int)Npc::gNpcMenuState.nCurrentInteractedNpcGUID == nNpc;
}

// Phases 0 and 1: walk to the NPC and interact; the game answers 0x13 with 0x27 and sends 0x2F (and 0x31) itself.
Result Approach(Job& j) {
    const int nNpc = j.Arg(0);
    if (j.nPhase == 0) {
        D2UnitStrc* pNpc = Client::UNIT::CUnit::UnitGetFromId(nNpc, UNIT_MONSTER);
        if (!pNpc) {
            return Bad("there is no such NPC near");
        }
        j.nBefore = g_anGameRecv[0x27];
        if (PressOn(pNpc)) {
            j.Next();
        }
    } else if (g_anGameRecv[0x27] != j.nBefore && IsTalkingTo(nNpc)) {
        return Good();
    }
    return j.Ms() > kTravelMs ? Bad("the NPC did not answer") : kRunning;
}

// Ends the talk with an NPC for good, so that the hero is never left in it.
void LeaveNpc(int nNpc) {
    if (IsShopOpen()) {
        Ui::SetUIFlag(UI_NPCSHOP, UI_RESET, 0);
    }
    if (IsTalkingTo(nNpc)) {
        Npc::CloseAndResetAll();
    } else {
        Msg::D2GSSendIntInt(0x30, 1, nNpc);
    }
}

// Phases 0 and 1 talk to the NPC, 2 asks for the shop, 3 waits for its goods.
Result NpcShopSteps(Job& j) {
    const int nNpc = j.Arg(0);
    const bool bGamble = j.Is(1, "gamble");
    if (j.nPhase < 2) {
        const Result t = Approach(j);
        if (!t.bDone || !t.bOk) {
            return t;
        }
        j.nPhase = 1;
        j.Next();
        return kRunning;
    }
    if (j.nPhase == 2) {
        if (j.PhaseMs() < kSettleMs) {
            return kRunning;
        }
        const int nStep = OpenShopStep(
            j.nStops, Text::IsScrollingTextActive() != 0, IsTalkingTo(nNpc), [] { Text::HandleEscapeKey(); },
            [&] {
                if (bGamble) {
                    Npc::OpenNpcShop();
                } else {
                    Npc::TradeOptionCallback();
                }
                return IsShopOpen();
            },
            [&] { LeaveNpc(nNpc); });
        if (nStep == kShopFailed) {
            return Bad("the NPC has no shop");
        }
        if (nStep == kShopAgain) {
            j.nPhase = 0;
            j.nStart = NowMs();
            return kRunning;
        }
        if (nStep == kShopOpened) {
            j.Next();
            return kRunning;
        }
        j.nPhaseStart = NowMs();
        if (j.Ms() <= kTravelMs) {
            return kRunning;
        }
        LeaveNpc(nNpc);
        return Bad("the NPC's talk did not end");
    }
    D2UnitStrc* pNpc = Client::UNIT::CUnit::UnitGetFromId(nNpc, UNIT_MONSTER);
    uint64_t nStock = 0;
    if (pNpc) {
        EachItemIn(pNpc->pInventory, [&](D2UnitStrc*) { ++nStock; });
    }
    if (nStock != j.nBefore2) {
        j.nBefore2 = nStock;
        j.nPhaseStart = NowMs();
    } else if (nStock && j.PhaseMs() > kShopMs) {
        return Good("," + Member("npc", nNpc) + ",\"vendor_items\":" + VendorItems(pNpc));
    }
    return j.PhaseMs() > kActMs ? Bad("the vendor showed no goods") : kRunning;
}

Result NpcOpen(Job& j) {
    const Result t = NpcShopSteps(j);
    // A failed shop step has closed the NPC already; in phases 0 and 1 nothing was said without a talk.
    if (t.bDone && !t.bOk && j.nPhase != 2 && (j.nPhase > 0 || IsTalkingTo(j.Arg(0)))) {
        LeaveNpc(j.Arg(0));
    }
    return t;
}

D2UnitStrc* ShopNpc(Job& j) {
    const int nNpc = j.Arg(0);
    return IsShopOpen() && IsTalkingTo(nNpc) ? Client::UNIT::CUnit::UnitGetFromId(nNpc, UNIT_MONSTER) : nullptr;
}

std::string Transaction() {
    return "," + Str("transaction_0x2a", LastFrame(0x2a)) + "," + Member("gold_total", Gold());
}

Result NpcBuy(Job& j) {
    if (j.nPhase == 0) {
        D2UnitStrc* pNpc = ShopNpc(j);
        if (!pNpc) {
            return Bad("no shop of that NPC is open; npc_open first");
        }
        D2UnitStrc* pItem = nullptr;
        EachItemIn(pNpc->pInventory, [&](D2UnitStrc* p) { pItem = (int)UnitGetId(p) == j.Arg(1) ? p : pItem; });
        if (!pItem) {
            return Bad("the vendor has no such item");
        }
        const int32_t nTxType = j.Is(2, "gamble") ? kGambleTransaction : 0;
        const int32_t nCost = Items::CalcTransactionCostThunk(UnitGetControlUnit(), pItem, Client::GAME::Game::GetDificulity(), Npc::GetQuestInfo(), UnitGetClass(pNpc), nTxType);
        const uint32_t nMode = ((uint32_t)UnitGetMode(pItem) << 16) | (uint32_t)nTxType;
        j.aBefore = CarriedIds();
        j.nBefore = g_anGameRecv[0x2a];
        j.nBefore2 = (uint64_t)Gold();
        Msg::D2GSSendIntIntIntInt(0x32, UnitGetId(pNpc), UnitGetId(pItem), nMode, nCost);
        j.Next();
        return kRunning;
    }
    if (g_anGameRecv[0x2a] != j.nBefore && j.PhaseMs() > kShopMs) {
        const std::vector<int> aNow = CarriedIds();
        std::vector<int> aNew;
        std::set_difference(aNow.begin(), aNow.end(), j.aBefore.begin(), j.aBefore.end(), std::back_inserter(aNew));
        const std::string sMore = ",\"new_items\":" + Ids(aNew) + Transaction();
        return !aNew.empty() || (uint64_t)Gold() < j.nBefore2 ? Good(sMore) : Bad("the vendor sold nothing", sMore);
    }
    return j.PhaseMs() > kActMs ? Bad("the vendor did not answer", Transaction()) : kRunning;
}

Result NpcSell(Job& j) {
    if (j.nPhase == 0) {
        D2UnitStrc* pItem = Carried(j.Arg(1));
        if (!ShopNpc(j) || !pItem) {
            return Bad("no shop of that NPC is open, or the hero has no such item");
        }
        j.nBefore = g_anGameRecv[0x2a];
        if (!Client::UI::Inv::PadSellItem(pItem)) {
            return j.Ms() > kActMs ? Bad("the game refuses to sell it") : kRunning;
        }
        j.Next();
        return kRunning;
    }
    if (g_anGameRecv[0x2a] != j.nBefore && j.PhaseMs() > kShopMs) {
        return !Carried(j.Arg(1)) && HandId() != j.Arg(1) ? Good(Transaction()) : Bad("the item was not sold", Transaction());
    }
    return j.PhaseMs() > kActMs ? Bad("the vendor did not answer", Transaction()) : kRunning;
}

bool IsRepaired(D2UnitStrc* p) {
    return Stat(p, UNITSTAT_durability) >= Stat(p, UNITSTAT_maxdurability);
}

Result NpcRepair(Job& j) {
    const bool bAll = j.aArgs.size() < 2;
    D2UnitStrc* pItem = bAll ? nullptr : Carried(j.Arg(1));
    if (!bAll && !pItem) {
        return Bad("the hero has no such item");
    }
    if (j.nPhase == 0) {
        D2UnitStrc* pNpc = Client::UNIT::CUnit::UnitGetFromId(j.Arg(0), UNIT_MONSTER);
        if (!pNpc || !IsTalkingTo(j.Arg(0))) {
            return Bad("we are not talking to that NPC; npc_open first");
        }
        j.nBefore = g_anGameRecv[0x2a];
        if (bAll) {
            Msg::D2GSSendIntIntIntInt(0x35, UnitGetId(pNpc), 0, 0, (int32_t)kRepairAll);
        } else {
            Msg::D2GSSendIntIntIntInt(0x35, UnitGetId(pNpc), UnitGetId(pItem), UnitGetMode(pItem), Stat(pItem, UNITSTAT_durability));
        }
        j.Next();
        return kRunning;
    }
    if (g_anGameRecv[0x2a] != j.nBefore && j.PhaseMs() > kShopMs) {
        bool bGood = !pItem || IsRepaired(pItem);
        if (bAll) {
            EachCarried([&](D2UnitStrc* p) { bGood = bGood && ((int)UnitGetMode(p) != (int)Equipment || IsRepaired(p)); });
        }
        return bGood ? Good(Transaction()) : Bad("something is still damaged", Transaction());
    }
    return j.PhaseMs() > kActMs ? Bad("the vendor did not answer", Transaction()) : kRunning;
}

Result NpcClose(Job& j) {
    if (!IsTalkingTo(j.Arg(0))) {
        return Bad("we are not talking to that NPC");
    }
    Ui::SetUIFlag(UI_NPCSHOP, UI_RESET, 0);
    Npc::CloseAndResetAll();
    return Good();
}

// quest_talk NPC [MESSAGE]: the whole talk; MESSAGE is one more 0x31 with that text id.
Result QuestTalk(Job& j) {
    if (j.nPhase < 2) {
        const Result t = Approach(j);
        if (!t.bDone || !t.bOk) {
            return t;
        }
        if (j.aArgs.size() > 1) {
            Msg::D2GSSendIntInt(0x31, j.Arg(0), j.Arg(1));
        }
        j.nPhase = 1;
        j.Next();
        return kRunning;
    }
    if (j.PhaseMs() < 3 * kShopMs) {
        return kRunning;
    }
    Npc::CloseAndResetAll();
    return Good(",\"quests\":" + Quests());
}

// ---- waypoints, objects ----

std::string Surroundings() {
    return "," + Member("area", Area()) + "," + Where(Player()) + "," + Flag("stash_open", Ui::GetUIFlag(UI_STASH)) + "," +
           Flag("waypoint_open", Ui::GetUIFlag(UI_WAYPOINT)) + "," + Flag("cube_open", Ui::GetUIFlag(UI_CUBE));
}

Result ObjUse(Job& j) {
    if (j.nPhase == 0) {
        D2UnitStrc* pObject = Client::UNIT::CUnit::UnitGetFromId(j.Arg(0), UNIT_OBJECT);
        if (!pObject) {
            return Bad("there is no such object near");
        }
        j.nBefore = (uint64_t)Area();
        j.nBefore2 = (uint64_t)UnitGetMode(pObject);
        if (PressOn(pObject)) {
            j.tLast = PlaceOf(Player());
            j.Next();
        }
        return j.Ms() > kActMs ? Bad("the object could not be pressed") : kRunning;
    }
    if (!InWorld()) {
        return j.Ms() > kTravelMs ? Bad("the world did not come back") : kRunning;
    }
    D2UnitStrc* pObject = Client::UNIT::CUnit::UnitGetFromId(j.Arg(0), UNIT_OBJECT);
    const bool bActed = Ui::GetUIFlag(UI_STASH) || Ui::GetUIFlag(UI_WAYPOINT) || (uint64_t)Area() != j.nBefore ||
                        (pObject && (uint64_t)UnitGetMode(pObject) != j.nBefore2);
    if (bActed && j.PhaseMs() > kShopMs) {
        return Good(Surroundings());
    }
    if (Distance(PlaceOf(Player()), j.tLast)) {
        j.tLast = PlaceOf(Player());
        j.nPhaseStart = NowMs();
    }
    if (j.PhaseMs() > 5 * kShopMs) {
        return Bad("the object did nothing that the client can see", Surroundings());
    }
    return j.Ms() > kTravelMs ? Bad("too long on the way to the object") : kRunning;
}

Result WpUse(Job& j) {
    if (j.nPhase == 0) {
        D2UnitStrc* pObject = Client::UNIT::CUnit::UnitGetFromId(j.Arg(0), UNIT_OBJECT);
        if (!pObject) {
            return Bad("there is no such waypoint near");
        }
        j.nBefore = g_anGameRecv[0x63];
        if (PressOn(pObject)) {
            j.Next();
        }
    } else if (j.nPhase == 1) {
        if (g_anGameRecv[0x63] != j.nBefore && Ui::GetUIFlag(UI_WAYPOINT)) {
            Msg::D2GSSendIntInt(0x49, D2Client::Waypoint::nWaypointSignature, j.Arg(1));
            D2Client::Waypoint::bNeedAllocation = true;
            Ui::SetUIFlag(UI_WAYPOINT, UI_RESET, 0);
            j.Next();
        }
    } else if (InWorld() && Area() == j.Arg(1)) {
        return Good(Surroundings());
    }
    return j.Ms() > kTravelMs ? Bad(j.nPhase < 2 ? "the waypoint did not open" : "we did not arrive") : kRunning;
}

Result UiClose(Job&) {
    if (Ui::GetUIFlag(UI_STASH)) {
        Msg::D2GSSendShortShortShort(0x4f, 0x12, 0, 0);
        Ui::SetUIFlag(UI_STASH, UI_RESET, 0);
    }
    if (Ui::GetUIFlag(UI_CUBE)) {
        Msg::D2GSSendShortShortShort(0x4f, 0x17, 0, 0);
        Ui::SetUIFlag(UI_CUBE, UI_RESET, 0);
    }
    if (Ui::GetUIFlag(UI_WAYPOINT)) {
        Msg::D2GSSendIntInt(0x49, D2Client::Waypoint::nWaypointSignature, 0);
        D2Client::Waypoint::bNeedAllocation = true;
        Ui::SetUIFlag(UI_WAYPOINT, UI_RESET, 0);
    }
    Ui::SetUIFlag(UI_INVENTORY, UI_RESET, 0);
    return Good();
}

// ---- trade ----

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
    return j.Ms() > kActMs ? Bad("the server did not confirm the question") : kRunning;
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
    return Trade::g_nTradeWindowState >= kTradeOpen && Ui::GetUIFlag(UI_MPTRADE);
}

Result TradePut(Job& j) {
    if (!IsTradeOpen()) {
        return Bad("no trade is open");
    }
    return PutOnPage(j, INVPAGE_TRADEGRID2, {j.Arg(1), j.Arg(2)});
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
    Ui::CloseTradeWindow(0);
    return Good();
}

// ---- party, death, chat, ping ----

Result Party(Job& j) {
    if (j.nPhase == 0) {
        if (!Roster::GetRosterByGUID(j.Arg(0))) {
            return Bad("no such player is in the game");
        }
        if (j.sVerb == "hostile") {
            Msg::SendPlayerRelation(kRelationHostile, (uint32_t)j.Arg(0), j.Arg(1) != 0);
        } else {
            Msg::SendPartyAction(j.sVerb == "party_invite" ? kPartyInvite : j.sVerb == "party_accept" ? kPartyAccept : kPartyLeave, j.Arg(0));
        }
        j.Next();
    }
    return j.PhaseMs() > 2 * kShopMs ? Good(",\"roster\":" + RosterList()) : kRunning;
}

Result Respawn(Job& j) {
    if (j.nPhase == 0) {
        if (!IsPlayerDead()) {
            return Bad("the hero is not dead");
        }
        Msg::D2GSSendCmd(0x41);
        j.Next();
    }
    if (InWorld() && !IsPlayerDead()) {
        return Good(Surroundings() + ",\"corpses\":" + Ids(Corpses()));
    }
    return j.PhaseMs() > kActMs ? Bad("the hero did not come back") : kRunning;
}

Result CorpsePickup(Job& j) {
    const std::vector<int> aCorpses = Corpses();
    const bool bThere = std::find(aCorpses.begin(), aCorpses.end(), j.Arg(0)) != aCorpses.end();
    const uint64_t nCarried = CarriedIds().size();
    if (j.nPhase == 0) {
        D2UnitStrc* pCorpse = Client::UNIT::CUnit::UnitGetFromId(j.Arg(0), UNIT_PLAYER);
        if (!pCorpse || pCorpse == Player()) {
            return Bad("there is no such corpse near");
        }
        j.nBefore = nCarried;
        if (PressOn(pCorpse)) {
            j.Next();
        }
    } else if ((!bThere || nCarried > j.nBefore) && j.PhaseMs() > kShopMs) {
        return Good("," + Member("items", nCarried) + ",\"corpses\":" + Ids(aCorpses));
    }
    return j.Ms() > kTravelMs ? Bad("the corpse gave nothing back") : kRunning;
}

Result Chat(Job& j) {
    std::string sText;
    for (const std::string& s : j.aArgs) {
        sText += (sText.empty() ? "" : " ") + s;
    }
    D2ChatPacketBuildStrc tChat{};
    tChat.nCmd = 0x15;
    tChat.nMsgType = 1;
    tChat.nIMEMode = (uint8_t)D2Client::UI::Chat::gnLanguageCode;
    if (sText.size() >= sizeof(tChat.szMsg) - 1) {
        return Bad("the text is too long");
    }
    std::memcpy(tChat.szMsg, sText.data(), sText.size());
    Msg::D2GSSendChat(&tChat);
    return Good();
}

// Waits for the next 0x6D, which the game sends at most every 5 s, and its 0x8F.
Result Ping(Job& j) {
    if (j.nPhase == 0) {
        j.nBefore = PingsSent();
        j.Next();
    }
    if (j.nPhase == 1) {
        if (PingsSent() == j.nBefore) {
            Msg::SendPing();
        } else {
            j.Next();
        }
    }
    if (j.nPhase == 2 && PingsAnswered() > j.nBefore) {
        return Good("," + Member("rtt_us", LastPingUs()));
    }
    return j.Ms() > kActMs ? Bad("no answer to a ping") : kRunning;
}

Result Leave(Job&) {
    NoteLeaving();
    Msg::SendLeaveGame();
    Client::ClientModeInGame::SetExitVar1(0);
    Client::GAME::Game::SetExitVar2(1);
    Client::GAME::Game::SetExitVar3ToTrue();
    return Good();
}

struct Verb {
    const char* szName;
    size_t nArgs;
    bool bThroughLoad;  // goes on while an act or a life is loading
    Result (*pfn)(Job&);
};

const Verb kVerbs[] = {
    {"state", 0, true, [](Job&) { return Good(State()); }},
    {"walk", 2, false, Walk},
    {"skill_select", 2, false, SkillSelect},
    {"cast", 4, false, Cast},
    {"cast_unit", 4, false, Cast},
    {"drop", 1, false, Drop},
    {"pickup", 1, false, PickUp},
    {"stash_put", 3, false, StashPut},
    {"stash_take", 1, false, StashTake},
    {"stash_gold", 2, false, StashGold},
    {"page6_open", 0, false, Page6Open},
    {"page6_close", 0, false, Page6Close},
    {"page6_quick", 1, false, Page6Quick},
    {"page6_move", 3, false, Page6Move},
    {"page6_swap", 3, false, Page6Move},
    {"cube_put", 3, false, CubePut},
    {"cube_take", 1, false, CubeTake},
    {"cube_transmute", 0, false, CubeTransmute},
    {"socket_item", 2, false, SocketItem},
    {"npc_open", 1, false, NpcOpen},
    {"npc_buy", 2, false, NpcBuy},
    {"npc_sell", 2, false, NpcSell},
    {"npc_repair", 1, false, NpcRepair},
    {"npc_close", 1, false, NpcClose},
    {"obj_use", 1, true, ObjUse},
    {"wp_use", 2, true, WpUse},
    {"ui_close", 0, false, UiClose},
    {"quest_talk", 1, false, QuestTalk},
    {"trade_ask", 1, false, TradeAsk},
    {"trade_accept", 0, false, TradeAccept},
    {"trade_put", 3, false, TradePut},
    {"trade_gold", 1, false, TradeGold},
    {"trade_ok", 0, false, TradeOk},
    {"trade_cancel", 0, false, TradeCancel},
    {"trade_close", 0, false, TradeClose},
    {"party_invite", 1, false, Party},
    {"party_accept", 1, false, Party},
    {"party_leave", 1, false, Party},
    {"hostile", 2, false, Party},
    {"respawn", 0, true, Respawn},
    {"corpse_pickup", 1, false, CorpsePickup},
    {"chat", 1, false, Chat},
    {"ping", 0, false, Ping},
    {"leave", 0, false, Leave},
};

Result Step(Job& j) {
    for (const Verb& t : kVerbs) {
        if (j.sVerb == t.szName) {
            if (j.aArgs.size() < t.nArgs) {
                return Bad("too few arguments");
            }
            const bool bLoading = t.bThroughLoad && (j.nPhase || j.sVerb == "state");
            return !InWorld() && !bLoading ? Bad("not in a game") : t.pfn(j);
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
        Say("{" + Member("reply", s_tJob.nNumber) + "," + Str("cmd", s_tJob.sVerb) + "," + Flag("ok", t.bOk) + t.sMore + "}");
        s_tJob = Job();
    }
}

}  // namespace
}  // namespace RealmE2ePlay

// In place of the pad's own test, on the engine's main thread in every frame.
extern "C" void __wrap__ZN8D2Client5Input11PadTestCallEv() {
    using namespace RealmE2ePlay;
    static bool s_bReady = false;
    QuitIfEnded();
    if (IsLeaving()) {
        return;
    }
    NoteFrame();
    if (!s_bReady && InWorld()) {
        s_bReady = true;
        NoteReady();
    }
    if (s_bReady) {
        StepCommands();
    }
}
