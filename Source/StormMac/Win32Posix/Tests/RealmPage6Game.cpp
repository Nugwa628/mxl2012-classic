// Page 6 through whole games: the connection's 0xAF, PfModesEnterGame from its first line to its last, and the next game after it.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/StormMac/Win32Posix/Tests/RealmPage6World.h"

#include "Source/D2Client/ClientModeInGame.h"
#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/D2IniConfigStrc.h"
#include "Source/D2Client/Game/Game.data.h"
#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/Message.h"
#include "Source/D2Client/UI/ExtraPages.h"

namespace {
std::function<void()> g_fnLoads;  // in the place of the local server, which loads the hero here
std::function<void()> g_fnPlays;  // in the place of the loop of frames
int g_nLogons, g_nPlayed;
}  // namespace

extern "C" int32_t __wrap_xp_has_player_pages() { return D2Net::SRC::RealmLink::IsActive(); }
extern "C" void __wrap__ZN8D2Client4GAME3Msg14SendCreateGameEPcj(char*, uint32_t) { g_fnLoads(); }
extern "C" void __wrap__ZN8D2Client4GAME3Msg13SendGameLogonEsi(int16_t, int32_t) { g_nLogons++; }
extern "C" void __wrap__ZN8D2Client8_Message15MessageGameLoopEPFjjE(::fpGameLoopFunction) {
    if (g_fnPlays) {
        g_nPlayed++;
        std::exchange(g_fnPlays, nullptr)();
    }
}
extern "C" void __wrap__ZN8D2Client4UNIT5CUnit12FreeAllUnitsEv() {
    memset(CUnit::ServerSideUnitHashTables, 0, sizeof(CUnit::ServerSideUnitHashTables));
    CUnit::pPlayerUnit = g_pPlayer = nullptr;
    g_aThings.clear();
    D2Client::GAME::Game::sgpDrlgAct = nullptr;  // made up, as the units: the original can't free it
}

// There is no window and no sound, and pictures need the game's files.
extern "C" {
void __wrap__ZN8D2Client8_Message25RegisterEventHandlerBatchEPvP16D2UIFlagInitStrci(HWND, D2UIFlagInitStrc*, int32_t) {}
void __wrap__ZN8D2Client8_Message27UnregisterEventHandlerBatchEPvP16D2UIFlagInitStrci(HWND, D2UIFlagInitStrc*, int32_t) {}
void __wrap__ZN8D2Client6Engine3Gfx17ClearAllModeFlagsEP10D2UnitStrci(D2UnitStrc*, int32_t) {}
void __wrap__ZN8D2Client6Engine3Gfx15LoadUnitModeCofEP10D2UnitStrci(D2UnitStrc*, int32_t) {}
int __wrap__ZN8D2Client6Cursor12UIInitCursorEi(int32_t) { return 1; }
void __wrap__ZN8D2Client6Cursor12UIFreeCursorEv() {}
void __wrap__ZN8D2Client6Warden4InitEj(uint32_t) {}
void __wrap__ZN8D2Client5Input5FrameEv() {}
void __wrap__ZN8D2Client5Sound8SoundHdr4InitEi(int32_t) {}
void __wrap__ZN8D2Client5Sound8SoundHdr8ShutdownEv() {}
void __wrap__ZN8D2Client5Sound8SoundHdr15ShutdownCleanupEv() {}
void __wrap__ZN7D2Sound3Src10D2SoundSmp15FreeSoundBufferEj(uint32_t) {}
void __wrap__ZN8D2Client2UI9MiniPanel13InitMiniPanelEv() {}
void __wrap__ZN8D2Client2UI4Draw14LoadingsScreenEv() {}
void __wrap__ZN8D2Client2UI4Draw8LoadGameEi(int32_t) {}
void __wrap__ZN8D2Client2UI4Draw18AdjustMemoryBudgetEP17D2PoolManagerStrci(D2PoolManagerStrc*, int32_t) {}
void __wrap__ZN8D2Client2UI4Draw34GfxShutdownSpriteCacheAndCofSystemEi(int32_t) {}
void __wrap__ZN8D2Client2UI4Draw8FreeDrawEv() {}
void __wrap__ZN8D2Client4GAME8PalShift7InitPalEv() {}
void __wrap__ZN8D2Client4GAME8PalShift16FreeGamePalShiftEv() {}
void __wrap__ZN5D2CMP7Pallete23PaletteInitItemPalettesEv() {}
void __wrap__ZN5D2CMP3SRC11SpriteCache18CancelPendingLoadsEv() {}
void __wrap__ZN5D2CMP3SRC11SpriteCache6UnlockEv() {}
void __wrap__ZN8D2Client4Draw7Weather15FreeDC6GraphicsEv() {}
void __wrap__ZN8D2Client4GAME6Record20SaveGameRecordToFileEv() {}
}

