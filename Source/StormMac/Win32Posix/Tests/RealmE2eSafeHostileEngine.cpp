// SPDX-License-Identifier: AGPL-3.0-or-later
#include <fcntl.h>
#include <ftw.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "Source/Bnclient/BnMessQueue.h"
#include "Source/Bnclient/BnRealm.h"
#include "Source/Bnclient/Bnclient.h"
#include "Source/Bnclient/net_sid.h"
#include "Source/D2Client/ClientModeInGame.h"
#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/D2IniConfigStrc.h"
#include "Source/D2Client/Engine/Cursor.data.h"
#include "Source/D2Client/Game/Game.data.h"
#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/Game/HostMessages.h"
#include "Source/D2Client/Game/Msg.h"
#include "Source/D2Client/Game/SCmd.h"
#include "Source/D2Client/UI/ExtraPages.h"
#include "Source/D2Client/UI/npcmenu.data.h"
#include "Source/D2Client/Unit/CUnit.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2DynamicPathStrc.h"
#include "Source/D2Common/D2RoomStrc.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/AnimTbls.h"
#include "Source/D2Common/DataTbls/ItemTbls.h"
#include "Source/D2Common/DataTbls/MonsterTbls.h"
#include "Source/D2Common/DataTbls/ObjectTbls.h"
#include "Source/D2Common/Inventory/Inventory.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/QuestRecord/QuestRecord.h"
#include "Source/D2Common/Skills/Skills.h"
#include "Source/D2Common/Stats/StatsEx.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2MCPClient/Src/McpConnect.h"
#include "Source/D2MCPClient/Src/McpRealm.h"
#include "Source/D2Net/Src/Client.h"
#include "Source/D2Net/Src/RealmGame.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/D2Net/Src/Server.h"
#include "Source/D2Win/DC6.h"
#include "Source/Fog/Fog.h"
#include "Source/Fog/Memory.h"
#include "Source/Fog/Src/ErrorManager.h"
#include "Source/Fog/Src/Excel/Excel.h"
#include "Source/StormMac/Win32Posix/Win32PosixKernel.h"
#include "xplay/include/d2_xplay_client.h"

extern int NET_D2GS_CLIENT_INCOMING_SIZE[181];

namespace {

using Bytes = std::vector<uint8_t>;

char g_szHome[256];
pid_t g_nHomeOwner = 0;
int g_nChecks = 0;
int g_nFailures = 0;
int g_nEscapedHalts = 0;
int g_nTotalDispatches = 0;
int g_aOpcodeDispatches[256] = {};
D2DrlgActStrc* g_pSavedAct = nullptr;

void RemoveHome() {
    if (g_nHomeOwner == getpid()) {
        nftw(g_szHome, [](const char* sz, const struct stat*, int nType, FTW*) {
            return unlinkat(AT_FDCWD, sz, nType == FTW_DP ? AT_REMOVEDIR : 0);
        }, 8, FTW_DEPTH | FTW_PHYS);
    }
}

__attribute__((constructor(101))) void IsolateHome() {
    const char* szExisting = getenv("HOME");
    if (szExisting && strstr(szExisting, "e2e-safe")) {
        return;
    }
    const char* szTmp = getenv("TMPDIR");
    snprintf(g_szHome, sizeof(g_szHome), "%s/e2e-safe-engine-XXXXXX", szTmp && *szTmp ? szTmp : "/tmp");
    if (!mkdtemp(g_szHome)) {
        _exit(1);
    }
    g_nHomeOwner = getpid();
    atexit(RemoveHome);
    setenv("HOME", g_szHome, 1);
    setenv("XDG_DATA_HOME", g_szHome, 1);
    setenv("XDG_CONFIG_HOME", g_szHome, 1);
    setenv("D2_REGISTRY", (std::string(g_szHome) + "/registry").c_str(), 1);
}

void Check(bool bOk, const std::string& sWhat) {
    ++g_nChecks;
    if (!bOk) {
        ++g_nFailures;
        if (g_nFailures <= 60) {
            fprintf(stderr, "FAIL: %s\n", sWhat.c_str());
        }
    }
}

template <class T>
T* Zeroed(size_t n = 1) {
    return (T*)calloc(n, sizeof(T));
}

struct ExactBuf {
    uint8_t* p = nullptr;
    size_t n = 0;
    explicit ExactBuf(const Bytes& a) : n(a.size()) {
        p = (uint8_t*)malloc(n ? n : 1);
        if (n) memcpy(p, a.data(), n);
    }
    ~ExactBuf() { free(p); }
    ExactBuf(const ExactBuf&) = delete;
    ExactBuf& operator=(const ExactBuf&) = delete;
};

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
constexpr uint32_t kNewPeerGuid = 3;
constexpr uint32_t kMonGuid = 10;
constexpr uint32_t kObjGuid = 20;
constexpr uint32_t kItemGuid = 30;

void InstallUnits();

template <class T>
T* FogAlloc(size_t n = 1) {
    void* p = Fog::Memory::AllocServerMemory(nullptr, sizeof(T) * n, (char*)__FILE__, __LINE__, 0);
    memset(p, 0, sizeof(T) * n);
    return (T*)p;
}

D2UnitStrc* MakeUnit(eD2UnitType eType, uint32_t nGuid, int nClassId, int nX, int nY) {
    auto* p = FogAlloc<D2UnitStrc>();
    p->eUnitType = eType;
    p->nUnitGUID = nGuid;
    p->nClassId = nClassId;
    D2RoomStrc* pRoom = D2Client::GAME::Game::sgpDrlgAct->pRoom;
    if (eType == UNIT_PLAYER || eType == UNIT_MONSTER) {
        p->eAnimMode.eMonsterMode = eD2MonsterAnimMode_ns::Neutral;
        auto* pDyn = FogAlloc<D2DynamicPathStrc>();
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
        auto* pStat = FogAlloc<D2StaticPathStrc>();
        pStat->pRoom = pRoom;
        pStat->nPosX = nX;
        pStat->nPosY = nY;
        p->pPath.pStaticPath = pStat;
    }
    if (eType == UNIT_PLAYER) {
        p->pInventory = D2Common::INVENTORY::Inventory::CreatePlayerInventory(nullptr, p);
        D2Common::Units::AllocPlayerData(p);
    } else if (eType == UNIT_MONSTER) {
        p->pUnitData.pUnitDataMonster = FogAlloc<D2UnitDataMonsterStrc>();
    } else if (eType == UNIT_OBJECT) {
        p->pUnitData.pUnitDataObject = FogAlloc<D2UnitDataObjectStrc>();
        p->pUnitData.pUnitDataObject->pTxtObjectsLine = &D2Common::DATATBLS::ObjectTbls::sgpTxtObjects[nClassId];
    } else if (eType == UNIT_ITEM) {
        D2Common::ITEMS::Items::CreateDataItem(nullptr, p);
    }
    p->pGfxInfo = (D2GfxInfoStrc*)Fog::Memory::AllocClientMemory(sizeof(D2GfxInfoStrc), (char*)__FILE__, __LINE__, 0);
    memset(p->pGfxInfo, 0, sizeof(D2GfxInfoStrc));
    p->pSkillsList = FogAlloc<D2SkillListStrc>();
    D2Common::Stats::StatsEx::AllocStatListEx(p, 0, nullptr, nullptr);
    p->pListNext = D2Client::UNIT::CUnit::ServerSideUnitHashTables[eType][nGuid & 0x7f];
    D2Client::UNIT::CUnit::ServerSideUnitHashTables[eType][nGuid & 0x7f] = p;
    D2Common::Unit::DrlgRoomAddUnitToRoom(p, pRoom);
    return p;
}

void InstallUnits() {
    memset(D2Client::UNIT::CUnit::ServerSideUnitHashTables, 0, sizeof(D2Client::UNIT::CUnit::ServerSideUnitHashTables));
    memset(D2Client::UNIT::CUnit::ClientSideUnitHashTables, 0, sizeof(D2Client::UNIT::CUnit::ClientSideUnitHashTables));
    if (D2RoomStrc* pRoom = D2Client::GAME::Game::sgpDrlgAct ? D2Client::GAME::Game::sgpDrlgAct->pRoom : nullptr) {
        pRoom->pUnitList = nullptr;
        pRoom->pUnitUpdate = nullptr;
        pRoom->nAllies = 0;
    }
    D2UnitStrc* pOwn = MakeUnit(UNIT_PLAYER, kOwnGuid, 0, 100, 100);
    D2Client::UNIT::CUnit::pPlayerUnit = pOwn;
    D2Common::Skills::AddOrRemoveItemSkill(pOwn, kItemGuid, (eD2Skills)357, 1, 1, 0);
    MakeUnit(UNIT_PLAYER, kPeerGuid, 2, 108, 100);
    MakeUnit(UNIT_MONSTER, kMonGuid, 0, 120, 120);
    static D2ShrinesTxt s_tShrine = {1};
    MakeUnit(UNIT_OBJECT, kObjGuid, 0x3b, 110, 105)->pUnitData.pUnitDataObject->pTxtShrinesLine = &s_tShrine;
    MakeUnit(UNIT_ITEM, kItemGuid, 0, 100, 100);
}

void MakeSyntheticEngineTables() {
    Fog::Memory::InitMemoryManagers(nullptr);
    Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);

