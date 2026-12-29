// Plays translated xplay/world recordings through D2Net sizing, HostMessages::Accepts (realm) and real SCmd handlers.
// SPDX-License-Identifier: AGPL-3.0-or-later
#define main ServerMessagesMain
#include "Source/StormMac/Win32Posix/Tests/ServerMessagesTest.cpp"
#undef main

#include <algorithm>
#include <cctype>
#include <set>
#include <sstream>

#include "Source/D2Client/D2IniConfigStrc.h"
#include "Source/D2Client/Skills/Skills.h"
#include "Source/D2Client/UI/npcmenu.data.h"
#include "Source/D2Client/Unit/Missile.h"
#include "Source/D2Common/DataTbls/AnimTbls.h"
#include "Source/D2Common/DataTbls/MissileTbls.h"
#include "Source/D2Common/DataTbls/OverlayTbls.h"
#include "Source/D2Common/Unit.h"
#include "Source/D2Net/Src/RealmLink.h"

#if D2_REALM_TEST_NO_WIFI
namespace Win32Posix::Wifi {
Role Now() { return Role::None; }
void ClientFault(const char*) {}
}  // namespace Win32Posix::Wifi
#endif

namespace {
int g_nMissilesCreated = 0;
int g_nLastMissileId = -1;
bool g_bTrapMissiles = false;
}  // namespace