namespace {

namespace Pages = D2Client::UI::ExtraPages;
using D2Client::UI::ExtraPages::BonusLine;

constexpr uint32_t kCharm = 100;
constexpr uint16_t kText[] = {'t', 'e', 'x', 't', 0};

D2UnitStrc* Unit(uint32_t n) { return CUnit::UnitGetFromId((int)n, UNIT_ITEM); }

void Welcome() {
    std::vector<uint8_t> a = {0xec, 6, 0, 22, 0, 101, 0, 1, 0, 0, 1, '1', '.', '0', '.', '0'};
    a.resize(27);
    Give(a);
    Give({0xec, 6, 0, 14, 0, 103, 0, 0, 1, 1, 6, 16, 16, 0, 1, 0, 0, 10, 6});
}

void Connect(eD2GSGameType eType, bool bRealm) {
    D2Net::SRC::RealmLink::SetActive(bRealm);
    geGameType = eType;
    uint8_t aGreeting[] = {0xaf, 0};
    SCmd::SCmdConnectionState(aGreeting, sizeof(aGreeting));
}

void Play(std::function<void()> fn) {
    static D2IniConfigStrc s_tIni;
    D2Client::ClientModeInGame::D2IniData_client = &s_tIni;
    const int nWas = g_nPlayed;
    g_fnPlays = std::move(fn);
    D2Client::GAME::Game::PfModesEnterGame();
    Check(g_nPlayed == nWas + 1, "the game was not played");
    Check(!CharmPage::IsOn() && !Pages::IsReady(), "the page outlives its game");
}

// One bonus line and what it says, or the muted one of an empty page.
void Lists(bool bBonus, const char* szNumber) {
    const BonusLine* p = nullptr;
    const int n = Pages::ListBonuses(false, &p);
    Check(n == 1 && p, "the list has " + std::to_string(n) + " lines");
    if (n != 1 || !p) {
        return;
    }
    const std::string s(p->wsz, std::find(p->wsz, std::end(p->wsz), 0));
    Check(p->eKind == (bBonus ? BonusLine::kBonus : BonusLine::kMuted) && s.find(szNumber) != std::string::npos, "the list says: " + s);
}

void RealmGame(int nStrength) {
    const int nLogons = g_nLogons;
    Connect(GAMETYPE_BNET, true);
    Check(CharmPage::IsOn(), "0xAF leaves the page off");
    Play([&] {
        Check(g_nLogons == nLogons + 1, "no logon");
        Check(CharmPage::IsOn(), "the page is off in a realm game");
        Check(!Pages::IsReady(), "the page is ready before the server's word");
        MakeHero();
        Welcome();
        Check(Pages::IsReady(), "the page is not ready");
        Lists(false, "No active charms");
        g_aThings[kCharm] = {kSmall, 0, 0, 0, 0, 0, nStrength};
        Put(kCharm, 6, 0, 0);
        Check(CharmPage::Counts(Unit(kCharm)) && Pages::IsCounting(Unit(kCharm)), "the charm does not count");
        Check(g_pPlayer->pInventory->nGridCount == 9, "the hero has no page");
        const int nHas = StatsEx::StatsGetCurrentStat(g_pPlayer, UNITSTAT_strength, 0);
        Check(nHas == 50 + nStrength, "strength is " + std::to_string(nHas));
        Lists(true, std::to_string(nStrength).c_str());
    });
}

void OfflineGame() {
    Connect(GAMETYPE_SINGLEPLAYER, false);
    bool bLoaded = false;
    g_fnLoads = [&] {
        bLoaded = true;
        Check(!CharmPage::IsOn(), "the save is loaded with the page on");
    };
    Play([&] {
        Check(bLoaded, "no save was loaded");
        Check(!CharmPage::IsOn() && !Pages::IsReady(), "the page is on in an offline game");
        MakeHero();
        Check(D2Common::Units::GetInventoryRecordId(g_pPlayer, 6, 1) == D2Common::Units::GetInventoryRecordId(g_pPlayer, 0, 1), "an offline hero has the page");
        const BonusLine* p = nullptr;
        Check(!Pages::ListBonuses(false, &p) && !p, "an offline game lists bonuses");
    });
}

void World(const char* szName, Role eRole, const std::function<void()>& fn) {
    Case(szName, eRole, [&] {
        MakeWorld(false);
        g_pwszText = kText;
        auto& t = D2Common::DATATBLS::MonsterTbls::sgtDataTable;
        auto& tRow = t.pTxtItemStatCost[UNITSTAT_strength];
        tRow.descpriority = 1, tRow.descfunc = 1, tRow.descval = 1, tRow.descstrpos = tRow.descstrneg = 1;
        t.pItemStatCostDescPriority = Zeroed<short>(1);
        t.pItemStatCostDescPriority[0] = UNITSTAT_strength;
        t.nItemStatCostDescPrioritySize = 1;
        fn();
    });
}

int CasesOfWholeGames() {
    World("a realm game", Role::None, [] { RealmGame(5); });
    World("a realm game, then another", Role::None, [] { RealmGame(5), RealmGame(7); });
    World("an offline game", Role::None, OfflineGame);
    World("offline, realm, offline, realm", Role::None, [] { OfflineGame(), RealmGame(5), OfflineGame(), RealmGame(7); });
    // The connection is there, and the player is gone before the game: nothing has switched the page off.
    World("a realm game that never starts, then an offline game", Role::None, [] {
        Connect(GAMETYPE_BNET, true);
        OfflineGame();
    });
    // The host's own hero is loaded before its client reads the first message.
    World("a realm game that never starts, then a Wi-Fi host's", Role::Host, [] {
        Connect(GAMETYPE_BNET, true);
        Check(CharmPage::IsOn(), "no page to begin with");
        D2Net::SRC::RealmLink::SetActive(false);
        geGameType = GAMETYPE_OBNET_HOST;
        g_fnLoads = [] {
            Check(!CharmPage::IsOn(), "the host's save is loaded with the page on");
            fflush(nullptr);
            _exit(g_nFailures ? 1 : 0);
        };
        D2Client::GAME::Game::PfModesEnterGame();
        Check(false, "no game was made");
    });
    return g_nFailures;
}

}  // namespace

int main() {
    MakeStart();
    const int nFailures = CasesOfWholeGames();
    printf("%d failed\n", nFailures);
    fflush(nullptr);
    _exit(nFailures ? 1 : 0);
}
