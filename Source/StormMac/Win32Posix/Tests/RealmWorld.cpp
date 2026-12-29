// SPDX-License-Identifier: AGPL-3.0-or-later

// Plays translated xplay/world XWR2 recordings through D2Net sizing, HostMessages::Accepts (realm), real SCmd handlers, and state/argument checks.
#define main ServerMessagesMain
#define __wrap__ZN8D2Client4GAME12HostMessages6HandleEPFvPvS2_ES2_S2_ ServerMessagesWrapHostHandle
#define __wrap__ZN8D2Client4UNIT5CUnit13CreateMonsterEP23D2CreateMonsterUnitStrcPhS4_tsi ServerMessagesWrapCreateMonster
#include "Source/StormMac/Win32Posix/Tests/ServerMessagesTest.cpp"
#undef __wrap__ZN8D2Client4UNIT5CUnit13CreateMonsterEP23D2CreateMonsterUnitStrcPhS4_tsi
#undef __wrap__ZN8D2Client4GAME12HostMessages6HandleEPFvPvS2_ES2_S2_
#undef main

#include <algorithm>
#include <cctype>
#include <set>
#include <sstream>

#include "Source/D2Client/D2Client.h"
#include "Source/D2Client/D2IniConfigStrc.h"
#include "Source/D2Client/Game/Game.data.h"
#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/Game/RosterPets.h"
#include "Source/D2Client/Skills/Skills.h"
#include "Source/D2Client/UI/npcmenu.data.h"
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

constexpr uint8_t kExpNone = 0;
constexpr uint8_t kExpStat = 1;
constexpr uint8_t kExpState = 2;
constexpr uint8_t kExpStatesAll = 3;
constexpr uint8_t kExpSkills = 4;
constexpr uint8_t kExpHandSkill = 5;
constexpr uint8_t kExpHotkey = 6;
constexpr uint8_t kExpCast = 7;
constexpr uint8_t kExpMissile = 8;
constexpr uint8_t kExpOverlay = 9;
constexpr uint8_t kExpPetOrMon = 10;
constexpr uint8_t kExpUseCursor = 11;
constexpr uint8_t kExpPortalArea = 12;
constexpr uint8_t kExpMonsterCreate = 13;
constexpr uint8_t kExpUnitClass = 14;
constexpr uint8_t kExpLifecycle = 15;

// Fixed ordered opcode manifest of the recording; any missing, extra, or reordered frame fails.
constexpr uint8_t kManifest[] = {
    0xAF, 0x00, 0x01, 0x03, 0x02, 0x0B, 0x07, 0x04, 0x5B, 0x5B, 0x59, 0xAC, 0xAC, 0xAC, 0xAC, 0x51,
    0x51, 0x7A, 0x7A, 0x7A, 0x81, 0x09, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x11, 0x15, 0x16, 0x18,
    0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x20, 0x1D, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x21,
    0x22, 0x23, 0x23, 0x26, 0x28, 0x27, 0x28, 0x28, 0x28, 0x29, 0x2A, 0x2C, 0x3E, 0x3E, 0x3F, 0x3F,
    0x42, 0x47, 0x48, 0x4C, 0x4D, 0x4C, 0x4D, 0x4C, 0x4E, 0x4F, 0x50, 0x52, 0x53, 0x57, 0x58, 0x5A,
    0x5A, 0x5A, 0x5D, 0x5E, 0x5F, 0x60, 0x61, 0x62, 0x63, 0x65, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C,
    0x6D, 0x73, 0x73, 0x73, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7B, 0x7B, 0x7C, 0x7D, 0x7E,
    0x7F, 0x7F, 0x82, 0x89, 0x8A, 0x8B, 0x8C, 0x8D, 0x8E, 0x8F, 0x90, 0x91, 0x92, 0x94, 0x95, 0x96,
    0x97, 0x98, 0x98, 0x99, 0x9A, 0x99, 0x9A, 0x9B, 0x9E, 0x9F, 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA4,
    0xA5, 0xA7, 0xA9, 0xA8, 0xA8, 0xA8, 0xA7, 0xA8, 0xA9, 0xA8, 0xA8, 0xAA, 0xAA, 0xAB, 0x0A, 0x5C,
    0x08, 0x05, 0x06,
};

struct CreateMonCapture {
    int nTimes = 0;
    uint32_t nGuid = 0;
    int32_t nClassId = -1;
    uint16_t nX = 0;
    uint16_t nY = 0;
    uint8_t nMode = 0;
    bool bHasComps = false;
    uint8_t aComps[16] = {};
    bool bHasMods = false;
    uint8_t aMods[9] = {};
    uint8_t nNameSeed = 0;
    int16_t nBossId = 0;
};

struct ItemStatCapture {
    int nTimes = 0;
    uint32_t nGuid = 0;
    uint16_t nStat = 0;
    int32_t nVal = 0;
    uint16_t nParam = 0;
};

struct HotkeyCapture {
    int nTimes = 0;
    int32_t nSlot = -1;
    int32_t nSkill = -1;
    int32_t nRight = 0;
    int32_t nOwner = -1;
};

struct CastCapture {
    int nTimes = 0;
    uint8_t nKind = 0;
    uint32_t nGuid = 0;
    uint16_t nSkill = 0;
};

struct PrecacheCapture {
    int nTimes = 0;
    int32_t nMonClass = -1;
};

struct CursorCapture {
    int nTimes = 0;
    uint8_t nSlot = 0;
    uint32_t nGuid = 0;
    uint16_t nSkill = 0;
};

struct LifecycleCapture {
    int nAllocActTimes = 0;
    uint8_t nAct = 0;
    uint32_t nArea = 0;
    int nAddRoomTimes = 0;
    uint32_t nAddLevel = 0;
    int nRemoveRoomTimes = 0;
    uint32_t nRemoveLevel = 0;
    int nLoadCofTimes = 0;
    uint8_t nCofAct = 0;
};

bool g_bInHandler = false;
bool g_bInUnitDispatch = false;
bool g_bHandlerRan = false;
bool g_bHitExistingUnit = false;
int g_nMissilesCreated = 0;
int g_nLastMissileId = -1;
bool g_bTrapMissiles = false;
CreateMonCapture g_tCreateMon;
ItemStatCapture g_tItemStat;
HotkeyCapture g_tHotkey;
CastCapture g_tCast;
PrecacheCapture g_tPrecache;
CursorCapture g_tCursor;
LifecycleCapture g_tLife;
D2DrlgActStrc* g_pSavedAct = nullptr;

void ResetCaptures() {
    g_bHandlerRan = false;
    g_bHitExistingUnit = false;
    g_nMissilesCreated = 0;
    g_nLastMissileId = -1;
    g_tCreateMon = {};
    g_tItemStat = {};
    g_tHotkey = {};
    g_tCast = {};
    g_tPrecache = {};
    g_tCursor = {};
    g_tLife = {};
    g_tMade.nTimes = 0;
}

void InstallWorldUnitsIntoAct();

}  // namespace