    auto& t = D2Common::DATATBLS::MonsterTbls::sgtDataTable;
    D2Common::ITEMS::Items::sgptDataTable = &t;

    const int kTypes = 128;
    t.nTxtItemTypesSize = kTypes;
    t.nItemTypesEquivRowDwords = kTypes / 32;
    t.pTxtItemTypes = Zeroed<D2ItemTypesTxt>(kTypes);
    auto* pEquals = Zeroed<uint32_t>(kTypes * kTypes / 32);
    auto Is = [pEquals](int nType, int nParent) { pEquals[nType * kTypes / 32 + nParent / 32] |= 1u << (nParent % 32); };
    for (int i = 0; i < kTypes; i++) {
        Is(i, i);
        t.pTxtItemTypes[i]._class = 7;
    }
    Is(30, ITEMTYPE_Weapon);
    Is(3, ITEMTYPE_AnyArmor);
    Is(ITEMTYPE_PlayerBodyPart, ITEMTYPE_BodyPart);
    t.pTxtItemTypesUnknown = pEquals;
    t.pTxtItemTypes[30].varinvgfx = 3;

    t.nChargedSkillLevelBits = 6;
    t.dwChargedSkillLevelMask = 0x3f;
    t.nTxtMonTypeSize = 4;
    t.nTxtSetItemsSize = 4;
    t.pTxtSetItems = Zeroed<D2SetItemsTxt>(4);
    t.nTxtUniqueItemsSize = 4;
    t.pTxtUniqueItems = Zeroed<D2UniqueItemsTxt>(4);

    auto* pAffixes = D2Common::DATATBLS::ItemTbls::MagicAffixesGetTableInfo();
    pAffixes->nSize = 90;
    pAffixes->pTable = pAffixes->pSuffixStart = Zeroed<D2MagicAffixTxt>(90);
    pAffixes->pPrefixStart = pAffixes->pTable + 30;
    pAffixes->pAutoMagicStart = pAffixes->pTable + 60;
    auto* pRare = D2Common::DATATBLS::ItemTbls::RareAffixesGetTableInfo();
    pRare->nSize = 4;
    pRare->pTable = pRare->pSuffixStart = pRare->pPrefixStart = Zeroed<D2RareAffixTxt>(4);
    auto* pBooks = D2Common::DATATBLS::ItemTbls::BooksGetTableInfo();
    pBooks->nSize = 4;
    pBooks->pTable = Zeroed<D2BooksTxt>(4);
    auto* pLow = D2Common::DATATBLS::ItemTbls::LowQualityItemsGetTableInfo();
    pLow->nSize = 4;
    pLow->pTable = Zeroed<D2LowQualityItemsTxt>(4);
    auto* pHigh = D2Common::DATATBLS::ItemTbls::QualityItemsGetTableInfo();
    pHigh->nSize = 4;
    pHigh->pTable = Zeroed<D2QualityItemsTxt>(4);

    const struct { const char* szCode; int nType; } kItems[] = {
        {"swd ", 30}, {"arm ", 3}, {"chm ", ITEMTYPE_Charm}, {"rin ", 10}, {"gld ", ITEMTYPE_Gold},
        {"ear ", ITEMTYPE_PlayerBodyPart}, {"scr ", ITEMTYPE_Scroll}, {"bok ", ITEMTYPE_Book}, {"r01 ", ITEMTYPE_Rune}};
    D2ItemsTableStrc* pItems = D2Common::DATATBLS::ItemTbls::ItemsGetSize();
    pItems->nSize = (int)std::size(kItems);
    pItems->pItems = Zeroed<D2ItemsTxt>(std::size(kItems));
    t.sTxtItemsLink = Fog::Src::Excel::CreateTxtLinkStrc((char*)"test", 0);
    for (size_t i = 0; i < std::size(kItems); i++) {
        D2ItemsTxt& r = pItems->pItems[i];
        memcpy(&r.dwCode, kItems[i].szCode, 4);
        r.wType = (short)kItems[i].nType;
        r.bInvWidth = r.bInvHeight = 1;
        r.bStackable = (i == 7);
        Fog::Src::Excel::AddTxtLinkRecord(t.sTxtItemsLink, (uint32_t)r.dwCode);
    }