extern "C" void __wrap__ZN8D2Client2UI2ui18LoadAllPanelAssetsEv() {}
extern "C" void __wrap__ZN8D2Client2UI2ui18FreeAllPanelAssetsEv() {}
extern "C" void __wrap__ZN8D2Client6Engine3Gfx17ClearAllModeFlagsEP10D2UnitStrci(D2UnitStrc*, int32_t) {}
extern "C" void __wrap__ZN8D2Client6Engine3Gfx15LoadUnitModeCofEP10D2UnitStrci(D2UnitStrc*, int32_t) {}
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
    D2RoomStrc* pRoom = D2Client::GAME::Game::sgpDrlgAct->pRoom;
    pRoom->pDrlgAct = D2Client::GAME::Game::sgpDrlgAct;
    auto* pRoomEx = Zeroed<D2RoomExStrc>();
    auto* pLevel = Zeroed<D2DrlgLevelStrc>();
    pLevel->eD2LevelId = LEVEL_RogueEncampment;
    pRoomEx->pLevel = pLevel;
    pRoom->pRoomEx = pRoomEx;
    auto& t = D2Common::DATATBLS::MonsterTbls::sgtDataTable;

    t.nTxtItemStatCostSize = kWorldStats;
    t.pTxtItemStatCost = Zeroed<D2ItemStatCostTxt>(kWorldStats);
    for (int i = 0; i < kWorldStats; i++) {
        D2ItemStatCostTxt& r = t.pTxtItemStatCost[i];
        r.stat = (uint16_t)i;
        if (i == 350) {
            r.sendBits = 10;
            r.sendParamBits = 0;
            r.aItemStatFlags[0] = 0;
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
        s.overlay[0] = s.overlay[1] = s.overlay[2] = s.overlay[3] = s.pgsvoverlay = s.castoverlay = s.removerlay = -1;
        s.onsound = s.offsound = s.cltevent = -1;
        s.nooverlays = 1;
        s.setfunc = 0;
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
    static const uint16_t kStubText[] = {'x', 0};
    g_pwszText = kStubText;
    g_nTextOf = -1;
}

D2UnitStrc* MakeUnitInRoom(eD2UnitType eType, uint32_t nGuid, int nClassId) {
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
        pDyn->Coords.tSubtile.nPosX = 100;
        pDyn->Coords.tSubtile.nPosY = 100;
        p->pPath.pDynamicPath = pDyn;
    } else {
        auto* pStat = Zeroed<D2StaticPathStrc>();
        pStat->pRoom = pRoom;
        pStat->nPosX = 100;
        pStat->nPosY = 100;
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
    p->pGfxInfo = Zeroed<D2GfxInfoStrc>();
    p->pSkillsList = Zeroed<D2SkillListStrc>();
    StatsEx::AllocStatListEx(p, 0, nullptr, nullptr);
    p->pListNext = CUnit::ServerSideUnitHashTables[eType][nGuid & 0x7f];
    CUnit::ServerSideUnitHashTables[eType][nGuid & 0x7f] = p;
    return p;
}

void SetupWorldUnits() {
    memset(CUnit::ServerSideUnitHashTables, 0, sizeof(CUnit::ServerSideUnitHashTables));
    memset(CUnit::ClientSideUnitHashTables, 0, sizeof(CUnit::ClientSideUnitHashTables));
    CUnit::pPlayerUnit = nullptr;
    MakeUnitInRoom(UNIT_PLAYER, kOwnGuid, 0);
    MakeUnitInRoom(UNIT_PLAYER, kPeerGuid, 2);
    g_pMonster = MakeUnitInRoom(UNIT_MONSTER, kMonGuid, 0);
    MakeUnitInRoom(UNIT_MONSTER, 15, 11);
    MakeUnitInRoom(UNIT_OBJECT, kObjGuid, 0x3b);
    MakeUnitInRoom(UNIT_ITEM, kItemGuid, 0);
    D2Net::SRC::RealmLink::SetActive(true);
    HostMessages::Reset();
    g_sFault.clear();
}

bool TargetsExistingUnit(const std::vector<uint8_t>& m) {
    if (m.empty()) {
        return false;
    }
    const auto Has = [](eD2UnitType t, uint32_t g) { return CUnit::UnitGetFromId((int32_t)g, t) != nullptr; };
    const auto U32 = [&](size_t at) {
        uint32_t v = 0;
        if (at + 4 <= m.size()) {
            memcpy(&v, m.data() + at, 4);
        }
        return v;
    };
    switch (m[0]) {
        case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x0e: case 0x0f: case 0x10: case 0x11: case 0x15: case 0x27:
        case 0x2c: case 0x42: case 0x4c: case 0x4d: case 0x62: case 0x76: case 0x7c: case 0x7d: case 0x8a: case 0x92:
        case 0x99: case 0x9a: case 0xa5: case 0xa7: case 0xa8: case 0xa9: case 0xaa: case 0xab:
            return m.size() >= 6 && m[1] < 6 && Has((eD2UnitType)m[1], U32(2));
        case 0x18: case 0x19: case 0x1a: case 0x1b: case 0x1c: case 0x1d: case 0x1e: case 0x1f: case 0x53: case 0x5f:
        case 0x63: case 0x77: case 0x7e: case 0x95: case 0x96: case 0x97:
            return CUnit::pPlayerUnit != nullptr;
        case 0x20: case 0x59:
            return m.size() >= 5 && Has(UNIT_PLAYER, U32(1));
        case 0x21: case 0x22: case 0x47: case 0x48:
            return m.size() >= 7 && m[1] < 6 && Has((eD2UnitType)m[1], U32(3));
        case 0x23:
            return m.size() >= 6 && m[1] < 6 && Has((eD2UnitType)m[1], U32(2));
        case 0x57: case 0x67: case 0x68: case 0x69: case 0x6a: case 0x6b: case 0x6c: case 0x6d: case 0x98: case 0xac:
            return m.size() >= 5 && Has(UNIT_MONSTER, U32(1));
        case 0x60:
            return m.size() >= 7 && Has(UNIT_OBJECT, U32(3));
        case 0x94:
            return m.size() >= 6 && Has(UNIT_PLAYER, U32(2));
        case 0x9e: case 0x9f: case 0xa0: case 0xa1: case 0xa2:
            return m.size() >= 6 && Has(UNIT_MONSTER, U32(2));
        case 0xa3:
            return m.size() >= 11 && m[6] < 6 && Has((eD2UnitType)m[6], U32(7));
        default:
            return false;
    }
}

bool PlayOne(const std::vector<uint8_t>& msg, std::string& sError) {
    if (msg.empty() || msg.size() > 512) {
        sError = "bad message length";
        return false;
    }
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
                            SCmd::ProcessIncomingPacketBuffer(p);
                            if (HostMessages::Stopped()) {
                                break;
                            }
                        }
                    }
                }
            }
        } else {
        SCmd::SCmdConnectionState(aBuf.data(), (uint32_t)msg.size());
    }
    if (HostMessages::Stopped()) {
        const char* sz = HostMessages::StoppedBy();
        sError = std::string("SCmd faulted: ") + (sz ? sz : "unknown");
        return false;
    }
    return true;
}

