// SPDX-License-Identifier: AGPL-3.0-or-later

// Plays the messages of xplay/world/examples/recording.rs to the engine's real length table and handlers, and compares what they do.
#include <fcntl.h>
#include <ftw.h>
#include <unistd.h>

#define main ServerMessagesMain
#define __wrap__ZN8D2Client4GAME12HostMessages6HandleEPFvPvS2_ES2_S2_ ServerMessagesWrapHostHandle
#define __wrap__ZN8D2Client4UNIT5CUnit13CreateMonsterEP23D2CreateMonsterUnitStrcPhS4_tsi ServerMessagesWrapCreateMonster
#include "Source/StormMac/Win32Posix/Tests/ServerMessagesTest.cpp"
#undef __wrap__ZN8D2Client4UNIT5CUnit13CreateMonsterEP23D2CreateMonsterUnitStrcPhS4_tsi
#undef __wrap__ZN8D2Client4GAME12HostMessages6HandleEPFvPvS2_ES2_S2_
#undef main

#include <algorithm>
#include <cctype>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>

#include "Source/D2Client/D2Client.h"
#include "Source/D2Client/D2IniConfigStrc.h"
#include "Source/D2Client/Game/Game.data.h"
#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/Game/Roster.h"
#include "Source/D2Client/Game/RosterPets.h"
#include "Source/D2Client/Skills/Skills.h"
#include "Source/D2Client/UI/npcmenu.data.h"
#include "Source/D2Client/UI/npcmenu.h"
#include "Source/D2Client/Unit/Missile.h"
#include "Source/D2Client/Unit/Path.h"
#include "Source/D2Common/DataTbls/AnimTbls.h"
#include "Source/D2Common/DataTbls/MissileTbls.h"
#include "Source/D2Common/DataTbls/OverlayTbls.h"
#include "Source/D2Common/Skills/Skills.h"
#include "Source/D2Common/Unit.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Net/Src/RealmLink.h"

#if D2_REALM_TEST_NO_WIFI
namespace Win32Posix::Wifi {
Role Now() { return Role::None; }
void ClientFault(const char*) {}
}  // namespace Win32Posix::Wifi
#endif

namespace {

char g_szHome[256];
pid_t g_nHomeOwner = 0;

void RemoveHome() {
    if (g_nHomeOwner == getpid()) {
        nftw(g_szHome, [](const char* sz, const struct stat*, int nType, FTW*) { return unlinkat(AT_FDCWD, sz, nType == FTW_DP ? AT_REMOVEDIR : 0); }, 8, FTW_DEPTH | FTW_PHYS);
    }
}

// Earlier than the game's first initializer (200), which already asks for the settings and the data folder.
__attribute__((constructor(101))) void MakeHome() {
    const char* szTmp = getenv("TMPDIR");
    snprintf(g_szHome, sizeof(g_szHome), "%s/realm-world-XXXXXX", szTmp && *szTmp ? szTmp : "/tmp");
    if (!mkdtemp(g_szHome)) {
        perror(g_szHome);
        _exit(1);
    }
    g_nHomeOwner = getpid();
    atexit(RemoveHome);
    g_pfnBeforeEnd = RemoveHome;
    for (const char* sz : {"HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME"}) {
        setenv(sz, g_szHome, 1);
    }
    setenv("D2_REGISTRY", (std::string(g_szHome) + "/registry").c_str(), 1);
    for (const char* sz : {"D2_INSTALL_DIR", "D2_MPQ_DIR", "D2_MOD", "D2_MOD_DIR", "D2_XPLAY_DATA_DIR", "D2_PLANT", "D2_RECORD"}) {
        unsetenv(sz);
    }
}

[[noreturn]] void Finish(int nCode) {
    fflush(nullptr);
    RemoveHome();
    _exit(nCode);
}

// The functions whose arguments are kept, with the numbers of `Call` in recording.rs.
enum class Call { CreateMonster = 1, ItemStat, Hotkey, CastOnUnit, CastAtPoint, Progress, StopSound, Precache, Cursor, LoadAct, AddRoom, RemoveRoom, LoadCofs, CreateMissile, Event, PlaySound, Talk, Send, Connection };
const char* const kCallNames[] = {"", "CreateMonster", "HandleStatUpdatePacket", "SetSkillSlot", "ExecuteItemCastOnUnit", "ExecuteItemCastAtCoords", "ExecuteClientProgress", "StopAndClearSound", "PrecacheMonsterAllModes", "HandleItemCursorAssign", "AllocAct", "AddRoomData", "RemoveRoomData", "LoadMonsterCofArchive", "CreateMissile", "HandleEventMessagePacket", "SoundPlaySound", "HandleNpcInteractionPacket", "D2GSSendIntInt", "SCmdConnectionState"};

struct Called {
    Call eCall;
    std::vector<int32_t> aArgs;
};

bool g_bInHandler = false;
bool g_bTrapMissiles = false;
bool g_bTrapMonsters = false;
D2UnitStrc* g_pDispatched = nullptr;
D2UnitStrc* g_pMissile = nullptr;
std::vector<Called> g_aCalls;
std::set<std::pair<int, uint32_t>> g_sTouched;
D2DrlgActStrc* g_pSavedAct = nullptr;

void Note(Call eCall, std::vector<int32_t> aArgs) { g_aCalls.push_back({eCall, std::move(aArgs)}); }

int Calls(Call eCall) {
    return (int)std::count_if(g_aCalls.begin(), g_aCalls.end(), [&](const Called& c) { return c.eCall == eCall; });
}

int32_t GuidOf(const D2UnitStrc* p) { return p ? (int32_t)p->nUnitGUID : -1; }

D2UnitStrc* Touch(D2UnitStrc* p) {
    if (g_bInHandler && p) {
        g_sTouched.insert({(int)p->eUnitType, (uint32_t)p->nUnitGUID});
    }
    return p;
}

int32_t FirstFour(const char* p) {
    int32_t n = 0;
    memcpy(&n, p, sizeof(n));
    return n;
}

void ResetCaptures() {
    g_aCalls.clear();
    g_sTouched.clear();
    g_pMissile = nullptr;
}

void InstallWorldUnitsIntoAct();

}  // namespace

extern "C" void __wrap__ZN8D2Client4GAME12HostMessages6HandleEPFvPvS2_ES2_S2_(void (*pfn)(void*, void*), void* pFirst, void* pSecond) {
    g_bInHandler = true;
    Touch(g_pDispatched);
    __real__ZN8D2Client4GAME12HostMessages6HandleEPFvPvS2_ES2_S2_(pfn, pFirst, pSecond);
    g_bInHandler = false;
}

extern "C" D2UnitStrc* __wrap__ZN8D2Client4UNIT5CUnit13CreateMonsterEP23D2CreateMonsterUnitStrcPhS4_tsi(
    D2CreateMonsterUnitStrc* pData, uint8_t* pParts, uint8_t* pMods, uint16_t nName, int16_t nBoss, int32_t bClient) {
    std::vector<int32_t> aArgs = {pData->nUnitGUID, pData->nMonstatId, pData->nX, pData->nY, (int32_t)pData->eUnitType, pData->eMonsterType,
                                  pData->nOwnerGUID, nName, nBoss, bClient, pParts != nullptr, pMods != nullptr};
    for (int i = 0; i < 16; i++) {
        aArgs.push_back(pParts ? pParts[i] : 0);
    }
    for (int i = 0; i < 9; i++) {
        aArgs.push_back(pMods ? pMods[i] : 0);
    }
    Note(Call::CreateMonster, std::move(aArgs));
    return g_bTrapMonsters ? nullptr : __real__ZN8D2Client4UNIT5CUnit13CreateMonsterEP23D2CreateMonsterUnitStrcPhS4_tsi(pData, pParts, pMods, nName, nBoss, bClient);
}

extern "C" D2UnitStrc* __real__ZN8D2Client4UNIT5CUnit13UnitGetFromIdEij(int32_t nGuid, eD2UnitType eType);
extern "C" D2UnitStrc* __wrap__ZN8D2Client4UNIT5CUnit13UnitGetFromIdEij(int32_t nGuid, eD2UnitType eType) {
    return Touch(__real__ZN8D2Client4UNIT5CUnit13UnitGetFromIdEij(nGuid, eType));
}

extern "C" D2UnitStrc* __real__ZN8D2Client4UNIT6Player15GetPlayerUnitUIEv();
extern "C" D2UnitStrc* __wrap__ZN8D2Client4UNIT6Player15GetPlayerUnitUIEv() { return Touch(__real__ZN8D2Client4UNIT6Player15GetPlayerUnitUIEv()); }

extern "C" D2UnitStrc* __real__ZN8D2Client4UNIT6Player18UnitGetControlUnitEv();
extern "C" D2UnitStrc* __wrap__ZN8D2Client4UNIT6Player18UnitGetControlUnitEv() { return Touch(__real__ZN8D2Client4UNIT6Player18UnitGetControlUnitEv()); }

extern "C" void __real__ZN8D2Client4UNIT22HandleStatUpdatePacketEjcjit(uint32_t nGuid, uint8_t bWorn, eD2UnitStat eStat, uint32_t nVal, uint16_t nParam);
extern "C" void __wrap__ZN8D2Client4UNIT22HandleStatUpdatePacketEjcjit(uint32_t nGuid, uint8_t bWorn, eD2UnitStat eStat, uint32_t nVal, uint16_t nParam) {
    Note(Call::ItemStat, {(int32_t)nGuid, bWorn, (int32_t)eStat, (int32_t)nVal, nParam});
    __real__ZN8D2Client4UNIT22HandleStatUpdatePacketEjcjit(nGuid, bWorn, eStat, nVal, nParam);
}

extern "C" void __real__ZN8D2Client2UI8SpellSel12SetSkillSlotEiiii(int32_t nSlot, int32_t nSkill, int32_t nRight, int32_t nOwner);
extern "C" void __wrap__ZN8D2Client2UI8SpellSel12SetSkillSlotEiiii(int32_t nSlot, int32_t nSkill, int32_t nRight, int32_t nOwner) {
    Note(Call::Hotkey, {nSlot, nSkill, nRight != 0, nOwner});
    __real__ZN8D2Client2UI8SpellSel12SetSkillSlotEiiii(nSlot, nSkill, nRight, nOwner);
}

extern "C" void __real__ZN8D2Client6SKILLS9SkillsPal21ExecuteItemCastOnUnitEP10D2UnitStrcjiS3_t(
    D2UnitStrc* pUnit, eD2Skills eSkill, uint32_t nLevel, D2UnitStrc* pTarget, uint16_t nFlags);
extern "C" void __wrap__ZN8D2Client6SKILLS9SkillsPal21ExecuteItemCastOnUnitEP10D2UnitStrcjiS3_t(
    D2UnitStrc* pUnit, eD2Skills eSkill, uint32_t nLevel, D2UnitStrc* pTarget, uint16_t nFlags) {
    Note(Call::CastOnUnit, {GuidOf(pUnit), (int32_t)eSkill, (int32_t)nLevel, GuidOf(pTarget), nFlags});
    __real__ZN8D2Client6SKILLS9SkillsPal21ExecuteItemCastOnUnitEP10D2UnitStrcjiS3_t(pUnit, eSkill, nLevel, pTarget, nFlags);
}

extern "C" void __real__ZN8D2Client6SKILLS9SkillsPal23ExecuteItemCastAtCoordsEP10D2UnitStrcjiiit(
    D2UnitStrc* pUnit, eD2Skills eSkill, uint32_t nLevel, uint32_t nX, uint32_t nY, uint16_t nFlags);
extern "C" void __wrap__ZN8D2Client6SKILLS9SkillsPal23ExecuteItemCastAtCoordsEP10D2UnitStrcjiiit(
    D2UnitStrc* pUnit, eD2Skills eSkill, uint32_t nLevel, uint32_t nX, uint32_t nY, uint16_t nFlags) {
    Note(Call::CastAtPoint, {GuidOf(pUnit), (int32_t)eSkill, (int32_t)nLevel, (int32_t)nX, (int32_t)nY, nFlags});
    __real__ZN8D2Client6SKILLS9SkillsPal23ExecuteItemCastAtCoordsEP10D2UnitStrcjiiit(pUnit, eSkill, nLevel, nX, nY, nFlags);
}

extern "C" void __real__ZN8D2Client6SKILLS6Skills25ExecuteClientProgressFuncEP10D2UnitStrcS3_jiiih(
    D2UnitStrc* pUnit, D2UnitStrc* pTarget, eD2Skills eSkill, int32_t nLevel, int32_t nX, int32_t nY, uint8_t nParam);
extern "C" void __wrap__ZN8D2Client6SKILLS6Skills25ExecuteClientProgressFuncEP10D2UnitStrcS3_jiiih(
    D2UnitStrc* pUnit, D2UnitStrc* pTarget, eD2Skills eSkill, int32_t nLevel, int32_t nX, int32_t nY, uint8_t nParam) {
    Note(Call::Progress, {GuidOf(pUnit), GuidOf(pTarget), (int32_t)eSkill, nLevel, nX, nY, nParam});
    __real__ZN8D2Client6SKILLS6Skills25ExecuteClientProgressFuncEP10D2UnitStrcS3_jiiih(pUnit, pTarget, eSkill, nLevel, nX, nY, nParam);
}

extern "C" void __real__ZN8D2Client6SKILLS6Skills29ExecuteClientProgressWithAuraEP10D2UnitStrcS3_jiiii(
    D2UnitStrc* pUnit, D2UnitStrc* pTarget, eD2Skills eSkill, int32_t nLevel, int32_t nX, int32_t nY, int32_t nParam);