    for (auto& p : t.pSingleStateDataTbl) {
        p = Zeroed<D2StatesDataTbls>();
    }
    t.nTxtItemStatCostSize = kWorldStats;
    t.pTxtItemStatCost = Zeroed<D2ItemStatCostTxt>(kWorldStats);
    for (int i = 0; i < kWorldStats; i++) {
        D2ItemStatCostTxt& r = t.pTxtItemStatCost[i];
        r.stat = (uint16_t)i;
        r.sendBits = (uint8_t)(i <= 3 ? 11 : 1 + (i % 16));
        r.sendParamBits = (i % 5 == 0) ? 16 : 0;
        r.aItemStatFlags[0] = (i % 3 == 0) ? 2 : 0;
        r.saveBits[0] = 8;
        r.saveParamBits = (i % 5 == 0) ? 16 : 0;
        r.encode = 0;
    }

    t.nTxtStatesSize = kWorldStates;
    t.pTxtStates = Zeroed<D2StatesTxt>(kWorldStates);
    for (int i = 0; i < kWorldStates; i++) {
        D2StatesTxt& s = t.pTxtStates[i];
        s.state = (short)i;
        s.overlay[0] = s.overlay[1] = s.overlay[2] = s.overlay[3] = s.pgsvoverlay = s.castoverlay = s.removerlay = -1;
        s.onsound = s.offsound = s.cltevent = -1;
        s.nooverlays = 1;
    }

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
        for (int c = 0; c < 16; c++) t.pTxtMonStatsEx[i].aComponents[c] = (uint8_t)((i + c) % 4);
    }

    t.nTxtSkillsCount = kWorldSkills;
    t.pTxtSkills = Zeroed<D2SkillsTxt>(kWorldSkills);
    for (int i = 0; i < kWorldSkills; i++) {
        t.pTxtSkills[i].skill = (short)i;
        t.pTxtSkills[i].anim = (char)(i % 20);
        t.pTxtSkills[i].monanim = 4;
        for (int k = 0; k < 4; k++) t.pTxtSkills[i].cltmissile[k] = -1;
        t.pTxtSkills[i].ItemCastOverlay = -1;
        t.pTxtSkills[i].ItemCastSound = -1;
        t.pTxtSkills[i].dosound = -1;
        t.pTxtSkills[i].tgtsound = -1;
        t.pTxtSkills[i].tgtoverlay = -1;
    }

    t.nTxtMissilesSize = kWorldMissiles;
    t.pTxtMissiles = Zeroed<D2MissilesTxt>(kWorldMissiles);
    D2Common::DATATBLS::ObjectTbls::nTxtObjectsSize = kWorldObjects;
    D2Common::DATATBLS::ObjectTbls::sgpTxtObjects = Zeroed<D2ObjectsTxt>(kWorldObjects);
    for (int i = 0; i < kWorldObjects; i++) {
        for (int m = 0; m < 8; m++) D2Common::DATATBLS::ObjectTbls::sgpTxtObjects[i].Mode[m] = 1;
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
    for (int i = 0; i < kWorldLevels; i++) t.pTxtLevels[i].Waypoint = 0xff;
    t.pTxtExperience = Zeroed<D2ExperienceTxt>(kWorldMaxLevel + 3) + 1;
    for (int cls = 0; cls < kWorldClasses; cls++) {
        t.pTxtExperience[-1].Class[cls] = 0x55;
        t.pTxtExperience[0].Class[cls] = kWorldMaxLevel;
    }

    auto* pAct = Zeroed<D2DrlgActStrc>();
    auto* pRoom = Zeroed<D2RoomStrc>();
    pAct->pRoom = pRoom;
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
    g_pSavedAct = pAct;
    D2Client::GAME::Game::sgpDrlgAct = pAct;

    D2Client::UI::npcmenu::gNpcMenuState.pBitBuffer = D2Common::QuestRecord::CreateBitBuffer(nullptr);
    D2Client::UI::npcmenu::gNpcMenuState.pGameQuestRecord = D2Common::QuestRecord::CreateBitBuffer(nullptr);
    D2Client::ClientModeInGame::D2IniData_client = Zeroed<D2IniConfigStrc>();
    D2Client::ClientModeInGame::D2IniData_client->bNOSOUND = 1;
    auto* pCursorDc6 = Zeroed<DC6>();
    pCursorDc6->nVersion = 6;
    pCursorDc6->nDirections = 1;
    pCursorDc6->nFrames = 9;
    D2Client::Cursor::pCursorsDC6[6] = pCursorDc6;
}

void ResetWorld() {
    D2Client::GAME::Game::sgpDrlgAct = g_pSavedAct;
    D2Client::GAME::Game::ServerLoadingComplete = 0;
    D2CLIENT_ExitVar3 = 0;
    D2Net::SRC::RealmLink::SetActive(true);
    D2Client::GAME::HostMessages::Reset();
    InstallUnits();
}

void DispatchGameFrame(const Bytes& aFrame) {
    if (aFrame.empty() || aFrame.size() > 512) {
        return;
    }
    if (aFrame[0] == 0x2B || aFrame[0] == 0xB3) {
        return;
    }
    ExactBuf tBuf(aFrame);
    const char* szWrong = D2Net::SRC::RealmGame::WrongFrame(tBuf.p, (uint32_t)tBuf.n, aFrame[0] != 0xAF);
    if (szWrong) {
        return;
    }
    D2Client::GAME::HostMessages::Reset();
    if (aFrame[0] == 0xEC) {
        ++g_aOpcodeDispatches[0xEC];
        ++g_nTotalDispatches;
        D2Client::GAME::HostMessages::HandleModMessage(tBuf.p, (int)tBuf.n);
        return;
    }
    if (aFrame[0] < 0xAF) {
        // Real 1.14d Game.cpp reads into a 512-byte buffer; check Accepts on exact buffer first for ASan overread coverage.
        if (!D2Client::GAME::HostMessages::Accepts(tBuf.p)) {
            return;
        }
        uint8_t aPad[512] = {};
        memcpy(aPad, tBuf.p, tBuf.n);
        D2Client::GAME::SCmd::D2GSPacketHandleTo0xAF((char*)aPad, (uint32_t)tBuf.n);
        if (!D2Client::GAME::HostMessages::Stopped()) {
            ++g_aOpcodeDispatches[aFrame[0]];
            ++g_nTotalDispatches;
            for (int t = 0; t < 3; t++) {
                for (int b = 0; b < 128; b++) {
                    for (D2UnitStrc* p = D2Client::UNIT::CUnit::ServerSideUnitHashTables[t][b]; p; p = p->pListNext) {
                        D2Client::GAME::SCmd::ProcessIncomingPacketBuffer(p);
                        if (D2Client::GAME::HostMessages::Stopped()) break;
                    }
                }
            }
        }
    } else {
        ++g_aOpcodeDispatches[aFrame[0]];
        ++g_nTotalDispatches;
        uint8_t aPad[512] = {};
        memcpy(aPad, tBuf.p, tBuf.n);
        D2Client::GAME::SCmd::SCmdConnectionState(aPad, (uint32_t)tBuf.n);
    }
}