extern "C" void __wrap__ZN8D2Client4GAME12HostMessages6HandleEPFvPvS2_ES2_S2_(void (*pfn)(void*, void*), void* pFirst, void* pSecond) {
    g_bInHandler = true;
    g_bHandlerRan = true;
    if (g_bInUnitDispatch && pFirst != nullptr) {
        g_bHitExistingUnit = true;
    }
    __real__ZN8D2Client4GAME12HostMessages6HandleEPFvPvS2_ES2_S2_(pfn, pFirst, pSecond);
    g_bInHandler = false;
}

extern "C" D2UnitStrc* __wrap__ZN8D2Client4UNIT5CUnit13CreateMonsterEP23D2CreateMonsterUnitStrcPhS4_tsi(
    D2CreateMonsterUnitStrc* pData, uint8_t* pComponents, uint8_t* pMods, uint16_t nName, int16_t nBoss, int32_t bClient) {
    if (!g_pMonster) {
        return __real__ZN8D2Client4UNIT5CUnit13CreateMonsterEP23D2CreateMonsterUnitStrcPhS4_tsi(pData, pComponents, pMods, nName, nBoss, bClient);
    }
    g_tMade.nTimes++;
    g_tMade.nClassId = pData ? pData->nMonstatId : -1;
    g_tMade.nBossId = nBoss;
    g_tCreateMon.nTimes++;
    if (pData) {
        g_tCreateMon.nGuid = (uint32_t)pData->nUnitGUID;
        g_tCreateMon.nClassId = pData->nMonstatId;
        g_tCreateMon.nX = (uint16_t)pData->nX;
        g_tCreateMon.nY = (uint16_t)pData->nY;
        g_tCreateMon.nMode = (uint8_t)pData->eUnitType;
    }
    g_tCreateMon.bHasComps = (pComponents != nullptr);
    if (pComponents) {
        memcpy(g_tCreateMon.aComps, pComponents, 16);
    }
    g_tCreateMon.bHasMods = (pMods != nullptr);
    if (pMods) {
        memcpy(g_tCreateMon.aMods, pMods, 9);
        g_tMade.aMods.assign(pMods, pMods + 9);
    }
    g_tCreateMon.nNameSeed = (uint8_t)nName;
    g_tCreateMon.nBossId = nBoss;
    return nullptr;
}

extern "C" D2UnitStrc* __real__ZN8D2Client4UNIT5CUnit13UnitGetFromIdEij(int32_t nGuid, eD2UnitType eType);
extern "C" D2UnitStrc* __wrap__ZN8D2Client4UNIT5CUnit13UnitGetFromIdEij(int32_t nGuid, eD2UnitType eType) {
    D2UnitStrc* p = __real__ZN8D2Client4UNIT5CUnit13UnitGetFromIdEij(nGuid, eType);
    if (g_bInHandler && p != nullptr) {
        g_bHitExistingUnit = true;
    }
    return p;
}

extern "C" D2UnitStrc* __real__ZN8D2Client4UNIT6Player15GetPlayerUnitUIEv();
extern "C" D2UnitStrc* __wrap__ZN8D2Client4UNIT6Player15GetPlayerUnitUIEv() {
    D2UnitStrc* p = __real__ZN8D2Client4UNIT6Player15GetPlayerUnitUIEv();
    if (g_bInHandler && p != nullptr) {
        g_bHitExistingUnit = true;
    }
    return p;
}

extern "C" D2UnitStrc* __real__ZN8D2Client4UNIT6Player18UnitGetControlUnitEv();
extern "C" D2UnitStrc* __wrap__ZN8D2Client4UNIT6Player18UnitGetControlUnitEv() {
    D2UnitStrc* p = __real__ZN8D2Client4UNIT6Player18UnitGetControlUnitEv();
    if (g_bInHandler && p != nullptr) {
        g_bHitExistingUnit = true;
    }
    return p;
}

extern "C" void __real__ZN8D2Client4UNIT22HandleStatUpdatePacketEjcjit(uint32_t nGuid, uint8_t bSigned, eD2UnitStat eStat, uint32_t nVal, uint16_t nParam);
extern "C" void __wrap__ZN8D2Client4UNIT22HandleStatUpdatePacketEjcjit(uint32_t nGuid, uint8_t bSigned, eD2UnitStat eStat, uint32_t nVal, uint16_t nParam) {
    g_tItemStat.nTimes++;
    g_tItemStat.nGuid = nGuid;
    g_tItemStat.nStat = (uint16_t)eStat;
    g_tItemStat.nVal = (int32_t)nVal;
    g_tItemStat.nParam = nParam;
    __real__ZN8D2Client4UNIT22HandleStatUpdatePacketEjcjit(nGuid, bSigned, eStat, nVal, nParam);
}

extern "C" void __real__ZN8D2Client2UI8SpellSel12SetSkillSlotEiiii(int32_t nSlot, int32_t nSkill, int32_t nRight, int32_t nOwner);
extern "C" void __wrap__ZN8D2Client2UI8SpellSel12SetSkillSlotEiiii(int32_t nSlot, int32_t nSkill, int32_t nRight, int32_t nOwner) {
    g_tHotkey.nTimes++;
    g_tHotkey.nSlot = nSlot;
    g_tHotkey.nSkill = nSkill;
    g_tHotkey.nRight = nRight;
    g_tHotkey.nOwner = nOwner;
    __real__ZN8D2Client2UI8SpellSel12SetSkillSlotEiiii(nSlot, nSkill, nRight, nOwner);
}

extern "C" void __real__ZN8D2Client6SKILLS9SkillsPal21ExecuteItemCastOnUnitEP10D2UnitStrcjiS3_t(
    D2UnitStrc* pUnit, eD2Skills eSkill, uint32_t nLevel, D2UnitStrc* pTarget, uint16_t nFlags);
extern "C" void __wrap__ZN8D2Client6SKILLS9SkillsPal21ExecuteItemCastOnUnitEP10D2UnitStrcjiS3_t(
    D2UnitStrc* pUnit, eD2Skills eSkill, uint32_t nLevel, D2UnitStrc* pTarget, uint16_t nFlags) {
    g_tCast.nTimes++;
    g_tCast.nKind = 1;
    g_tCast.nGuid = pUnit ? pUnit->nUnitGUID : 0;
    g_tCast.nSkill = (uint16_t)eSkill;
    __real__ZN8D2Client6SKILLS9SkillsPal21ExecuteItemCastOnUnitEP10D2UnitStrcjiS3_t(pUnit, eSkill, nLevel, pTarget, nFlags);
}

extern "C" void __real__ZN8D2Client6SKILLS9SkillsPal23ExecuteItemCastAtCoordsEP10D2UnitStrcjiiit(
    D2UnitStrc* pUnit, eD2Skills eSkill, uint32_t nLevel, uint32_t nX, uint32_t nY, uint16_t nFlags);
extern "C" void __wrap__ZN8D2Client6SKILLS9SkillsPal23ExecuteItemCastAtCoordsEP10D2UnitStrcjiiit(
    D2UnitStrc* pUnit, eD2Skills eSkill, uint32_t nLevel, uint32_t nX, uint32_t nY, uint16_t nFlags) {
    g_tCast.nTimes++;
    g_tCast.nKind = 2;
    g_tCast.nGuid = pUnit ? pUnit->nUnitGUID : 0;
    g_tCast.nSkill = (uint16_t)eSkill;
    __real__ZN8D2Client6SKILLS9SkillsPal23ExecuteItemCastAtCoordsEP10D2UnitStrcjiiit(pUnit, eSkill, nLevel, nX, nY, nFlags);
}