int PlayRecordingFile(const char* szPath) {
    std::ifstream f(szPath, std::ios::binary);
    if (!f) {
        fprintf(stderr, "cannot open recording: %s\n", szPath);
        return 1;
    }
    std::vector<std::vector<uint8_t>> aMsgs;
    for (;;) {
        uint8_t aLen[2];
        if (!f.read((char*)aLen, 2)) {
            break;
        }
        const uint16_t nLen = (uint16_t)(aLen[0] | (aLen[1] << 8));
        std::vector<uint8_t> m(nLen);
        if (!f.read((char*)m.data(), nLen)) {
            fprintf(stderr, "truncated recording\n");
            return 1;
        }
        aMsgs.push_back(std::move(m));
    }
    if (aMsgs.empty()) {
        fprintf(stderr, "empty recording\n");
        return 1;
    }

    SetupWorldUnits();
    std::set<uint8_t> sWithUnit, sNoUnit, sFailed;
    int nPassed = 0, nFailed = 0;
    for (size_t i = 0; i < aMsgs.size(); i++) {
        const auto& m = aMsgs[i];
        const uint8_t op = m.empty() ? 0 : m[0];
        const bool bHasUnit = TargetsExistingUnit(m);
        std::string sErr;
        if (PlayOne(m, sErr)) {
            nPassed++;
            if (bHasUnit || TargetsExistingUnit(m)) {
                sWithUnit.insert(op);
            } else {
                sNoUnit.insert(op);
            }
        } else {
            nFailed++;
            sFailed.insert(op);
            fprintf(stderr, "FAIL msg[%zu] 0x%02X (%zu B): %s\n", i, op, m.size(), sErr.c_str());
            HostMessages::Reset();
            g_sFault.clear();
        }
    }
    for (uint8_t op : sWithUnit) {
        sNoUnit.erase(op);
    }
    printf("recording %s: %d passed, %d failed (%zu messages)\n", szPath, nPassed, nFailed, aMsgs.size());
    printf("reached-with-unit (%zu):", sWithUnit.size());
    for (uint8_t op : sWithUnit) {
        printf(" 0x%02X", op);
    }
    printf("\nreached-no-unit (%zu):", sNoUnit.size());
    for (uint8_t op : sNoUnit) {
        printf(" 0x%02X", op);
    }
    printf("\nfailed-opcodes (%zu):", sFailed.size());
    for (uint8_t op : sFailed) {
        printf(" 0x%02X", op);
    }
    printf("\n");
    return nFailed ? 1 : 0;
}