void TestS2CAllOpcodesBoundaryAndHostile() {
    fprintf(stderr, "[engine] 1. Exhaustive S2C 0x00..0xFF boundary lengths & dispatcher sweep...\n");
    ResetWorld();

    // Forbidden opcodes must be refused by WrongFrame at every size 1..513.
    for (uint8_t nId : {(uint8_t)0x2B, (uint8_t)0xB3, (uint8_t)0xE5, (uint8_t)0xE6, (uint8_t)0xFF}) {
        for (size_t n : {1u, 2u, 4u, 8u, 16u, 32u, 252u, 512u, 513u}) {
            Bytes a(n, 0);
            a[0] = nId;
            ExactBuf t(a);
            const char* sz = D2Net::SRC::RealmGame::WrongFrame(t.p, (uint32_t)t.n, true);
            Check(sz != nullptr, "forbidden S2C rejected id=" + std::to_string(nId) + " len=" + std::to_string(n));
        }
    }

    // 0xAF rules: only AF 00 allowed once at start.
    {
        Bytes a0{0xAF, 0x00}, a1{0xAF, 0x01}, aShort{0xAF}, aLong{0xAF, 0x00, 0x00};
        Check(D2Net::SRC::RealmGame::WrongFrame(a0.data(), 2, false) == nullptr, "AF 00 valid at start");
        Check(D2Net::SRC::RealmGame::WrongFrame(a0.data(), 2, true) != nullptr, "second AF 00 refused");
        Check(D2Net::SRC::RealmGame::WrongFrame(a1.data(), 2, false) != nullptr, "AF 01 refused");
        Check(D2Net::SRC::RealmGame::WrongFrame(aShort.data(), 1, false) != nullptr, "AF 1B refused");
        Check(D2Net::SRC::RealmGame::WrongFrame(aLong.data(), 3, false) != nullptr, "AF 3B refused");
    }

    // Every opcode 0x00..0xFF at boundary lengths (0, min-1, min, max, max+1, 512, 513).
    std::mt19937 tRng(0xE2E5AFE1u);
    for (int nId = 0; nId < 256; ++nId) {
        const int nTbl = nId < 181 ? NET_D2GS_CLIENT_INCOMING_SIZE[nId] : 0;
        std::vector<size_t> aLens = {0, 1, 2, 3, 512, 513};
        if (nTbl > 0) {
            if (nTbl > 1) aLens.push_back((size_t)nTbl - 1);
            aLens.push_back((size_t)nTbl);
            aLens.push_back((size_t)nTbl + 1);
        }
        for (size_t nLen : aLens) {
            Bytes a(nLen, 0);
            if (nLen > 0) a[0] = (uint8_t)nId;
            ExactBuf t(a);
            (void)D2Net::SRC::RealmGame::WrongFrame(t.p, (uint32_t)t.n, true);
            if (nLen > 0 && nLen <= 512 && nId < 0xB5 && nId != 0x2B && nId != 0xB3) {
                ResetWorld();
                DispatchGameFrame(a);
            }
        }
        // Crafted hostile payloads for every opcode 0x00..0xB4: 0xFF-filled, invalid unit types, OOB IDs, random bytes.
        if (nId < 0xB5 && nId != 0x2B && nId != 0xB3 && nTbl > 0) {
            Bytes aFF((size_t)nTbl, 0xFF);
            aFF[0] = (uint8_t)nId;
            ResetWorld();
            DispatchGameFrame(aFF);

            for (uint8_t nUt : {(uint8_t)0, (uint8_t)1, (uint8_t)2, (uint8_t)4, (uint8_t)5, (uint8_t)6, (uint8_t)255}) {
                Bytes aMut((size_t)nTbl, 0);
                for (size_t k = 1; k < aMut.size(); ++k) aMut[k] = (uint8_t)(tRng() & 0xFF);
                aMut[0] = (uint8_t)nId;
                if (aMut.size() > 1) aMut[1] = nUt;
                if (aMut.size() >= 6) {
                    const uint32_t nGuid = (nUt == 0) ? kOwnGuid : (nUt == 1) ? kMonGuid : (nUt == 2) ? kObjGuid : kItemGuid;
                    memcpy(aMut.data() + 2, &nGuid, 4);
                }
                ResetWorld();
                DispatchGameFrame(aMut);
            }
        }
    }

    // Crafted 0x5B with 0, 1, 2 strings, truncated, overlong guild tag & name.
    {
        auto Make5B = [](const std::string& sTag, const std::string& sName, int nNuls) {
            Bytes a(34, 0);
            a[0] = 0x5B;
            memcpy(a.data() + 3, &kPeerGuid, 4);
            memcpy(a.data() + 8, "Peer", 5);
            a.insert(a.end(), sTag.begin(), sTag.end());
            if (nNuls >= 1) a.push_back(0);
            a.insert(a.end(), sName.begin(), sName.end());
            if (nNuls >= 2) a.push_back(0);
            uint16_t wLen = (uint16_t)a.size();
            a[1] = (uint8_t)(wLen & 0xFF);
            a[2] = (uint8_t)(wLen >> 8);
            return a;
        };
        for (const Bytes& a : {
                 Make5B("TG", "GuildName", 0),
                 Make5B("TG", "GuildName", 1),
                 Make5B("TG", "GuildName", 2),
                 Make5B("", "", 2),
                 Make5B("LONG_TAG", "Guild", 2),
                 Make5B("TG", std::string(40, 'G'), 2),
                 Bytes{0x5B, 10, 0, 1, 2, 3, 4, 5, 6, 7},
             }) {
            ResetWorld();
            DispatchGameFrame(a);
        }
    }

    // Out-of-order sequences: 0x04 with null room, 0x03 with units in rooms, duplicate 0x01/0x0B.
    {
        ResetWorld();
        D2Client::UNIT::CUnit::pPlayerUnit->pPath.pDynamicPath->pRoom = nullptr;
        Bytes a04{0x04};
        Check(!D2Client::GAME::HostMessages::Accepts(a04.data()), "0x04 rejected when player room is null");
        ResetWorld();
        Bytes a03{0x03, 0, 1, 2, 3, 4, 1, 0, 5, 6, 7, 8};
        Check(!D2Client::GAME::HostMessages::Accepts(a03.data()), "0x03 rejected while units remain in rooms");
        ResetWorld();
        Bytes a0B{0x0B, 0, 2, 0, 0, 0};
        Check(!D2Client::GAME::HostMessages::Accepts(a0B.data()), "0x0B rejected when control player already assigned");
    }
    Check(g_nEscapedHalts == 0, "S2C sweep caused 0 escaped halts");
}