extern "C" void __real__ZN8D2Client6SKILLS6Skills25ExecuteClientProgressFuncEP10D2UnitStrcS3_jiiih(
    D2UnitStrc* pUnit, D2UnitStrc* pTarget, eD2Skills eSkill, int32_t nLevel, int32_t nX, int32_t nY, uint8_t nParam);
extern "C" void __wrap__ZN8D2Client6SKILLS6Skills25ExecuteClientProgressFuncEP10D2UnitStrcS3_jiiih(
    D2UnitStrc* pUnit, D2UnitStrc* pTarget, eD2Skills eSkill, int32_t nLevel, int32_t nX, int32_t nY, uint8_t nParam) {
    g_tCast.nTimes++;
    g_tCast.nKind = 3;
    g_tCast.nGuid = pUnit ? pUnit->nUnitGUID : 0;
    g_tCast.nSkill = (uint16_t)eSkill;
    __real__ZN8D2Client6SKILLS6Skills25ExecuteClientProgressFuncEP10D2UnitStrcS3_jiiih(pUnit, pTarget, eSkill, nLevel, nX, nY, nParam);
}

extern "C" void __real__ZN8D2Client6SKILLS6Skills29ExecuteClientProgressWithAuraEP10D2UnitStrcS3_jiiii(
    D2UnitStrc* pUnit, D2UnitStrc* pTarget, eD2Skills eSkill, int32_t nLevel, int32_t nX, int32_t nY, int32_t nParam);
extern "C" void __wrap__ZN8D2Client6SKILLS6Skills29ExecuteClientProgressWithAuraEP10D2UnitStrcS3_jiiii(
    D2UnitStrc* pUnit, D2UnitStrc* pTarget, eD2Skills eSkill, int32_t nLevel, int32_t nX, int32_t nY, int32_t nParam) {
    g_tCast.nTimes++;
    g_tCast.nKind = 3;
    g_tCast.nGuid = pUnit ? pUnit->nUnitGUID : 0;
    g_tCast.nSkill = (uint16_t)eSkill;
    __real__ZN8D2Client6SKILLS6Skills29ExecuteClientProgressWithAuraEP10D2UnitStrcS3_jiiii(pUnit, pTarget, eSkill, nLevel, nX, nY, nParam);
}

extern "C" void __real__ZN8D2Client6SKILLS9SkillsBar17StopAndClearSoundEP10D2UnitStrcj(D2UnitStrc* pUnit, eD2Skills eSkill);
extern "C" void __wrap__ZN8D2Client6SKILLS9SkillsBar17StopAndClearSoundEP10D2UnitStrcj(D2UnitStrc* pUnit, eD2Skills eSkill) {
    g_tCast.nTimes++;
    g_tCast.nKind = 4;
    g_tCast.nGuid = pUnit ? pUnit->nUnitGUID : 0;
    g_tCast.nSkill = (uint16_t)eSkill;
    __real__ZN8D2Client6SKILLS9SkillsBar17StopAndClearSoundEP10D2UnitStrcj(pUnit, eSkill);
}

extern "C" void __wrap__ZN8D2Client6Engine3Gfx23PrecacheMonsterAllModesEii(int32_t nMonClass, int32_t) {
    g_tPrecache.nTimes++;
    g_tPrecache.nMonClass = nMonClass;
}

extern "C" void __real__ZN8D2Client4UNIT22HandleItemCursorAssignEP22D2SCmdSetSpellIconStrc(D2SCmdSetSpellIconStrc* pPacket);
extern "C" void __wrap__ZN8D2Client4UNIT22HandleItemCursorAssignEP22D2SCmdSetSpellIconStrc(D2SCmdSetSpellIconStrc* pPacket) {
    g_tCursor.nTimes++;
    if (pPacket) {
        g_tCursor.nSlot = pPacket->nItemSlot;
        g_tCursor.nGuid = pPacket->nUnitGUID;
        g_tCursor.nSkill = pPacket->nSkillId;
    }
    __real__ZN8D2Client4UNIT22HandleItemCursorAssignEP22D2SCmdSetSpellIconStrc(pPacket);
}

extern "C" void __wrap__ZN8D2Client2UI4Draw6InitUIEv() {}
extern "C" void __wrap__ZN8D2Client4GAME4Game8AllocActEhiij(uint8_t nAct, int32_t, int32_t, eD2LevelId eLevel) {
    g_tLife.nAllocActTimes++;
    g_tLife.nAct = nAct;
    g_tLife.nArea = (uint32_t)eLevel;
    D2Client::GAME::Game::sgpDrlgAct = g_pSavedAct;
    InstallWorldUnitsIntoAct();
}
extern "C" void __wrap__ZN8D2Common7DUNGEON7Dungeon11AddRoomDataEP13D2DrlgActStrcjiiP10D2RoomStrc(
    D2DrlgActStrc*, eD2LevelId eLevel, int32_t, int32_t, D2RoomStrc*) {
    g_tLife.nAddRoomTimes++;
    g_tLife.nAddLevel = (uint32_t)eLevel;
}
extern "C" void __wrap__ZN8D2Common7DUNGEON7Dungeon14RemoveRoomDataEP13D2DrlgActStrcjiiP10D2RoomStrc(
    D2DrlgActStrc*, eD2LevelId eLevel, int32_t, int32_t, D2RoomStrc*) {
    g_tLife.nRemoveRoomTimes++;
    g_tLife.nRemoveLevel = (uint32_t)eLevel;
}
extern "C" void __wrap__ZN8D2Client6Engine3Gfx21LoadMonsterCofArchiveEh(uint8_t nAct) {
    g_tLife.nLoadCofTimes++;
    g_tLife.nCofAct = nAct;
}

extern "C" void __wrap__ZN8D2Client2UI2ui18LoadAllPanelAssetsEv() {}
extern "C" void __wrap__ZN8D2Client2UI2ui18FreeAllPanelAssetsEv() {}
extern "C" void __wrap__ZN8D2Client6Engine3Gfx17ClearAllModeFlagsEP10D2UnitStrci(D2UnitStrc*, int32_t) {}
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
    g_nMissilesCreated++;
    g_nLastMissileId = pArg ? (int)pArg->nMissileTxtNo : -1;
    if (g_bTrapMissiles) {
        return nullptr;
    }
    return __real__ZN8D2Client4UNIT7Missile13CreateMissileEP14D2SkillArgStrc(pArg);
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

bool HasParam(int i) { return i % 5 == 0 || i == 83 || i == 98 || i == 151 || i == 188; }