int NegativeProofs() {
    int nFail = 0;
    Case("untranslated native 0x1D (4 bytes) fails D2Net sizer", Role::None, [] {
        SetupWorldUnits();
        CUnit::pPlayerUnit = CUnit::UnitGetFromId(kOwnGuid, UNIT_PLAYER);
        // Native D2r34Extended 0x1D has a 16-bit stat id (4 bytes total), while 1.14d expects 3 bytes.
        std::vector<uint8_t> aNative1d = {0x1d, 0x00, 0x00, 0x05};
        std::string sErr;
        Check(!PlayOne(aNative1d, sErr), "untranslated 4-byte 0x1D unexpectedly passed");
        printf("    native 0x1D rejected as expected: %s\n", sErr.c_str());
    });
    Case("untranslated native 0xAA (10-bit stat ids) fails SCmd with scmd.stats", Role::None, [] {
        SetupWorldUnits();
        // Native D2r34Extended 0xAA with stat 4 (10-bit id, sendBits=5) twice: 9-bit reader shifts past 0x3FF and hits end-of-stream.
        Bits b({0xaa, UNIT_MONSTER, kMonGuid, 0, 0, 0, 0});
        b.Put(2, 8).Put(1, 1).Put(4, 10).Put(0, 5).Put(4, 10).Put(0, 5).Put(0x3ff, 10).Put(0xff, 8);
        std::vector<uint8_t> aNativeAa = b.Done(6);
        std::string sErr;
        Check(!PlayOne(aNativeAa, sErr), "untranslated 10-bit 0xAA unexpectedly passed");
        printf("    native 0xAA rejected as expected: %s\n", sErr.c_str());
    });
    nFail += g_nFailures;
    return nFail;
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

bool LoadRealStandInTables(const char* szClassicDir) {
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
    std::map<std::string, size_t> mPm, mMm, mMs, mSk, mM1, mM2;
    std::vector<std::vector<std::string>> aPm, aMm, aMs, aSk, aM1, aM2;
    if (!ReadTsv("plrmode.txt", mPm, aPm) || !ReadTsv("monmode.txt", mMm, aMm) || !ReadTsv("missiles.txt", mMs, aMs) ||
        !ReadTsv("skills.txt", mSk, aSk) || !ReadTsv("monstats.txt", mM1, aM1) || !ReadTsv("monstats2.txt", mM2, aM2)) {
        return false;
    }
    const auto Cell = [](const std::vector<std::string>& r, const std::map<std::string, size_t>& m, const char* k) -> std::string {
        auto it = m.find(k);
        return (it != m.end() && it->second < r.size()) ? r[it->second] : "";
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
    const size_t nSkLimit = std::min((size_t)t.nTxtSkillsCount, aSk.size());
    for (size_t i = 0; i < nSkLimit; i++) {
        D2SkillsTxt& r = t.pTxtSkills[i];
        const auto Int = [&](const char* k) {
            std::string s = Cell(aSk[i], mSk, k);
            return s.empty() ? 0 : atoi(s.c_str());
        };
        auto itP = mPlrMode.find(Lower(Cell(aSk[i], mSk, "anim")));
        r.anim = itP != mPlrMode.end() ? (char)itP->second : (char)-1;
        auto itM = mMonMode.find(Lower(Cell(aSk[i], mSk, "monanim")));
        r.monanim = itM != mMonMode.end() ? (char)itM->second : (char)-1;
        r.cltstfunc = (short)Int("cltstfunc");
        r.cltdofunc = (short)Int("cltdofunc");
        r.ItemCltEffect = (short)Int("itemclteffect");
        r.aFlagBytes[0] = (uint8_t)((Int("lob") ? 2 : 0) | (Int("progressive") ? 4 : 0));
        r.aFlagBytes[4] = (uint8_t)(Int("itemcltcheckstart") ? 4 : 0);
        const char* aMCols[4] = {"cltmissile", "cltmissilea", "cltmissileb", "cltmissilec"};
        for (int k = 0; k < 4; k++) {
            auto it = mMissile.find(Lower(Cell(aSk[i], mSk, aMCols[k])));
            r.cltmissile[k] = it != mMissile.end() ? (short)it->second : (short)-1;
        }
    }
    const size_t nMsLimit = std::min((size_t)t.nTxtMissilesSize, aMs.size());
    for (size_t i = 0; i < nMsLimit; i++) {
        D2MissilesTxt& r = t.pTxtMissiles[i];
        const auto Int = [&](const char* k) {
            std::string s = Cell(aMs[i], mMs, k);
            return s.empty() ? 0 : atoi(s.c_str());
        };
        const auto MRef = [&](const char* k) -> short {
            auto it = mMissile.find(Lower(Cell(aMs[i], mMs, k)));
            return it != mMissile.end() ? (short)it->second : (short)-1;
        };
        r.Missile = (uint16_t)i;
        r.nCltDoFunc = (short)Int("pcltdofunc");
        r.nCltHitFunc = (short)Int("pclthitfunc");
        r.TravelSound = r.HitSound = r.ProgSound = r.ProgOverlay = -1;
        r.ExplosionMissile = MRef("explosionmissile");
        r.CltSubMissile1 = MRef("cltsubmissile1");
        r.CltSubMissile2 = MRef("cltsubmissile2");
        r.CltSubMissile3 = MRef("cltsubmissile3");
        r.CltHitSubMissile1 = MRef("clthitsubmissile1");
        r.CltHitSubMissile2 = MRef("clthitsubmissile2");
        r.CltHitSubMissile3 = MRef("clthitsubmissile3");
        r.CltHitSubMissile4 = MRef("clthitsubmissile4");
        r.CltParam1 = Int("cltparam1");
        r.CltParam2 = Int("cltparam2");
        r.CltParam3 = Int("cltparam3");
        r.CltParam4 = Int("cltparam4");
        r.CltParam5 = Int("cltparam5");
        r.cHitPar1 = Int("chitpar1");
        r.cHitPar2 = Int("chitpar2");
        r.cHitPar3 = Int("chitpar3");
        r.Range = (short)Int("range");
        r.LevRange = (short)Int("levrange");
        r.Vel = (uint8_t)Int("vel");
        r.VelLev = (uint8_t)Int("vellev");
        r.MaxVel = (uint8_t)Int("maxvel");
        r.Accel = (short)Int("accel");
        r.InitSteps = (uint8_t)Int("initsteps");
        r.Activate = (uint8_t)Int("activate");
        r.LoopAnim = (char)Int("loopanim");
        r.AnimLen = (uint8_t)Int("animlen");
        r.AnimSpeed = (uint8_t)Int("animspeed");
        r.SubLoop = (char)Int("subloop");
        r.SubStart = (uint8_t)Int("substart");
        r.SubStop = (uint8_t)Int("substop");
        r.CollideKill = (char)Int("collidekill");
        r.AlwaysExplode = (char)Int("alwaysexplode");
        r.LastCollide = (uint8_t)(Int("lastcollide") ? 1 : 0);
        r.Explosion = (uint8_t)(Int("explosion") ? 1 : 0);
        r.Town = (uint8_t)(Int("town") ? 1 : 0);
    }
    const size_t nM1Limit = std::min((size_t)t.nTxtMonStatsSize, aM1.size());
    for (size_t i = 0; i < nM1Limit; i++) {
        auto it = mMon2.find(Lower(Cell(aM1[i], mM1, "monstatsex")));
        t.pTxtMonStats[i].MonStatsEx = it != mMon2.end() ? (short)it->second : (short)-1;
    }
    const char* aModeCols[16] = {"mdt", "mnu", "mwl", "mgh", "ma1", "ma2", "mbl", "msc", "ms1", "ms2", "ms3", "ms4", "mdd", "mkb", "msq", "mrn"};
    const size_t nM2Limit = std::min((size_t)t.nTxtMonStatsExSize, aM2.size());
    for (size_t i = 0; i < nM2Limit; i++) {
        uint16_t nMask = 0;
        for (int b = 0; b < 16; b++) {
            std::string s = Cell(aM2[i], mM2, aModeCols[b]);
            if (!s.empty() && atoi(s.c_str()) != 0) {
                nMask |= (uint16_t)(1u << b);
            }
        }
        t.pTxtMonStatsEx[i].mDT[0] = (uint8_t)(nMask & 0xff);
        t.pTxtMonStatsEx[i].mDT[1] = (uint8_t)(nMask >> 8);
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

int StandInProofs(const char* szClassicDir) {
    StandInTargets targets;
    if (!LoadMedianMapStandIns(targets)) {
        fprintf(stderr, "stand-in proofs: failed to load median.map\n");
        return 1;
    }
    if (szClassicDir && *szClassicDir) {
        if (LoadRealStandInTables(szClassicDir)) {
            printf("stand-in proofs: loaded real tables from %s (%zu skills, %zu missiles from median.map)\n",
                   szClassicDir, targets.skills.size(), targets.missiles.size());
        } else {
            fprintf(stderr, "stand-in proofs: failed to load %s\n", szClassicDir);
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
                    D2UnitStrc* pCaster = MakeUnitInRoom(c.eType, c.nGuid, c.nClass);
                    g_bTrapMissiles = true;
                    g_nMissilesCreated = 0;
                    g_nLastMissileId = -1;
                    g_tMade.nTimes = 0;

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
                        uint16_t xy = 105;
                        memcpy(m.data() + 11, &xy, 2);
                        memcpy(m.data() + 13, &xy, 2);
                    }
                    std::string sLocalErr;
                    const bool bOk = PlayOne(m, sLocalErr);
                    const int nAnimMode = (int)pCaster->eAnimMode.eMonsterMode;
                    // For 0x4C/0x4D, also run the skill's client do-func to catch missiles/summons/movement fired on the action frame.
                    if (bOk && (op == 0x4c || op == 0x4d)) {
                        D2Client::SKILLS::Skills::ExecuteClientDoFunc(pCaster, (eD2Skills)nSkill, 1, 0);
                    }
                    D2DynamicPathStrc* pDyn = pCaster->pPath.pDynamicPath;
                    const bool bMoved = pDyn && (pDyn->dwPathPoints > 0 || pDyn->Coords.tSubtile.nPosX != 100 || pDyn->Coords.tSubtile.nPosY != 100);
                    char szBuf[256];
                    int nLen = snprintf(szBuf, sizeof(szBuf), "%d %d %d %d %d %d %s",
                                        bOk ? 1 : 0, g_nMissilesCreated, g_nLastMissileId, g_tMade.nTimes, bMoved ? 1 : 0, nAnimMode, sLocalErr.c_str());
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

    // Play each stand-in missile (0x73) in a non-town room until it ends: 1 missile created, nothing left behind, no extra missiles.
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
            g_nMissilesCreated = 0;
            g_nLastMissileId = -1;
            g_tMade.nTimes = 0;

            std::vector<uint8_t> m(32, 0);
            m[0] = 0x73;
            uint16_t ms = (uint16_t)nMissile;
            memcpy(m.data() + 5, &ms, 2);
            uint32_t x = 100, y = 100, tx = 110, ty = 110, owner = kOwnGuid;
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
                                bOk ? 1 : 0, g_nMissilesCreated, g_nLastMissileId, nInitialLive, nTicks, nFinalLive, g_tMade.nTimes, sLocalErr.c_str());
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
    if (szRec && *szRec) {
        nFailures += PlayRecordingFile(szRec);
    }
    const char* szStandIn = getenv("XPLAY_STANDIN_CHECK");
    if (szStandIn && *szStandIn) {
        nFailures += StandInProofs(getenv("XPLAY_CLASSIC_TABLES"));
    }
    printf("%d failed\n", nFailures);
    fflush(nullptr);
    _exit(nFailures ? 1 : 0);
}