void TestCraftedItemBitstreams() {
    fprintf(stderr, "[engine] 2. Crafted 0x9C/0x9D item bitstreams into HostMessages::WrongItem + SCmd...\n");
    std::mt19937 tRng(0x9C9D114Du);
    for (uint8_t nOp : {(uint8_t)0x9C, (uint8_t)0x9D}) {
        const size_t nHdr = (nOp == 0x9C) ? 8 : 13;
        for (size_t nLen = 0; nLen <= 255; ++nLen) {
            Bytes a(nLen, 0);
            if (nLen > 0) a[0] = nOp;
            if (nLen > 2) a[2] = (uint8_t)nLen;
            for (size_t k = 3; k < nLen; ++k) a[k] = (uint8_t)(tRng() & 0xFF);
            ExactBuf t(a);
            const char* szWrong = D2Net::SRC::RealmGame::WrongFrame(t.p, (uint32_t)t.n, true);
            if (nLen > 252) {
                Check(szWrong != nullptr, "item >252B rejected by WrongFrame len=" + std::to_string(nLen));
            }
            if (nLen > nHdr) {
                D2Client::GAME::HostMessages::HostItem tOut{};
                (void)D2Client::GAME::HostMessages::WrongItem(t.p + nHdr, (int)(nLen - nHdr), &tOut);
            }
            if (!szWrong) {
                ResetWorld();
                DispatchGameFrame(a);
            }
        }
    }
    // Crafted valid-header compact & full items with every quality 0..15, invalid codes, sockets/runewords.
    for (uint8_t nQual = 0; nQual < 16; ++nQual) {
        Bytes a(32, 0);
        a[0] = 0x9C;
        a[1] = 0;
        a[2] = (uint8_t)a.size();
        a[4] = 99;
        a[8] = 0x10; // identified
        a[9] = 0x08; // socketed
        a[11] = 0x04; // runeword
        a[12] = 0x05;
        memcpy(a.data() + 14, "rin ", 4);
        a[24] = (uint8_t)(nQual << 2);
        ResetWorld();
        DispatchGameFrame(a);
    }

    // Valid 1.14d 0x9C compact ground ring and valid 1.14d 0x9D stored full ring to prove real SCmdItemEx/SCmdItemAction reach.
    struct BitWriter {
        Bytes out;
        size_t pos = 0;
        void Push(uint64_t v, size_t w) {
            for (size_t i = 0; i < w; ++i) {
                if (pos / 8 >= out.size()) out.push_back(0);
                if ((v >> i) & 1u) out[pos / 8] |= (uint8_t)(1u << (pos % 8));
                ++pos;
            }
        }
    };
    {
        BitWriter bw;
        bw.Push(0x00200000u, 32);
        bw.Push(101, 10);
        bw.Push(3, 3);
        bw.Push(105, 16);
        bw.Push(105, 16);
        for (uint8_t ch : {'r', 'i', 'n', ' '}) bw.Push(ch, 8);
        Bytes a9c(8 + bw.out.size(), 0);
        a9c[0] = 0x9C;
        a9c[1] = 0;
        a9c[2] = (uint8_t)a9c.size();
        uint32_t nGuid = 501;
        memcpy(a9c.data() + 4, &nGuid, 4);
        memcpy(a9c.data() + 8, bw.out.data(), bw.out.size());
        ResetWorld();
        DispatchGameFrame(a9c);
    }
    {
        BitWriter bw;
        bw.Push(0x00000010u, 32);
        bw.Push(101, 10);
        bw.Push(1, 3);
        bw.Push(6, 4);
        bw.Push(0, 4);
        bw.Push(0, 4);
        bw.Push(0, 3);
        for (uint8_t ch : {'r', 'i', 'n', ' '}) bw.Push(ch, 8);
        bw.Push(0, 3);
        bw.Push(50, 7);
        bw.Push(2, 4);
        bw.Push(0, 1);
        bw.Push(0, 1);
        bw.Push(1, 9);
        bw.Push(5, 8);
        bw.Push(0x1FF, 9);
        Bytes a9d(13 + bw.out.size(), 0);
        a9d[0] = 0x9D;
        a9d[1] = 6;
        a9d[2] = (uint8_t)a9d.size();
        uint32_t nGuid = 502;
        uint32_t nOwner = kOwnGuid;
        memcpy(a9d.data() + 4, &nGuid, 4);
        a9d[8] = 0;
        memcpy(a9d.data() + 9, &nOwner, 4);
        memcpy(a9d.data() + 13, bw.out.data(), bw.out.size());
        ResetWorld();
        DispatchGameFrame(a9d);
    }
    Check(g_aOpcodeDispatches[0x9C] > 0, "engine sweep dispatched valid 0x9C item (" + std::to_string(g_aOpcodeDispatches[0x9C]) + ")");
    Check(g_aOpcodeDispatches[0x9D] > 0, "engine sweep dispatched valid 0x9D item (" + std::to_string(g_aOpcodeDispatches[0x9D]) + ")");
    Check(g_nEscapedHalts == 0, "Item bitstream sweep caused 0 escaped halts");
}

Bytes NewPlayer(size_t nLetters) {
    Bytes a(26, 0);
    a[0] = 0x59;
    memcpy(a.data() + 1, &kNewPeerGuid, 4);
    memset(a.data() + 6, 'A', nLetters);
    a[22] = 110;
    a[24] = 105;
    return a;
}

void RefusedByRule(const Bytes& a, const char* szRule, const std::string& sWhat) {
    ResetWorld();
    ExactBuf t(a);
    Check(!D2Client::GAME::HostMessages::Accepts(t.p), sWhat + " is refused");
    const char* szBy = D2Client::GAME::HostMessages::StoppedBy();
    Check(szBy && !strcmp(szBy, szRule), sWhat + " is refused by " + szRule);
}

void TestFixedFindings() {
    fprintf(stderr, "[engine] 5. Fixed findings F20, F21, F22 and F24...\n");
    Bytes aEvent(40, 0);
    aEvent[0] = 0x5A;
    aEvent[1] = 2;
    memset(aEvent.data() + 8, 'A', 32);
    RefusedByRule(aEvent, "scmd.text", "F20 0x5A without an end of its names");
    RefusedByRule({0x8E, 2, 7, 0, 0, 0, 9, 0, 0, 0}, "scmd.bodies", "F22b 0x8E with 2");
    RefusedByRule(NewPlayer(16), "scmd.text", "F24 0x59 without an end of its name");
    Check(g_aOpcodeDispatches[0x27] > 0, "F21 the sweep dispatched 0x27");
    Check(g_aOpcodeDispatches[0x8A] > 0, "F22a the sweep dispatched 0x8A");

    const auto Peer = [] { return D2Client::UNIT::CUnit::UnitGetFromId(kNewPeerGuid, UNIT_PLAYER); };
    Bytes aGone{0x0A, UNIT_PLAYER, 0, 0, 0, 0};
    memcpy(aGone.data() + 2, &kNewPeerGuid, 4);
    ResetWorld();
    DispatchGameFrame(NewPlayer(15));
    Check(Peer() && !strcmp(D2Common::Units::GetPlayerName(Peer()), "AAAAAAAAAAAAAAA"), "F24 the longest name stays whole");
    DispatchGameFrame(aGone);
    Check(!Peer(), "F24 the honest player leaves");

    // Past HostMessages, as if it had let the message through.
    ResetWorld();
    ExactBuf tEndless(NewPlayer(16));
    D2Client::GAME::SCmd::SCmdNewPlayerUnit((char*)tEndless.p);
    Check(Peer() && strnlen(D2Common::Units::GetPlayerName(Peer()), 16) == 15, "F24 a name without an end is cut to 15 letters");
    DispatchGameFrame(aGone);
    Check(!Peer(), "F24 its player leaves with whole quest records");
    Check(g_nEscapedHalts == 0, "Fixed findings caused 0 escaped halts");
}