// Matches xplay/world/examples/recording.rs made_up_rows() so every table size and bit width agrees on both sides.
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
    pLevel->eD2LevelId = LEVEL_BloodMoor;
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
        if (i >= 0 && i <= 3) {
            r.sendBits = 11;
            r.sendParamBits = 0;
            r.aItemStatFlags[0] = 0;
        } else if (i == 4 || i == 12 || i == 350) {
            r.sendBits = 9;
            r.sendParamBits = 0;
            r.aItemStatFlags[0] = 0;
        } else if (i == 183) {
            r.sendBits = 12;
            r.sendParamBits = 0;
            r.aItemStatFlags[0] = 2;
        } else if (i == 355) {
            r.sendBits = 16;
            r.sendParamBits = 0;
            r.aItemStatFlags[0] = 0;
        } else {
            r.sendBits = (uint8_t)(1 + (i % 32));
            r.sendParamBits = HasParam(i) ? 16 : 0;
            r.aItemStatFlags[0] = (i % 3 == 0) ? 2 : 0;
        }
        r.saveBits[0] = 8;
        r.saveParamBits = HasParam(i) ? 16 : 0;
        r.encode = (i == 20) ? 1 : (i == 25) ? 2 : (i == 30) ? 3 : 0;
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
            t.pTxtMonStatsEx[i].aComponents[c] = (uint8_t)((i + c) % 9);
        }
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
    MakeUnitAt(UNIT_PLAYER, kOwnGuid, 0, 100, 100);
    MakeUnitAt(UNIT_PLAYER, kPeerGuid, 2, 108, 100);
    g_pMonster = MakeUnitAt(UNIT_MONSTER, kMonGuid, 0, 120, 120);
    MakeUnitAt(UNIT_MONSTER, 15, 11, 100, 100);
    MakeUnitAt(UNIT_OBJECT, kObjGuid, 0x3b, 110, 105);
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
                        g_bInUnitDispatch = true;
                        SCmd::ProcessIncomingPacketBuffer(p);
                        g_bInUnitDispatch = false;
                        if (HostMessages::Stopped()) {
                            break;
                        }
                    }
                }
            }
        }
    } else {
        g_bHandlerRan = true;
        SCmd::SCmdConnectionState(aBuf.data(), (uint32_t)msg.size());
    }
    if (HostMessages::Stopped()) {
        const char* sz = HostMessages::StoppedBy();
        sError = std::string("SCmd faulted: ") + (sz ? sz : "unknown");
        return false;
    }
    return true;
}

uint16_t RdU16(const std::vector<uint8_t>& d, size_t at) {
    uint16_t v = 0;
    memcpy(&v, d.data() + at, 2);
    return v;
}

int16_t RdI16(const std::vector<uint8_t>& d, size_t at) {
    int16_t v = 0;
    memcpy(&v, d.data() + at, 2);
    return v;
}

uint32_t RdU32(const std::vector<uint8_t>& d, size_t at) {
    uint32_t v = 0;
    memcpy(&v, d.data() + at, 4);
    return v;
}

int32_t RdI32(const std::vector<uint8_t>& d, size_t at) {
    int32_t v = 0;
    memcpy(&v, d.data() + at, 4);
    return v;
}

enum class VerifyKind { None, State, Arg };