extern "C" void __wrap__ZN8D2Client6SKILLS6Skills29ExecuteClientProgressWithAuraEP10D2UnitStrcS3_jiiii(
    D2UnitStrc* pUnit, D2UnitStrc* pTarget, eD2Skills eSkill, int32_t nLevel, int32_t nX, int32_t nY, int32_t nParam) {
    Note(Call::Progress, {GuidOf(pUnit), GuidOf(pTarget), (int32_t)eSkill, nLevel, nX, nY, nParam});
    __real__ZN8D2Client6SKILLS6Skills29ExecuteClientProgressWithAuraEP10D2UnitStrcS3_jiiii(pUnit, pTarget, eSkill, nLevel, nX, nY, nParam);
}

extern "C" void __real__ZN8D2Client6SKILLS9SkillsBar17StopAndClearSoundEP10D2UnitStrcj(D2UnitStrc* pUnit, eD2Skills eSkill);
extern "C" void __wrap__ZN8D2Client6SKILLS9SkillsBar17StopAndClearSoundEP10D2UnitStrcj(D2UnitStrc* pUnit, eD2Skills eSkill) {
    Note(Call::StopSound, {GuidOf(pUnit), (int32_t)eSkill});
    __real__ZN8D2Client6SKILLS9SkillsBar17StopAndClearSoundEP10D2UnitStrcj(pUnit, eSkill);
}

extern "C" void __wrap__ZN8D2Client6Engine3Gfx23PrecacheMonsterAllModesEii(int32_t nMonClass, int32_t) { Note(Call::Precache, {nMonClass}); }

extern "C" void __real__ZN8D2Client4UNIT22HandleItemCursorAssignEP22D2SCmdSetSpellIconStrc(D2SCmdSetSpellIconStrc* pPacket);
extern "C" void __wrap__ZN8D2Client4UNIT22HandleItemCursorAssignEP22D2SCmdSetSpellIconStrc(D2SCmdSetSpellIconStrc* pPacket) {
    Note(Call::Cursor, {(int32_t)pPacket->nUnitGUID, pPacket->nItemSlot, pPacket->nSkillId});
    __real__ZN8D2Client4UNIT22HandleItemCursorAssignEP22D2SCmdSetSpellIconStrc(pPacket);
}

extern "C" void __real__ZN8D2Client2UI4Text24HandleEventMessagePacketEP19D2SCmdSystemMsgStrc(D2SCmdSystemMsgStrc* pPacket);
extern "C" void __wrap__ZN8D2Client2UI4Text24HandleEventMessagePacketEP19D2SCmdSystemMsgStrc(D2SCmdSystemMsgStrc* pPacket) {
    Note(Call::Event, {pPacket->nMessageType, pPacket->nColor, (int32_t)pPacket->nArg, pPacket->nArgTypes, FirstFour(pPacket->szName1), FirstFour(pPacket->szName2)});
    __real__ZN8D2Client2UI4Text24HandleEventMessagePacketEP19D2SCmdSystemMsgStrc(pPacket);
}

extern "C" int __real__ZN8D2Client5Sound14SoundPlaySoundEjP10D2UnitStrciii(eD2Sounds eSound, D2UnitStrc* pUnit, int32_t nDelay, int32_t nVolume, int32_t nParam);
extern "C" int __wrap__ZN8D2Client5Sound14SoundPlaySoundEjP10D2UnitStrciii(eD2Sounds eSound, D2UnitStrc* pUnit, int32_t nDelay, int32_t nVolume, int32_t nParam) {
    Note(Call::PlaySound, {(int32_t)eSound, GuidOf(pUnit)});
    return __real__ZN8D2Client5Sound14SoundPlaySoundEjP10D2UnitStrciii(eSound, pUnit, nDelay, nVolume, nParam);
}

extern "C" void __real__ZN8D2Client2UI7npcmenu26HandleNpcInteractionPacketEhiPch(uint8_t nType, int32_t nGuid, char* pQuests, uint8_t nAction);
extern "C" void __wrap__ZN8D2Client2UI7npcmenu26HandleNpcInteractionPacketEhiPch(uint8_t nType, int32_t nGuid, char* pQuests, uint8_t nAction) {
    Note(Call::Talk, {nType, nGuid, nAction, (uint8_t)pQuests[0]});
    __real__ZN8D2Client2UI7npcmenu26HandleNpcInteractionPacketEhiPch(nType, nGuid, pQuests, nAction);
}

extern "C" void __wrap__ZN8D2Client4GAME3Msg14D2GSSendIntIntEhii(uint8_t nId, int32_t nFirst, int32_t nSecond) { Note(Call::Send, {nId, nFirst, nSecond}); }

extern "C" void __wrap__ZN8D2Client2UI4Draw6InitUIEv() {}
extern "C" void __wrap__ZN8D2Client4GAME4Game8AllocActEhiij(uint8_t nAct, int32_t nFirst, int32_t nSecond, eD2LevelId eLevel) {
    Note(Call::LoadAct, {nAct, nFirst, nSecond, (int32_t)eLevel});
    D2Client::GAME::Game::sgpDrlgAct = g_pSavedAct;
    InstallWorldUnitsIntoAct();
}
extern "C" void __wrap__ZN8D2Common7DUNGEON7Dungeon11AddRoomDataEP13D2DrlgActStrcjiiP10D2RoomStrc(
    D2DrlgActStrc*, eD2LevelId eLevel, int32_t nX, int32_t nY, D2RoomStrc*) {
    Note(Call::AddRoom, {(int32_t)eLevel, nX, nY});
}
extern "C" void __wrap__ZN8D2Common7DUNGEON7Dungeon14RemoveRoomDataEP13D2DrlgActStrcjiiP10D2RoomStrc(
    D2DrlgActStrc*, eD2LevelId eLevel, int32_t nX, int32_t nY, D2RoomStrc*) {
    Note(Call::RemoveRoom, {(int32_t)eLevel, nX, nY});
}
extern "C" void __wrap__ZN8D2Client6Engine3Gfx21LoadMonsterCofArchiveEh(uint8_t nAct) { Note(Call::LoadCofs, {nAct}); }

extern "C" void __wrap__ZN8D2Client2UI2ui18LoadAllPanelAssetsEv() {}
extern "C" void __wrap__ZN8D2Client2UI2ui18FreeAllPanelAssetsEv() {}
extern "C" void __wrap__ZN8D2Client6Engine3Gfx17ClearAllModeFlagsEP10D2UnitStrci(D2UnitStrc*, int32_t) {}
extern "C" void __wrap__ZN8D2Client6Engine3Gfx26AnimResetMonsterFrameCacheEP10D2UnitStrc(D2UnitStrc*) {}
extern "C" void __wrap__ZN8D2Client6Engine3Gfx15LoadUnitModeCofEP10D2UnitStrci(D2UnitStrc*, int32_t) {}
extern "C" void __wrap__ZN8D2Client6Engine3Gfx19EnsureUnitCofLoadedEP10D2UnitStrcii(D2UnitStrc*, int32_t, int32_t) {}
extern "C" D2AnimDataRecordStrc* __wrap__ZN8D2Common8DATATBLS8AnimTbls26AnimDataGetAnimDataForUnitEP10D2UnitStrcjjjP15D2InventoryStrc(
    D2UnitStrc*, uint32_t, uint32_t, uint32_t, D2InventoryStrc*) {
    static D2AnimDataRecordStrc tDefault = {"DEFAULT", 8, 256, {}};
    return &tDefault;
}
extern "C" void __wrap__ZN8D2Common8DATATBLS8AnimTbls27AnimDataSetAnimSpeedForUnitEP10D2UnitStrci(D2UnitStrc*, int32_t) {}
extern "C" void __wrap__ZN8D2Client4UNIT7UnitSnd15PlayPlayerSoundEP10D2UnitStrct(D2UnitStrc*, uint16_t) {}
extern "C" uint16_t __wrap__ZN8D2Client4UNIT18SoundGetIdFromUnitEP10D2UnitStrc(D2UnitStrc*) { return 0; }
extern "C" int __wrap__ZN5D2CMP3SRC11SpriteCache15GetOrLoadSpriteEP13D2GfxDataStrcii(D2GfxDataStrc*, int, int) { return 0; }
extern "C" void __wrap__ZN8D2Client2UI4Text15PrintGameStringEPth(uint16_t*, uint8_t) {}
extern "C" void __wrap__ZN8D2Client8_Message25RegisterEventHandlerBatchEPvP16D2UIFlagInitStrci(void*, D2UIFlagInitStrc*, int32_t) {}
extern "C" void __wrap__ZN8D2Client8_Message27UnregisterEventHandlerBatchEPvP16D2UIFlagInitStrci(void*, D2UIFlagInitStrc*, int32_t) {}
extern "C" void __wrap__ZN8D2Client20ExitGamePlayCutSceneEi(int32_t) {}
extern "C" int32_t __wrap__ZN5D2Win3Src9D2WinFont19GetStringPixelWidthEPti(uint16_t* p, int32_t n) {
    int32_t c = 0;
    while (p && p[c] && c < n) {
        c++;
    }
    return c * 8;
}
extern "C" int32_t __wrap__ZN5D2Win3Src9D2WinFont20GetStringPixelWidthNEPti(uint16_t* p, int32_t n) {
    return __wrap__ZN5D2Win3Src9D2WinFont19GetStringPixelWidthEPti(p, n);
}
extern "C" void __wrap__ZN8D2Client2UI9MiniPanel13InitMiniPanelEv() {}

extern "C" D2UnitStrc* __real__ZN8D2Client4UNIT7Missile13CreateMissileEP14D2SkillArgStrc(D2SkillArgStrc* pArg);
extern "C" D2UnitStrc* __wrap__ZN8D2Client4UNIT7Missile13CreateMissileEP14D2SkillArgStrc(D2SkillArgStrc* pArg) {
    Note(Call::CreateMissile, {(int32_t)pArg->nMissileTxtNo, pArg->nX, pArg->nY, pArg->nUnitX, pArg->nUnitY, pArg->nSkillLevel});
    g_pMissile = g_bTrapMissiles ? nullptr : __real__ZN8D2Client4UNIT7Missile13CreateMissileEP14D2SkillArgStrc(pArg);
    return g_pMissile;
}