void TestHostile0xECDirect() {
    fprintf(stderr, "[engine] 3. Hostile 0xEC mod frames into RealmGame + HostMessages + ExtraPages...\n");
    ResetWorld();
    D2Client::UI::ExtraPages::Reset();

    auto ModFrame = [](uint16_t nCh, const Bytes& aPay) {
        Bytes a(5 + aPay.size());
        a[0] = 0xEC;
        a[1] = (uint8_t)(nCh & 0xFF);
        a[2] = (uint8_t)(nCh >> 8);
        a[3] = (uint8_t)(aPay.size() & 0xFF);
        a[4] = (uint8_t)(aPay.size() >> 8);
        if (!aPay.empty()) memcpy(a.data() + 5, aPay.data(), aPay.size());
        return a;
    };

    // Wrong channel & oversized payload
    for (uint16_t nCh : {(uint16_t)0, (uint16_t)5, (uint16_t)7, (uint16_t)0xFFFF}) {
        Bytes a = ModFrame(nCh, {101, 0, 1, 0, 0, 1});
        ExactBuf t(a);
        Check(D2Net::SRC::RealmGame::WrongFrame(t.p, (uint32_t)t.n, true) != nullptr, "wrong 0xEC channel rejected");
    }
    {
        Bytes a = ModFrame(XP_PAGES_CHANNEL, Bytes(225, 0));
        ExactBuf t(a);
        Check(D2Net::SRC::RealmGame::WrongFrame(t.p, (uint32_t)t.n, true) != nullptr, "oversized 0xEC (>229B) rejected");
    }

    // Hostile Welcome / Layout / MoveDone payloads straight into ExtraPages::HandleMessage
    auto PushEC = [&](const Bytes& aPay) {
        Bytes a = ModFrame(XP_PAGES_CHANNEL, aPay);
        ExactBuf t(a);
        D2Client::UI::ExtraPages::HandleMessage(t.p, (int)t.n);
    };
    // Malformed Welcomes
    PushEC({101, 0});
    PushEC({101, 0, 2, 0, 0, 1, '1', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}); // bad proto
    PushEC({101, 0, 1, 0, 1, 1, '1', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}); // verdict 1
    PushEC({101, 0, 1, 0, 0, 0, '1', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}); // layout_frames 0
    Check(!D2Client::UI::ExtraPages::IsReady(), "malformed welcomes never activate ExtraPages");

    // Valid Welcome (proto=1, verdict=0, layout_frames=1)
    Bytes aGoodWelcome(22, 0);
    aGoodWelcome[0] = 101;
    aGoodWelcome[2] = 1;
    aGoodWelcome[5] = 1;
    memcpy(aGoodWelcome.data() + 6, "0.1.0", 5);
    PushEC(aGoodWelcome);

    // Hostile Layouts (total=0, OOB cols/rows, OOB name_len, rect_count=17, outside-10x6 rect, gap index=1)
    PushEC({103, 0, 0, 0, 0});
    PushEC({103, 0, 1, 1, 1, 6, 16, 16, 1, 'C', 1, 0, 0, 10, 6}); // gap index=1 before 0
    PushEC({103, 0, 0, 1, 1, 6, 0, 16, 1, 'C', 1, 0, 0, 10, 6});  // cols=0
    PushEC({103, 0, 0, 1, 1, 6, 17, 16, 1, 'C', 1, 0, 0, 10, 6}); // cols=17
    PushEC({103, 0, 0, 1, 1, 6, 16, 16, 0, 1, 0, 0, 10, 6});      // name_len=0
    PushEC({103, 0, 0, 1, 1, 6, 16, 16, 1, 'C', 17});             // rect_count=17
    PushEC({103, 0, 0, 1, 1, 6, 16, 16, 1, 'C', 1, 10, 0, 6, 6}); // outside 10x6 charm rect
    PushEC({103, 0, 0, 1, 1, 6, 16, 16, 1, 'C', 1, 0, 0, 20, 6}); // rect beyond cols
    // Unsolicited MoveDone (seq 99, invalid result 255)
    PushEC({102, 0, 99, 0, 0, 0, 1, 0, 0, 0, 255, 6, 0, 0});
    // Random 0xEC payloads of lengths 0..224
    std::mt19937 tRng(0xEC06114Du);
    for (int i = 0; i < 200; ++i) {
        Bytes aRand(tRng() % 225);
        for (uint8_t& b : aRand) b = (uint8_t)tRng();
        PushEC(aRand);
    }
    D2Client::UI::ExtraPages::Reset();
    Check(g_nEscapedHalts == 0, "Hostile 0xEC direct sweep caused 0 escaped halts");
}