VerifyKind CheckExpect(uint8_t nKind, const std::vector<uint8_t>& d, std::string& sErr) {
    switch (nKind) {
        case kExpNone:
            return VerifyKind::None;
        case kExpStat: {
            if (d.size() != 12) {
                sErr = "malformed EXP_STAT";
                return VerifyKind::State;
            }
            const uint8_t uType = d[0];
            const uint32_t guid = RdU32(d, 1);
            const uint16_t stat = RdU16(d, 5);
            const int32_t val = RdI32(d, 7);
            const uint8_t mode = d[11];
            if (mode == 1) {
                if (g_tItemStat.nTimes == 0) {
                    sErr = "HandleStatUpdatePacket not called for 0x3E";
                } else if (g_tItemStat.nGuid != guid || g_tItemStat.nStat != stat || g_tItemStat.nVal != val) {
                    sErr = "0x3E HandleStatUpdatePacket got (guid=" + std::to_string(g_tItemStat.nGuid) +
                           ", stat=" + std::to_string(g_tItemStat.nStat) + ", val=" + std::to_string(g_tItemStat.nVal) +
                           "), expected (" + std::to_string(guid) + ", " + std::to_string(stat) + ", " + std::to_string(val) + ")";
                }
                return VerifyKind::Arg;
            }
            D2UnitStrc* p = CUnit::UnitGetFromId((int32_t)guid, (eD2UnitType)uType);
            if (!p) {
                sErr = "unit " + std::to_string(guid) + " missing for stat check";
                return VerifyKind::State;
            }
            const int32_t nGot = StatsEx::StatsGetCurrentStat(p, (eD2UnitStat)stat, 0);
            if (nGot != val) {
                sErr = "unit " + std::to_string(guid) + " stat " + std::to_string(stat) + " = " + std::to_string(nGot) +
                       ", expected " + std::to_string(val);
            }
            return VerifyKind::State;
        }
        case kExpState: {
            if (d.size() < 9) {
                sErr = "malformed EXP_STATE";
                return VerifyKind::State;
            }
            const uint8_t uType = d[0];
            const uint32_t guid = RdU32(d, 1);
            const uint16_t state = RdU16(d, 5);
            const bool bWantSet = d[7] != 0;
            const uint8_t nStats = d[8];
            D2UnitStrc* p = CUnit::UnitGetFromId((int32_t)guid, (eD2UnitType)uType);
            if (!p) {
                sErr = "unit " + std::to_string(guid) + " missing for state check";
                return VerifyKind::State;
            }
            const bool bGotSet = StatsEx::GetStateBitFlag(p, (eD2States)state) != 0;
            if (bGotSet != bWantSet) {
                sErr = "unit " + std::to_string(guid) + " state " + std::to_string(state) + " = " + (bGotSet ? "on" : "off") +
                       ", expected " + (bWantSet ? "on" : "off");
                return VerifyKind::State;
            }
            if (bWantSet && nStats > 0) {
                D2StatListExStrc* pList = StatsEx::GetStatsByState(p, (eD2States)state);
                if (!pList) {
                    sErr = "state " + std::to_string(state) + " on unit " + std::to_string(guid) +
                           " has no stat list (expected " + std::to_string(nStats) + " stats)";
                    return VerifyKind::State;
                }
                const int nGotCount = pList->sStatList.sBaseStats.wStatCount;
                if (nGotCount != nStats) {
                    sErr = "state " + std::to_string(state) + " stat count = " + std::to_string(nGotCount) +
                           ", expected " + std::to_string(nStats);
                    return VerifyKind::State;
                }
                for (uint8_t k = 0; k < nStats; k++) {
                    const size_t at = 9 + k * 8;
                    const uint16_t st = RdU16(d, at);
                    const uint16_t param = RdU16(d, at + 2);
                    const int32_t val = RdI32(d, at + 4);
                    const int32_t got = StatsEx::GetBaseStatValue(pList, (eD2UnitStat)st, param);
                    if (got != val) {
                        sErr = "state " + std::to_string(state) + " stat " + std::to_string(st) + " = " + std::to_string(got) +
                               ", expected " + std::to_string(val);
                        return VerifyKind::State;
                    }
                }
            }
            return VerifyKind::State;
        }
        case kExpStatesAll: {
            if (d.size() < 7) {
                sErr = "malformed EXP_STATES_ALL";
                return VerifyKind::State;
            }
            const uint8_t uType = d[0];
            const uint32_t guid = RdU32(d, 1);
            D2UnitStrc* p = CUnit::UnitGetFromId((int32_t)guid, (eD2UnitType)uType);
            if (!p) {
                sErr = "unit " + std::to_string(guid) + " missing for 0xAA check";
                return VerifyKind::State;
            }
            size_t pos = 5;
            const uint8_t nCleared = d[pos++];
            for (uint8_t k = 0; k < nCleared; k++) {
                const uint16_t st = RdU16(d, pos);
                pos += 2;
                if (StatsEx::GetStateBitFlag(p, (eD2States)st) != 0) {
                    sErr = "0xAA state " + std::to_string(st) + " still set, expected cleared";
                    return VerifyKind::State;
                }
            }
            const uint8_t nActive = d[pos++];
            for (uint8_t a = 0; a < nActive; a++) {
                const uint16_t state = RdU16(d, pos);
                pos += 2;
                const uint8_t nStats = d[pos++];
                if (StatsEx::GetStateBitFlag(p, (eD2States)state) == 0) {
                    sErr = "0xAA state " + std::to_string(state) + " not set";
                    return VerifyKind::State;
                }
                if (nStats > 0) {
                    D2StatListExStrc* pList = StatsEx::GetStatsByState(p, (eD2States)state);
                    if (!pList) {
                        sErr = "0xAA state " + std::to_string(state) + " missing stat list";
                        return VerifyKind::State;
                    }
                    if (pList->sStatList.sBaseStats.wStatCount != nStats) {
                        sErr = "0xAA state " + std::to_string(state) + " stat count = " +
                               std::to_string(pList->sStatList.sBaseStats.wStatCount) + ", expected " + std::to_string(nStats);
                        return VerifyKind::State;
                    }
                    for (uint8_t k = 0; k < nStats; k++) {
                        const uint16_t st = RdU16(d, pos);
                        const uint16_t param = RdU16(d, pos + 2);
                        const int32_t val = RdI32(d, pos + 4);
                        pos += 8;
                        const int32_t got = StatsEx::GetBaseStatValue(pList, (eD2UnitStat)st, param);
                        if (got != val) {
                            sErr = "0xAA state " + std::to_string(state) + " stat " + std::to_string(st) + " = " +
                                   std::to_string(got) + ", expected " + std::to_string(val);
                            return VerifyKind::State;
                        }
                    }
                }
            }
            return VerifyKind::State;
        }
        case kExpSkills: {
            if (d.size() < 7) {
                sErr = "malformed EXP_SKILLS";
                return VerifyKind::State;
            }
            const uint8_t uType = d[0];
            const uint32_t guid = RdU32(d, 1);
            const bool bQty = d[5] != 0;
            const uint8_t nPairs = d[6];
            D2UnitStrc* p = CUnit::UnitGetFromId((int32_t)guid, (eD2UnitType)uType);
            if (!p) {
                sErr = "unit " + std::to_string(guid) + " missing for skill check";
                return VerifyKind::State;
            }
            for (uint8_t k = 0; k < nPairs; k++) {
                const uint16_t sk = RdU16(d, 7 + k * 3);
                const uint8_t lvl = d[7 + k * 3 + 2];
                D2SkillStrc* pSk = D2Common::Skills::GetSkillByIdAndOwner(p, (eD2Skills)sk, -1);
                if (!pSk) {
                    sErr = "skill " + std::to_string(sk) + " not found on unit " + std::to_string(guid);
                    return VerifyKind::State;
                }
                const int got = bQty ? pSk->nQuantity : pSk->nLevel;
                if (got != lvl) {
                    sErr = "skill " + std::to_string(sk) + (bQty ? " qty=" : " lvl=") + std::to_string(got) +
                           ", expected " + std::to_string(lvl);
                    return VerifyKind::State;
                }
            }
            return VerifyKind::State;
        }
        case kExpHandSkill: {
            if (d.size() != 7) {
                sErr = "malformed EXP_HAND_SKILL";
                return VerifyKind::State;
            }
            const uint32_t guid = RdU32(d, 0);
            const bool bLeft = d[4] != 0;
            const uint16_t sk = RdU16(d, 5);
            D2UnitStrc* p = CUnit::UnitGetFromId((int32_t)guid, UNIT_PLAYER);
            if (!p) {
                sErr = "player " + std::to_string(guid) + " missing for hand skill";
                return VerifyKind::State;
            }
            D2SkillStrc* pHand = bLeft ? D2Common::Units::GetLeftSkill(p) : D2Common::Units::GetRightSkill(p);
            const int got = (pHand && pHand->pRecord) ? pHand->pRecord->skill : -1;
            if (got != sk) {
                sErr = std::string(bLeft ? "left" : "right") + " hand skill = " + std::to_string(got) + ", expected " + std::to_string(sk);
            }
            return VerifyKind::State;
        }
        case kExpHotkey: {
            if (d.size() != 6) {
                sErr = "malformed EXP_HOTKEY";
                return VerifyKind::Arg;
            }
            const uint8_t slot = d[0];
            const int32_t sk = RdI32(d, 1);
            const int32_t right = d[5] != 0 ? 1 : 0;
            if (g_tHotkey.nTimes == 0) {
                sErr = "SetSkillSlot not called for 0x7B";
            } else if (g_tHotkey.nSlot != slot || g_tHotkey.nSkill != sk || (g_tHotkey.nRight != 0) != (right != 0)) {
                sErr = "0x7B SetSkillSlot got (slot=" + std::to_string(g_tHotkey.nSlot) + ", skill=" +
                       std::to_string(g_tHotkey.nSkill) + ", right=" + std::to_string(g_tHotkey.nRight) + "), expected (" +
                       std::to_string(slot) + ", " + std::to_string(sk) + ", " + std::to_string(right) + ")";
            }
            return VerifyKind::Arg;
        }
        case kExpCast: {
            if (d.size() != 8) {
                sErr = "malformed EXP_CAST";
                return VerifyKind::State;
            }
            const uint8_t kind = d[0];
            const uint8_t uType = d[1];
            const uint32_t guid = RdU32(d, 2);
            const uint16_t sk = RdU16(d, 6);
            if (kind == 0) {
                D2UnitStrc* p = CUnit::UnitGetFromId((int32_t)guid, (eD2UnitType)uType);
                D2SkillStrc* pCur = (p && p->pSkillsList) ? p->pSkillsList->pCurrentSkill : nullptr;
                const int got = (pCur && pCur->pRecord) ? pCur->pRecord->skill : -1;
                if (got != sk) {
                    sErr = "cast current skill on unit " + std::to_string(guid) + " = " + std::to_string(got) +
                           ", expected " + std::to_string(sk);
                }
                return VerifyKind::State;
            }
            if (g_tCast.nTimes == 0) {
                sErr = "cast wrap (kind " + std::to_string(kind) + ") not called";
            } else if (g_tCast.nKind != kind || g_tCast.nGuid != guid || g_tCast.nSkill != sk) {
                sErr = "cast wrap got (kind=" + std::to_string(g_tCast.nKind) + ", guid=" + std::to_string(g_tCast.nGuid) +
                       ", skill=" + std::to_string(g_tCast.nSkill) + "), expected (" + std::to_string(kind) + ", " +
                       std::to_string(guid) + ", " + std::to_string(sk) + ")";
            }
            return VerifyKind::Arg;
        }
        case kExpMissile: {
            if (d.size() != 2) {
                sErr = "malformed EXP_MISSILE";
                return VerifyKind::Arg;
            }
            const uint16_t row = RdU16(d, 0);
            if (g_nMissilesCreated != 1 || g_nLastMissileId != row) {
                sErr = "0x73 CreateMissile got (count=" + std::to_string(g_nMissilesCreated) + ", row=" +
                       std::to_string(g_nLastMissileId) + "), expected (1, " + std::to_string(row) + ")";
            }
            return VerifyKind::Arg;
        }
        case kExpOverlay: {
            if (d.size() != 7) {
                sErr = "malformed EXP_OVERLAY";
                return VerifyKind::State;
            }
            const uint8_t uType = d[0];
            const uint32_t guid = RdU32(d, 1);
            const uint16_t ov = RdU16(d, 5);
            D2UnitStrc* p = CUnit::UnitGetFromId((int32_t)guid, (eD2UnitType)uType);
            bool bFound = false;
            int nFirst = -1;
            if (p && p->pGfxInfo) {
                for (D2GfxUnknown_0xa8* cur = p->pGfxInfo->pOverlayList; cur; cur = cur->pNext) {
                    if (nFirst < 0) {
                        nFirst = (int)cur->neOverlayId;
                    }
                    if ((int)cur->neOverlayId == ov) {
                        bFound = true;
                        break;
                    }
                }
            }
            if (!bFound) {
                sErr = "0x11 overlay " + std::to_string(ov) + " not on unit " + std::to_string(guid) +
                       " (head=" + std::to_string(nFirst) + ")";
            }
            return VerifyKind::State;
        }
        case kExpPetOrMon: {
            if (d.size() != 8) {
                sErr = "malformed EXP_PET_OR_MON";
                return VerifyKind::State;
            }
            const uint8_t sub = d[0];
            const uint32_t guid = RdU32(d, 1);
            const uint16_t monCls = RdU16(d, 5);
            const uint8_t petType = d[7];
            if (sub == 0 || sub == 1) {
                D2RosterPetStrc* pPet = D2Client::GAME::RosterPets::FindRosterPet((int)guid);
                if (!pPet) {
                    sErr = "roster pet/merc " + std::to_string(guid) + " not registered";
                } else if (pPet->nRosterClass != monCls || pPet->nSkillID != petType) {
                    sErr = "roster pet " + std::to_string(guid) + " got (class=" + std::to_string(pPet->nRosterClass) +
                           ", type=" + std::to_string(pPet->nSkillID) + "), expected (" + std::to_string(monCls) + ", " +
                           std::to_string(petType) + ")";
                }
                return VerifyKind::State;
            }
            if (sub == 2) {
                D2UnitStrc* p = CUnit::UnitGetFromId((int32_t)guid, UNIT_MONSTER);
                const uint32_t want = (monCls == 0xffff) ? 0xffffffffu : (uint32_t)monCls;
                const uint32_t got = (p && p->pUnitData.pUnitDataMonster) ? (uint32_t)p->pUnitData.pUnitDataMonster->nNecroPetGUID : 0xdeadbeefu;
                if (got != want) {
                    sErr = "0x98 spawner class on unit " + std::to_string(guid) + " = " + std::to_string((int32_t)got) +
                           ", expected " + std::to_string((int32_t)want);
                }
                return VerifyKind::State;
            }
            if (g_tPrecache.nTimes == 0 || g_tPrecache.nMonClass != monCls) {
                sErr = "0xA4 PrecacheMonsterAllModes got (times=" + std::to_string(g_tPrecache.nTimes) + ", class=" +
                       std::to_string(g_tPrecache.nMonClass) + "), expected (1, " + std::to_string(monCls) + ")";
            }
            return VerifyKind::Arg;
        }
        case kExpUseCursor: {
            if (d.size() != 7) {
                sErr = "malformed EXP_USE_CURSOR";
                return VerifyKind::Arg;
            }
            const uint32_t guid = RdU32(d, 0);
            const uint8_t slot = d[4];
            const uint16_t sk = RdU16(d, 5);
            if (g_tCursor.nTimes == 0) {
                sErr = "0x3F HandleItemCursorAssign not called";
            } else if (g_tCursor.nGuid != guid || g_tCursor.nSlot != slot || g_tCursor.nSkill != sk) {
                sErr = "0x3F HandleItemCursorAssign got (guid=" + std::to_string(g_tCursor.nGuid) + ", slot=" +
                       std::to_string(g_tCursor.nSlot) + ", skill=" + std::to_string(g_tCursor.nSkill) + "), expected (" +
                       std::to_string(guid) + ", " + std::to_string(slot) + ", " + std::to_string(sk) + ")";
            }
            return VerifyKind::Arg;
        }
        case kExpPortalArea: {
            if (d.size() != 5) {
                sErr = "malformed EXP_PORTAL_AREA";
                return VerifyKind::State;
            }
            const uint32_t guid = RdU32(d, 0);
            const uint8_t area = d[4];
            D2UnitStrc* p = CUnit::UnitGetFromId((int32_t)guid, UNIT_OBJECT);
            const int got = (p && p->pUnitData.pUnitDataObject) ? (int)p->pUnitData.pUnitDataObject->nShrineId : -1;
            if (got != area) {
                sErr = "0x60 portal area on object " + std::to_string(guid) + " = " + std::to_string(got) +
                       ", expected " + std::to_string(area);
            }
            return VerifyKind::State;
        }
        case kExpMonsterCreate: {
            if (d.size() != 41) {
                sErr = "malformed EXP_MONSTER_CREATE";
                return VerifyKind::Arg;
            }
            const uint32_t guid = RdU32(d, 0);
            const uint16_t cls = RdU16(d, 4);
            const uint16_t x = RdU16(d, 6);
            const uint16_t y = RdU16(d, 8);
            const uint8_t mode = d[10];
            const bool bHasComps = d[11] != 0;
            const bool bHasMods = d[28] != 0;
            const uint8_t nameSeed = d[38];
            const int16_t bossId = RdI16(d, 39);
            if (g_tCreateMon.nTimes != 1) {
                sErr = "0xAC CreateMonster called " + std::to_string(g_tCreateMon.nTimes) + " times, expected 1";
            } else if (g_tCreateMon.nGuid != guid || g_tCreateMon.nClassId != cls || g_tCreateMon.nX != x || g_tCreateMon.nY != y ||
                       g_tCreateMon.nMode != mode || g_tCreateMon.nNameSeed != nameSeed || g_tCreateMon.nBossId != bossId ||
                       g_tCreateMon.bHasComps != bHasComps || g_tCreateMon.bHasMods != bHasMods) {
                sErr = "0xAC CreateMonster mismatch: got(guid=" + std::to_string(g_tCreateMon.nGuid) +
                       ", cls=" + std::to_string(g_tCreateMon.nClassId) + ", pos=" + std::to_string(g_tCreateMon.nX) + "," +
                       std::to_string(g_tCreateMon.nY) + ", mode=" + std::to_string(g_tCreateMon.nMode) +
                       ", hasComps=" + std::to_string(g_tCreateMon.bHasComps) + ", hasMods=" + std::to_string(g_tCreateMon.bHasMods) +
                       ", seed=" + std::to_string(g_tCreateMon.nNameSeed) + ", boss=" + std::to_string(g_tCreateMon.nBossId) +
                       ") expected(guid=" + std::to_string(guid) + ", cls=" + std::to_string(cls) + ", pos=" + std::to_string(x) + "," +
                       std::to_string(y) + ", mode=" + std::to_string(mode) + ", hasComps=" + std::to_string(bHasComps) +
                       ", hasMods=" + std::to_string(bHasMods) + ", seed=" + std::to_string(nameSeed) + ", boss=" + std::to_string(bossId) + ")";
            } else if (bHasComps && memcmp(g_tCreateMon.aComps, d.data() + 12, 16) != 0) {
                for (int c = 0; c < 16; c++) {
                    if (g_tCreateMon.aComps[c] != d[12 + c]) {
                        sErr = "0xAC CreateMonster component[" + std::to_string(c) + "] = " +
                               std::to_string(g_tCreateMon.aComps[c]) + ", expected " + std::to_string(d[12 + c]);
                        break;
                    }
                }
            } else if (bHasMods && memcmp(g_tCreateMon.aMods, d.data() + 29, 9) != 0) {
                for (int m = 0; m < 9; m++) {
                    if (g_tCreateMon.aMods[m] != d[29 + m]) {
                        sErr = "0xAC CreateMonster mod[" + std::to_string(m) + "] = " + std::to_string(g_tCreateMon.aMods[m]) +
                               ", expected " + std::to_string(d[29 + m]);
                        break;
                    }
                }
            }
            return VerifyKind::Arg;
        }
        case kExpUnitClass: {
            if (d.size() != 7) {
                sErr = "malformed EXP_UNIT_CLASS";
                return VerifyKind::State;
            }
            const uint8_t uType = d[0];
            const uint32_t guid = RdU32(d, 1);
            const uint16_t cls = RdU16(d, 5);
            D2UnitStrc* p = CUnit::UnitGetFromId((int32_t)guid, (eD2UnitType)uType);
            if (!p) {
                sErr = "unit type " + std::to_string(uType) + " guid " + std::to_string(guid) + " not created";
            } else if (p->nClassId != cls) {
                sErr = "unit guid " + std::to_string(guid) + " class = " + std::to_string(p->nClassId) +
                       ", expected " + std::to_string(cls);
            }
            return VerifyKind::State;
        }
        case kExpLifecycle: {
            if (d.size() != 9) {
                sErr = "malformed EXP_LIFECYCLE";
                return VerifyKind::State;
            }
            const uint8_t sub = d[0];
            const uint32_t a = RdU32(d, 1);
            const uint32_t b = RdU32(d, 5);
            switch (sub) {
                case 0:
                    if (D2Client::GAME::Game::GetDificulity() != a || (D2Client::GAME::Game::CheckExpansion() != 0) != (b != 0)) {
                        sErr = "0x01 game state got (diff=" + std::to_string(D2Client::GAME::Game::GetDificulity()) +
                               ", exp=" + std::to_string(D2Client::GAME::Game::CheckExpansion()) + "), expected (" +
                               std::to_string(a) + ", " + std::to_string(b) + ")";
                    }
                    return VerifyKind::State;
                case 1:
                    if (g_tLife.nAllocActTimes != 1 || g_tLife.nAct != a || g_tLife.nArea != b) {
                        sErr = "0x03 AllocAct got (times=" + std::to_string(g_tLife.nAllocActTimes) + ", act=" +
                               std::to_string(g_tLife.nAct) + ", area=" + std::to_string(g_tLife.nArea) + "), expected (1, " +
                               std::to_string(a) + ", " + std::to_string(b) + ")";
                    }
                    return VerifyKind::Arg;
                case 2:
                    if (g_tLife.nAddRoomTimes != 1 || g_tLife.nAddLevel != a) {
                        sErr = "0x07 AddRoomData got (times=" + std::to_string(g_tLife.nAddRoomTimes) + ", level=" +
                               std::to_string(g_tLife.nAddLevel) + "), expected (1, " + std::to_string(a) + ")";
                    }
                    return VerifyKind::Arg;
                case 3:
                    if (g_tLife.nRemoveRoomTimes != 1 || g_tLife.nRemoveLevel != a) {
                        sErr = "0x08 RemoveRoomData got (times=" + std::to_string(g_tLife.nRemoveRoomTimes) + ", level=" +
                               std::to_string(g_tLife.nRemoveLevel) + "), expected (1, " + std::to_string(a) + ")";
                    }
                    return VerifyKind::Arg;
                case 4:
                    if (g_tLife.nLoadCofTimes != 1 || g_tLife.nCofAct != a) {
                        sErr = "0x7E LoadMonsterCofArchive got (times=" + std::to_string(g_tLife.nLoadCofTimes) + ", act=" +
                               std::to_string(g_tLife.nCofAct) + "), expected (1, " + std::to_string(a) + ")";
                    }
                    return VerifyKind::Arg;
                case 5:
                    if (D2Client::GAME::Game::ServerLoadingComplete != (int)a) {
                        sErr = "0x05 ServerLoadingComplete = " + std::to_string(D2Client::GAME::Game::ServerLoadingComplete) +
                               ", expected " + std::to_string(a);
                    }
                    return VerifyKind::State;
                case 6:
                    if ((D2CLIENT_ExitVar3 != 0) != (a != 0)) {
                        sErr = "0x06 D2CLIENT_ExitVar3 = " + std::to_string(D2CLIENT_ExitVar3) + ", expected " + std::to_string(a);
                    }
                    return VerifyKind::State;
                default:
                    sErr = "unknown EXP_LIFECYCLE subkind";
                    return VerifyKind::State;
            }
        }
        default:
            sErr = "unknown expect kind " + std::to_string(nKind);
            return VerifyKind::State;
    }
}