namespace {

constexpr int kWorldStats = 508;
constexpr int kWorldStates = 255;
constexpr int kWorldMonsters = 1822;
constexpr int kWorldLooks = 1210;
constexpr int kWorldSkills = 1038;
constexpr int kWorldMissiles = 2665;
constexpr int kWorldObjects = 573;
constexpr int kWorldOverlays = 524;
constexpr int kWorldPets = 66;
constexpr int kWorldSuperUniques = 84;
constexpr int kWorldSounds = 4900;
constexpr int kWorldClasses = 7;
constexpr int kWorldLevels = 137;
constexpr int kWorldMaxLevel = 150;

constexpr uint32_t kOwnGuid = 1;
constexpr uint32_t kPeerGuid = 2;
constexpr uint32_t kMonGuid = 10;
constexpr uint32_t kObjGuid = 20;
constexpr uint32_t kItemGuid = 30;

struct SentAs {
    int nFirst, nLast;
    uint8_t nBits, nParamBits;
    bool bSigned;
};
constexpr SentAs kSentAs[] = {{0, 3, 11, 0, false}, {4, 4, 9, 0, false}, {12, 12, 9, 0, false}, {83, 83, 5, 3, true}, {97, 97, 15, 11, true}, {98, 98, 1, 8, false}, {155, 155, 7, 11, false}, {183, 183, 12, 0, true}, {188, 188, 3, 6, true}, {195, 195, 7, 17, true}, {342, 342, 11, 8, true}, {350, 350, 9, 0, false}, {355, 355, 16, 0, false}};

// The same tables as made_up_rows() of recording.rs.
void MakeWorldTables() {
    MakeTables();
    D2DrlgActStrc* pAct = D2Client::GAME::Game::sgpDrlgAct;
    g_pSavedAct = pAct;
    D2RoomStrc* pRoom = pAct->pRoom;
    pRoom->pDrlgAct = pAct;
    pRoom->sCoords.dwXStart = 80;
    pRoom->sCoords.dwYStart = 80;
    pRoom->sCoords.dwXSize = 140;
    pRoom->sCoords.dwYSize = 140;
    auto* pGrid = (D2RoomCollisionGridStrc*)calloc(1, sizeof(D2RoomCollisionGridStrc) + sizeof(eCollisionFlags) * 140 * 140);
    pGrid->sCoords = pRoom->sCoords;
    pGrid->pMapStart = pGrid->aMap;
    pRoom->pCollisionGrid = pGrid;
    auto* pDrlg = Zeroed<D2DrlgStrc>();
    auto* pRoomEx = Zeroed<D2RoomExStrc>();
    auto* pLevel = Zeroed<D2DrlgLevelStrc>();
    pDrlg->nActNo = 0;
    pDrlg->pAct = pAct;
    pDrlg->pLevel = pLevel;
    pLevel->pDrlg = pDrlg;
    pLevel->eD2LevelId = (eD2LevelId)2;
    pLevel->pRoomExFirst = pRoomEx;
    pRoomEx->pLevel = pLevel;
    pRoomEx->sCoords.WorldPosition.x = 0;
    pRoomEx->sCoords.WorldPosition.y = 0;
    pRoomEx->sCoords.WorldSize.x = 200;
    pRoomEx->sCoords.WorldSize.y = 200;
    pRoom->pRoomEx = pRoomEx;
    pAct->pDrlg = pDrlg;

    auto& t = D2Common::DATATBLS::MonsterTbls::sgtDataTable;

    t.nTxtItemStatCostSize = kWorldStats;
    t.pTxtItemStatCost = Zeroed<D2ItemStatCostTxt>(kWorldStats);
    for (int i = 0; i < kWorldStats; i++) {
        D2ItemStatCostTxt& r = t.pTxtItemStatCost[i];
        r.stat = (uint16_t)i;
        const uint8_t nParamBits = i % 5 == 0 || i == 151 ? 16 : 0;
        const auto* pSent = std::find_if(std::begin(kSentAs), std::end(kSentAs), [&](const SentAs& s) { return i >= s.nFirst && i <= s.nLast; });
        const SentAs sSent = pSent != std::end(kSentAs) ? *pSent : SentAs{i, i, (uint8_t)(1 + i % 32), nParamBits, i % 3 == 0};
        r.sendBits = sSent.nBits;
        r.sendParamBits = sSent.nParamBits;
        r.aItemStatFlags[0] = sSent.bSigned ? 2 : 0;
        r.saveBits[0] = 8;
        r.saveParamBits = nParamBits;
        r.encode = i == 97 ? 1 : i == 195 ? 2 : 0;
    }

    t.nTxtStatesSize = kWorldStates;
    t.pTxtStates = Zeroed<D2StatesTxt>(kWorldStates);
    for (int i = 0; i < kWorldStates; i++) {
        D2StatesTxt& s = t.pTxtStates[i];
        s.state = (short)i;
        s.overlay[0] = s.overlay[1] = s.overlay[2] = s.overlay[3] = s.pgsvoverlay = s.castoverlay = s.removerlay = -1;
        s.onsound = s.offsound = s.cltevent = -1;
        s.nooverlays = 1;
        s.setfunc = 0;
    }
    t.pTxtStates[142].setfunc = 5;

    t.nTxtMonStatsSize = kWorldMonsters;
    t.pTxtMonStats = Zeroed<D2MonStatsTxt>(kWorldMonsters);
    t.nTxtMonStatsExSize = kWorldLooks;
    t.pTxtMonStatsEx = Zeroed<D2MonStats2Txt>(kWorldLooks);
    for (int i = 0; i < kWorldMonsters; i++) {
        t.pTxtMonStats[i].Id = (short)i;
        t.pTxtMonStats[i].MonStatsEx = (short)(i % kWorldLooks);
    }
    for (int i = 0; i < kWorldLooks; i++) {
        t.pTxtMonStatsEx[i].Id = (short)i;
        for (int c = 0; c < 16; c++) {
            t.pTxtMonStatsEx[i].aComponents[c] = i != 53 ? (uint8_t)((i + c) % 9) : c == 1 ? 1 : c == 5 ? 6 : 0;
        }
    }
    for (int c = 0; c < 16; c++) {
        t.pTxtMonStatsEx[1207].aComponents[c] = c < 10 && c != 6;
    }

    t.nTxtSkillsCount = kWorldSkills;
    t.pTxtSkills = Zeroed<D2SkillsTxt>(kWorldSkills);
    for (int i = 0; i < kWorldSkills; i++) {
        t.pTxtSkills[i].skill = (short)i;
        t.pTxtSkills[i].anim = (char)(i % 20);
        t.pTxtSkills[i].monanim = 4;
        for (int k = 0; k < 4; k++) {
            t.pTxtSkills[i].cltmissile[k] = -1;
        }
        t.pTxtSkills[i].ItemCastOverlay = -1;
        t.pTxtSkills[i].ItemCastSound = -1;
        t.pTxtSkills[i].dosound = -1;
        t.pTxtSkills[i].tgtsound = -1;
        t.pTxtSkills[i].tgtoverlay = -1;
        if (i % 7 == 0) {
            t.pTxtSkills[i].aFlagBytes[0] |= 4;
        }
        if (i % 2 == 0) {
            t.pTxtSkills[i].aFlagBytes[4] |= 4;
        }
    }
    t.pTxtSkills[27].srvdofunc = 0x4c;
    t.pTxtSkills[31].anim = -1;

    t.nTxtMissilesSize = kWorldMissiles;
    t.pTxtMissiles = Zeroed<D2MissilesTxt>(kWorldMissiles);

    D2Common::DATATBLS::ObjectTbls::nTxtObjectsSize = kWorldObjects;
    D2Common::DATATBLS::ObjectTbls::sgpTxtObjects = Zeroed<D2ObjectsTxt>(kWorldObjects);
    for (int i = 0; i < kWorldObjects; i++) {
        for (int m = 0; m < 8; m++) {
            D2Common::DATATBLS::ObjectTbls::sgpTxtObjects[i].Mode[m] = 1;
        }
    }

    t.nTxtOverlaySize = kWorldOverlays;
    t.pTxtOverlay = Zeroed<D2OverlayTxt>(kWorldOverlays);

    t.nTxtPetTypeSize = kWorldPets;
    t.pTxtPetType = Zeroed<D2PetTypeTxt>(kWorldPets);

    t.nTxtSuperUniquesSize = kWorldSuperUniques;
    t.pTxtSuperUniques = Zeroed<D2SuperUniquesTxt>(kWorldSuperUniques);

    t.nTxtDifficultyLevelsSize = 3;
    t.pTxtDifficultyLevels = Zeroed<D2DifficultyLevelsTxt>(3);
    t.nTxtSoundsSize = kWorldSounds;
    t.nTxtCharStatsSize = kWorldClasses;
    t.pTxtCharStats = (D2CharStatsTxt*)calloc(kWorldClasses, 0xc4);
    t.nTxtLevelsSize = kWorldLevels;
    t.pTxtLevels = Zeroed<D2LevelsTxt>(kWorldLevels);
    for (int i = 0; i < kWorldLevels; i++) {
        t.pTxtLevels[i].Waypoint = 0xff;
    }
    D2Client::Waypoint::pWaypoint = Zeroed<D2WaypointStrc>();

    t.pTxtExperience = Zeroed<D2ExperienceTxt>(kWorldMaxLevel + 3) + 1;
    for (int cls = 0; cls < kWorldClasses; cls++) {
        t.pTxtExperience[-1].Class[cls] = 0x55;
        t.pTxtExperience[0].Class[cls] = kWorldMaxLevel;
    }

    D2Client::UI::npcmenu::gNpcMenuState.pBitBuffer = D2Common::QuestRecord::CreateBitBuffer(nullptr);
    D2Client::UI::npcmenu::gNpcMenuState.pGameQuestRecord = D2Common::QuestRecord::CreateBitBuffer(nullptr);
    D2Client::ClientModeInGame::D2IniData_client = Zeroed<D2IniConfigStrc>();
    D2Client::ClientModeInGame::D2IniData_client->bNOSOUND = 1;
    auto* pCursorDc6 = Zeroed<DC6>();
    pCursorDc6->nVersion = 6;
    pCursorDc6->nDirections = 1;
    pCursorDc6->nFrames = 9;
    D2Client::Cursor::pCursorsDC6[6] = pCursorDc6;
    static const uint16_t kStubText[] = {'x', 0};
    g_pwszText = kStubText;
    g_nTextOf = -1;
}

D2UnitStrc* MakeUnitAt(eD2UnitType eType, uint32_t nGuid, int nClassId, int nX, int nY) {
    auto* p = Zeroed<D2UnitStrc>();
    p->eUnitType = eType;
    p->nUnitGUID = nGuid;
    p->nClassId = nClassId;
    D2RoomStrc* pRoom = D2Client::GAME::Game::sgpDrlgAct->pRoom;
    if (eType == UNIT_PLAYER || eType == UNIT_MONSTER) {
        p->eAnimMode.eMonsterMode = eD2MonsterAnimMode_ns::Neutral;
        auto* pDyn = Zeroed<D2DynamicPathStrc>();
        pDyn->pOwner = p;
        pDyn->pRoom = pRoom;
        pDyn->nUnitSize = 1;
        pDyn->nCollisionPattern = 1;
        pDyn->dwVelocity = 0x800;
        pDyn->ePathType = PATHTYPE_STRAIGHT;
        pDyn->nDistMax = 73;
        pDyn->nIdaStarVariable = 70;
        pDyn->Coords.tFixed.x = (nX << 16) + 0x8000;
        pDyn->Coords.tFixed.y = (nY << 16) + 0x8000;
        p->pPath.pDynamicPath = pDyn;
    } else {
        auto* pStat = Zeroed<D2StaticPathStrc>();
        pStat->pRoom = pRoom;
        pStat->nPosX = nX;
        pStat->nPosY = nY;
        p->pPath.pStaticPath = pStat;
    }
    if (eType == UNIT_PLAYER) {
        p->pInventory = D2Common::INVENTORY::Inventory::CreatePlayerInventory(nullptr, p);
        p->pUnitData.pUnitDataPlayer = Zeroed<D2UnitDataPlayerStrc>();
    } else if (eType == UNIT_MONSTER) {
        p->pUnitData.pUnitDataMonster = Zeroed<D2UnitDataMonsterStrc>();
    } else if (eType == UNIT_OBJECT) {
        p->pUnitData.pUnitDataObject = Zeroed<D2UnitDataObjectStrc>();
        p->pUnitData.pUnitDataObject->pTxtObjectsLine = &D2Common::DATATBLS::ObjectTbls::sgpTxtObjects[nClassId];
    } else if (eType == UNIT_ITEM) {
        Items::CreateDataItem(nullptr, p);
    }
    p->pGfxInfo = (D2GfxInfoStrc*)Fog::Memory::AllocClientMemory(sizeof(D2GfxInfoStrc), (char*)__FILE__, __LINE__, 0);
    memset(p->pGfxInfo, 0, sizeof(D2GfxInfoStrc));
    p->pSkillsList = Zeroed<D2SkillListStrc>();
    StatsEx::AllocStatListEx(p, 0, nullptr, nullptr);
    p->pListNext = CUnit::ServerSideUnitHashTables[eType][nGuid & 0x7f];
    CUnit::ServerSideUnitHashTables[eType][nGuid & 0x7f] = p;
    return p;
}

void InstallWorldUnitsIntoAct() {
    memset(CUnit::ServerSideUnitHashTables, 0, sizeof(CUnit::ServerSideUnitHashTables));
    memset(CUnit::ClientSideUnitHashTables, 0, sizeof(CUnit::ClientSideUnitHashTables));
    CUnit::pPlayerUnit = nullptr;
    // A skill of the item, and a shrine without anything but a sound.
    D2Common::Skills::AddOrRemoveItemSkill(MakeUnitAt(UNIT_PLAYER, kOwnGuid, 0, 100, 100), kItemGuid, (eD2Skills)357, 1, 1, 0);
    static D2ShrinesTxt s_tShrine = {1};
    MakeUnitAt(UNIT_PLAYER, kPeerGuid, 2, 108, 100);
    g_pMonster = MakeUnitAt(UNIT_MONSTER, kMonGuid, 0, 120, 120);
    MakeUnitAt(UNIT_MONSTER, 15, 11, 100, 100);
    MakeUnitAt(UNIT_OBJECT, kObjGuid, 0x3b, 110, 105)->pUnitData.pUnitDataObject->pTxtShrinesLine = &s_tShrine;
    MakeUnitAt(UNIT_ITEM, kItemGuid, 0, 100, 100);
}

void SetupWorldUnits() {
    D2Client::GAME::Game::sgpDrlgAct = g_pSavedAct;
    D2Client::GAME::Game::ServerLoadingComplete = 0;
    D2CLIENT_ExitVar3 = 0;
    InstallWorldUnitsIntoAct();
    D2Net::SRC::RealmLink::SetActive(true);
    HostMessages::Reset();
    g_sFault.clear();
}

void SetupPreGame() {
    memset(CUnit::ServerSideUnitHashTables, 0, sizeof(CUnit::ServerSideUnitHashTables));
    memset(CUnit::ClientSideUnitHashTables, 0, sizeof(CUnit::ClientSideUnitHashTables));
    CUnit::pPlayerUnit = nullptr;
    g_pMonster = nullptr;
    D2Client::GAME::Game::sgpDrlgAct = nullptr;
    D2Client::GAME::Game::ServerLoadingComplete = 0;
    D2CLIENT_ExitVar3 = 0;
    D2Net::SRC::RealmLink::SetActive(true);
    HostMessages::Reset();
    g_sFault.clear();
}

bool PlayOne(const std::vector<uint8_t>& msg, std::string& sError) {
    if (msg.empty() || msg.size() > 512) {
        sError = "bad message length";
        return false;
    }
    ResetCaptures();
    std::vector<uint8_t> aBuf(512, 0);
    memcpy(aBuf.data(), msg.data(), msg.size());
    int nSized = 0;
    D2Net::Game::Server::GetIncomingPacketSizeFromTableAndVariableSize((char*)aBuf.data(), (int)aBuf.size(), &nSized);
    if (nSized != (int)msg.size()) {
        sError = "D2Net sizer returned " + std::to_string(nSized) + ", expected " + std::to_string(msg.size());
        return false;
    }
    if (msg[0] < 0xaf) {
        if (!HostMessages::Accepts(aBuf.data())) {
            const char* sz = HostMessages::StoppedBy();
            sError = std::string("HostMessages::Accepts refused: ") + (sz ? sz : "unknown");
            return false;
        }
        SCmd::D2GSPacketHandleTo0xAF((char*)aBuf.data(), (uint32_t)msg.size());
        if (!HostMessages::Stopped()) {
            for (int t = 0; t < 3; t++) {
                for (int b = 0; b < 128; b++) {
                    for (D2UnitStrc* p = CUnit::ServerSideUnitHashTables[t][b]; p; p = p->pListNext) {
                        g_pDispatched = p;
                        SCmd::ProcessIncomingPacketBuffer(p);
                        g_pDispatched = nullptr;
                        if (HostMessages::Stopped()) {
                            break;
                        }
                    }
                }
            }
        }
    } else {
        Note(Call::Connection, {msg[0], msg[1]});
        SCmd::SCmdConnectionState(aBuf.data(), (uint32_t)msg.size());
    }
    if (HostMessages::Stopped()) {
        const char* sz = HostMessages::StoppedBy();
        sError = std::string("SCmd faulted: ") + (sz ? sz : "unknown");
        return false;
    }
    return true;
}

// What can be read from the engine, with the numbers of `Is` in recording.rs.
enum class Is { Exists = 1, Class, Stat, State, StateStats, StateStat, Level, Charges, LeftHand, RightHand, CurrentSkill, Target, CastX, CastY, Overlay, SpawnClass, PortalArea, OwnerType, Owner, PartyArea, PartyLife, PortalFrom, PortalTo, PetKind, Difficulty, Expansion, Loaded, Left, MissileOwnerType, MissileOwner, LeftItem, Name, X, Y, MissileRange, MissilePierce, Argument = 64 };
const char* const kIsNames[] = {"", "exists", "class", "stat", "state", "number of stats in state", "state and stat", "level of skill", "charges of skill", "skill in the left hand", "skill in the right hand", "current skill", "target", "x of the cast", "y of the cast", "overlay", "class it spawns", "portal area", "type of the owner", "owner", "party area", "party life", "portal", "portal at the other end", "kind of pet", "difficulty", "expansion", "loaded", "left the game", "type of the missile's owner", "owner of the missile", "item of the skill in the left hand", "name", "x", "y", "range of the missile", "pierce of the missile"};

constexpr uint8_t kRoster = 6;
constexpr uint8_t kPets = 7;
constexpr uint8_t kNobody = 0xff;

enum class Kind : uint8_t { Nothing, NoFault, Facts, FromEngine };

struct Fact {
    uint8_t nWhat = 0;
    uint16_t aAt[3] = {};
    int32_t nValue = 0;
};

struct Step {
    uint8_t nId = 0;
    Kind eKind = Kind::Nothing;
    uint8_t nUnitType = 0;
    uint32_t nGuid = 0;
    std::string sStopped;
    std::vector<std::vector<uint8_t>> aFrames;
    std::vector<Fact> aFacts;
};

struct Pinned {
    uint8_t nId;
    char cKind;
    uint8_t nUnitType;
    uint32_t nGuid;
    uint32_t nFacts;
};

// Every message in its order: id, kind (n nothing, - no fault, a arguments, s state, c from the engine), unit, and a sum of what is compared.
constexpr Pinned kManifest[] = {
    {0xAF, 'a', 255, 0, 0x545352fb}, {0xAF, 'n', 255, 0, 0x00000000}, {0x00, '-', 255, 0, 0x00000000}, {0x01, 's', 255, 0, 0x6a4c0e4e}, {0x03, 'a', 255, 0, 0xa30f6786},
    {0x02, '-', 255, 0, 0x00000000}, {0x0B, '-', 0, 1, 0x00000000}, {0x07, 'a', 255, 0, 0xa343fd66}, {0x04, '-', 255, 0, 0x00000000}, {0x5B, 's', 6, 1, 0xf15b217f},
    {0x5B, 's', 6, 2, 0xa5562cad}, {0x59, 's', 0, 429, 0x0a127747}, {0xAC, 's', 1, 11, 0xcdc78b14}, {0xAC, 's', 1, 12, 0x48b0b381}, {0xAC, 's', 1, 13, 0x88d72300},
    {0xAC, 's', 1, 17, 0xd40c9b45}, {0xAC, 's', 1, 18, 0x8894d25d}, {0xAC, 'n', 255, 0, 0x00000000}, {0xAC, 's', 1, 16, 0x18c1d571}, {0x51, 's', 2, 21, 0x1990cec8},
    {0x51, 's', 2, 24, 0xd79d32d5}, {0x51, 's', 2, 22, 0x3a20e392}, {0x51, 'n', 255, 0, 0x00000000}, {0x0E, 'n', 255, 0, 0x00000000}, {0x60, 'n', 255, 0, 0x00000000},
    {0x82, 'n', 255, 0, 0x00000000}, {0x82, 'n', 255, 0, 0x00000000}, {0x82, 's', 6, 1, 0x093514e1}, {0x7A, 's', 7, 40, 0x58474ad5}, {0x7A, 's', 7, 41, 0xccc4034c},
    {0x7A, 's', 7, 42, 0x6ead02e3}, {0x81, 's', 7, 43, 0x002b1af2}, {0x81, 's', 7, 44, 0x6ead02e3}, {0x7A, 's', 7, 41, 0xe7c3e5e4}, {0x7A, 's', 7, 42, 0xe7c3e5e4},
    {0x09, 's', 5, 50, 0x0dc6604d}, {0x0C, '-', 1, 10, 0x00000000}, {0x0D, '-', 0, 2, 0x00000000}, {0x0E, '-', 2, 20, 0x00000000}, {0x0F, '-', 0, 2, 0x00000000},
    {0x10, '-', 0, 2, 0x00000000}, {0x11, 's', 1, 10, 0x325141d2}, {0x11, 's', 1, 10, 0x221d10c8}, {0x11, 'n', 255, 0, 0x00000000}, {0x15, '-', 1, 10, 0x00000000},
    {0x16, '-', 1, 10, 0x00000000}, {0x18, '-', 0, 1, 0x00000000}, {0x19, 's', 0, 1, 0x6f8742c2}, {0x1A, 's', 0, 1, 0x4fc91d11}, {0x1B, 's', 0, 1, 0x63ebcecf},
    {0x1C, 's', 0, 1, 0xc2d640df}, {0x1D, 's', 0, 1, 0x2405ac4c}, {0x1E, 's', 0, 1, 0xee9dd238}, {0x1F, 's', 0, 1, 0x3d1d300a}, {0x20, 's', 0, 2, 0x1f7fda26},
    {0x1D, 's', 0, 1, 0xba35157a}, {0x1E, 's', 0, 1, 0xb4e10eae}, {0x1F, 's', 0, 1, 0x311dd21b}, {0x20, 's', 0, 2, 0x2be44cef}, {0x1D, 'n', 255, 0, 0x00000000},
    {0x1D, 'n', 255, 0, 0x00000000}, {0x21, 's', 0, 1, 0x10b1ee69}, {0x22, 's', 0, 1, 0x467d34a8}, {0x23, 's', 0, 1, 0x698f1821}, {0x21, 's', 0, 1, 0x656cb8f8},
    {0x22, 's', 0, 1, 0x2add9621}, {0x23, 's', 0, 1, 0x63e89b10}, {0x21, 'n', 255, 0, 0x00000000}, {0x22, 'n', 255, 0, 0x00000000}, {0x23, 's', 0, 1, 0xb59915c7},
    {0x21, 'n', 255, 0, 0x00000000}, {0x22, 'n', 255, 0, 0x00000000}, {0x23, 's', 0, 1, 0xb59915c7}, {0x21, 's', 0, 1, 0xe5528539}, {0x21, 's', 0, 1, 0x38b06d4a},
    {0x26, '-', 255, 0, 0x00000000}, {0x28, 'a', 255, 0, 0x52392a68}, {0x27, '-', 1, 10, 0x00000000}, {0x28, 'a', 1, 10, 0x8cd31d23}, {0x30, 'c', 1, 10, 0xb06deec7},
    {0x28, 'a', 255, 0, 0xea43140c}, {0x28, 'a', 255, 0, 0x6e2a4bf2}, {0x29, '-', 255, 0, 0x00000000}, {0x2A, '-', 255, 0, 0x00000000}, {0x2C, '-', 1, 10, 0x00000000},
    {0x3E, 'a', 4, 30, 0xc8bf7cf3}, {0x3E, 'a', 4, 30, 0xc076bc57}, {0x3E, 'a', 4, 30, 0x2feba894}, {0x3E, 'n', 255, 0, 0x00000000}, {0x3F, 'a', 4, 30, 0xecef86b9},
    {0x3F, 'a', 4, 30, 0x4ea5078d}, {0x3F, 'a', 4, 30, 0xbca22af3}, {0x42, '-', 0, 1, 0x00000000}, {0x47, '-', 0, 1, 0x00000000}, {0x48, '-', 0, 1, 0x00000000},
    {0x4C, 's', 1, 10, 0x1549467f}, {0x4D, 's', 1, 10, 0xae14b6e7}, {0x4C, 's', 1, 10, 0x1a6ffd44}, {0x4D, 's', 1, 10, 0x34b0bf2b}, {0x4C, 's', 1, 15, 0xc9b36c3c},
    {0x4D, 's', 1, 15, 0xcd3c1667}, {0x4C, 'n', 255, 0, 0x00000000}, {0x4D, 'n', 255, 0, 0x00000000}, {0x4C, 'n', 255, 0, 0x00000000}, {0x4D, 'n', 255, 0, 0x00000000},
    {0x4D, 'a', 2, 20, 0x249b3728}, {0x99, 'a', 1, 10, 0x7666695a}, {0x9A, 'a', 1, 10, 0xcf41a56a}, {0x99, 'a', 1, 10, 0x9b5f6e80}, {0x9A, 'a', 1, 10, 0xbdb31330},
    {0x99, 'n', 255, 0, 0x00000000}, {0x9A, 'n', 255, 0, 0x00000000}, {0xA3, 'a', 1, 10, 0x4736efdc}, {0xA5, 'a', 1, 10, 0x6015973d}, {0x7B, 'a', 255, 0, 0xced5d027},
    {0xA3, 'n', 255, 0, 0x00000000}, {0xA5, 'n', 255, 0, 0x00000000}, {0x7B, 'a', 255, 0, 0xc95eef32}, {0xA3, 'n', 255, 0, 0x00000000}, {0xA5, 'n', 255, 0, 0x00000000},
    {0x7B, 'a', 255, 0, 0xc95eef32}, {0x94, 's', 0, 1, 0xa7c926fb}, {0x94, 'n', 255, 0, 0x00000000}, {0x4E, '-', 255, 0, 0x00000000}, {0x4F, '-', 255, 0, 0x00000000},
    {0x50, '-', 255, 0, 0x00000000}, {0x52, '-', 255, 0, 0x00000000}, {0x53, '-', 255, 0, 0x00000000}, {0x57, '-', 1, 10, 0x00000000}, {0x58, '-', 255, 0, 0x00000000},
    {0x5A, 'a', 255, 0, 0x55ebc312}, {0x5A, 'a', 255, 0, 0x9e3eb253}, {0x5A, 'a', 255, 0, 0x81f62080}, {0x5A, 'a', 255, 0, 0xb2595070}, {0x5A, 'a', 255, 0, 0xf9160209},
    {0x5A, 'a', 255, 0, 0x81f62080}, {0x5A, 'a', 255, 0, 0x3f07a0c4}, {0x5A, 'a', 255, 0, 0x8fedba49}, {0x5A, 'n', 255, 0, 0x00000000}, {0x5D, 'a', 255, 0, 0x03b266f3},
    {0x5D, 'a', 255, 0, 0xec8b7cf2}, {0x5D, 'n', 255, 0, 0x00000000}, {0x5E, '-', 255, 0, 0x00000000}, {0x5F, '-', 255, 0, 0x00000000}, {0x60, 's', 2, 20, 0xbc44c346},
    {0x60, 'n', 255, 0, 0x00000000}, {0x61, '-', 255, 0, 0x00000000}, {0x62, '-', 1, 10, 0x00000000}, {0x63, '-', 255, 0, 0x00000000}, {0x65, '-', 6, 1, 0x00000000},
    {0x67, '-', 1, 10, 0x00000000}, {0x68, '-', 1, 10, 0x00000000}, {0x69, '-', 1, 10, 0x00000000}, {0x6A, '-', 1, 10, 0x00000000}, {0x6B, '-', 1, 10, 0x00000000},
    {0x6C, '-', 1, 10, 0x00000000}, {0x6D, '-', 1, 10, 0x00000000}, {0x73, 's', 0, 1, 0x45abab9b}, {0x73, 's', 0, 1, 0x49baa7a5}, {0x73, 's', 0, 1, 0x1d64d026},
    {0x73, 's', 0, 1, 0xacea663a}, {0x73, 'n', 255, 0, 0x00000000}, {0x98, 's', 1, 10, 0xa21e92cd}, {0x98, 's', 1, 10, 0xea443540}, {0x98, 's', 1, 10, 0xf77805d3},
    {0x98, 'n', 255, 0, 0x00000000}, {0xA4, 'a', 255, 0, 0x97304d35}, {0xA4, 'a', 255, 0, 0xd56c4ba8}, {0xA4, 'n', 255, 0, 0x00000000}, {0x9E, 's', 1, 10, 0x54197f94},
    {0x9F, 's', 1, 10, 0x7042210b}, {0xA0, 's', 1, 10, 0x8ddf76ef}, {0xA1, 's', 1, 10, 0xda1bebae}, {0xA2, 's', 1, 10, 0xb7620eeb}, {0x9E, 'n', 255, 0, 0x00000000},
    {0x9F, 'n', 255, 0, 0x00000000}, {0xA0, 'n', 255, 0, 0x00000000}, {0xA1, 'n', 255, 0, 0x00000000}, {0xA2, 'n', 255, 0, 0x00000000}, {0x74, '-', 255, 0, 0x00000000},
    {0x75, '-', 6, 2, 0x00000000}, {0x76, '-', 0, 2, 0x00000000}, {0x77, '-', 255, 0, 0x00000000}, {0x78, '-', 255, 0, 0x00000000}, {0x79, '-', 255, 0, 0x00000000},
    {0x7C, '-', 4, 30, 0x00000000}, {0x7D, '-', 0, 1, 0x00000000}, {0x7E, 'a', 255, 0, 0x606a2d80}, {0x7F, 's', 6, 2, 0xc1e2fc8b}, {0x7F, 's', 6, 2, 0x5c836ba0},
    {0x89, '-', 255, 0, 0x00000000}, {0x8A, '-', 1, 10, 0x00000000}, {0x8B, '-', 6, 2, 0x00000000}, {0x8C, '-', 6, 2, 0x00000000}, {0x8D, '-', 6, 2, 0x00000000},
    {0x8E, '-', 255, 0, 0x00000000}, {0x8F, '-', 255, 0, 0x00000000}, {0x90, '-', 6, 2, 0x00000000}, {0x91, '-', 255, 0, 0x00000000}, {0x92, '-', 0, 2, 0x00000000},
    {0x95, '-', 0, 1, 0x00000000}, {0x96, '-', 0, 1, 0x00000000}, {0x97, '-', 255, 0, 0x00000000}, {0x9B, '-', 255, 0, 0x00000000}, {0xA7, 's', 1, 10, 0xa6cdc591},
    {0xA9, 's', 1, 10, 0x80cb4b28}, {0xA8, 's', 1, 10, 0xb1093efc}, {0xA8, 's', 1, 10, 0x1d226543}, {0xA8, 's', 1, 10, 0x56d39736}, {0xA7, 's', 1, 10, 0x066eca5e},
    {0xA8, 's', 1, 10, 0xc72c1166}, {0xA9, 's', 1, 10, 0x2c7144c7}, {0xA7, 'n', 255, 0, 0x00000000}, {0xA8, 's', 0, 1, 0x1feebeca}, {0xA8, 's', 1, 10, 0xaf67858c},
    {0xA7, 's', 1, 10, 0xe2652545}, {0xA8, 's', 1, 10, 0x88e70e70}, {0xAA, 's', 0, 2, 0x9eb41634}, {0xAA, 's', 0, 2, 0x00f722f5}, {0xAA, 's', 0, 2, 0xf3bdd866},
    {0xAB, '-', 1, 10, 0x00000000}, {0x0A, 's', 1, 12, 0xe7c3e5e4}, {0x0A, 'n', 255, 0, 0x00000000}, {0x5C, 's', 6, 2, 0xe7c3e5e4}, {0x08, 'a', 255, 0, 0x92530259},
    {0x05, 's', 255, 0, 0xe58d3fce}, {0x06, 's', 255, 0, 0x04e40cb8},
};
// Ids compared by the engine's state, by the arguments of its functions, and only played without a fault.
constexpr size_t kIdCounts[3] = {41, 17, 63};

template <class... T>
std::string Text(const char* szFormat, T... aValues) {
    char sz[160];
    snprintf(sz, sizeof(sz), szFormat, aValues...);
    return sz;
}

int32_t SkillOf(const D2SkillStrc* p) { return p && p->pRecord ? p->pRecord->skill : -1; }

std::optional<int32_t> UnitFact(Is eWhat, const uint16_t (&aAt)[3], D2UnitStrc* p) {
    D2DynamicPathStrc* pPath = p->eUnitType <= UNIT_MONSTER ? p->pPath.pDynamicPath : nullptr;
    switch (eWhat) {
        case Is::Class: return p->nClassId;
        case Is::Stat: return StatsEx::StatsGetCurrentStat(p, (eD2UnitStat)aAt[0], aAt[1]);
        case Is::State: return StatsEx::GetStateBitFlag(p, (eD2States)aAt[0]) != 0;
        case Is::StateStats:
        case Is::StateStat: {
            D2StatListExStrc* pList = aAt[0] ? StatsEx::GetStatsByState(p, (eD2States)aAt[0]) : StatsEx::GetStatList(p, STATE_none, 0x40);
            if (eWhat == Is::StateStats) {
                return pList ? pList->sStatList.sBaseStats.wStatCount : 0;
            }
            return pList ? std::optional<int32_t>(StatsEx::GetBaseStatValue(pList, (eD2UnitStat)aAt[1], aAt[2])) : std::nullopt;
        }
        case Is::Level:
        case Is::Charges: {
            D2SkillStrc* pSkill = D2Common::Skills::GetSkillByIdAndOwner(p, (eD2Skills)aAt[0], -1);
            return !pSkill ? -1 : eWhat == Is::Level ? pSkill->nLevel : pSkill->nQuantity;
        }
        case Is::LeftHand: return SkillOf(D2Common::Units::GetLeftSkill(p));
        case Is::LeftItem: return D2Common::Units::GetLeftSkill(p) ? D2Common::Units::GetLeftSkill(p)->nOwnerGUID : -2;
        case Is::Name: return FirstFour(p->pUnitData.pUnitDataPlayer->szCharName);
        case Is::X: return pPath ? pPath->Coords.tSubtile.nPosX : -1;
        case Is::Y: return pPath ? pPath->Coords.tSubtile.nPosY : -1;
        case Is::RightHand: return SkillOf(D2Common::Units::GetRightSkill(p));
        case Is::CurrentSkill: return SkillOf(p->pSkillsList->pCurrentSkill);
        case Is::Target: return pPath ? GuidOf(pPath->pTargetUnit) : -1;
        case Is::CastX: return pPath ? pPath->tTargetCoord.nX : -1;
        case Is::CastY: return pPath ? pPath->tTargetCoord.nY : -1;
        case Is::Overlay: {
            int32_t nTimes = 0;
            for (D2GfxUnknown_0xa8* pOne = p->pGfxInfo ? p->pGfxInfo->pOverlayList : nullptr; pOne; pOne = pOne->pNext) {
                nTimes += (int)pOne->neOverlayId == aAt[0];
            }
            return nTimes;
        }
        case Is::SpawnClass: return p->pUnitData.pUnitDataMonster->nNecroPetGUID;
        case Is::PortalArea: return p->pUnitData.pUnitDataObject->nShrineId;
        case Is::OwnerType: return (int32_t)p->eOwnerType;
        case Is::Owner: return (int32_t)p->nOwnerGUID;
        default: return std::nullopt;
    }
}

bool UnitExists(uint8_t nType, uint32_t nGuid) {
    switch (nType) {
        case kNobody: return true;
        case kRoster: return D2Client::GAME::Roster::GetRosterByGUID((int32_t)nGuid) != nullptr;
        case kPets: return D2Client::GAME::RosterPets::FindRosterPet((int32_t)nGuid) != nullptr;
        default: return CUnit::UnitGetFromId((int32_t)nGuid, (eD2UnitType)nType) != nullptr;
    }
}

std::optional<int32_t> Read(const Fact& f, const Step& s) {
    const Is eWhat = (Is)f.nWhat;
    switch (eWhat) {
        case Is::Argument: {
            const auto pCalled = std::find_if(g_aCalls.begin(), g_aCalls.end(), [&](const Called& c) { return (uint16_t)c.eCall == f.aAt[0]; });
            const bool bOnce = pCalled != g_aCalls.end() && Calls(pCalled->eCall) == 1 && f.aAt[1] < pCalled->aArgs.size();
            return bOnce ? std::optional<int32_t>(pCalled->aArgs[f.aAt[1]]) : std::nullopt;
        }
        case Is::Exists: return UnitExists(s.nUnitType, s.nGuid);
        case Is::Difficulty: return D2Client::GAME::Game::GetDificulity();
        case Is::Expansion: return D2Client::GAME::Game::CheckExpansion() != 0;
        case Is::Loaded: return D2Client::GAME::Game::ServerLoadingComplete;
        case Is::Left: return D2CLIENT_ExitVar3 != 0;
        case Is::MissileOwnerType: return g_pMissile ? std::optional<int32_t>((int32_t)g_pMissile->eOwnerType) : std::nullopt;
        case Is::MissileRange: return D2Common::Units::Missile::GetCurrentFrame(g_pMissile);
        case Is::MissilePierce: return g_pMissile ? StatsEx::StatsGetCurrentStat(g_pMissile, UNITSTAT_pierce_idx, 0) : -1;
        case Is::MissileOwner: return g_pMissile ? std::optional<int32_t>((int32_t)g_pMissile->nOwnerGUID) : std::nullopt;
        default: break;
    }
    if (!UnitExists(s.nUnitType, s.nGuid) || s.nUnitType == kNobody) {
        return std::nullopt;
    }
    if (s.nUnitType == kRoster) {
        const D2RosterStrc* p = D2Client::GAME::Roster::GetRosterByGUID((int32_t)s.nGuid);
        switch (eWhat) {
            case Is::Class: return p->nCharType;
            case Is::PartyArea: return (int32_t)p->eLevelId;
            case Is::PartyLife: return p->nHpPercent;
            case Is::PortalFrom: return p->nPortalGUID1;
            case Is::PortalTo: return (int32_t)p->nPortalGUID2;
            default: return std::nullopt;
        }
    }
    if (s.nUnitType == kPets) {
        const D2RosterPetStrc* p = D2Client::GAME::RosterPets::FindRosterPet((int32_t)s.nGuid);
        switch (eWhat) {
            case Is::Class: return p->nRosterClass;
            case Is::PetKind: return p->nSkillID;
            case Is::Owner: return p->nOwnerGUID;
            default: return std::nullopt;
        }
    }
    return UnitFact(eWhat, f.aAt, CUnit::UnitGetFromId((int32_t)s.nGuid, (eD2UnitType)s.nUnitType));
}

std::string NameOf(const Fact& f) {
    if (f.nWhat == (uint8_t)Is::Argument) {
        const char* szCall = f.aAt[0] < std::size(kCallNames) ? kCallNames[f.aAt[0]] : "?";
        return std::string(szCall) + " argument " + std::to_string(f.aAt[1]);
    }
    std::string s = f.nWhat < std::size(kIsNames) ? kIsNames[f.nWhat] : "?";
    const Is eWhat = (Is)f.nWhat;
    const int nPlaces = eWhat == Is::StateStat ? 3 : eWhat == Is::Stat ? 2 : eWhat == Is::State || eWhat == Is::StateStats || eWhat == Is::Level || eWhat == Is::Charges || eWhat == Is::Overlay ? 1 : 0;
    for (int i = 0; i < nPlaces; i++) {
        s += (i ? "/" : " ") + std::to_string(f.aAt[i]);
    }
    return s;
}

// The first fact that is not so, or nothing.
std::string FirstDifference(const Step& s) {
    for (const Fact& f : s.aFacts) {
        const std::optional<int32_t> nGot = Read(f, s);
        if (nGot != f.nValue) {
            std::string sGot = nGot ? std::to_string(*nGot) : "not there";
            if (f.nWhat == (uint8_t)Is::Argument && !nGot) {
                sGot = "called " + std::to_string(Calls((Call)f.aAt[0])) + " times";
            }
            return NameOf(f) + " = " + sGot + ", expected " + std::to_string(f.nValue);
        }
    }
    return {};
}

char KindOf(const Step& s) {
    if (s.eKind != Kind::Facts) {
        return s.eKind == Kind::Nothing ? 'n' : s.eKind == Kind::NoFault ? '-' : 'c';
    }
    return std::any_of(s.aFacts.begin(), s.aFacts.end(), [](const Fact& f) { return f.nWhat != (uint8_t)Is::Argument; }) ? 's' : 'a';
}

uint32_t SumOf(const std::vector<Fact>& aFacts) {
    uint32_t nSum = 2166136261u;
    const auto Add = [&](uint32_t n) { nSum = (nSum ^ n) * 16777619u; };
    for (const Fact& f : aFacts) {
        for (uint32_t n : {(uint32_t)f.nWhat, (uint32_t)f.aAt[0], (uint32_t)f.aAt[1], (uint32_t)f.aAt[2], (uint32_t)f.nValue}) {
            Add(n & 0xffff);
            Add(n >> 16);
        }
    }
    return aFacts.empty() ? 0 : nSum;
}

// Casts and hands are cleared first, or a message that does nothing could pass on what the one before left.
void ForgetSkills(const Step& s) {
    D2UnitStrc* p = s.nUnitType <= UNIT_MONSTER ? CUnit::UnitGetFromId((int32_t)s.nGuid, (eD2UnitType)s.nUnitType) : nullptr;
    const auto Compares = [&](Is eWhat) { return std::any_of(s.aFacts.begin(), s.aFacts.end(), [&](const Fact& f) { return f.nWhat == (uint8_t)eWhat; }); };
    if (p && Compares(Is::CurrentSkill)) {
        p->pSkillsList->pCurrentSkill = nullptr;
        p->pPath.pDynamicPath->pTargetUnit = nullptr;
        p->pPath.pDynamicPath->tTargetCoord = {};
    }
    if (p && (Compares(Is::LeftHand) || Compares(Is::RightHand))) {
        p->pSkillsList->pLeftSkill = p->pSkillsList->pRightSkill = nullptr;
    }
}

std::string PlayStep(const Step& s) {
    if (!s.sStopped.empty()) {
        return "the translation stopped: " + s.sStopped;
    }
    const size_t nWanted = s.eKind == Kind::Nothing ? 0 : 1;
    if (s.aFrames.size() != nWanted) {
        return std::to_string(s.aFrames.size()) + " messages came out, expected " + std::to_string(nWanted);
    }
    if (nWanted == 0) {
        return {};
    }
    const std::vector<uint8_t>& aFrame = s.aFrames[0];
    if (aFrame.empty() || aFrame[0] != s.nId) {
        return Text("came out as 0x%02X", aFrame.empty() ? 0 : aFrame[0]);
    }
    ForgetSkills(s);
    ResetCaptures();
    const bool bThere = UnitExists(s.nUnitType, s.nGuid);
    const bool bOldNews = KindOf(s) == 's' && FirstDifference(s).empty();
    std::string sError;
    if (s.eKind == Kind::FromEngine) {
        g_bInHandler = true;
        D2Client::UI::npcmenu::CloseNpcInteraction((int32_t)s.nGuid);
        g_bInHandler = false;
        std::vector<uint8_t> aSent(9);
        for (const Called& c : g_aCalls) {
            if (c.eCall == Call::Send) {
                aSent[0] = (uint8_t)c.aArgs[0];
                memcpy(&aSent[1], &c.aArgs[1], 8);
            }
        }
        if (aSent != aFrame) {
            return "the engine sends other bytes than the translation got";
        }
    } else if (!PlayOne(aFrame, sError)) {
        return sError;
    }
    g_bInHandler = false;
    const std::set<std::pair<int, uint32_t>> sTouched = g_sTouched;
    if (sError = FirstDifference(s); !sError.empty()) {
        return sError;
    }
    if (bOldNews) {
        return "all of it was so before the message";
    }
    const bool bIsThere = UnitExists(s.nUnitType, s.nGuid);
    if (s.nUnitType >= kRoster ? !bThere && !bIsThere : bThere == bIsThere && !sTouched.count({s.nUnitType, s.nGuid})) {
        return "did not reach unit " + std::to_string(s.nUnitType) + "/" + std::to_string(s.nGuid);
    }
    return {};
}

bool LoadRecording(const char* szPath, std::vector<Step>& aSteps) {
    std::ifstream f(szPath, std::ios::binary);
    const auto Get = [&](auto& v) { return (bool)f.read((char*)&v, sizeof(v)); };
    const auto GetAll = [&](auto& v, size_t n) { v.resize(n); return (bool)f.read((char*)v.data(), (std::streamsize)n); };
    char aMagic[4] = {};
    uint32_t nCount = 0;
    if (!Get(aMagic) || memcmp(aMagic, "XWR3", 4) != 0 || !Get(nCount)) {
        return false;
    }
    for (uint32_t i = 0; i < nCount; i++) {
        Step s;
        uint8_t n = 0;
        if (!Get(s.nId) || !Get(s.eKind) || !Get(s.nUnitType) || !Get(s.nGuid) || !Get(n) || !GetAll(s.sStopped, n) || !Get(n)) {
            return false;
        }
        s.aFrames.resize(n);
        for (std::vector<uint8_t>& aFrame : s.aFrames) {
            uint16_t nLength = 0;
            if (!Get(nLength) || !GetAll(aFrame, nLength)) {
                return false;
            }
        }
        if (!Get(n)) {
            return false;
        }
        s.aFacts.resize(n);
        for (Fact& t : s.aFacts) {
            if (!Get(t.nWhat) || !Get(t.aAt) || !Get(t.nValue)) {
                return false;
            }
        }
        aSteps.push_back(std::move(s));
    }
    return f.peek() == std::ifstream::traits_type::eof();
}

int CheckManifest(const std::vector<Step>& aSteps) {
    int nDiffer = aSteps.size() != std::size(kManifest);
    if (nDiffer) {
        fprintf(stderr, "FAIL manifest: %zu messages, expected %zu\n", aSteps.size(), std::size(kManifest));
    }
    for (size_t i = 0; i < std::min(aSteps.size(), std::size(kManifest)); i++) {
        const Step& s = aSteps[i];
        const Pinned& m = kManifest[i];
        std::string sWhy;
        if (s.nId != m.nId) {
            sWhy = Text("is 0x%02X, expected 0x%02X", s.nId, m.nId);
        } else if (KindOf(s) != m.cKind) {
            sWhy = Text("0x%02X has expectation '%c', expected '%c'", s.nId, KindOf(s), m.cKind);
        } else if (s.nUnitType != m.nUnitType || s.nGuid != m.nGuid) {
            sWhy = Text("0x%02X is for unit %u/%u, expected %u/%u", s.nId, s.nUnitType, s.nGuid, m.nUnitType, m.nGuid);
        } else if (SumOf(s.aFacts) != m.nFacts) {
            sWhy = Text("0x%02X compares something else (%zu facts)", s.nId, s.aFacts.size());
        } else {
            continue;
        }
        if (++nDiffer <= 5) {
            fprintf(stderr, "FAIL manifest[%zu]: %s\n", i, sWhy.c_str());
        }
    }
    if (nDiffer > 5) {
        fprintf(stderr, "FAIL manifest: %d differences in all\n", nDiffer);
    }
    return nDiffer;
}

int PlayRecordingFile(const char* szPath) {
    std::vector<Step> aSteps;
    if (!LoadRecording(szPath, aSteps)) {
        fprintf(stderr, "FAIL unreadable recording %s\n", szPath);
        return 1;
    }
    if (getenv("XPLAY_PRINT_MANIFEST")) {
        for (size_t i = 0; i < aSteps.size(); i++) {
            const Step& s = aSteps[i];
            printf("%s{0x%02X, '%c', %u, %u, 0x%08x},%s", i % 5 ? " " : "    ", s.nId, KindOf(s), s.nUnitType, s.nGuid, SumOf(s.aFacts), i % 5 == 4 ? "\n" : "");
        }
        printf("\n");
    }
    int nFailed = CheckManifest(aSteps);
    int nPassed = 0;
    std::set<uint8_t> aIds[3], sSeen;
    SetupPreGame();
    for (const char* szKinds : {"s", "ac", "-"}) {
        std::set<uint8_t>& sIds = aIds[*szKinds == 's' ? 0 : *szKinds == 'a' ? 1 : 2];
        for (const Step& s : aSteps) {
            if (strchr(szKinds, KindOf(s)) && !sSeen.count(s.nId)) {
                sIds.insert(s.nId);
            }
        }
        sSeen.insert(sIds.begin(), sIds.end());
    }
    for (size_t i = 0; i < aSteps.size(); i++) {
        const std::string sError = PlayStep(aSteps[i]);
        if (sError.empty()) {
            nPassed++;
            continue;
        }
        nFailed++;
        fprintf(stderr, "FAIL [%zu] 0x%02X: %s\n", i, aSteps[i].nId, sError.c_str());
        HostMessages::Reset();
        g_sFault.clear();
    }
    printf("%d of %zu messages passed\n", nPassed, aSteps.size());
    const char* const aLabels[3] = {"compared by state", "compared by argument", "only without a fault"};
    for (int i = 0; i < 3; i++) {
        printf("%s (%zu):", aLabels[i], aIds[i].size());
        for (uint8_t nId : aIds[i]) {
            printf(" %02X", nId);
        }
        printf("\n");
        if (aIds[i].size() != kIdCounts[i]) {
            fprintf(stderr, "FAIL ids %s: %zu, expected %zu\n", aLabels[i], aIds[i].size(), kIdCounts[i]);
            nFailed++;
        }
    }
    return nFailed;
}

int NegativeProofs() {
    g_nFailures = 0;
    Case("untranslated native 0x1D (4 bytes) fails D2Net sizer with 'returned 3, expected 4'", Role::None, [] {
        SetupWorldUnits();
        CUnit::pPlayerUnit = CUnit::UnitGetFromId(kOwnGuid, UNIT_PLAYER);
        std::vector<uint8_t> aNative1d = {0x1d, 0x00, 0x00, 0x05};
        std::string sErr;
        Check(!PlayOne(aNative1d, sErr), "untranslated 4-byte 0x1D unexpectedly passed");
        Check(sErr.find("returned 3, expected 4") != std::string::npos, ("wrong reason for 0x1D: " + sErr).c_str());
        printf("    native 0x1D rejected as expected: %s\n", sErr.c_str());
    });
    Case("untranslated native 0xAA (10-bit stat ids) fails SCmd with 'scmd.stats'", Role::None, [] {
        SetupWorldUnits();
        Bits b({0xaa, UNIT_MONSTER, kMonGuid, 0, 0, 0, 0});
        b.Put(2, 8).Put(1, 1).Put(1, 10).Put(0, 11).Put(1, 10).Put(0, 11).Put(1, 10).Put(0, 11).Put(0x3ff, 10).Put(0xff, 8);
        std::vector<uint8_t> aNativeAa = b.Done(6);
        std::string sErr;
        Check(!PlayOne(aNativeAa, sErr), "untranslated 10-bit 0xAA unexpectedly passed");
        Check(sErr.find("scmd.stats") != std::string::npos, ("wrong reason for 0xAA: " + sErr).c_str());
        printf("    native 0xAA rejected as expected: %s\n", sErr.c_str());
    });
    return g_nFailures;
}

std::string Lower(std::string s) {
    for (char& c : s) {
        c = (char)std::tolower((unsigned char)c);
    }
    return s;
}

int32_t LastMissile() {
    const auto p = std::find_if(g_aCalls.rbegin(), g_aCalls.rend(), [](const Called& c) { return c.eCall == Call::CreateMissile; });
    return p == g_aCalls.rend() ? -1 : p->aArgs[0];
}

struct StandInTargets {
    std::vector<int> skills;
    std::vector<int> missiles;
    std::vector<int> monsters;
    std::vector<int> classes;
};

bool LoadMedianMapStandIns(StandInTargets& out) {
    const char* szMap = getenv("XPLAY_MEDIAN_MAP");
#ifdef XPLAY_MEDIAN_MAP_PATH
    if (!szMap || !*szMap) {
        szMap = XPLAY_MEDIAN_MAP_PATH;
    }
#endif
    if (!szMap || !*szMap) {
        return false;
    }
    std::ifstream f(szMap);
    if (!f) {
        return false;
    }
    std::string sTable, sLine;
    std::set<int> sSkills, sMissiles, sMonsters, sClasses;
    while (std::getline(f, sLine)) {
        if (sLine.rfind("table ", 0) == 0) {
            std::istringstream iss(sLine.substr(6));
            iss >> sTable;
        } else if (sLine.rfind("> ", 0) == 0) {
            int nNative = 0, nClassic = 0, nCount = 0;
            std::istringstream iss(sLine.substr(2));
            if (iss >> nNative >> nClassic >> nCount) {
                for (int k = 0; k < nCount; k++) {
                    if (sTable == "skills") {
                        sSkills.insert(nClassic + k);
                    } else if (sTable == "missiles") {
                        sMissiles.insert(nClassic + k);
                    } else if (sTable == "monstats") {
                        sMonsters.insert(nClassic + k);
                    } else if (sTable == "charstats") {
                        sClasses.insert(nClassic + k);
                    }
                }
            }
        }
    }
    out.skills.assign(sSkills.begin(), sSkills.end());
    out.missiles.assign(sMissiles.begin(), sMissiles.end());
    out.monsters.assign(sMonsters.begin(), sMonsters.end());
    out.classes.assign(sClasses.begin(), sClasses.end());
    return !out.skills.empty() && !out.missiles.empty();
}

bool LoadAllRealTables(const char* szClassicDir) {
    const auto ReadTsv = [&](const char* szName, std::map<std::string, size_t>& mHead, std::vector<std::vector<std::string>>& aRows) {
        std::ifstream f(std::string(szClassicDir) + "/" + szName);
        if (!f) {
            return false;
        }
        std::string sLine;
        if (!std::getline(f, sLine)) {
            return false;
        }
        if (!sLine.empty() && sLine.back() == '\r') {
            sLine.pop_back();
        }
        size_t nCol = 0;
        for (size_t i = 0; i <= sLine.size();) {
            size_t j = sLine.find('\t', i);
            if (j == std::string::npos) {
                j = sLine.size();
            }
            mHead.emplace(Lower(sLine.substr(i, j - i)), nCol++);
            i = j + 1;
        }
        while (std::getline(f, sLine)) {
            if (!sLine.empty() && sLine.back() == '\r') {
                sLine.pop_back();
            }
            if (sLine.empty()) {
                continue;
            }
            std::vector<std::string> aFields;
            for (size_t i = 0; i <= sLine.size();) {
                size_t j = sLine.find('\t', i);
                if (j == std::string::npos) {
                    j = sLine.size();
                }
                aFields.push_back(sLine.substr(i, j - i));
                i = j + 1;
            }
            if (!aFields.empty() && aFields[0] == "Expansion") {
                continue;
            }
            aRows.push_back(std::move(aFields));
        }
        return true;
    };
    std::map<std::string, size_t> mPm, mMm, mMs, mSk, mM1, mM2, mIsc, mSt, mObj;
    std::vector<std::vector<std::string>> aPm, aMm, aMs, aSk, aM1, aM2, aIsc, aSt, aObj;
    if (!ReadTsv("plrmode.txt", mPm, aPm) || !ReadTsv("monmode.txt", mMm, aMm) || !ReadTsv("missiles.txt", mMs, aMs) ||
        !ReadTsv("skills.txt", mSk, aSk) || !ReadTsv("monstats.txt", mM1, aM1) || !ReadTsv("monstats2.txt", mM2, aM2) ||
        !ReadTsv("itemstatcost.txt", mIsc, aIsc) || !ReadTsv("states.txt", mSt, aSt) || !ReadTsv("objects.txt", mObj, aObj)) {
        return false;
    }
    const auto Cell = [](const std::vector<std::string>& r, const std::map<std::string, size_t>& m, const char* k) -> std::string {
        auto it = m.find(k);
        return (it != m.end() && it->second < r.size()) ? r[it->second] : "";
    };
    const auto IntCell = [&](const std::vector<std::string>& r, const std::map<std::string, size_t>& m, const char* k) {
        std::string s = Cell(r, m, k);
        return s.empty() ? 0 : atoi(s.c_str());
    };
    std::map<std::string, int> mPlrMode, mMonMode, mMissile, mMon2;
    for (size_t i = 0; i < aPm.size(); i++) {
        mPlrMode.emplace(Lower(Cell(aPm[i], mPm, "code")), (int)i);
    }
    for (size_t i = 0; i < aMm.size(); i++) {
        mMonMode.emplace(Lower(Cell(aMm[i], mMm, "code")), (int)i);
    }
    for (size_t i = 0; i < aMs.size(); i++) {
        mMissile.emplace(Lower(Cell(aMs[i], mMs, "missile")), (int)i);
    }
    for (size_t i = 0; i < aM2.size(); i++) {
        mMon2.emplace(Lower(Cell(aM2[i], mM2, "id")), (int)i);
    }

    auto& t = D2Common::DATATBLS::MonsterTbls::sgtDataTable;
    const size_t nIscLimit = std::min((size_t)t.nTxtItemStatCostSize, aIsc.size());
    for (size_t i = 0; i < nIscLimit; i++) {
        D2ItemStatCostTxt& r = t.pTxtItemStatCost[i];
        r.stat = (uint16_t)i;
        r.sendBits = (uint8_t)IntCell(aIsc[i], mIsc, "send bits");
        r.sendParamBits = (uint8_t)IntCell(aIsc[i], mIsc, "send param bits");
        r.aItemStatFlags[0] = (uint8_t)(IntCell(aIsc[i], mIsc, "signed") ? 2 : 0);
        r.encode = (uint8_t)IntCell(aIsc[i], mIsc, "encode");
        r.valshift = (char)IntCell(aIsc[i], mIsc, "valshift");
        r.saveBits[0] = (uint8_t)IntCell(aIsc[i], mIsc, "save bits");
        r.saveParamBits = IntCell(aIsc[i], mIsc, "save param bits");
    }

    const size_t nStLimit = std::min((size_t)t.nTxtStatesSize, aSt.size());
    for (size_t i = 0; i < nStLimit; i++) {
        D2StatesTxt& s = t.pTxtStates[i];
        s.state = (short)i;
        s.setfunc = (short)IntCell(aSt[i], mSt, "setfunc");
        s.remfunc = (short)IntCell(aSt[i], mSt, "remfunc");
        s.transform = (uint8_t)(IntCell(aSt[i], mSt, "transform") ? 1 : 0);
        s.disguise = (uint8_t)(IntCell(aSt[i], mSt, "disguise") ? 1 : 0);
    }

    const size_t nSkLimit = std::min((size_t)t.nTxtSkillsCount, aSk.size());
    for (size_t i = 0; i < nSkLimit; i++) {
        D2SkillsTxt& r = t.pTxtSkills[i];
        auto itP = mPlrMode.find(Lower(Cell(aSk[i], mSk, "anim")));
        r.anim = itP != mPlrMode.end() ? (char)itP->second : (char)-1;
        auto itM = mMonMode.find(Lower(Cell(aSk[i], mSk, "monanim")));
        r.monanim = itM != mMonMode.end() ? (char)itM->second : (char)-1;
        r.srvdofunc = (short)IntCell(aSk[i], mSk, "srvdofunc");
        r.cltstfunc = (short)IntCell(aSk[i], mSk, "cltstfunc");
        r.cltdofunc = (short)IntCell(aSk[i], mSk, "cltdofunc");
        r.ItemCltEffect = (short)IntCell(aSk[i], mSk, "itemclteffect");
        r.aFlagBytes[0] = (uint8_t)((IntCell(aSk[i], mSk, "lob") ? 2 : 0) | (IntCell(aSk[i], mSk, "progressive") ? 4 : 0));
        r.aFlagBytes[4] = (uint8_t)(IntCell(aSk[i], mSk, "itemcltcheckstart") ? 4 : 0);
        const char* aMCols[4] = {"cltmissile", "cltmissilea", "cltmissileb", "cltmissilec"};
        for (int k = 0; k < 4; k++) {
            auto it = mMissile.find(Lower(Cell(aSk[i], mSk, aMCols[k])));
            r.cltmissile[k] = it != mMissile.end() ? (short)it->second : (short)-1;
        }
    }

    const size_t nMsLimit = std::min((size_t)t.nTxtMissilesSize, aMs.size());
    for (size_t i = 0; i < nMsLimit; i++) {
        D2MissilesTxt& r = t.pTxtMissiles[i];
        const auto MRef = [&](const char* k) -> short {
            auto it = mMissile.find(Lower(Cell(aMs[i], mMs, k)));
            return it != mMissile.end() ? (short)it->second : (short)-1;
        };
        r.Missile = (uint16_t)i;
        r.nCltDoFunc = (short)IntCell(aMs[i], mMs, "pcltdofunc");
        r.nCltHitFunc = (short)IntCell(aMs[i], mMs, "pclthitfunc");
        r.TravelSound = r.HitSound = r.ProgSound = r.ProgOverlay = -1;
        r.ExplosionMissile = MRef("explosionmissile");
        r.CltSubMissile1 = MRef("cltsubmissile1");
        r.CltSubMissile2 = MRef("cltsubmissile2");
        r.CltSubMissile3 = MRef("cltsubmissile3");
        r.CltHitSubMissile1 = MRef("clthitsubmissile1");
        r.CltHitSubMissile2 = MRef("clthitsubmissile2");
        r.CltHitSubMissile3 = MRef("clthitsubmissile3");
        r.CltHitSubMissile4 = MRef("clthitsubmissile4");
        r.CltParam1 = IntCell(aMs[i], mMs, "cltparam1");
        r.CltParam2 = IntCell(aMs[i], mMs, "cltparam2");
        r.CltParam3 = IntCell(aMs[i], mMs, "cltparam3");
        r.CltParam4 = IntCell(aMs[i], mMs, "cltparam4");
        r.CltParam5 = IntCell(aMs[i], mMs, "cltparam5");
        r.cHitPar1 = IntCell(aMs[i], mMs, "chitpar1");
        r.cHitPar2 = IntCell(aMs[i], mMs, "chitpar2");
        r.cHitPar3 = IntCell(aMs[i], mMs, "chitpar3");
        r.Range = (short)IntCell(aMs[i], mMs, "range");
        r.LevRange = (short)IntCell(aMs[i], mMs, "levrange");
        r.Vel = (uint8_t)IntCell(aMs[i], mMs, "vel");
        r.VelLev = (uint8_t)IntCell(aMs[i], mMs, "vellev");
        r.MaxVel = (uint8_t)IntCell(aMs[i], mMs, "maxvel");
        r.Accel = (short)IntCell(aMs[i], mMs, "accel");
        r.InitSteps = (uint8_t)IntCell(aMs[i], mMs, "initsteps");
        r.Activate = (uint8_t)IntCell(aMs[i], mMs, "activate");
        r.LoopAnim = (char)IntCell(aMs[i], mMs, "loopanim");
        r.AnimLen = (uint8_t)IntCell(aMs[i], mMs, "animlen");
        r.AnimSpeed = (uint8_t)IntCell(aMs[i], mMs, "animspeed");
        r.SubLoop = (char)IntCell(aMs[i], mMs, "subloop");
        r.SubStart = (uint8_t)IntCell(aMs[i], mMs, "substart");
        r.SubStop = (uint8_t)IntCell(aMs[i], mMs, "substop");
        r.CollideKill = (char)IntCell(aMs[i], mMs, "collidekill");
        r.AlwaysExplode = (char)IntCell(aMs[i], mMs, "alwaysexplode");
        r.LastCollide = (uint8_t)(IntCell(aMs[i], mMs, "lastcollide") ? 1 : 0);
        r.Explosion = (uint8_t)(IntCell(aMs[i], mMs, "explosion") ? 1 : 0);
        r.Town = (uint8_t)(IntCell(aMs[i], mMs, "town") ? 1 : 0);
    }

    const size_t nM1Limit = std::min((size_t)t.nTxtMonStatsSize, aM1.size());
    for (size_t i = 0; i < nM1Limit; i++) {
        auto it = mMon2.find(Lower(Cell(aM1[i], mM1, "monstatsex")));
        t.pTxtMonStats[i].MonStatsEx = it != mMon2.end() ? (short)it->second : (short)-1;
    }

    const char* aModeCols[16] = {"mdt", "mnu", "mwl", "mgh", "ma1", "ma2", "mbl", "msc", "ms1", "ms2", "ms3", "ms4", "mdd", "mkb", "msq", "mrn"};
    const char* aPartCols[16] = {"hdv", "trv", "lgv", "rav", "lav", "rhv", "lhv", "shv", "s1v", "s2v", "s3v", "s4v", "s5v", "s6v", "s7v", "s8v"};
    const size_t nM2Limit = std::min((size_t)t.nTxtMonStatsExSize, aM2.size());
    for (size_t i = 0; i < nM2Limit; i++) {
        uint16_t nMask = 0;
        for (int b = 0; b < 16; b++) {
            if (IntCell(aM2[i], mM2, aModeCols[b]) != 0) {
                nMask |= (uint16_t)(1u << b);
            }
        }
        t.pTxtMonStatsEx[i].mDT[0] = (uint8_t)(nMask & 0xff);
        t.pTxtMonStatsEx[i].mDT[1] = (uint8_t)(nMask >> 8);
        for (int c = 0; c < 16; c++) {
            std::string s = Cell(aM2[i], mM2, aPartCols[c]);
            if (!s.empty() && s.front() == '"') {
                s.erase(s.begin());
            }
            if (!s.empty() && s.back() == '"') {
                s.pop_back();
            }
            int nChoices = 0;
            for (size_t p = 0; p <= s.size() && nChoices < 12;) {
                size_t q = s.find(',', p);
                if (q == std::string::npos) {
                    q = s.size();
                }
                std::string tok = s.substr(p, q - p);
                while (!tok.empty() && tok.front() == ' ') {
                    tok.erase(tok.begin());
                }
                while (!tok.empty() && tok.back() == ' ') {
                    tok.pop_back();
                }
                if (!tok.empty() && tok.size() <= 4) {
                    nChoices++;
                }
                p = q + 1;
            }
            t.pTxtMonStatsEx[i].aComponents[c] = (uint8_t)nChoices;
        }
    }

    const size_t nObjLimit = std::min((size_t)D2Common::DATATBLS::ObjectTbls::nTxtObjectsSize, aObj.size());
    for (size_t i = 0; i < nObjLimit; i++) {
        for (int m = 0; m < 8; m++) {
            char szCol[12];
            snprintf(szCol, sizeof(szCol), "mode%d", m);
            D2Common::DATATBLS::ObjectTbls::sgpTxtObjects[i].Mode[m] = (uint8_t)(IntCell(aObj[i], mObj, szCol) == 1 ? 1 : 0);
        }
    }
    return true;
}

int CountMissilesInTables(D2UnitStrc** ppFirst) {
    int nCount = 0;
    if (ppFirst) {
        *ppFirst = nullptr;
    }
    for (auto* aTable : {CUnit::ServerSideUnitHashTables[UNIT_MISSILE], CUnit::ClientSideUnitHashTables[UNIT_MISSILE]}) {
        for (int b = 0; b < 128; b++) {
            for (D2UnitStrc* p = aTable[b]; p; p = p->pListNext) {
                if (ppFirst && !*ppFirst) {
                    *ppFirst = p;
                }
                nCount++;
            }
        }
    }
    return nCount;
}

int StandInProofs(const char* szClassicDir, bool bAlreadyLoaded) {
    StandInTargets targets;
    if (!LoadMedianMapStandIns(targets)) {
        fprintf(stderr, "stand-in proofs: failed to load median.map\n");
        return 1;
    }
    if (szClassicDir && *szClassicDir && !bAlreadyLoaded) {
        if (LoadAllRealTables(szClassicDir)) {
            printf("stand-in proofs: loaded real tables from %s (%zu skills, %zu missiles from median.map)\n",
                   szClassicDir, targets.skills.size(), targets.missiles.size());
        } else {
            fprintf(stderr, "stand-in proofs: failed to load %s\n", szClassicDir);
            return 1;
        }
    }

    // Prove once that both the movement detector and summon counter actually trip when the engine moves or spawns a monster.
    {
        SetupWorldUnits();
        D2UnitStrc* pProbe = MakeUnitAt(UNIT_PLAYER, 199, 2, 100, 100);
        D2Client::UNIT::Path::SetTargetAndCalc(pProbe, 120, 120);
        D2DynamicPathStrc* pDyn = pProbe->pPath.pDynamicPath;
        const bool bMoveTripped = pDyn && (pDyn->dwPathPoints > 0 || pDyn->Coords.tSubtile.nPosX != 100 || pDyn->Coords.tSubtile.nPosY != 100);
        D2CreateMonsterUnitStrc sTest = {};
        sTest.nUnitGUID = 999;
        sTest.nMonstatId = 1;
        sTest.nX = 115;
        sTest.nY = 115;
        g_bTrapMonsters = true;
        ResetCaptures();
        D2Client::UNIT::CUnit::CreateMonster(&sTest, nullptr, nullptr, 0, 0, 0);
        const bool bSummonTripped = (Calls(Call::CreateMonster) == 1);
        printf("counter self-proof: movement_tripped=%d (path_points=%u) summon_tripped=%d (count=%d)\n",
               bMoveTripped ? 1 : 0, pDyn ? pDyn->dwPathPoints : 0u, bSummonTripped ? 1 : 0, Calls(Call::CreateMonster));
        if (!bMoveTripped || !bSummonTripped) {
            fprintf(stderr, "FAIL counter self-proof failed\n");
            return 1;
        }
    }

    struct Caster { std::string sLabel; eD2UnitType eType; int nClass; uint32_t nGuid; };
    std::vector<Caster> aCasters;
    uint32_t nNextGuid = 200;
    for (int nCls : targets.classes) {
        aCasters.push_back({"player(class " + std::to_string(nCls) + ")", UNIT_PLAYER, nCls, nNextGuid++});
    }
    for (int nMon : targets.monsters) {
        aCasters.push_back({"pet(mon " + std::to_string(nMon) + ")", UNIT_MONSTER, nMon, nNextGuid++});
    }
    const uint8_t aOps[] = {0x4c, 0x4d, 0x99, 0x9a};
    int nIssues = 0;
    for (int nSkill : targets.skills) {
        for (const auto& c : aCasters) {
            for (uint8_t op : aOps) {
                int nChildMissiles = 0, nChildSummons = 0, nMode = -1;
                bool bChildMoved = false;
                fflush(nullptr);
                int aPipe[2];
                if (pipe(aPipe) != 0) {
                    return 1;
                }
                const pid_t nPid = fork();
                if (nPid == 0) {
                    close(aPipe[0]);
                    alarm(5);
                    SetupWorldUnits();
                    CUnit::pPlayerUnit = CUnit::UnitGetFromId(kOwnGuid, UNIT_PLAYER);
                    D2Client::GAME::Game::sgpDrlgAct->pRoom->pRoomEx->pLevel->eD2LevelId = (eD2LevelId)2;
                    D2UnitStrc* pCaster = MakeUnitAt(c.eType, c.nGuid, c.nClass, 100, 100);
                    g_bTrapMissiles = true;
                    ResetCaptures();

                    std::vector<uint8_t> m;
                    if (op == 0x4c || op == 0x99) {
                        m.assign(16, 0);
                        m[0] = op;
                        m[1] = (uint8_t)c.eType;
                        memcpy(m.data() + 2, &c.nGuid, 4);
                        uint16_t sk = (uint16_t)nSkill;
                        memcpy(m.data() + 6, &sk, 2);
                        m[8] = 1;
                        m[9] = UNIT_MONSTER;
                        uint32_t tgt = kMonGuid;
                        memcpy(m.data() + 10, &tgt, 4);
                    } else {
                        m.assign(17, 0);
                        m[0] = op;
                        m[1] = (uint8_t)c.eType;
                        memcpy(m.data() + 2, &c.nGuid, 4);
                        uint32_t sk = (uint32_t)nSkill;
                        memcpy(m.data() + 6, &sk, 4);
                        m[10] = 1;
                        uint16_t xy = 120;
                        memcpy(m.data() + 11, &xy, 2);
                        memcpy(m.data() + 13, &xy, 2);
                    }
                    std::string sLocalErr;
                    const bool bOk = PlayOne(m, sLocalErr);
                    const int nAnimMode = (int)pCaster->eAnimMode.eMonsterMode;
                    if (bOk && (op == 0x4c || op == 0x4d)) {
                        D2Client::SKILLS::Skills::ExecuteClientDoFunc(pCaster, (eD2Skills)nSkill, 1, 0);
                    }
                    D2DynamicPathStrc* pDyn = pCaster->pPath.pDynamicPath;
                    const bool bMoved = pDyn && (pDyn->dwPathPoints > 0 || pDyn->Coords.tSubtile.nPosX != 100 || pDyn->Coords.tSubtile.nPosY != 100);
                    char szBuf[256];
                    int nLen = snprintf(szBuf, sizeof(szBuf), "%d %d %d %d %d %d %s",
                                        bOk ? 1 : 0, Calls(Call::CreateMissile), LastMissile(), Calls(Call::CreateMonster), bMoved ? 1 : 0, nAnimMode, sLocalErr.c_str());
                    (void)write(aPipe[1], szBuf, (size_t)std::max(0, nLen));
                    close(aPipe[1]);
                    _exit(0);
                }
                close(aPipe[1]);
                char szBuf[256] = {};
                (void)read(aPipe[0], szBuf, sizeof(szBuf) - 1);
                close(aPipe[0]);
                int nStatus = 0;
                waitpid(nPid, &nStatus, 0);
                int nOk = 0, nMissileId = -1, nMoved = 0;
                char szMsg[160] = {};
                sscanf(szBuf, "%d %d %d %d %d %d %159[^\n]", &nOk, &nChildMissiles, &nMissileId, &nChildSummons, &nMoved, &nMode, szMsg);
                bChildMoved = nMoved != 0;
                const bool bCleanExit = WIFEXITED(nStatus) && WEXITSTATUS(nStatus) == 0;
                const auto& t = D2Common::DATATBLS::MonsterTbls::sgtDataTable;
                const int nExpectedRow = t.pTxtSkills[nSkill].cltmissile[0];
                const int nWantMissiles = (nSkill == 239 || nSkill == 533) && nExpectedRow > 0 ? 1 : 0;
                const bool bMissileOk = nChildMissiles == nWantMissiles && (nWantMissiles == 0 || nMissileId == nExpectedRow);
                bool bAnimOk = true;
                if (c.eType == UNIT_MONSTER && c.nClass == 11 && nSkill == 239 && (op == 0x4c || op == 0x4d)) {
                    const short nEx = t.pTxtMonStats[11].MonStatsEx;
                    const bool bHasPic = nEx >= 0 && nEx < t.nTxtMonStatsExSize && nMode >= 0 && nMode < 16 &&
                                         ((t.pTxtMonStatsEx[nEx].mDT[nMode >> 3] >> (nMode & 7)) & 1) != 0;
                    bAnimOk = (nMode > 1) && (nMode != 14) && bHasPic;
                    printf("    pet(mon 11) skill 239 op=0x%02X -> mode=%d (has_pic=%d, ok=%d)\n", op, nMode, bHasPic ? 1 : 0, bAnimOk ? 1 : 0);
                }
                if (!bCleanExit || !nOk || !bMissileOk || nChildSummons > 0 || bChildMoved || !bAnimOk) {
                    nIssues++;
                    printf("STANDIN-ISSUE skill=%d caster=%s op=0x%02X exit=%d ok=%d missiles=%d(want=%d) row=%d(want=%d) summons=%d moved=%d mode=%d err='%s'\n",
                           nSkill, c.sLabel.c_str(), op, bCleanExit ? 0 : nStatus, nOk, nChildMissiles, nWantMissiles, nMissileId, nExpectedRow, nChildSummons, bChildMoved ? 1 : 0, nMode, szMsg);
                }
            }
        }
    }
    printf("stand-in skills summary: %d issues across %zu cases\n", nIssues, targets.skills.size() * aCasters.size() * 4);

    int nMissileIssues = 0;
    for (int nMissile : targets.missiles) {
        fflush(nullptr);
        int aPipe[2];
        if (pipe(aPipe) != 0) {
            return 1;
        }
        const pid_t nPid = fork();
        if (nPid == 0) {
            close(aPipe[0]);
            alarm(5);
            SetupWorldUnits();
            CUnit::pPlayerUnit = CUnit::UnitGetFromId(kOwnGuid, UNIT_PLAYER);
            D2Client::GAME::Game::sgpDrlgAct->pRoom->pRoomEx->pLevel->eD2LevelId = (eD2LevelId)2;
            g_bTrapMissiles = false;
            ResetCaptures();

            std::vector<uint8_t> m(32, 0);
            m[0] = 0x73;
            uint16_t ms = (uint16_t)nMissile;
            memcpy(m.data() + 5, &ms, 2);
            uint32_t x = 100, y = 100, tx = 120, ty = 120, owner = kOwnGuid;
            memcpy(m.data() + 7, &x, 4);
            memcpy(m.data() + 11, &y, 4);
            memcpy(m.data() + 15, &tx, 4);
            memcpy(m.data() + 19, &ty, 4);
            const auto& t = D2Common::DATATBLS::MonsterTbls::sgtDataTable;
            uint16_t nRange = (uint16_t)std::max<int>(1, t.pTxtMissiles[nMissile].Range);
            memcpy(m.data() + 23, &nRange, 2);
            m[25] = UNIT_PLAYER;
            memcpy(m.data() + 26, &owner, 4);
            m[30] = 1;

            std::string sLocalErr;
            const bool bOk = PlayOne(m, sLocalErr);
            D2UnitStrc* pFirst = nullptr;
            const int nInitialLive = CountMissilesInTables(&pFirst);
            int nTicks = 0;
            if (bOk && nInitialLive == 1) {
                for (; nTicks < 500; nTicks++) {
                    D2UnitStrc* pCur = nullptr;
                    if (CountMissilesInTables(&pCur) == 0) {
                        break;
                    }
                    D2Client::UNIT::Missile::ClientFrameUpdate(pCur);
                }
            }
            const int nFinalLive = CountMissilesInTables(nullptr);
            char szBuf[256];
            int nLen = snprintf(szBuf, sizeof(szBuf), "%d %d %d %d %d %d %d %s",
                                bOk ? 1 : 0, Calls(Call::CreateMissile), LastMissile(), nInitialLive, nTicks, nFinalLive, Calls(Call::CreateMonster), sLocalErr.c_str());
            (void)write(aPipe[1], szBuf, (size_t)std::max(0, nLen));
            close(aPipe[1]);
            _exit(0);
        }
        close(aPipe[1]);
        char szBuf[256] = {};
        (void)read(aPipe[0], szBuf, sizeof(szBuf) - 1);
        close(aPipe[0]);
        int nStatus = 0;
        waitpid(nPid, &nStatus, 0);
        int nOk = 0, nCreated = 0, nLastId = -1, nInitLive = 0, nTicks = 0, nEndLive = 0, nSummons = 0;
        char szMsg[160] = {};
        sscanf(szBuf, "%d %d %d %d %d %d %d %159[^\n]", &nOk, &nCreated, &nLastId, &nInitLive, &nTicks, &nEndLive, &nSummons, szMsg);
        const bool bCleanExit = WIFEXITED(nStatus) && WEXITSTATUS(nStatus) == 0;
        const bool bPass = bCleanExit && nOk && nCreated == 1 && nLastId == nMissile && nInitLive == 1 &&
                           nTicks == std::max<int>(1, D2Common::DATATBLS::MonsterTbls::sgtDataTable.pTxtMissiles[nMissile].Range) &&
                           nEndLive == 0 && nSummons == 0;
        printf("    stand-in missile %d: ok=%d created=%d init_live=%d ticks=%d end_live=%d summons=%d%s\n",
               nMissile, bPass ? 1 : 0, nCreated, nInitLive, nTicks, nEndLive, nSummons, bPass ? "" : " [ISSUE]");
        if (!bPass) {
            nMissileIssues++;
        }
    }
    printf("stand-in missiles summary: %d issues across %zu missiles\n", nMissileIssues, targets.missiles.size());
    return nIssues + nMissileIssues;
}
}  // namespace

