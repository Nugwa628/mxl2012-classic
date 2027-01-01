// What a Wi-Fi game takes from its host, and a realm game from its server (HostMessages.h). Refused is only what the original would halt on, or index or follow outside its tables.
#include "Source/D2Client/Game/HostMessages.h"

#if D2_HOST_CHECKS

#include <cstdio>
#include <cstring>

#include "Source/D2CMP/D2CMP.h"
#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/Engine/Cursor.data.h"
#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/Game/ModChannels.h"
#include "Source/D2Client/Game/RealmTables.h"
#include "Source/D2Client/Game/Roster.h"
#include "Source/D2Client/Game/RosterPets.h"
#include "Source/D2Client/UI/Dialog.h"
#include "Source/D2Client/UI/ExtraPages.h"
#include "Source/D2Client/UI/Text.h"
#include "Source/D2Client/UI/npcmenu.data.h"
#include "Source/D2Client/Unit/CUnit.h"
#include "Source/D2Client/Unit/Player.h"
#include "Source/D2Common/Collision.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2DynamicPathStrc.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/DataTbls.h"
#include "Source/D2Common/Drlg/Drlg.h"
#include "Source/D2Common/Dungeon/Dungeon.h"
#include "Source/D2Common/Inventory/CharmPage.h"
#include "Source/D2Common/Inventory/Inventory.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/Skills/Skills.h"
#include "Source/D2Common/Stats/StatsEx.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Net/Src/Client.h"
#include "Source/D2Net/Src/ClassicSp.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/Fog/Src/ErrorManager.h"
#include "Source/StormMac/Win32Posix/Win32PosixKernel.h"
#include "Source/StormMac/Win32Posix/WifiPlay.h"
#include "xplay/include/d2_xplay_client.h"