void TestBncsAndMcpDirectHandlers() {
    fprintf(stderr, "[engine] 4. Exhaustive BNCS (0x00..0xFF) & MCP (0x00..0xFF) direct handler sweep...\n");
    Bnclient::Init();
    D2Net::SRC::RealmLink::SetActive(true);

    auto MakeBnet = [](uint8_t nId, const Bytes& aBody) {
        Bytes a(4 + aBody.size());
        a[0] = 0xFF;
        a[1] = nId;
        uint16_t w = (uint16_t)a.size();
        a[2] = (uint8_t)(w & 0xFF);
        a[3] = (uint8_t)(w >> 8);
        if (!aBody.empty()) memcpy(a.data() + 4, aBody.data(), aBody.size());
        return a;
    };

    std::mt19937 tRng(0xB4E7114Du);
    int nBnetUsed = 0;
    for (int nId = 0; nId < 256; ++nId) {
        for (size_t nBody : {0u, 1u, 3u, 4u, 8u, 12u, 24u, 32u, 73u, 128u}) {
            Bytes aBody(nBody, 0);
            for (uint8_t& b : aBody) b = (uint8_t)(tRng() & 0xFF);
            Bytes aFrame = MakeBnet((uint8_t)nId, aBody);
            ExactBuf t(aFrame);
            uint32_t nSz = (uint32_t)t.n;
            auto eVerdict = Bnclient::BnRealm::CheckFrame(t.p, &nSz);
            if (eVerdict == Bnclient::BnRealm::Verdict::Use) {
                ++nBnetUsed;
                Bnclient::_net_sid::IncomingPacketHandler((uint8_t)nId, (char*)t.p + 4, nSz - 4);
            }
        }
    }
    // Boundary-valid BNCS frames for all engine-used opcodes (0x0A, 0x0B, 0x0F, 0x1C, 0x26, 0x3E, 0x40, 0x46).
    {
        std::vector<Bytes> aValidBnet;
        // 0x0A EnterChat
        {
            Bytes b;
            for (const char* s : {"HeroName", "PX2D", "Acct"}) {
                b.insert(b.end(), s, s + strlen(s) + 1);
            }
            aValidBnet.push_back(MakeBnet(0x0A, b));
        }
        // 0x0B ChannelList
        aValidBnet.push_back(MakeBnet(0x0B, {'D', '2', 0, 0}));
        // 0x0F ChatEvent (text > 255 -> truncated in place by CheckFrame)
        {
            Bytes b(24, 0);
            b[0] = 5;
            const char* szN = "User";
            b.insert(b.end(), szN, szN + 5);
            b.insert(b.end(), 300, 'a');
            b.push_back(0);
            aValidBnet.push_back(MakeBnet(0x0F, b));
        }
        // 0x1C StartAdvEx3
        aValidBnet.push_back(MakeBnet(0x1C, {0, 0, 0, 0}));
        // 0x26 ReadUserData
        aValidBnet.push_back(MakeBnet(0x26, {1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 'v', 0}));
        // 0x3E LogonRealmEx refusal (8B) and success (0x49B)
        aValidBnet.push_back(MakeBnet(0x3E, Bytes(8, 0)));
        aValidBnet.push_back(MakeBnet(0x3E, Bytes(0x49, 0)));
        // 0x40 QueryRealms2
        aValidBnet.push_back(MakeBnet(0x40, {0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 'R', 0, 'D', 0}));
        // 0x46 NewsInfo
        {
            Bytes b(13, 0);
            b[0] = 1;
            b.insert(b.end(), {1, 0, 0, 0, 'N', 'e', 'w', 's', 0});
            aValidBnet.push_back(MakeBnet(0x46, b));
        }
        for (const Bytes& a : aValidBnet) {
            ExactBuf t(a);
            uint32_t nSz = (uint32_t)t.n;
            auto eV = Bnclient::BnRealm::CheckFrame(t.p, &nSz);
            Check(eV == Bnclient::BnRealm::Verdict::Use, "valid BNCS accepted id=" + std::to_string(a[1]));
            if (eV == Bnclient::BnRealm::Verdict::Use) {
                Bnclient::_net_sid::IncomingPacketHandler(t.p[1], (char*)t.p + 4, nSz - 4);
            }
        }
    }
    Check(nBnetUsed > 0, "BNCS sweep exercised IncomingPacketHandler");

    // MCP sweep 0x00..0xFF through McpRealm::CheckFrame + HandleIncomingPacket & SocketCallbackDispatch.
    int nMcpUsed = 0;
    for (int nId = 0; nId < 256; ++nId) {
        for (size_t nLen : {1u, 2u, 4u, 5u, 7u, 11u, 17u, 19u, 48u, 128u, 1024u, 1025u}) {
            Bytes a(nLen, 0);
            a[0] = (uint8_t)nId;
            for (size_t k = 1; k < nLen; ++k) a[k] = (uint8_t)(tRng() & 0xFF);
            ExactBuf t(a);
            uint32_t nSz = (uint32_t)t.n;
            auto eV = D2MCPClient::McpRealm::CheckFrame(t.p, &nSz);
            if (nId == 0x0E || nLen > 1024) {
                Check(eV == D2MCPClient::McpRealm::Verdict::Broken, "MCP 0x0E or >1024B rejected as Broken");
            }
            if (eV == D2MCPClient::McpRealm::Verdict::Use) {
                ++nMcpUsed;
                if (nId == 0x01) {
                    D2MCPClient::McpConnect::SocketCallbackDispatch(t.p, (int)nSz, nullptr);
                } else {
                    D2MCPClient::McpConnect::HandleIncomingPacket((char*)t.p, nSz);
                }
            }
        }
    }
    // Boundary-valid MCP 0x01, 0x05, 0x06 (32B text truncated to 31B), 0x07, 0x11, 0x12, 0x19.
    {
        std::vector<Bytes> aValidMcp;
        aValidMcp.push_back({0x01, 0, 0, 0, 0});
        // 0x05 game entry
        {
            Bytes b = {0x05, 1, 0, 1, 0, 0, 0, 1, 4, 0, 0, 0};
            b.insert(b.end(), 31, 'g');
            b.push_back(0);
            b.insert(b.end(), 32, 'd');
            b.push_back(0);
            aValidMcp.push_back(b);
        }
        // 0x06 game info with 32B text + 2 players
        {
            Bytes b = {0x06, 1, 0, 4, 0, 0, 0, 60, 0, 0, 0, 1, 255, 8, 2};
            b.insert(b.end(), 32, 0);
            b.insert(b.end(), 32, 't');
            b.push_back(0);
            for (const char* s : {"P1", "P2"}) b.insert(b.end(), s, s + 3);
            aValidMcp.push_back(b);
        }
        // 0x07 CharLogon
        aValidMcp.push_back({0x07, 0, 0, 0, 0});
        // 0x12 MOTD
        {
            Bytes b = {0x12, 0, 'h', 'i', 0};
            aValidMcp.push_back(b);
        }
        // 0x19 CharList2 with 1 hero
        {
            Bytes b = {0x19, 8, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 'H', 'e', 'r', 'o', 0};
            Bytes looks(33, 1);
            looks[13] = 4;
            b.insert(b.end(), looks.begin(), looks.end());
            b.push_back(0);
            aValidMcp.push_back(b);
        }
        for (const Bytes& a : aValidMcp) {
            ExactBuf t(a);
            uint32_t nSz = (uint32_t)t.n;
            auto eV = D2MCPClient::McpRealm::CheckFrame(t.p, &nSz);
            Check(eV == D2MCPClient::McpRealm::Verdict::Use, "valid MCP accepted id=" + std::to_string(a[0]));
            if (eV == D2MCPClient::McpRealm::Verdict::Use) {
                if (t.p[0] == 0x01) {
                    D2MCPClient::McpConnect::SocketCallbackDispatch(t.p, (int)nSz, nullptr);
                } else {
                    D2MCPClient::McpConnect::HandleIncomingPacket((char*)t.p, nSz);
                }
            }
        }
    }
    Check(nMcpUsed > 0, "MCP sweep exercised HandleIncomingPacket");
    Bnclient::Shutdown();
    Check(g_nEscapedHalts == 0, "BNCS/MCP direct sweep caused 0 escaped halts");
}

}  // namespace

struct D2GfxDataStrc;