struct FrameEntry {
    std::vector<uint8_t> msg;
    uint8_t expectKind = 0;
    std::vector<uint8_t> expectData;
};

int PlayRecordingFile(const char* szPath) {
    std::ifstream f(szPath, std::ios::binary);
    if (!f) {
        fprintf(stderr, "cannot open recording: %s\n", szPath);
        return 1;
    }
    char aMagic[4] = {};
    uint32_t nCount = 0;
    if (!f.read(aMagic, 4) || memcmp(aMagic, "XWR2", 4) != 0 || !f.read((char*)&nCount, 4)) {
        fprintf(stderr, "bad recording header (expected XWR2)\n");
        return 1;
    }
    std::vector<FrameEntry> aEntries;
    aEntries.reserve(nCount);
    for (uint32_t i = 0; i < nCount; i++) {
        uint16_t nMsgLen = 0, nExpLen = 0;
        uint8_t nExpKind = 0;
        if (!f.read((char*)&nMsgLen, 2)) {
            fprintf(stderr, "truncated recording at frame %u\n", i);
            return 1;
        }
        FrameEntry e;
        e.msg.resize(nMsgLen);
        if (!f.read((char*)e.msg.data(), nMsgLen) || !f.read((char*)&nExpKind, 1) || !f.read((char*)&nExpLen, 2)) {
            fprintf(stderr, "truncated recording payload at frame %u\n", i);
            return 1;
        }
        e.expectKind = nExpKind;
        e.expectData.resize(nExpLen);
        if (nExpLen > 0 && !f.read((char*)e.expectData.data(), nExpLen)) {
            fprintf(stderr, "truncated recording expect at frame %u\n", i);
            return 1;
        }
        aEntries.push_back(std::move(e));
    }
    if (f.peek() != std::ifstream::traits_type::eof()) {
        fprintf(stderr, "trailing bytes after %u frames\n", nCount);
        return 1;
    }

    int nFailed = 0;
    constexpr size_t kManifestLen = sizeof(kManifest) / sizeof(kManifest[0]);
    if (aEntries.size() != kManifestLen) {
        fprintf(stderr, "FAIL manifest mismatch: recording has %zu frames, expected %zu\n", aEntries.size(), kManifestLen);
        for (size_t i = 0; i < std::min(aEntries.size(), kManifestLen); i++) {
            const uint8_t got = aEntries[i].msg.empty() ? 0 : aEntries[i].msg[0];
            if (got != kManifest[i]) {
                fprintf(stderr, "FAIL manifest first diff at slot %zu: got 0x%02X, expected 0x%02X\n", i, got, kManifest[i]);
                break;
            }
        }
        nFailed++;
    } else {
        for (size_t i = 0; i < kManifestLen; i++) {
            const uint8_t got = aEntries[i].msg.empty() ? 0 : aEntries[i].msg[0];
            if (got != kManifest[i]) {
                fprintf(stderr, "FAIL manifest mismatch at slot %zu: got 0x%02X, expected 0x%02X\n", i, got, kManifest[i]);
                nFailed++;
                break;
            }
        }
    }

    SetupPreGame();
    std::set<uint8_t> sStateCmp, sArgCmp, sNoFaultOnly, sWithUnit, sNoUnit, sFailed;
    int nPassed = 0;
    for (size_t i = 0; i < aEntries.size(); i++) {
        const auto& e = aEntries[i];
        const uint8_t op = e.msg.empty() ? 0 : e.msg[0];
        std::string sErr;
        if (!PlayOne(e.msg, sErr)) {
            nFailed++;
            sFailed.insert(op);
            fprintf(stderr, "FAIL msg[%zu] 0x%02X (%zu B): %s\n", i, op, e.msg.size(), sErr.c_str());
            HostMessages::Reset();
            g_sFault.clear();
            continue;
        }
        const bool bRan = g_bHandlerRan;
        const bool bHitUnit = g_bHitExistingUnit;
        const VerifyKind eVk = CheckExpect(e.expectKind, e.expectData, sErr);
        if (!sErr.empty()) {
            nFailed++;
            sFailed.insert(op);
            fprintf(stderr, "FAIL msg[%zu] 0x%02X expect: %s\n", i, op, sErr.c_str());
            continue;
        }
        nPassed++;
        if (bRan && bHitUnit) {
            sWithUnit.insert(op);
        } else if (bRan) {
            sNoUnit.insert(op);
        }
        if (eVk == VerifyKind::State) {
            sStateCmp.insert(op);
        } else if (eVk == VerifyKind::Arg) {
            sArgCmp.insert(op);
        } else {
            sNoFaultOnly.insert(op);
        }
    }
    for (uint8_t op : sWithUnit) {
        sNoUnit.erase(op);
    }
    for (uint8_t op : sStateCmp) {
        sArgCmp.erase(op);
        sNoFaultOnly.erase(op);
    }
    for (uint8_t op : sArgCmp) {
        sNoFaultOnly.erase(op);
    }

    const auto PrintSet = [](const char* szLabel, const std::set<uint8_t>& s) {
        printf("%s (%zu):", szLabel, s.size());
        for (uint8_t op : s) {
            printf(" 0x%02X", op);
        }
        printf("\n");
    };
    printf("recording %s: %d passed, %d failed (%zu messages)\n", szPath, nPassed, nFailed, aEntries.size());
    PrintSet("state-compared", sStateCmp);
    PrintSet("arg-compared", sArgCmp);
    PrintSet("only-no-fault", sNoFaultOnly);
    PrintSet("measured-reached-with-unit", sWithUnit);
    PrintSet("measured-reached-no-unit", sNoUnit);
    PrintSet("failed-opcodes", sFailed);
    return nFailed ? 1 : 0;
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
        g_tCreateMon = {};
        D2Client::UNIT::CUnit::CreateMonster(&sTest, nullptr, nullptr, 0, 0, 0);
        const bool bSummonTripped = (g_tCreateMon.nTimes == 1);
        printf("counter self-proof: movement_tripped=%d (path_points=%u) summon_tripped=%d (count=%d)\n",
               bMoveTripped ? 1 : 0, pDyn ? pDyn->dwPathPoints : 0u, bSummonTripped ? 1 : 0, g_tCreateMon.nTimes);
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
                    D2Client::GAME::Game::sgpDrlgAct->pRoom->pRoomEx->pLevel->eD2LevelId = LEVEL_BloodMoor;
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
                                        bOk ? 1 : 0, g_nMissilesCreated, g_nLastMissileId, g_tCreateMon.nTimes, bMoved ? 1 : 0, nAnimMode, sLocalErr.c_str());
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
            D2Client::GAME::Game::sgpDrlgAct->pRoom->pRoomEx->pLevel->eD2LevelId = LEVEL_BloodMoor;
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
                                bOk ? 1 : 0, g_nMissilesCreated, g_nLastMissileId, nInitialLive, nTicks, nFinalLive, g_tCreateMon.nTimes, sLocalErr.c_str());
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

    int nFailures = NegativeProofs();
    const char* szRec = argc > 1 ? argv[1] : getenv("XPLAY_WORLD_RECORDING");
    const char* szStandIn = getenv("XPLAY_STANDIN_CHECK");
    const bool bHasRec = szRec && *szRec;
    const bool bHasStandIn = szStandIn && *szStandIn;
    if (!bHasRec && !bHasStandIn) {
        printf("no recording supplied (set XPLAY_WORLD_RECORDING or pass path); %d negative-proof failures -> SKIP\n", nFailures);
        fflush(nullptr);
        _exit(nFailures ? 1 : 77);
    }

    bool bLoadedReal = false;
    const char* szRealFlag = getenv("XPLAY_REAL_TABLES");
    const char* szClassicDir = getenv("XPLAY_CLASSIC_TABLES");
    if (szRealFlag && *szRealFlag && szClassicDir && *szClassicDir) {
        if (!LoadAllRealTables(szClassicDir)) {
            fprintf(stderr, "failed to load real tables from %s\n", szClassicDir);
            _exit(1);
        }
        bLoadedReal = true;
        printf("loaded full real classic tables from %s\n", szClassicDir);
    }

    if (bHasRec) {
        nFailures += PlayRecordingFile(szRec);
        Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);
    }
    if (bHasStandIn) {
        nFailures += StandInProofs(szClassicDir, bLoadedReal);
    }
    printf("%d failed\n", nFailures);
    fflush(nullptr);
    _exit(nFailures ? 1 : 0);
}