int main(int argc, char** argv) {
    Fog::Memory::InitMemoryManagers(nullptr);
    Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);
    MakeWorldTables();

    const auto Set = [](const char* sz) { return sz && *sz; };
    int nFailures = NegativeProofs();
    const char* szRecording = argc > 1 ? argv[1] : getenv("XPLAY_WORLD_RECORDING");
    const bool bStandIns = Set(getenv("XPLAY_STANDIN_CHECK"));
    if (!Set(szRecording) && !bStandIns) {
        const char* szRequired = getenv("D2_REALM_WORLD_REQUIRED");
        const bool bRequired = szRequired && !strcmp(szRequired, "1");
        printf("no recording (XPLAY_WORLD_RECORDING or the first argument): %s\n", bRequired ? "FAIL, D2_REALM_WORLD_REQUIRED is set" : "skipped");
        Finish(nFailures || bRequired ? 1 : 77);
    }
    const char* szClassicDir = getenv("XPLAY_CLASSIC_TABLES");
    const bool bReal = Set(getenv("XPLAY_REAL_TABLES"));
    if (bReal && !(Set(szClassicDir) && LoadAllRealTables(szClassicDir))) {
        fprintf(stderr, "FAIL no real tables in XPLAY_CLASSIC_TABLES\n");
        Finish(1);
    }
    printf("tables: %s\n", bReal ? "real" : "made up");
    if (Set(szRecording)) {
        nFailures += PlayRecordingFile(szRecording);
        Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);
    }
    if (bStandIns) {
        nFailures += StandInProofs(szClassicDir, bReal);
    }
    printf("%d failed\n", nFailures);
    Finish(nFailures ? 1 : 0);
}