extern "C" {
void __wrap_D2CRASH_ReportHalt(int nLine, void*) {
    if (Fog::Src::ErrorManager::gpfnHostHalt) {
        return;
    }
    ++g_nEscapedHalts;
    fprintf(stderr, "FAIL: unexpected engine halt at line %d\n", nLine);
}
uint16_t* __wrap__ZN6D2Lang8StrTable8strtable15GetLocaleStringEt(uint16_t) {
    static uint16_t s_wsz[] = {'x', 0};
    return s_wsz;
}
DC6* __wrap__ZN8D2Client2UI2ui33ArchiveLoadOverlayImageUsedInGameEPc(char*) {
    static DC6 s_tDc6 = {};
    s_tDc6.nFrames = 1;
    return &s_tDc6;
}
void __wrap__ZN5D2gfx5D2GFX16DrawShiftedImageEP13D2GfxDataStrciiijj(D2GfxDataStrc*, int, int, int, uint32_t, uint32_t) {}
void __wrap__ZN8D2Client2UI2ui18LoadAllPanelAssetsEv() {}
void __wrap__ZN8D2Client2UI2ui18FreeAllPanelAssetsEv() {}
void __wrap__ZN8D2Client6Engine3Gfx17ClearAllModeFlagsEP10D2UnitStrci(D2UnitStrc*, int32_t) {}
void __wrap__ZN8D2Client6Engine3Gfx26AnimResetMonsterFrameCacheEP10D2UnitStrc(D2UnitStrc*) {}
void __wrap__ZN8D2Client6Engine3Gfx15LoadUnitModeCofEP10D2UnitStrci(D2UnitStrc*, int32_t) {}
void __wrap__ZN8D2Client6Engine3Gfx19EnsureUnitCofLoadedEP10D2UnitStrcii(D2UnitStrc*, int32_t, int32_t) {}
void __wrap__ZN8D2Client6Engine3Gfx23PrecacheMonsterAllModesEii(int32_t, int32_t) {}
void __wrap__ZN8D2Client6Engine3Gfx21LoadMonsterCofArchiveEh(uint8_t) {}
D2AnimDataRecordStrc* __wrap__ZN8D2Common8DATATBLS8AnimTbls26AnimDataGetAnimDataForUnitEP10D2UnitStrcjjjP15D2InventoryStrc(
    D2UnitStrc*, uint32_t, uint32_t, uint32_t, D2InventoryStrc*) {
    static D2AnimDataRecordStrc tDefault = {"DEFAULT", 8, 256, {}};
    return &tDefault;
}
void __wrap__ZN8D2Common8DATATBLS8AnimTbls27AnimDataSetAnimSpeedForUnitEP10D2UnitStrci(D2UnitStrc*, int32_t) {}
void __wrap__ZN8D2Client4UNIT7UnitSnd15PlayPlayerSoundEP10D2UnitStrct(D2UnitStrc*, uint16_t) {}
uint16_t __wrap__ZN8D2Client4UNIT18SoundGetIdFromUnitEP10D2UnitStrc(D2UnitStrc*) { return 0; }
int __wrap__ZN5D2CMP3SRC11SpriteCache15GetOrLoadSpriteEP13D2GfxDataStrcii(D2GfxDataStrc*, int, int) { return 0; }
void __wrap__ZN8D2Client2UI4Text15PrintGameStringEPth(uint16_t*, uint8_t) {}
void __wrap__ZN8D2Client8_Message25RegisterEventHandlerBatchEPvP16D2UIFlagInitStrci(void*, D2UIFlagInitStrc*, int32_t) {}
void __wrap__ZN8D2Client8_Message27UnregisterEventHandlerBatchEPvP16D2UIFlagInitStrci(void*, D2UIFlagInitStrc*, int32_t) {}
void __wrap__ZN8D2Client20ExitGamePlayCutSceneEi(int32_t) {}
int32_t __wrap__ZN5D2Win3Src9D2WinFont19GetStringPixelWidthEPti(uint16_t*, int32_t) { return 8; }
int32_t __wrap__ZN5D2Win3Src9D2WinFont20GetStringPixelWidthNEPti(uint16_t*, int32_t) { return 8; }
void __wrap__ZN8D2Client2UI9MiniPanel13InitMiniPanelEv() {}
void __wrap__ZN8D2Client2UI4Draw6InitUIEv() {}
void __wrap__ZN8D2Client4GAME4Game8AllocActEhiij(uint8_t, int32_t, int32_t, eD2LevelId) {
    D2Client::GAME::Game::sgpDrlgAct = g_pSavedAct;
    InstallUnits();
}
void __wrap__ZN8D2Common7DUNGEON7Dungeon11AddRoomDataEP13D2DrlgActStrcjiiP10D2RoomStrc(D2DrlgActStrc*, eD2LevelId, int32_t, int32_t, D2RoomStrc*) {}
void __wrap__ZN8D2Common7DUNGEON7Dungeon14RemoveRoomDataEP13D2DrlgActStrcjiiP10D2RoomStrc(D2DrlgActStrc*, eD2LevelId, int32_t, int32_t, D2RoomStrc*) {}
void __wrap__ZN8D2Client4GAME3Msg14D2GSSendIntIntEhii(uint8_t, int32_t, int32_t) {}
void __wrap__ZN8D2Client4GAME3Msg27NET_D2GS_CLIENT_Send_ExternEPhi(uint8_t*, int32_t) {}
DC6* __wrap__ZN5D2Win3Src12D2WinArchive12ImageLoadDC6EPci(char*, BOOL) { return nullptr; }
void __wrap__ZN7D2Sound3Src11D2SoundFast22InitSoundEffectBuffersEv() {}
void __wrap__ZN7D2Sound3Src11D2SoundFast22FreeSoundEffectBuffersEv() {}
void __wrap__ZN7D2Sound3Src11D2SoundFast11LoadWavFileEPc(char*) {}
void __wrap__ZN7D2Sound3Src11D2SoundFast15SetMusicEnabledEi(int32_t) {}
}

int main() {
    Check(xp_abi_version() == XP_ABI_VERSION, "xp_abi_version matches");
    const char* szInfo = xp_build_info();
    fprintf(stderr, "[engine] xp_build_info = %s\n", szInfo ? szInfo : "(null)");
    MakeSyntheticEngineTables();
    TestS2CAllOpcodesBoundaryAndHostile();
    TestCraftedItemBitstreams();
    TestHostile0xECDirect();
    TestBncsAndMcpDirectHandlers();
    TestFixedFindings();
    int nDistinctOpcodes = 0;
    for (int i = 0; i < 256; ++i) {
        if (g_aOpcodeDispatches[i] > 0) ++nDistinctOpcodes;
    }
    Check(g_nTotalDispatches > 0 && nDistinctOpcodes >= 40,
          "engine sweep reached real handlers (total=" + std::to_string(g_nTotalDispatches) +
              ", distinct=" + std::to_string(nDistinctOpcodes) + ")");
    fprintf(stderr, "[engine] reach: total_dispatches=%d distinct_opcodes=%d 0x9C=%d 0x9D=%d 0xEC=%d\n",
            g_nTotalDispatches, nDistinctOpcodes, g_aOpcodeDispatches[0x9C], g_aOpcodeDispatches[0x9D], g_aOpcodeDispatches[0xEC]);
    fprintf(stderr, "d2_realm_e2e_safe_hostile_engine_test: %d checks, %d failed\n", g_nChecks, g_nFailures);
    fflush(nullptr);
    RemoveHome();
    return g_nFailures ? 1 : 0;
}