namespace D2Client::GAME::HostMessages {

namespace {

#if D2_WIFI_PLAY
namespace Wifi = Win32Posix::Wifi;
#endif

constexpr int kUnitTypes = 6;
constexpr int kDifficulties = 3;
constexpr int kActs = 5;
constexpr int kCutScenes = 8;
constexpr int kQuestEvents = 20;
constexpr int kQuests = 41;
constexpr int kQuestSteps = 15;       // gaQuestDescData_*[32], two texts and the next one for each
constexpr int kPresetTexts = 8;
constexpr int kTextColors = 19;       // the font's last colour table before the end of the renderer's list
constexpr int kStateTransforms = 8;   // aFlagBytes[0]: another look, which only players, monsters and objects have
constexpr int kNoNpc = 6;             // 0x28: the quests alone
constexpr int kHotkeys = 16;
constexpr int kMonsterMessages = 30;   // gaMonMsgAnimModeTable
constexpr int kMonsterModifiers = 44;  // gapMonUniqueModInitFuncs
constexpr int kPathTypes = 17;         // PATHTYPEFUNC
constexpr int kDurielsLeap = 0x65;     // a path type of the server's; SCmd.cpp keeps it from the client's table
constexpr int kEnvironmentCycles = 6;
constexpr int kObjectModes = 8;
constexpr int kItemModes = 7;
constexpr int kBodySlots = 13;
constexpr int kPlayerModes = 20;
constexpr int kSkillStartsForItems = 4;  // aFlagBytes[4]: an item's skill is cast like the unit's own
constexpr int kSkillCharges = 4;          // aFlagBytes[0]: 0xA3 holds the number of charges, a row of the skill's own; else any number
constexpr int kMostUnitsInOneChain = 512;  // of 128 for each type; the server itself never has a tenth of it
constexpr int kHireling = 7;               // the kind of a pet
constexpr int kMostListed = 4096;          // pets, bodies and players: no list of the client's has an end of its own

constexpr int kMostItemBytes = 252;       // SCmdItemEx copies no more
constexpr int kNameBytes = 16, kGuildTagBytes = 3, kGuildNameBytes = 27;  // D2RosterStrc, the last two without their end

constexpr uint16_t kPagesWelcome = 101, kPagesMoveDone = 102, kPagesLayout = 103;

struct Halt {};

const char* s_szFault;
int s_nPets, s_nBodies, s_nPlayers;
thread_local bool t_bArmed, t_bInStep;
thread_local int t_nHeld;

uint16_t U16(const uint8_t* p) {
    uint16_t n;
    memcpy(&n, p, sizeof(n));
    return n;
}

int32_t I32(const uint8_t* p) {
    int32_t n;
    memcpy(&n, p, sizeof(n));
    return n;
}

const D2DataTableTxtStrc& Tables() { return *D2Common::ITEMS::Items::sgptDataTable; }

bool IsSkill(int n) { return n < Tables().nTxtSkillsCount; }

// A cast sets the skill's mode, and one that players don't have has no picture to load.
bool Casts(const D2UnitStrc* pUnit, int nSkill) {
    return IsSkill(nSkill) && (!pUnit || pUnit->eUnitType != UNIT_PLAYER || (uint8_t)Tables().pTxtSkills[nSkill].anim < kPlayerModes);
}

bool Counts(int* pn, bool bMore) {
    *pn += bMore ? 1 : *pn > 0 ? -1 : 0;
    return *pn <= kMostListed;
}

// A message that states its own size has to hold what is read from it whatever stands there. That it isn't cut SCmd.cpp has seen to.
const char* WrongSize(const uint8_t* p) {
    bool bGood = true;
    switch (p[0]) {
        case 0x16:
            bGood = U16(p + 1) >= 4 + 9 * p[3];
            break;
        case 0x3e:  // its five numbers at their shortest
            bGood = p[1] >= 7;
            break;
        case 0x5b: {
            const char* pTag = (const char*)p + 0x22;
            const int nTexts = U16(p + 1) - 0x22;
            const int nTag = nTexts > 0 ? (int)strnlen(pTag, nTexts) : 0;
            const int nName = nTag + 1 < nTexts ? (int)strnlen(pTag + nTag + 1, nTexts - nTag - 1) : 0;
            bGood = nTag + 1 + nName < nTexts && nTag <= kGuildTagBytes && nName <= kGuildNameBytes && memchr(p + 8, 0, kNameBytes);
            break;
        }
        case 0x9c:
            bGood = p[2] > 8 && p[2] <= kMostItemBytes;
            break;
        case 0x9d:  // its handler copies 257, more than a byte can say
            bGood = p[2] > 0xd;
            break;
        case 0xa8:  // the end mark of its list alone takes two bytes; one that is missing further on SCmd.cpp finds
            bGood = p[6] >= 10;
            break;
        case 0xaa:
            bGood = p[6] >= 8;
            break;
        case 0xac:
            bGood = p[12] >= 14;
            break;
    }
    return bGood ? nullptr : "scmd.size";
}

// A pet that comes again only gets its entry anew, and the player's own hireling keeps it when it goes.
bool CountsPet(int32_t nGuid, bool bMore) {
    const D2RosterPetStrc* pPet = RosterPets::FindRosterPet(nGuid);
    const D2UnitStrc* pPlayer = UNIT::Player::GetPlayerUnitUI();
    const bool bKept = pPet && pPet->nSkillID == kHireling && pPlayer && (uint32_t)pPet->nOwnerGUID == pPlayer->nUnitGUID;
    if (bMore ? pPet != nullptr : !pPet || bKept) {
        return true;
    }
    return Counts(&s_nPets, bMore);
}

// The experience of a level is looked up in every frame.
const char* WrongLevel(const D2UnitStrc* pUnit, int nStat, int64_t nValue, bool bAdd) {
    if (nStat != UNITSTAT_level) {
        return nullptr;
    }
    if (bAdd && pUnit) {
        nValue += D2Common::Stats::StatsEx::GetUnitStat((D2UnitStrc*)pUnit, UNITSTAT_level, 0);
    }
    const int nClass = pUnit && pUnit->eUnitType == UNIT_PLAYER ? pUnit->nClassId : 0;
    return nValue >= 0 && nValue <= D2Common::DATATBLS::DataTbls::ExperienceGetMaxLevel(nClass) ? nullptr : "scmd.level_stat";
}

bool Moves(const D2UnitStrc* pUnit) {
    const int nType = pUnit->eUnitType;
    return (nType == UNIT_PLAYER || nType == UNIT_MONSTER || nType == UNIT_MISSILE) && pUnit->pPath.pDynamicPath;
}

bool IsInARoom(int nX, int nY) {
    if (!nX && !nY) {
        return false;
    }
    D2UnitStrc* pPlayer = UNIT::Player::GetPlayerUnitUI();
    return (pPlayer && D2Common::Collision::DungeonFindRoomGame(D2Common::Units::UnitGetRoom(pPlayer), nX, nY)) ||
           (Game::sgpDrlgAct && D2Common::DUNGEON::Dungeon::FindRoomBySubtileCoordinates(Game::sgpDrlgAct, nX, nY));
}

bool HasPlace(int nType, int32_t nGuid) {
    int n = 0;
    for (const D2UnitStrc* p = UNIT::CUnit::ServerSideUnitHashTables[nType][nGuid & 0x7f]; p; p = p->pListNext) {
        n++;
    }
    return n < kMostUnitsInOneChain;
}

// A new act frees the old one; an honest host has taken its units out of the rooms by then, the client's own may still stand there.
bool UnitsInRooms() {
    for (int nType = 0; nType < UNIT_COUNT; nType++) {
        for (D2UnitStrc* p : UNIT::CUnit::ServerSideUnitHashTables[nType]) {
            for (; p; p = p->pListNext) {
                if (nType != UNIT_ITEM && p->pPath.pStaticPath && D2Common::Units::UnitGetRoom(p)) {
                    return true;
                }
            }
        }
    }
    return false;
}

const char* WrongRoom(const uint8_t* p) {
    D2DrlgActStrc* pAct = Game::sgpDrlgAct;
    const int nLevel = p[5];
    if (!pAct) {
        return "scmd.no_act";
    }
    D2DrlgStrc* pDrlg = D2Common::DUNGEON::Dungeon::GetDrlgFromAct(pAct);
    if (nLevel == 0 || nLevel >= Tables().nTxtLevelsSize || !pDrlg || D2Common::Drlg::GetActNoFromLevelNumber((eD2LevelId)nLevel) != pDrlg->nActNo) {
        return "scmd.level";
    }
    D2DrlgLevelStrc* pLevel = D2Common::Drlg::GetLevelAndAlloc(pDrlg, nLevel);
    return pLevel && D2Common::Drlg::GetRoomOfCoords(U16(p + 1), U16(p + 3), pDrlg, nullptr, pLevel) ? nullptr : "scmd.room";
}

// A mode's picture is loaded with the mode, and one the object doesn't have halts.
bool HasMode(int nClassId, uint32_t nMode) {
    return (uint32_t)nClassId < (uint32_t)D2Common::DATATBLS::ObjectTbls::nTxtObjectsSize && nMode < kObjectModes &&
           D2Common::DATATBLS::ObjectTbls::ObjectsGetLine(nClassId)->Mode[nMode] == 1;
}

// p[6]: a message of UnitMode::HandleMessage; p + nTarget: a unit's type for those that walk to one.
const char* WrongUnitMessage(const uint8_t* p) {
    const D2UnitStrc* pUnit = UNIT::CUnit::UnitGetFromId(I32(p + 2), (eD2UnitType)p[1]);
    if (!pUnit) {
        return nullptr;
    }
    const int nMessage = p[6];
    if ((p[0] == 0x0f || p[0] == 0x10) && !Moves(pUnit)) {
        return "scmd.unit_type";
    }
    switch (pUnit->eUnitType) {
        case UNIT_PLAYER: {
            constexpr uint32_t kKnown = 1u << 0 | 1u << 1 | 1u << 2 | 1u << 6 | 1u << 7 | 1u << 8 | 1u << 9 | 1u << 0x12 | 1u << 0x13 | 1u << 0x14 | 1u << 0x17 | 1u << 0x18 | 1u << 0x19;
            if (nMessage >= 32 || !(kKnown >> nMessage & 1) || !Moves(pUnit)) {
                return "scmd.message";
            }
            if (nMessage == 2) {
                D2UnitStrc* pPlayer = UNIT::Player::GetPlayerUnitUI();
                if (!pPlayer || !D2Common::Skills::GetSkillByIdAndOwner(pPlayer, SKILL_Kick, -1) || !D2Common::Skills::GetSkillByIdAndOwner(pPlayer, SKILL_Attack, -1)) {
                    return "scmd.message";
                }
            }
            break;
        }
        case UNIT_MONSTER:
            // 0x15 and 0x16 cast a skill, and these messages have no room for one.
            if (nMessage >= kMonsterMessages || nMessage == 0x15 || nMessage == 0x16 || !Moves(pUnit) || (nMessage == 9 && !UNIT::Player::GetPlayerUnitUI())) {
                return "scmd.message";
            }
            break;
        case UNIT_OBJECT:
            // 3 sets a mode, 0x15 is a skill.
            if (nMessage != 3 || p[0] == 0x0c || !HasMode(pUnit->nClassId, p[0] == 0x0e ? I32(p + 8) : U16(p + 9))) {
                return "scmd.message";
            }
            break;
        case UNIT_ITEM:
            if (p[0] != 0x0e || (nMessage == 2 && (uint32_t)I32(p + 8) >= kItemModes)) {  // the others take its mode from what is no mode
                return "scmd.message";
            }
            break;
        default:
            break;
    }
    const bool bToUnit = nMessage == 0 || nMessage == 2 || nMessage == 0x18 || pUnit->eUnitType == UNIT_MONSTER;
    if (bToUnit && (p[0] == 0x0e || p[0] == 0x10) && pUnit->eUnitType <= UNIT_MONSTER && p[7] >= kUnitTypes) {
        return "scmd.target_type";
    }
    return nullptr;
}

const char* WrongMonsterMessage(const uint8_t* p) {
    const D2UnitStrc* pUnit = UNIT::CUnit::UnitGetFromId(I32(p + 1), UNIT_MONSTER);
    if (!pUnit) {
        return nullptr;
    }
    const int nMessage = p[5];
    const bool bAtUnit = p[0] == 0x68 || p[0] == 0x6a || p[0] == 0x6c;
    if (!Moves(pUnit) || (p[0] != 0x6d && (nMessage >= kMonsterMessages || nMessage == 0x15 || nMessage == 0x16 || (nMessage == 9 && !UNIT::Player::GetPlayerUnitUI())))) {
        return "scmd.message";
    }
    if (bAtUnit && p[p[0] == 0x68 ? 0x0a : 6] >= kUnitTypes) {
        return "scmd.target_type";
    }
    if (p[0] == 0x67 || p[0] == 0x68) {
        const int nPath = p[p[0] == 0x67 ? 0x0c : 0x11];
        // These three have no way of walking: one of the missiles' and two that nothing uses.
        if ((nPath >= kPathTypes && nPath != kDurielsLeap) || nPath == 4 || nPath == 10 || nPath == 14) {
            return "scmd.path_type";
        }
    }
    return nullptr;
}

const char* WrongWarp(const uint8_t* p) {
    const D2UnitStrc* pUnit = UNIT::CUnit::UnitGetFromId(I32(p + 2), (eD2UnitType)p[1]);
    if (!pUnit) {
        return nullptr;
    }
    if (!Moves(pUnit)) {
        return "scmd.unit_type";
    }
    return IsInARoom(U16(p + 6), U16(p + 8)) && U16(p + 6) && U16(p + 8) ? nullptr : "scmd.place";
}

const char* WrongNewUnit(const uint8_t* p, int nType, int32_t nGuid, int nX, int nY, bool bMayBeNowhere) {
    if (nGuid == -1) {
        return "scmd.guid";
    }
    if (!HasPlace(nType, nGuid)) {
        return "scmd.units";
    }
    return (bMayBeNowhere && !nX && !nY) || IsInARoom(nX, nY) ? nullptr : "scmd.place";
}

bool HoldsItems(D2UnitStrc* pUnit) { return pUnit->pInventory && D2Common::INVENTORY::Inventory::GetFirstItem(pUnit->pInventory); }

const char* WrongItemMessage(const uint8_t* p) {
    const bool bOwned = p[0] == 0x9d;
    const int nAction = p[1];
    const int32_t nGuid = I32(p + 4);
    const D2UnitStrc* pPlayer = UNIT::Player::GetPlayerUnitUI();
    if (!pPlayer || !pPlayer->pInventory) {
        return "scmd.no_player";
    }
    if (nGuid == -1 || !HasPlace(UNIT_ITEM, nGuid)) {
        return "scmd.units";
    }
    HostItem tItem;
    const int nHead = bOwned ? 0xd : 8;
    if (const char* szWrong = WrongItem(p + nHead, p[2] - nHead, &tItem)) {
        return szWrong;
    }
    D2UnitStrc* pItem = UNIT::CUnit::UnitGetFromId(nGuid, UNIT_ITEM);
    const bool bLies = tItem.nMode == 3 || tItem.nMode == 5;
    const bool bToGround = !bOwned && (nAction == 0 || nAction == 2 || nAction == 3);
    if (bToGround ? !IsInARoom(tItem.nX, tItem.nY) : bLies) {
        return "item.place";
    }
    // 4 gives an item that is here the new flags, but not the new name.
    if (nAction == 4 && !bOwned && pItem && (tItem.nFlags & ITEMFLAG_RUNEWORD) && !(tItem.nFlags & ITEMFLAG_RELOAD) && !IsName(D2Common::ITEMS::Items::GetMagicPrefix(pItem, 0))) {
        return "item.runeword";
    }
    if (!bOwned) {
        // 10 reads the item anew where it lies: of another size it would leave its cells.
        return nAction == 10 && (!pItem || pItem->nClassId != tItem.nClass) ? "item.code" : nullptr;
    }
    const int nOwnerType = p[8];
    if (nOwnerType != UNIT_PLAYER && nOwnerType != UNIT_MONSTER && (nOwnerType != UNIT_ITEM || (nAction != 5 && nAction != 0x13))) {
        return "item.owner";
    }
    const bool bWorn = (nAction >= 6 && nAction <= 9) || nAction == 0x11 || nAction == 0x14 || nAction == 0x17 || (nAction == 0x15 && tItem.nMode == 1);
    if (bWorn && tItem.nBodyLoc >= kBodySlots) {
        return "item.place";
    }
    // An item in itself, or in one that lies in it, would be freed for ever.
    if (nAction == 0x13 && nOwnerType == UNIT_ITEM && (I32(p + 9) == nGuid || (pItem && HoldsItems(pItem)))) {
        return "item.owner";
    }
    return nullptr;
}

// Items have states of their own; those of an object, a missile or a warp no server sends, and the client halts on them.
const char* WrongState(const uint8_t* p) {
    const D2UnitStrc* pUnit = UNIT::CUnit::UnitGetFromId(I32(p + 2), (eD2UnitType)p[1]);
    const int nState = p[0] == 0xa8 ? p[7] : p[6];
    if (p[0] == 0xa8 && nState >= Tables().nTxtStatesSize) {
        return "scmd.state";
    }
    if (!pUnit || Moves(pUnit) && pUnit->eUnitType != UNIT_MISSILE) {
        return nullptr;
    }
    if (pUnit->eUnitType != UNIT_ITEM || p[0] == 0xaa) {
        return "scmd.unit_type";
    }
    if (nState >= Tables().nTxtStatesSize) {
        return nullptr;
    }
    const D2StatesTxt& tState = Tables().pTxtStates[nState];
    // The functions of states are written for units that walk; no server sends one for an item.
    return tState.setfunc > 0 || tState.remfunc > 0 || (tState.aFlagBytes[0] & kStateTransforms) ? "scmd.state" : nullptr;
}

const char* WrongNpc(const uint8_t* p) {
    if (p[1] == kNoNpc) {
        return nullptr;
    }
    if (p[1] != UNIT_MONSTER) {
        return "scmd.unit_type";
    }
    const D2UnitStrc* pUnit = UNIT::CUnit::UnitGetFromId(I32(p + 2), UNIT_MONSTER);
    if (!pUnit) {
        return nullptr;
    }
    const D2UnitStrc* pPlayer = UNIT::Player::GetPlayerUnitUI();
    if (!pPlayer || !pPlayer->pInventory) {
        return "scmd.no_player";
    }
    return UI::npcmenu::gNpcMenuState.bInitialized || UI::Text::GetOverheadGlobalPointer() ? nullptr : "scmd.npc";
}

const char* WrongCube(const uint8_t* p) {
    switch (p[5]) {
        case 0: case 1: case 4: case 6: case 7:
            return nullptr;
        case 5: {
            const D2UnitStrc* pPlayer = UNIT::Player::GetPlayerUnitUI();
            return pPlayer && pPlayer->pInventory ? nullptr : "scmd.no_player";
        }
    }
    return "scmd.cube";
}

// Where a message names a unit: its type byte is read as a table's row.
bool HasUnitType(int nMessage) {
    switch (nMessage) {
        case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x0e: case 0x0f: case 0x10: case 0x11: case 0x15: case 0x21: case 0x27: case 0x2c:
        case 0x42: case 0x47: case 0x48: case 0x4c: case 0x4d: case 0x76: case 0x7c: case 0x7d: case 0x8a: case 0x92: case 0x99: case 0x9a:
        case 0xa5: case 0xa7: case 0xa8: case 0xa9: case 0xaa: case 0xab:
            return true;
    }
    return false;
}

const char* Wrong(const uint8_t* p) {
    const int nMessage = p[0];
    // A level's exit only ever goes away again; its short path has no direction and no speed.
    if (HasUnitType(nMessage) && (p[1] >= kUnitTypes || (p[1] == UNIT_WARP && nMessage != 0x0a))) {
        return "scmd.unit_type";
    }
    if (const char* szWrong = WrongSize(p)) {
        return szWrong;
    }
    D2UnitStrc* pPlayer = UNIT::Player::GetPlayerUnitUI();
    switch (nMessage) {
        case 0x01:  // sets the whole screen up anew; what is open would click into nothing
            if (pPlayer || Game::sgpDrlgAct || UI::Dialog::GetDialogCounter()) {
                return "scmd.game";
            }
            return p[1] < kDifficulties ? nullptr : "scmd.difficulty";
        case 0x03:
            if (p[1] >= kActs || U16(p + 6) >= Tables().nTxtLevelsSize) {
                return "scmd.act";
            }
            return Game::sgpDrlgAct && (Game::ServerLoadingComplete || UnitsInRooms()) ? "scmd.act_units" : nullptr;
        case 0x04:
            return UNIT::CUnit::GetCurrentRoom() ? nullptr : "scmd.no_room";
        case 0x07: case 0x08:
            return WrongRoom(p);
        case 0x09:
            return p[1] == UNIT_WARP ? WrongNewUnit(p, UNIT_WARP, I32(p + 2), U16(p + 7), U16(p + 9), false) : "scmd.unit_type";
        case 0x0a:  // the world's next step would halt without the player; while it loads there may be none
            return Game::ServerLoadingComplete && pPlayer && p[1] == UNIT_PLAYER && pPlayer->nUnitGUID == (uint32_t)I32(p + 2) ? "scmd.no_player" : nullptr;
        case 0x0b:
            return p[1] != UNIT_PLAYER ? "scmd.unit_type" : pPlayer ? "scmd.own_player" : nullptr;
        case 0x0c: case 0x0d: case 0x0e: case 0x0f: case 0x10:
            return WrongUnitMessage(p);
        case 0x15:
            return WrongWarp(p);
        case 0x16:
            for (int i = 0; i < p[3]; i++) {
                const uint8_t* pOne = p + 4 + 9 * i;
                const D2UnitStrc* pUnit = pOne[0] < kUnitTypes ? UNIT::CUnit::UnitGetFromId(I32(pOne + 1), (eD2UnitType)pOne[0]) : nullptr;
                if (pOne[0] >= kUnitTypes || (pUnit && !Moves(pUnit))) {
                    return "scmd.unit_type";
                }
            }
            return nullptr;
        case 0x19: case 0x1a: case 0x1b: case 0x1c: case 0x5f:
            return pPlayer ? nullptr : "scmd.no_player";
        case 0x1d: case 0x1e: case 0x1f:
            return pPlayer ? WrongLevel(pPlayer, p[1], nMessage == 0x1d ? p[2] : nMessage == 0x1e ? U16(p + 2) : I32(p + 2), false) : "scmd.no_player";
        case 0x20:
            return WrongLevel(UNIT::CUnit::UnitGetFromId(I32(p + 1), UNIT_PLAYER), p[5], I32(p + 6), false);
        case 0x21:
            return IsSkill(U16(p + 7)) ? nullptr : "scmd.skill";
        case 0x22: {
            D2UnitStrc* pUnit = UNIT::CUnit::UnitGetFromId(I32(p + 3), UNIT_PLAYER);
            return p[0x0b] || !pUnit || D2Common::Skills::GetSkillByIdAndOwner(pUnit, (eD2Skills)U16(p + 7), -1) ? nullptr : "scmd.skill";
        }
        case 0x23:
            return IsSkill(U16(p + 7)) ? nullptr : "scmd.skill";
        case 0x26:
            if (p[3] >= kUnitTypes) {
                return "scmd.unit_type";
            }
            return p[8] < kTextColors || (p[1] != 1 && p[1] != 4 && p[1] != 7) ? nullptr : "scmd.color";
        case 0x27:
            if (p[1] == UNIT_MONSTER) {
                return p[6] < kPresetTexts ? nullptr : "scmd.text";
            }
            return p[1] == UNIT_OBJECT || UI::Text::GetOverheadGlobalPointer() ? nullptr : "scmd.text";
        case 0x28:
            return WrongNpc(p);
        case 0x2b:  // the stash of Wi-Fi play, and of a realm that shares it
            return IsRealm() && xp_has_shared_stash() != 1 ? "scmd.unused" : nullptr;
        case 0xae:  // the watcher of the company's own servers
            return IsRealm() ? "scmd.unused" : nullptr;
        case 0x3f: {
            const DC6* pPictures = Cursor::pCursorsDC6[6];
            const bool bEmptied = p[1] == 0xff && U16(p + 6) == 0xffff;
            return bEmptied || (pPictures && p[1] < D2CMP::SRC::CelCmp::ImageGetFramesCount((DC6*)pPictures)) ? nullptr : "scmd.picture";
        }
        case 0x4c: {
            const D2UnitStrc* pUnit = UNIT::CUnit::UnitGetFromId(I32(p + 2), (eD2UnitType)p[1]);
            if (!Casts(pUnit, U16(p + 6))) {
                return "scmd.skill";
            }
            return p[9] >= kUnitTypes ? "scmd.target_type" : pUnit && !Moves(pUnit) ? "scmd.unit_type" : nullptr;
        }
        case 0x4d: {
            if (p[1] == UNIT_OBJECT) {
                return nullptr;  // a shrine: the number is the player's who used it
            }
            const D2UnitStrc* pUnit = UNIT::CUnit::UnitGetFromId(I32(p + 2), (eD2UnitType)p[1]);
            if (I32(p + 6) < 0 || !Casts(pUnit, I32(p + 6))) {
                return "scmd.skill";
            }
            return pUnit && !Moves(pUnit) ? "scmd.unit_type" : nullptr;
        }
        case 0x51:
            if (p[1] != UNIT_OBJECT) {
                return "scmd.unit_type";
            }
            if (!HasMode(U16(p + 6), p[0x0c])) {
                return "scmd.object";
            }
            return WrongNewUnit(p, UNIT_OBJECT, I32(p + 2), U16(p + 8), U16(p + 0x0a), false);
        case 0x52:
            for (int i = 1; i <= kQuests; i++) {
                if (p[i] >= kQuestSteps) {
                    return "scmd.quest";
                }
            }
            return nullptr;
        case 0x53:
            if (!pPlayer) {
                return "scmd.no_player";
            }
            return (uint32_t)I32(p + 1) < kEnvironmentCycles && I32(p + 5) >= 0 ? nullptr : "scmd.environment";
        case 0x57:
            return p[8] < kMonsterModifiers && p[9] < kMonsterModifiers && p[10] < kMonsterModifiers ? nullptr : "scmd.monster_mods";
        case 0x58:
            return WrongCube(p);
        case 0x59:
            if (!memchr(p + 6, 0, kNameBytes)) {
                return "scmd.text";
            }
            if (pPlayer && pPlayer->nUnitGUID == (uint32_t)I32(p + 1)) {
                return "scmd.own_player";  // made anew, the player at play would be gone
            }
            return p[5] < Tables().nTxtCharStatsSize ? WrongNewUnit(p, UNIT_PLAYER, I32(p + 1), U16(p + 0x16), U16(p + 0x18), true) : "scmd.class";
        case 0x5a:
            if (!memchr(p + 8, 0, kNameBytes) || !memchr(p + 0x18, 0, kNameBytes)) {
                return "scmd.text";
            }
            if (p[1] == 6 && p[7] == UNIT_OBJECT && (uint32_t)I32(p + 3) >= (uint32_t)D2Common::DATATBLS::ObjectTbls::nTxtObjectsSize) {
                return "scmd.object";
            }
            return p[2] < kTextColors || p[1] == 12 || p[1] == 14 || p[1] > 18 ? nullptr : "scmd.color";
        case 0x5b:
            return I32(p + 3) == -1 ? "scmd.guid" : p[7] >= Tables().nTxtCharStatsSize ? "scmd.class" : Counts(&s_nPlayers, true) ? nullptr : "scmd.players";
        case 0x5c:
            Counts(&s_nPlayers, false);
            return I32(p + 1) == -1 ? "scmd.guid" : nullptr;
        case 0x5d:
            if (p[2] == 0x10 && p[1] == 0x21) {
                const int32_t nSounds = IsRealm() ? RealmTables::SoundCount() : Tables().nTxtSoundsSize;
                if ((!IsRealm() || nSounds > 0) && (int16_t)U16(p + 4) >= nSounds) {
                    return "scmd.sound";
                }
            }
            return p[3] < kQuestSteps ? nullptr : "scmd.quest";
        case 0x60: {
            const D2UnitStrc* pUnit = UNIT::CUnit::UnitGetFromId(I32(p + 3), UNIT_OBJECT);
            if (!pPlayer) {
                return "scmd.no_player";
            }
            return !pUnit || pUnit->nClassId == 0x3b || pUnit->nClassId == 0x3c ? nullptr : "scmd.portal";
        }
        case 0x61:
            return p[1] < kCutScenes ? nullptr : "scmd.cutscene";
        case 0x63: {
            const int nSignature = U16(p + 5);  // a wrong one halts again when the menu is freed
            return nSignature == 0 || nSignature == 0x101 || nSignature == 0x102 ? pPlayer ? nullptr : "scmd.no_player" : "scmd.waypoint";
        }
        case 0x67: case 0x68: case 0x69: case 0x6a: case 0x6b: case 0x6c: case 0x6d:
            return WrongMonsterMessage(p);
        case 0x40:  // sets any flag of an item, "rune word" on one without such a name too; its sender is never called
            return "scmd.unused";
        case 0x6e: case 0x6f: case 0x70: case 0x71: case 0x72:
            return "scmd.unused";  // a byte alone, for which the dispatcher reads a unit behind it; no server sends them
        case 0x73:
            return pPlayer && p[0x19] < kUnitTypes ? nullptr : "scmd.missile";
        case 0x74:
        case 0x77:
        case 0x7e:
            return pPlayer && (nMessage != 0x7e || D2Common::Units::UnitGetRoom(pPlayer)) ? nullptr : "scmd.no_player";
        case 0x7a:
            return CountsPet(I32(p + 9), p[1] != 0) ? nullptr : "scmd.pets";
        case 0x81:
            return CountsPet(I32(p + 8), true) ? nullptr : "scmd.pets";
        case 0x7b:
            return p[1] < kHotkeys && (U16(p + 2) & 0xfff) != Tables().nTxtSkillsCount ? nullptr : "scmd.hotkey";
        case 0x89:
            return p[1] < kQuestEvents ? nullptr : "scmd.quest";
        case 0x8e:
            return p[1] <= 1 && Counts(&s_nBodies, p[1] != 0) ? nullptr : "scmd.bodies";
        case 0x93:
            return "scmd.skill_tab";  // no server sends it, and the client can go round in it for ever
        case 0x8a:
            return p[1] == UNIT_MONSTER ? nullptr : "scmd.unit_type";
        case 0x94:
            for (int i = 0; i < p[1]; i++) {
                if (!IsSkill(U16(p + 6 + 3 * i))) {
                    return "scmd.skill";
                }
            }
            return nullptr;
        case 0x99: case 0x9a: {
            const D2UnitStrc* pUnit = UNIT::CUnit::UnitGetFromId(I32(p + 2), (eD2UnitType)p[1]);
            const int nSkill = U16(p + 6);
            if (!IsSkill(nSkill) || ((Tables().pTxtSkills[nSkill].aFlagBytes[4] & kSkillStartsForItems) && !Casts(pUnit, nSkill))) {
                return "scmd.skill";
            }
            return pUnit && !Moves(pUnit) ? "scmd.unit_type" : nMessage == 0x99 && p[9] >= kUnitTypes ? "scmd.target_type" : nullptr;
        }
        case 0x9c: case 0x9d:
            return WrongItemMessage(p);
        case 0x9e: case 0x9f: case 0xa0: case 0xa1: case 0xa2: {
            const int64_t nValue = nMessage == 0x9e || nMessage == 0xa1 ? p[6] : nMessage == 0xa0 ? I32(p + 6) : U16(p + 6);
            return WrongLevel(UNIT::CUnit::UnitGetFromId(I32(p + 2), UNIT_MONSTER), p[1], nValue, nMessage >= 0xa1);
        }
        case 0xa3: {
            if (p[6] >= kUnitTypes || p[0x0b] >= kUnitTypes) {
                return "scmd.unit_type";
            }
            const D2UnitStrc* pUnit = UNIT::CUnit::UnitGetFromId(I32(p + 7), (eD2UnitType)p[6]);
            const int nSkill = U16(p + 2);
            const bool bCharges = IsSkill(nSkill) && (Tables().pTxtSkills[nSkill].aFlagBytes[0] & kSkillCharges);
            return bCharges && (p[1] < 1 || p[1] > 3) ? "scmd.skill" : pUnit && !Moves(pUnit) ? "scmd.unit_type" : nullptr;
        }
        case 0xa5: {
            const D2UnitStrc* pUnit = UNIT::CUnit::UnitGetFromId(I32(p + 2), (eD2UnitType)p[1]);
            return pUnit && !Moves(pUnit) ? "scmd.unit_type" : nullptr;
        }
        case 0xa6:  // a row of a table, which grows for a number past its end; neither our host nor a realm sends one
            return !IsRealm() && p[1] == 0 && U16(p + 2) == 6 + sizeof(D2RunesTxt) && U16(p + 4) < D2Common::DATATBLS::ItemTbls::nTxtRunesSize.nSize ? nullptr : "scmd.unused";
        case 0xa7: case 0xa8: case 0xa9: case 0xaa:
            return WrongState(p);
        case 0xac:
            return WrongNewUnit(p, UNIT_MONSTER, I32(p + 1), U16(p + 7), U16(p + 9), false);
    }
    return nullptr;
}

// Unwinding past a held section would leave it locked for good, for this thread and for the host's own server.
void OnHalt(int32_t) {
    if (Win32Posix_SectionsHeld() == t_nHeld) {
        throw Halt();
    }
}

class Net {
public:
    Net() : m_nHeld(t_nHeld), m_pfn(Fog::Src::ErrorManager::gpfnHostHalt) {
        t_bArmed = true;
        if (!t_bInStep) {
            t_nHeld = Win32Posix_SectionsHeld();
        }
        Fog::Src::ErrorManager::gpfnHostHalt = OnHalt;
    }
    ~Net() {
        t_bArmed = false;
        t_nHeld = m_nHeld;
        Fog::Src::ErrorManager::gpfnHostHalt = m_pfn;
    }
    Net(const Net&) = delete;
    Net& operator=(const Net&) = delete;

private:
    int m_nHeld;
    void (*m_pfn)(int32_t);
};

// Game.cpp leaves the game with its own message once the client is no longer connected.
void EndRealmConnection(const char* szRule) {
    fprintf(stderr, "Realm: the connection ends: %s\n", szRule);
    D2Net::SRC::Client::SetConnected(0);
}

}  // namespace

bool IsRealm() { return D2Net::SRC::RealmLink::IsActive() || D2Net::SRC::ClassicSp::IsActive(); }

bool HasForeignHost() {
#if D2_WIFI_PLAY
    if (Wifi::Now() != Wifi::Role::None) {
        return true;
    }
#endif
    return IsRealm();
}

bool Fault(const char* szRule) {
    if (!HasForeignHost()) {
        return false;
    }
    if (!s_szFault) {
        s_szFault = szRule;
#if D2_WIFI_PLAY
        if (!IsRealm()) {
            Wifi::ClientFault(szRule);
            return true;
        }
#endif
        EndRealmConnection(szRule);
    }
    return true;
}

bool Stopped() { return s_szFault; }

const char* StoppedBy() { return s_szFault; }

void Reset() {
    s_szFault = nullptr;
    s_nPets = s_nBodies = s_nPlayers = 0;
    UI::ExtraPages::SwitchOff();
    ModChannels::Reset();
    D2Common::INVENTORY::CharmPage::SetOn(IsRealm());
}

bool Accepts(const uint8_t* pBytes) {
    if (!HasForeignHost()) {
        return true;
    }
    if (s_szFault) {
        return false;
    }
    const char* szRule = Wrong(pBytes);
    return !szRule || !Fault(szRule);
}

int HandleModMessage(const uint8_t* pBytes, int nBytes) {
    if (s_szFault) {
        return 0;
    }
    const uint16_t nChannel = nBytes >= XP_PAGES_HEADER ? (uint16_t)U16(pBytes + 1) : 0;
    int nSize = nBytes >= XP_PAGES_HEADER ? XP_PAGES_HEADER + U16(pBytes + 3) : 0;
    const bool bOptional = nBytes >= XP_PAGES_HEADER && ModChannels::IsOptional(nChannel);
    if (nSize < XP_PAGES_HEADER + (bOptional ? 1 : 2) || nSize > nBytes || nSize > XP_PAGES_HEADER + (int)ModChannels::MaxPayload(nChannel)) {
        Fault("scmd.mod_size");
        return 0;
    }
    if (bOptional) {
        Handle([](void* pMessage, void* pSize) {
            const uint8_t* p = (const uint8_t*)pMessage;
            ModChannels::Dispatch((uint16_t)U16(p + 1), p + XP_PAGES_HEADER, *(int*)pSize - XP_PAGES_HEADER);
        }, const_cast<uint8_t*>(pBytes), &nSize);
        return s_szFault ? 0 : nSize;
    }
    // The realm library hands on nothing else.
    const uint16_t nId = U16(pBytes + XP_PAGES_HEADER);
    if (U16(pBytes + 1) != XP_PAGES_CHANNEL || (nId != kPagesWelcome && nId != kPagesMoveDone && nId != kPagesLayout)) {
        Fault("scmd.mod");
        return 0;
    }
    Handle([](void* pMessage, void* pSize) { UI::ExtraPages::HandleMessage((const uint8_t*)pMessage, *(int*)pSize); }, const_cast<uint8_t*>(pBytes), &nSize);
    return s_szFault ? 0 : nSize;
}

bool ComesAfterKept(const uint8_t* pBytes) {
    const D2UnitStrc* pPlayer = !HasForeignHost() ? nullptr : UNIT::Player::GetPlayerUnitUI();
    if (!pPlayer) {
        return false;
    }
    switch (pBytes[0]) {
        case 0x18: case 0x95:
            return true;
        case 0x15:
            return pBytes[1] == UNIT_PLAYER && (uint32_t)I32(pBytes + 2) == pPlayer->nUnitGUID;
        case 0x1d: case 0x1e: case 0x1f:
            return pBytes[1] == UNITSTAT_hitpoints;
        case 0x74:
            return true;
    }
    return false;
}

void Handle(void (*pfn)(void*, void*), void* pFirst, void* pSecond) {
    if (t_bArmed || !HasForeignHost()) {
        pfn(pFirst, pSecond);
        return;
    }
    if (t_bInStep) {
        Net tNet;
        pfn(pFirst, pSecond);
        return;
    }
    try {
        Net tNet;
        pfn(pFirst, pSecond);
    } catch (const Halt&) {
        Fault("scmd.halt");
    }
}

void StepWorld(void(__stdcall* pfnStep)()) {
    if (!HasForeignHost()) {
        pfnStep();
        return;
    }
    if (s_szFault) {
        return;
    }
    if (!UNIT::Player::GetPlayerUnitUI()) {
        Fault("scmd.no_player");
        return;
    }
    try {
        t_nHeld = Win32Posix_SectionsHeld();
        t_bInStep = true;
        pfnStep();
    } catch (const Halt&) {
        Fault("scmd.halt");
    }
    t_bInStep = false;
}

}  // namespace D2Client::GAME::HostMessages

#endif  // D2_HOST_CHECKS
