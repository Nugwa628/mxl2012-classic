// SPDX-License-Identifier: AGPL-3.0-or-later
#include <fcntl.h>
#include <ftw.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <thread>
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
#include "Source/D2MCPClient/Src/McpConnect.h"
#include "Source/D2MCPClient/Src/McpRealm.h"
#include "Source/D2Net/Src/Client.h"
#include "Source/D2Net/Src/RealmGame.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/D2Win/DC6.h"
#include "Source/Fog/Fog.h"
#include "Source/Fog/Memory.h"
#include "Source/Fog/Src/ErrorManager.h"
#include "Source/Fog/Src/Excel/Excel.h"
#include "xplay/include/d2_xplay_client.h"

namespace {

using Bytes = std::vector<uint8_t>;
using namespace std::chrono_literals;

char g_szHome[256];
pid_t g_nHomeOwner = 0;
int g_nChecks = 0;
int g_nFailures = 0;
int g_nEscapedHalts = 0;
int g_nDataSeq = 0;
int g_nDispItem9C = 0;
int g_nDispItem9D = 0;
int g_nDispPlayerJoined5B = 0;
int g_nDispPagesWelcome = 0;
int g_nDispPagesLayout = 0;
int g_nDispPagesMoveDone = 0;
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
    snprintf(g_szHome, sizeof(g_szHome), "%s/e2e-safe-quic-XXXXXX", szTmp && *szTmp ? szTmp : "/tmp");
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
        if (g_nFailures <= 80) {
            fprintf(stderr, "FAIL: %s\n", sWhat.c_str());
        }
    }
}

std::string MakeDataDir() {
    const char* szHome = getenv("HOME");
    std::string sBase = (szHome && *szHome) ? szHome : "/tmp";
    std::string sDir = sBase + "/xpdata-" + std::to_string(getpid()) + "-" + std::to_string(++g_nDataSeq);
    mkdir(sDir.c_str(), 0700);
    chmod(sDir.c_str(), 0700);
    return sDir;
}

std::string ToHex(const Bytes& a) {
    static const char kHex[] = "0123456789abcdef";
    std::string s;
    s.reserve(a.size() * 2);
    for (uint8_t b : a) {
        s.push_back(kHex[b >> 4]);
        s.push_back(kHex[b & 0x0F]);
    }
    return s;
}

Bytes FromHex(const std::string& s) {
    Bytes out;
    out.reserve(s.size() / 2);
    auto Nib = [](char c) -> uint8_t {
        if (c >= '0' && c <= '9') return (uint8_t)(c - '0');
        if (c >= 'a' && c <= 'f') return (uint8_t)(c - 'a' + 10);
        if (c >= 'A' && c <= 'F') return (uint8_t)(c - 'A' + 10);
        return 0;
    };
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
        out.push_back((uint8_t)((Nib(s[i]) << 4) | Nib(s[i + 1])));
    }
    return out;
}

class HostileController {
public:
    bool Start(const std::string& sBin) {
        int aToChild[2], aFromChild[2];
        if (pipe(aToChild) != 0 || pipe(aFromChild) != 0) return false;
        m_nPid = fork();
        if (m_nPid < 0) return false;
        if (m_nPid == 0) {
            dup2(aToChild[0], STDIN_FILENO);
            dup2(aFromChild[1], STDOUT_FILENO);
            close(aToChild[0]);
            close(aToChild[1]);
            close(aFromChild[0]);
            close(aFromChild[1]);
            execl(sBin.c_str(), sBin.c_str(), (char*)nullptr);
            _exit(127);
        }
        close(aToChild[0]);
        close(aFromChild[1]);
        m_pOut = fdopen(aToChild[1], "w");
        m_pIn = fdopen(aFromChild[0], "r");
        return m_pOut && m_pIn;
    }

    std::map<std::string, std::string> Cmd(const std::string& sLine) {
        std::map<std::string, std::string> m;
        if (!m_pOut || !m_pIn) return m;
        fprintf(m_pOut, "%s\n", sLine.c_str());
        fflush(m_pOut);
        std::string sReply;
        char aChunk[4096];
        while (fgets(aChunk, sizeof(aChunk), m_pIn)) {
            sReply += aChunk;
            if (!sReply.empty() && sReply.back() == '\n') break;
        }
        std::istringstream iss(sReply);
        std::string sTok;
        if (iss >> sTok) m["_status"] = sTok;
        while (iss >> sTok) {
            size_t nEq = sTok.find('=');
            if (nEq != std::string::npos) {
                m[sTok.substr(0, nEq)] = sTok.substr(nEq + 1);
            } else {
                m["_extra"] += (m["_extra"].empty() ? "" : " ") + sTok;
            }
        }
        return m;
    }

    void Quit() {
        if (m_pOut) {
            (void)Cmd("QUIT");
            fclose(m_pOut);
            m_pOut = nullptr;
        }
        if (m_pIn) {
            fclose(m_pIn);
            m_pIn = nullptr;
        }
        if (m_nPid > 0) {
            int nStatus = 0;
            waitpid(m_nPid, &nStatus, 0);
            m_nPid = -1;
        }
    }

    ~HostileController() { Quit(); }

private:
    pid_t m_nPid = -1;
    FILE* m_pOut = nullptr;
    FILE* m_pIn = nullptr;
};

template <class T>
T* Zeroed(size_t n = 1) {
    return (T*)calloc(n, sizeof(T));
}

void InstallUnits() {
    memset(D2Client::UNIT::CUnit::ServerSideUnitHashTables, 0, sizeof(D2Client::UNIT::CUnit::ServerSideUnitHashTables));
    memset(D2Client::UNIT::CUnit::ClientSideUnitHashTables, 0, sizeof(D2Client::UNIT::CUnit::ClientSideUnitHashTables));
    auto Make = [](eD2UnitType eType, uint32_t nGuid, int nClassId) {
        auto* p = Zeroed<D2UnitStrc>();
        p->eUnitType = eType;
        p->nUnitGUID = nGuid;
        p->nClassId = nClassId;
        D2RoomStrc* pRoom = D2Client::GAME::Game::sgpDrlgAct->pRoom;
        if (eType == UNIT_PLAYER || eType == UNIT_MONSTER) {
            auto* pDyn = Zeroed<D2DynamicPathStrc>();
            pDyn->pOwner = p;
            pDyn->pRoom = pRoom;
            pDyn->Coords.tFixed.x = (100 << 16) + 0x8000;
            pDyn->Coords.tFixed.y = (100 << 16) + 0x8000;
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
        } else if (eType == UNIT_ITEM) {
            D2Common::ITEMS::Items::CreateDataItem(nullptr, p);
        }
        p->pGfxInfo = (D2GfxInfoStrc*)Fog::Memory::AllocClientMemory(sizeof(D2GfxInfoStrc), (char*)__FILE__, __LINE__, 0);
        memset(p->pGfxInfo, 0, sizeof(D2GfxInfoStrc));
        p->pSkillsList = Zeroed<D2SkillListStrc>();
        D2Common::Stats::StatsEx::AllocStatListEx(p, 0, nullptr, nullptr);
        p->pListNext = D2Client::UNIT::CUnit::ServerSideUnitHashTables[eType][nGuid & 0x7f];
        D2Client::UNIT::CUnit::ServerSideUnitHashTables[eType][nGuid & 0x7f] = p;
        return p;
    };
    D2Client::UNIT::CUnit::pPlayerUnit = Make(UNIT_PLAYER, 1, 3);
    Make(UNIT_MONSTER, 10, 0);
    Make(UNIT_ITEM, 30, 0);
}

void InitEngineState() {
    Fog::Memory::InitMemoryManagers(nullptr);
    Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);
    auto& t = D2Common::DATATBLS::MonsterTbls::sgtDataTable;
    D2Common::ITEMS::Items::sgptDataTable = &t;

    const int kTypes = 128;
    t.nTxtItemTypesSize = kTypes;
    t.nItemTypesEquivRowDwords = kTypes / 32;
    t.pTxtItemTypes = Zeroed<D2ItemTypesTxt>(kTypes);
    auto* pEq = Zeroed<uint32_t>(kTypes * kTypes / 32);
    for (int i = 0; i < kTypes; i++) {
        pEq[i * kTypes / 32 + i / 32] |= 1u << (i % 32);
        t.pTxtItemTypes[i]._class = 7;
    }
    t.pTxtItemTypesUnknown = pEq;
    t.nChargedSkillLevelBits = 6;
    t.dwChargedSkillLevelMask = 0x3f;
    t.nTxtMonTypeSize = 4;
    t.nTxtSetItemsSize = 4;
    t.pTxtSetItems = Zeroed<D2SetItemsTxt>(4);
    t.nTxtUniqueItemsSize = 4;
    t.pTxtUniqueItems = Zeroed<D2UniqueItemsTxt>(4);
    auto* pAff = D2Common::DATATBLS::ItemTbls::MagicAffixesGetTableInfo();
    pAff->nSize = 90;
    pAff->pTable = pAff->pSuffixStart = Zeroed<D2MagicAffixTxt>(90);
    pAff->pPrefixStart = pAff->pTable + 30;
    pAff->pAutoMagicStart = pAff->pTable + 60;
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

    const char* aszCodes[] = {"swd ", "arm ", "chm ", "rin ", "gld ", "ear ", "scr ", "bok ", "r01 "};
    D2ItemsTableStrc* pItems = D2Common::DATATBLS::ItemTbls::ItemsGetSize();
    pItems->nSize = (int)std::size(aszCodes);
    pItems->pItems = Zeroed<D2ItemsTxt>(std::size(aszCodes));
    t.sTxtItemsLink = Fog::Src::Excel::CreateTxtLinkStrc((char*)"quic", 0);
    for (size_t i = 0; i < std::size(aszCodes); i++) {
        memcpy(&pItems->pItems[i].dwCode, aszCodes[i], 4);
        pItems->pItems[i].wType = (i == 2) ? ITEMTYPE_Charm : (i == 0 ? 30 : 10);
        pItems->pItems[i].bInvWidth = pItems->pItems[i].bInvHeight = 1;
        Fog::Src::Excel::AddTxtLinkRecord(t.sTxtItemsLink, (uint32_t)pItems->pItems[i].dwCode);
    }

    for (auto& p : t.pSingleStateDataTbl) p = Zeroed<D2StatesDataTbls>();
    t.nTxtItemStatCostSize = 508;
    t.pTxtItemStatCost = Zeroed<D2ItemStatCostTxt>(508);
    for (int i = 0; i < 508; i++) {
        t.pTxtItemStatCost[i].stat = (uint16_t)i;
        t.pTxtItemStatCost[i].sendBits = (uint8_t)(i <= 3 ? 11 : 8);
        t.pTxtItemStatCost[i].saveBits[0] = (uint8_t)(i <= 3 ? 12 : 8);
        t.pTxtItemStatCost[i].saveAdd[0] = (i == 7) ? 150 : (i == 89) ? 5 : (i <= 3 ? 100 : 0);
    }
    t.nTxtStatesSize = 255;
    t.pTxtStates = Zeroed<D2StatesTxt>(255);
    t.nTxtMonStatsSize = 1822;
    t.pTxtMonStats = Zeroed<D2MonStatsTxt>(1822);
    t.nTxtMonStatsExSize = 1210;
    t.pTxtMonStatsEx = Zeroed<D2MonStats2Txt>(1210);
    t.nTxtSkillsCount = 1038;
    t.pTxtSkills = Zeroed<D2SkillsTxt>(1038);
    t.nTxtMissilesSize = 2665;
    t.pTxtMissiles = Zeroed<D2MissilesTxt>(2665);
    D2Common::DATATBLS::ObjectTbls::nTxtObjectsSize = 573;
    D2Common::DATATBLS::ObjectTbls::sgpTxtObjects = Zeroed<D2ObjectsTxt>(573);
    t.nTxtOverlaySize = 524;
    t.pTxtOverlay = Zeroed<D2OverlayTxt>(524);
    t.nTxtPetTypeSize = 66;
    t.pTxtPetType = Zeroed<D2PetTypeTxt>(66);
    t.nTxtSuperUniquesSize = 84;
    t.pTxtSuperUniques = Zeroed<D2SuperUniquesTxt>(84);
    t.nTxtDifficultyLevelsSize = 3;
    t.pTxtDifficultyLevels = Zeroed<D2DifficultyLevelsTxt>(3);
    t.nTxtSoundsSize = 4900;
    t.nTxtCharStatsSize = 7;
    t.pTxtCharStats = (D2CharStatsTxt*)calloc(7, 0xc4);
    t.nTxtLevelsSize = 137;
    t.pTxtLevels = Zeroed<D2LevelsTxt>(137);
    t.pTxtExperience = Zeroed<D2ExperienceTxt>(153) + 1;
    for (int cls = 0; cls < 7; cls++) {
        t.pTxtExperience[-1].Class[cls] = 0x55;
        t.pTxtExperience[0].Class[cls] = 150;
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
    InstallUnits();
    Bnclient::Init();
}

void PushAllXplayTables() {
    auto PutU16 = [](uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)(v >> 8); };
    auto PutU32 = [](uint8_t* p, uint32_t v) {
        p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)((v >> 8) & 0xFF);
        p[2] = (uint8_t)((v >> 16) & 0xFF); p[3] = (uint8_t)(v >> 24);
    };

    // 1. Stats (508 x 12) matching xplay-items realm checks
    Bytes aStats(508 * XP_ROW_STATS, 0);
    for (uint32_t i = 0; i < 508; ++i) {
        uint8_t* p = aStats.data() + i * XP_ROW_STATS;
        uint8_t nSaveBits = (uint8_t)(i % 12);
        uint8_t nParamBits = 0;
        uint8_t nEncode = 0;
        int32_t nSaveAdd = (int32_t)((i % 5) * 7);
        if (i <= 3) { nSaveBits = 12; nSaveAdd = 100; }
        else if (i == 7) { nSaveBits = 11; nSaveAdd = 150; }
        else if (i == 89) { nSaveBits = 8; nSaveAdd = 5; }
        else if (i == 31) { nSaveBits = 11; nSaveAdd = 10; }
        else if (i == 72) { nSaveBits = 9; nSaveAdd = 0; }
        else if (i == 73) { nSaveBits = 8; nSaveAdd = 0; }
        else if (i == 194) { nSaveBits = 4; nSaveAdd = 0; }
        p[0] = 21; p[1] = 22; p[2] = (uint8_t)(i & 1); p[3] = nEncode;
        p[4] = nSaveBits; p[5] = nParamBits; p[6] = 0; p[7] = 0;
        PutU32(p + 8, (uint32_t)nSaveAdd);
    }
    Check(xp_set_tables(XP_TABLE_STATS, XP_ROW_STATS, 508, aStats.data()) == XP_OK, "xp_set_tables STATS");

    Bytes aSkills(1038 * XP_ROW_SKILLS, 0);
    Check(xp_set_tables(XP_TABLE_SKILLS, XP_ROW_SKILLS, 1038, aSkills.data()) == XP_OK, "xp_set_tables SKILLS");
    Bytes aMonsters(1822 * XP_ROW_MONSTERS, 0);
    Check(xp_set_tables(XP_TABLE_MONSTERS, XP_ROW_MONSTERS, 1822, aMonsters.data()) == XP_OK, "xp_set_tables MONSTERS");
    Bytes aLooks(1210 * XP_ROW_LOOKS, 0);
    Check(xp_set_tables(XP_TABLE_LOOKS, XP_ROW_LOOKS, 1210, aLooks.data()) == XP_OK, "xp_set_tables LOOKS");
    Bytes aObjects(573 * XP_ROW_OBJECTS, 0xFF);
    Check(xp_set_tables(XP_TABLE_OBJECTS, XP_ROW_OBJECTS, 573, aObjects.data()) == XP_OK, "xp_set_tables OBJECTS");
    Bytes aStates(255 * XP_ROW_STATES, 1);
    Check(xp_set_tables(XP_TABLE_STATES, XP_ROW_STATES, 255, aStates.data()) == XP_OK, "xp_set_tables STATES");
    Bytes aClasses(7 * XP_ROW_CLASSES, 150);
    Check(xp_set_tables(XP_TABLE_CLASSES, XP_ROW_CLASSES, 7, aClasses.data()) == XP_OK, "xp_set_tables CLASSES");

    // 8. Items (base items + 24 marked legacy codes + runes r01..r12)
    struct ItemDef { char c[4]; uint16_t f; uint16_t t; };
    std::vector<ItemDef> aDefs = {
        {{'s','w','d',' '}, (1 << 1) | (1 << 12), 30},
        {{'a','r','m',' '}, (1 << 0) | (1 << 12), 3},
        {{'c','h','m',' '}, (1 << 10) | (1 << 11), 13},
        {{'r','i','n',' '}, (1 << 11), 10},
        {{'g','l','d',' '}, (1 << 2) | (1 << 4), 4},
        {{'e','a','r',' '}, (1 << 6) | (1 << 7), 8},
        {{'s','c','r',' '}, (1 << 8), 22},
        {{'b','o','k',' '}, (1 << 9) | (1 << 3), 18},
    };
    for (int d = 0; d < 10; ++d) {
        aDefs.push_back({{(char)('0' + d), 'o', (char)0xB5, ' '}, (1 << 4), 9});
    }
    for (int n = 1; n <= 14; ++n) {
        aDefs.push_back({{(char)0xB5, (char)('0' + n / 10), (char)('0' + n % 10), ' '}, (1 << 4), 9});
    }
    for (int n = 1; n <= 12; ++n) {
        aDefs.push_back({{'r', (char)('0' + n / 10), (char)('0' + n % 10), ' '}, (1 << 4), 74});
    }
    Bytes aItems(aDefs.size() * XP_ROW_ITEMS, 0);
    for (size_t i = 0; i < aDefs.size(); ++i) {
        uint8_t* p = aItems.data() + i * XP_ROW_ITEMS;
        memcpy(p, aDefs[i].c, 4);
        PutU16(p + 4, aDefs[i].f);
        p[6] = 5;
        p[8 + aDefs[i].t / 8] |= (uint8_t)(1u << (aDefs[i].t % 8));
    }
    Check(xp_set_tables(XP_TABLE_ITEMS, XP_ROW_ITEMS, (uint32_t)aDefs.size(), aItems.data()) == XP_OK, "xp_set_tables ITEMS");

    Bytes aRunes(XP_ROW_RUNES, 0);
    PutU16(aRunes.data(), 102);
    PutU16(aRunes.data() + 2, 1);
    PutU16(aRunes.data() + 4, 30);
    memcpy(aRunes.data() + 24, "r01 ", 4);
    Check(xp_set_tables(XP_TABLE_RUNES, XP_ROW_RUNES, 1, aRunes.data()) == XP_OK, "xp_set_tables RUNES");

    uint32_t aCounts[9] = {4, 4, 4, 2665, 524, 4900, 84, 66, 227};
    Bytes aCountsBytes(XP_ROW_COUNTS, 0);
    for (int i = 0; i < 9; ++i) PutU32(aCountsBytes.data() + i * 4, aCounts[i]);
    Check(xp_set_tables(XP_TABLE_COUNTS, XP_ROW_COUNTS, 1, aCountsBytes.data()) == XP_OK, "xp_set_tables COUNTS");
}

xp_channel_info ChanInfo(int32_t nCh) {
    xp_channel_info t{};
    t.struct_size = sizeof(t);
    xp_get_channel(nCh, &t);
    return t;
}

xp_channel_info WaitStateNot(int32_t nCh, int32_t nNotState, int nMs = 8000) {
    const auto tEnd = std::chrono::steady_clock::now() + std::chrono::milliseconds(nMs);
    while (std::chrono::steady_clock::now() < tEnd) {
        xp_channel_info t = ChanInfo(nCh);
        if (t.state != nNotState) return t;
        std::this_thread::sleep_for(5ms);
    }
    return ChanInfo(nCh);
}

bool OpenClient(const std::string& sAddr, const std::string& sFpHex, const std::string& sDataDir) {
    Bytes aFp = FromHex(sFpHex);
    xp_config cfg{};
    cfg.struct_size = sizeof(cfg);
    cfg.abi_version = XP_ABI_VERSION;
    cfg.host = sAddr.c_str();
    cfg.trust = aFp.data();
    cfg.trust_size = (uint32_t)aFp.size();
    cfg.trust_kind = XP_TRUST_FINGERPRINT;
    cfg.data_dir = sDataDir.c_str();
    cfg.client_version = "1.14d-e2e";
    return xp_open(&cfg) == XP_OK;
}

bool StartSignIn(bool bOwner) {
    static const uint8_t kRigOwner[] = {'R','I','G','P',1, 7,0,0,0, 5,'R','i','g','b','y'};
    xp_sign_in_request req{};
    req.struct_size = sizeof(req);
    if (bOwner) {
        req.method = XP_SIGN_IN_OWNER_FILE;
        req.account = "OwnerOne";
        req.password = "pass1234";
        req.owner_file = kRigOwner;
        req.owner_file_size = sizeof(kRigOwner);
    } else {
        req.method = XP_SIGN_IN_INVITE;
        req.code = "ABCD-EFGH-JKLM-NPQR";
        req.account = "GuestOne";
        req.device_label = "testbox";
    }
    return xp_sign_in(&req) == XP_OK;
}

bool RecvOne(int32_t nCh, Bytes& aOut, int32_t* pnRc = nullptr, uint32_t nWaitMs = 1000) {
    aOut.resize(8192);
    uint32_t nSz = 0;
    int32_t nRc = xp_recv(nCh, aOut.data(), (uint32_t)aOut.size(), &nSz, nWaitMs);
    if (pnRc) *pnRc = nRc;
    if (nRc == XP_OK) {
        aOut.resize(nSz);
        return true;
    }
    aOut.clear();
    return false;
}

bool DoRealmJoinToGame(bool bExpectJoinOk = true) {
    if (xp_open_channel(XP_CHANNEL_REALM) != XP_OK) return false;
    if (WaitStateNot(XP_CHANNEL_REALM, XP_STATE_OPENING).state != XP_STATE_OPEN) return false;
    Bytes aFrame;
    // Read initial 0x19 hero list
    if (!RecvOne(XP_CHANNEL_REALM, aFrame, nullptr, 3000) || aFrame.empty() || aFrame[0] != 0x19) return false;
    // Feed 0x19 into real McpRealm::CheckFrame + HandleIncomingPacket
    uint32_t nSz = (uint32_t)aFrame.size();
    if (D2MCPClient::McpRealm::CheckFrame(aFrame.data(), &nSz) == D2MCPClient::McpRealm::Verdict::Use) {
        D2MCPClient::McpConnect::HandleIncomingPacket((char*)aFrame.data(), nSz);
    }
    // Send CharLogon (0x07) "hero"
    Bytes aLogon = {0x07, 'h', 'e', 'r', 'o', 0};
    if (xp_send(XP_CHANNEL_REALM, aLogon.data(), (uint32_t)aLogon.size()) != XP_OK) return false;
    if (!RecvOne(XP_CHANNEL_REALM, aFrame, nullptr, 3000) || aFrame.empty() || aFrame[0] != 0x07) return false;
    // Send JoinGame (0x04) req_id=5, "game", ""
    Bytes aJoin = {0x04, 5, 0, 'g', 'a', 'm', 'e', 0, 0};
    if (xp_send(XP_CHANNEL_REALM, aJoin.data(), (uint32_t)aJoin.size()) != XP_OK) return false;
    if (!RecvOne(XP_CHANNEL_REALM, aFrame, nullptr, 3000) || aFrame.empty() || aFrame[0] != 0x04) return false;
    if (!bExpectJoinOk) return true;
    // Check result == 0 (bytes 15..19)
    return aFrame.size() >= 19 && aFrame[15] == 0 && aFrame[16] == 0 && aFrame[17] == 0 && aFrame[18] == 0;
}

bool FeedGameFrameToEngine(const Bytes& aFrame) {
    if (aFrame.empty() || aFrame.size() > 512) return false;
    Check(aFrame[0] != 0x2B && aFrame[0] != 0xB3 && aFrame[0] != 0xE5 && aFrame[0] != 0xE6,
          "forbidden opcode never reaches engine: " + std::to_string(aFrame[0]));
    if (aFrame[0] == 0xEC) {
        Check(aFrame.size() >= 5 && aFrame[1] == XP_PAGES_CHANNEL && aFrame[2] == 0, "0xEC channel is XP_PAGES_CHANNEL");
        D2Client::UI::ExtraPages::HandleMessage(aFrame.data(), (int)aFrame.size());
        if (aFrame.size() >= 7) {
            const uint16_t nKind = (uint16_t)(aFrame[5] | ((uint16_t)aFrame[6] << 8));
            if (nKind == 101) ++g_nDispPagesWelcome;
            else if (nKind == 103) ++g_nDispPagesLayout;
            else if (nKind == 102) ++g_nDispPagesMoveDone;
        }
        return true;
    }
    if (aFrame[0] < 0xAF) {
        D2Client::GAME::HostMessages::Reset();
        if (!D2Client::GAME::HostMessages::Accepts(aFrame.data())) {
            return false;
        }
        uint8_t aPad[512] = {};
        memcpy(aPad, aFrame.data(), aFrame.size());
        D2Client::GAME::SCmd::D2GSPacketHandleTo0xAF((char*)aPad, (uint32_t)aFrame.size());
        const bool bClean = !D2Client::GAME::HostMessages::Stopped();
        if (bClean) {
            if (aFrame[0] == 0x9C) ++g_nDispItem9C;
            else if (aFrame[0] == 0x9D) ++g_nDispItem9D;
            else if (aFrame[0] == 0x5B) ++g_nDispPlayerJoined5B;
        }
        return bClean;
    }
    uint8_t aPad[512] = {};
    memcpy(aPad, aFrame.data(), aFrame.size());
    D2Client::GAME::SCmd::SCmdConnectionState(aPad, (uint32_t)aFrame.size());
    return true;
}

void TestGatewayHandshakes(HostileController& ctrl) {
    fprintf(stderr, "[quic] 1. Hostile gateway TLS pinning & BNCS handshake mutations...\n");

    // 1a. Wrong TLS cert fingerprint on gateway
    {
        auto m = ctrl.Cmd("GW interactive_bnet");
        Check(m["_status"] == "OK", "GW start for wrong cert");
        std::string sDir = MakeDataDir();
        Check(OpenClient(m["addr"], m["wrong_fp"], sDir), "xp_open wrong_fp");
        Check(StartSignIn(false), "xp_sign_in wrong_fp");
        xp_channel_info info = WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPENING);
        Check(info.state == XP_STATE_ENDED && info.reason == XP_REASON_CERTIFICATE,
              "wrong gw cert -> XP_REASON_CERTIFICATE (got reason=" + std::to_string(info.reason) + ")");
        xp_close();
        auto st = ctrl.Cmd("STOP " + m["id"]);
        Check(st["gw_proof"] == "0", "wrong gw cert never signs proof");
    }

    // 1b. Every BNCS handshake mutation (device-key flow)
    struct GwCase { const char* szScen; bool bOwner; std::vector<int32_t> aAllow; bool bNoProof; };
    const GwCase aCases[] = {
        {"bncs_50_bad_magic", false, {XP_REASON_PROTOCOL}, true},
        {"bncs_50_truncated", false, {XP_REASON_LOST, XP_REASON_PROTOCOL}, true},
        {"bncs_50_oversized", false, {XP_REASON_PROTOCOL}, true},
        {"bncs_50_len_lt_4", false, {XP_REASON_PROTOCOL}, true},
        {"bncs_50_bad_logon_type", false, {XP_REASON_PROTOCOL}, true},
        {"bncs_50_eof", false, {XP_REASON_CLOSED, XP_REASON_LOST}, true},
        {"bncs_51_truncated", false, {XP_REASON_LOST, XP_REASON_PROTOCOL}, true},
        {"bncs_51_refused", false, {XP_REASON_CLIENT_TOO_OLD}, true},
        {"bncs_51_bad_magic", false, {XP_REASON_PROTOCOL}, true},
        {"bncs_51_eof", false, {XP_REASON_CLOSED, XP_REASON_LOST}, true},
        {"bncs_e8_unknown_ver", false, {XP_REASON_PROTOCOL}, true},
        {"bncs_e8_unknown_kind", false, {XP_REASON_PROTOCOL}, true},
        {"bncs_e8_unknown_reason", false, {XP_REASON_PROTOCOL}, true},
        {"bncs_e8_trailing_bytes", false, {XP_REASON_PROTOCOL}, true},
        {"bncs_e8_zero_nonce", false, {XP_REASON_PROTOCOL}, true},
        {"bncs_e8_signed_in_before_announced", false, {XP_REASON_PROTOCOL}, true},
        {"bncs_e8_disabled", false, {XP_REASON_CLASSIC_OFF}, true},
        {"bncs_e8_eof_after_announce", false, {XP_REASON_CLASSIC_OFF}, true},
        {"bncs_e8_eof_after_proof", false, {XP_REASON_CLOSED, XP_REASON_LOST}, false},
        {"bncs_e8_bad_code", false, {XP_REASON_BAD_CODE}, false},
        {"bncs_3a_truncated", true, {XP_REASON_LOST, XP_REASON_PROTOCOL}, true},
        {"bncs_3a_wrong_pw", true, {XP_REASON_BAD_PASSWORD}, true},
        {"bncs_3a_eof", true, {XP_REASON_CLOSED, XP_REASON_LOST}, true},
        {"bncs_e6_truncated", true, {XP_REASON_PROTOCOL}, true},
        {"bncs_e6_wrong_kind", true, {XP_REASON_PROTOCOL}, true},
        {"bncs_e6_short_nonce", true, {XP_REASON_PROTOCOL}, true},
        {"bncs_e6_eof", true, {XP_REASON_CLOSED, XP_REASON_LOST}, true},
        {"bncs_e6_expired", true, {XP_REASON_OWNER_FILE_OLD}, false},
        {"bncs_e6_other_owner", true, {XP_REASON_OTHER_OWNER}, false},
        {"bncs_e6_bogus_result", true, {XP_REASON_PROTOCOL}, false},
    };
    for (const auto& c : aCases) {
        auto m = ctrl.Cmd(std::string("GW ") + c.szScen + (c.bOwner ? " owner=1" : ""));
        Check(m["_status"] == "OK", std::string("GW start ") + c.szScen);
        std::string sDir = MakeDataDir();
        Check(OpenClient(m["addr"], m["fp"], sDir), std::string("xp_open ") + c.szScen);
        Check(StartSignIn(c.bOwner), std::string("xp_sign_in ") + c.szScen);
        xp_channel_info info = WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPENING);
        bool bReasonOk = std::find(c.aAllow.begin(), c.aAllow.end(), info.reason) != c.aAllow.end();
        Check(info.state == XP_STATE_ENDED && bReasonOk,
              std::string(c.szScen) + " ended reason=" + std::to_string(info.reason));
        xp_close();
        auto st = ctrl.Cmd("STOP " + m["id"]);
        if (c.bNoProof) {
            Check(st["gw_proof"] == "0", std::string(c.szScen) + " never sent proof");
        }
        if (std::string(c.szScen) == "bncs_e8_zero_nonce" && st["gw_proof"] == "1") {
            fprintf(stderr, "NOTE_FINDING: bncs_e8_zero_nonce accepted all-zero nonce in Announced and sent signed device request!\n");
        }
    }

    // 1c. Silent hang on 0x50 -> verify xp_close cancels promptly (< 2s)
    {
        auto m = ctrl.Cmd("GW bncs_50_hang");
        std::string sDir = MakeDataDir();
        Check(OpenClient(m["addr"], m["fp"], sDir), "xp_open bncs_50_hang");
        Check(StartSignIn(false), "xp_sign_in bncs_50_hang");
        std::this_thread::sleep_for(150ms);
        const auto t0 = std::chrono::steady_clock::now();
        Check(xp_close() == XP_OK, "xp_close aborts hanging gateway");
        const auto nMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        Check(nMs < 2500, "xp_close on hang finished promptly (" + std::to_string(nMs) + " ms)");
        (void)ctrl.Cmd("STOP " + m["id"]);
    }
}

void TestHostilePostLoginBnetAndMcp(HostileController& ctrl) {
    fprintf(stderr, "[quic] 2. Hostile post-login BNCS & MCP frames over QUIC -> real 1.14d handlers...\n");

    auto MakeBnet = [](uint8_t nId, const Bytes& aBody) {
        Bytes a(4 + aBody.size());
        a[0] = 0xFF; a[1] = nId;
        uint16_t w = (uint16_t)a.size();
        a[2] = (uint8_t)(w & 0xFF); a[3] = (uint8_t)(w >> 8);
        if (!aBody.empty()) memcpy(a.data() + 4, aBody.data(), aBody.size());
        return a;
    };
    auto MakeMcpWire = [](uint8_t nId, const Bytes& aBody) {
        uint16_t w = (uint16_t)(3 + aBody.size());
        Bytes a(3 + aBody.size());
        a[0] = (uint8_t)(w & 0xFF); a[1] = (uint8_t)(w >> 8); a[2] = nId;
        if (!aBody.empty()) memcpy(a.data() + 3, aBody.data(), aBody.size());
        return a;
    };

    // 2a. Valid boundary BNCS frames over QUIC -> real BnRealm::CheckFrame + _net_sid::IncomingPacketHandler
    {
        auto m = ctrl.Cmd("GW interactive_bnet");
        std::string sDir = MakeDataDir();
        Check(OpenClient(m["addr"], m["fp"], sDir) && StartSignIn(false), "interactive_bnet sign_in");
        Check(WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPENING).state == XP_STATE_OPEN, "interactive_bnet open");

        // 0x0F with text >255 (truncated in xplay), 0x46 with text >1023, 0x0B channel list, 0x3E 8B refusal, 0xE7 unknown dropped
        Bytes a0F(24, 0); a0F[0] = 5;
        a0F.insert(a0F.end(), {'U','s','e','r',0});
        a0F.insert(a0F.end(), 300, 'x'); a0F.push_back(0);
        Bytes a0B = {'D','i','a','b','l','o',0,0};
        Bytes a3E(8, 0);
        Bytes aDrop = MakeBnet(0xE7, {1, 2, 3, 4});
        ctrl.Cmd("SEND_BNET " + m["id"] + " " + ToHex(aDrop));
        ctrl.Cmd("SEND_BNET " + m["id"] + " " + ToHex(MakeBnet(0x0F, a0F)));
        ctrl.Cmd("SEND_BNET " + m["id"] + " " + ToHex(MakeBnet(0x0B, a0B)));
        ctrl.Cmd("SEND_BNET " + m["id"] + " " + ToHex(MakeBnet(0x3E, a3E)));

        for (uint8_t nWant : {(uint8_t)0x0F, (uint8_t)0x0B, (uint8_t)0x3E}) {
            Bytes aGot;
            Check(RecvOne(XP_CHANNEL_BNET, aGot, nullptr, 3000) && aGot.size() >= 4 && aGot[1] == nWant,
                  "bnet recv id=" + std::to_string(nWant));
            if (aGot.size() >= 4) {
                uint32_t nSz = (uint32_t)aGot.size();
                auto eV = Bnclient::BnRealm::CheckFrame(aGot.data(), &nSz);
                Check(eV == Bnclient::BnRealm::Verdict::Use, "BnRealm::CheckFrame accepts sanitized bnet");
                if (eV == Bnclient::BnRealm::Verdict::Use) {
                    Bnclient::_net_sid::IncomingPacketHandler(aGot[1], (char*)aGot.data() + 4, nSz - 4);
                }
            }
        }
        // Now inject hostile oversized BNCS (>8192) -> must end channel with XP_REASON_PROTOCOL
        Bytes aOver = {0xFF, 0x0B, 0x04, 0x20, 0, 0, 0, 0};
        ctrl.Cmd("SEND_BNET " + m["id"] + " " + ToHex(aOver));
        xp_channel_info info = WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPEN);
        Check(info.state == XP_STATE_ENDED && info.reason == XP_REASON_PROTOCOL,
              "oversized BNCS -> XP_REASON_PROTOCOL (got " + std::to_string(info.reason) + ")");
        xp_close();
        (void)ctrl.Cmd("STOP " + m["id"]);
    }

    // 2b. Hostile BNCS frames that must each end BNET with XP_REASON_PROTOCOL
    const std::vector<std::pair<const char*, Bytes>> aBadBnet = {
        {"bad_magic", {0xFE, 0x0B, 5, 0, 0}},
        {"len_lt_4", {0xFF, 0x0B, 3, 0}},
        {"0a_overlong_name", MakeBnet(0x0A, [&] { Bytes b(50, 'a'); b.push_back(0); b.push_back(0); b.push_back(0); return b; }())},
        {"26_overflow", MakeBnet(0x26, {0,0,1,0, 0,0,1,0, 0,0,0,0})},
        {"3e_truncated_7b", MakeBnet(0x3E, Bytes(7, 0))},
        {"3e_oversized_149h", MakeBnet(0x3E, [&] { Bytes b(0x48, 0); b.insert(b.end(), 0x100, 'a'); b.push_back(0); return b; }())},
        {"40_512_realms", MakeBnet(0x40, {0,0,0,0, 0,2,0,0})},
    };
    for (const auto& [szName, aRaw] : aBadBnet) {
        auto m = ctrl.Cmd("GW interactive_bnet");
        std::string sDir = MakeDataDir();
        Check(OpenClient(m["addr"], m["fp"], sDir) && StartSignIn(false), std::string("bnet bad ") + szName);
        Check(WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPENING).state == XP_STATE_OPEN, std::string("bnet open ") + szName);
        ctrl.Cmd("SEND_BNET " + m["id"] + " " + ToHex(aRaw));
        xp_channel_info info = WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPEN);
        Check(info.state == XP_STATE_ENDED && info.reason == XP_REASON_PROTOCOL,
              std::string("bnet hostile ") + szName + " -> PROTOCOL (got " + std::to_string(info.reason) + ")");
        xp_close();
        (void)ctrl.Cmd("STOP " + m["id"]);
    }

    // 2c. Valid boundary MCP frames (0x01, 0x05, 0x06 with 32B text truncation, 0x11 max, 0x19, unknown 0xE2/0xE5 dropped)
    {
        auto m = ctrl.Cmd("GW interactive_mcp");
        std::string sDir = MakeDataDir();
        Check(OpenClient(m["addr"], m["fp"], sDir) && StartSignIn(false), "interactive_mcp sign_in");
        Check(WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPENING).state == XP_STATE_OPEN, "interactive_mcp bnet open");
        Check(xp_open_channel(XP_CHANNEL_REALM) == XP_OK, "open realm");
        Check(WaitStateNot(XP_CHANNEL_REALM, XP_STATE_OPENING).state == XP_STATE_OPEN, "realm open");

        // Gateway-internal MCP opcodes (0xE0, 0xE1, 0xE2, 0xE3, 0xE5) must be dropped silently and never reach engine!
        ctrl.Cmd("SEND_MCP " + m["id"] + " " + ToHex(MakeMcpWire(0xE0, {1, 0, 0, 0})));
        ctrl.Cmd("SEND_MCP " + m["id"] + " " + ToHex(MakeMcpWire(0xE1, {2, 3, 4, 5})));
        ctrl.Cmd("SEND_MCP " + m["id"] + " " + ToHex(MakeMcpWire(0xE2, {1, 2, 3, 4})));
        ctrl.Cmd("SEND_MCP " + m["id"] + " " + ToHex(MakeMcpWire(0xE3, {1, 0, 0, 0, 2, 0})));
        ctrl.Cmd("SEND_MCP " + m["id"] + " " + ToHex(MakeMcpWire(0xE5, {5, 6, 7, 8})));
        // 0x01 startup
        ctrl.Cmd("SEND_MCP " + m["id"] + " " + ToHex(MakeMcpWire(0x01, {0, 0, 0, 0})));
        // 0x06 with 32B description -> xplay truncates to 31B and does NOT end channel!
        Bytes a06 = {1, 0, 4, 0, 0, 0, 60, 0, 0, 0, 1, 255, 8, 2};
        a06.insert(a06.end(), 32, 0);
        a06.insert(a06.end(), 32, 'D'); a06.push_back(0);
        a06.insert(a06.end(), {'A', 0, 'B', 0});
        ctrl.Cmd("SEND_MCP " + m["id"] + " " + ToHex(MakeMcpWire(0x06, a06)));

        Bytes aGot;
        Check(RecvOne(XP_CHANNEL_REALM, aGot, nullptr, 3000) && aGot.size() == 5 && aGot[0] == 0x01, "mcp 0x01 arrived (0xE2/0xE5 dropped)");
        if (!aGot.empty()) {
            uint32_t nSz = (uint32_t)aGot.size();
            Check(D2MCPClient::McpRealm::CheckFrame(aGot.data(), &nSz) == D2MCPClient::McpRealm::Verdict::Use, "0x01 passes McpRealm");
            D2MCPClient::McpConnect::SocketCallbackDispatch(aGot.data(), (int)nSz, nullptr);
        }
        Check(RecvOne(XP_CHANNEL_REALM, aGot, nullptr, 3000) && !aGot.empty() && aGot[0] == 0x06, "mcp 0x06 arrived with 32B->31B truncation");
        if (!aGot.empty()) {
            Check(aGot.size() == 1 + 14 + 32 + 32 + 4, "0x06 text truncated cleanly to 31 bytes");
            uint32_t nSz = (uint32_t)aGot.size();
            Check(D2MCPClient::McpRealm::CheckFrame(aGot.data(), &nSz) == D2MCPClient::McpRealm::Verdict::Use, "0x06 passes McpRealm");
            D2MCPClient::McpConnect::HandleIncomingPacket((char*)aGot.data(), nSz);
        }
        Check(ChanInfo(XP_CHANNEL_REALM).state == XP_STATE_OPEN, "realm still OPEN after 32B 0x06");
        xp_close();
        (void)ctrl.Cmd("STOP " + m["id"]);
    }

    // 2d. Hostile MCP frames that must each end REALM with XP_REASON_PROTOCOL
    const std::vector<std::pair<const char*, Bytes>> aBadMcp = {
        {"oversized_1025", MakeMcpWire(0x01, Bytes(1024, 0))},
        {"truncated_01", MakeMcpWire(0x01, {0, 0})},
        {"forbidden_0e", MakeMcpWire(0x0E, Bytes(16, 'x'))},
        {"05_overlong_name", MakeMcpWire(0x05, [&] { Bytes b = {1,0,1,0,0,0,1,4,0,0,0}; b.insert(b.end(), 32, 'g'); b.push_back(0); b.push_back(0); return b; }())},
        {"06_17_players", MakeMcpWire(0x06, [&] { Bytes b = {1,0,4,0,0,0,60,0,0,0,1,255,8,17}; b.insert(b.end(), 32, 0); b.push_back(0); for (int i=0;i<17;i++){b.push_back('p');b.push_back(0);} return b; }())},
        {"11_total_28673", MakeMcpWire(0x11, {1, 0x01, 0x70, 0x04, 0x00, 0x00, 0x00, 1, 2, 3, 4})},
        {"11_offset_overflow", MakeMcpWire(0x11, {1, 200, 0, 100, 0, 150, 0})},
        {"19_head_256", MakeMcpWire(0x19, {0, 1, 0, 0, 0, 0, 0, 0})},
        {"19_short_looks", MakeMcpWire(0x19, [&] { Bytes b = {8,0,1,0,0,0,1,0, 1,0,0,0, 'A',0}; b.insert(b.end(), 32, 1); b.push_back(0); return b; }())},
        {"19_overlong_name", MakeMcpWire(0x19, [&] { Bytes b = {8,0,1,0,0,0,1,0, 1,0,0,0}; b.insert(b.end(), 16, 'A'); b.push_back(0); b.insert(b.end(), 33, 1); b.push_back(0); return b; }())},
    };
    for (const auto& [szName, aRaw] : aBadMcp) {
        auto m = ctrl.Cmd("GW interactive_mcp");
        std::string sDir = MakeDataDir();
        Check(OpenClient(m["addr"], m["fp"], sDir) && StartSignIn(false), std::string("mcp bad ") + szName);
        Check(WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPENING).state == XP_STATE_OPEN, std::string("mcp bnet ") + szName);
        Check(xp_open_channel(XP_CHANNEL_REALM) == XP_OK, std::string("mcp open ") + szName);
        Check(WaitStateNot(XP_CHANNEL_REALM, XP_STATE_OPENING).state == XP_STATE_OPEN, std::string("mcp wait ") + szName);
        ctrl.Cmd("SEND_MCP " + m["id"] + " " + ToHex(aRaw));
        xp_channel_info info = WaitStateNot(XP_CHANNEL_REALM, XP_STATE_OPEN);
        Check(info.state == XP_STATE_ENDED && info.reason == XP_REASON_PROTOCOL,
              std::string("mcp hostile ") + szName + " -> PROTOCOL (got " + std::to_string(info.reason) + ")");
        xp_close();
        (void)ctrl.Cmd("STOP " + m["id"]);
    }

    // 2e. Missing 0xE4 before 0x04 OK, corrupt 0xE4 frame, corrupt 0xE4 ticket, cert mismatch
    {
        auto m = ctrl.Cmd("PAIR mcp_missing_e4 interactive_game");
        std::string sDir = MakeDataDir();
        Check(OpenClient(m["gw_addr"], m["gw_fp"], sDir) && StartSignIn(false), "missing_e4 sign_in");
        Check(WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPENING).state == XP_STATE_OPEN, "missing_e4 bnet");
        Check(DoRealmJoinToGame(false), "missing_e4 join replied (rewritten 0x7A)");
        PushAllXplayTables();
        Check(xp_open_channel(XP_CHANNEL_GAME) == XP_OK, "missing_e4 open game");
        xp_channel_info info = WaitStateNot(XP_CHANNEL_GAME, XP_STATE_OPENING);
        Check(info.state == XP_STATE_ENDED && info.reason == XP_REASON_NO_ENDPOINT,
              "missing 0xE4 -> XP_REASON_NO_ENDPOINT (got " + std::to_string(info.reason) + ")");
        xp_close();
        auto st = ctrl.Cmd("STOP " + m["id"]);
        Check(st["node_accepted"] == "0", "missing 0xE4 never dials node");
    }
    {
        auto m = ctrl.Cmd("PAIR mcp_corrupt_e4_frame interactive_game");
        std::string sDir = MakeDataDir();
        Check(OpenClient(m["gw_addr"], m["gw_fp"], sDir) && StartSignIn(false), "corrupt_e4_frame sign_in");
        Check(WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPENING).state == XP_STATE_OPEN, "corrupt_e4_frame bnet");
        Check(xp_open_channel(XP_CHANNEL_REALM) == XP_OK && WaitStateNot(XP_CHANNEL_REALM, XP_STATE_OPENING).state == XP_STATE_OPEN, "corrupt_e4_frame realm");
        Bytes aTmp;
        RecvOne(XP_CHANNEL_REALM, aTmp, nullptr, 3000);
        Bytes aLogon = {0x07, 'h', 'e', 'r', 'o', 0};
        xp_send(XP_CHANNEL_REALM, aLogon.data(), (uint32_t)aLogon.size());
        RecvOne(XP_CHANNEL_REALM, aTmp, nullptr, 3000);
        Bytes aJoin = {0x04, 5, 0, 'g', 'a', 'm', 'e', 0, 0};
        xp_send(XP_CHANNEL_REALM, aJoin.data(), (uint32_t)aJoin.size());
        xp_channel_info info = WaitStateNot(XP_CHANNEL_REALM, XP_STATE_OPEN);
        Check(info.state == XP_STATE_ENDED && info.reason == XP_REASON_PROTOCOL,
              "corrupt 0xE4 frame -> XP_REASON_PROTOCOL (got " + std::to_string(info.reason) + ")");
        xp_close();
        (void)ctrl.Cmd("STOP " + m["id"]);
    }
    for (const auto& [szGwScen, nWantReason, bNoDial] : std::vector<std::tuple<const char*, int32_t, bool>>{
             {"mcp_corrupt_e4_ticket", XP_REASON_TICKET, true},
             {"mcp_cert_mismatch_ticket_vs_e4", XP_REASON_TICKET, true},
             {"mcp_wrong_node_cert", XP_REASON_CERTIFICATE, false},
         }) {
        auto m = ctrl.Cmd(std::string("PAIR ") + szGwScen + " interactive_game");
        std::string sDir = MakeDataDir();
        Check(OpenClient(m["gw_addr"], m["gw_fp"], sDir) && StartSignIn(false), std::string(szGwScen) + " sign_in");
        Check(WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPENING).state == XP_STATE_OPEN, std::string(szGwScen) + " bnet");
        Check(DoRealmJoinToGame(true), std::string(szGwScen) + " join");
        PushAllXplayTables();
        Check(xp_open_channel(XP_CHANNEL_GAME) == XP_OK, std::string(szGwScen) + " open game");
        xp_channel_info info = WaitStateNot(XP_CHANNEL_GAME, XP_STATE_OPENING);
        Check(info.state == XP_STATE_ENDED && info.reason == nWantReason,
              std::string(szGwScen) + " -> expected " + std::to_string(nWantReason) + ", got " + std::to_string(info.reason));
        xp_close();
        auto st = ctrl.Cmd("STOP " + m["id"]);
        Check(st["node_proof"] == "0", std::string(szGwScen) + " never sends proof");
        if (bNoDial) Check(st["node_accepted"] == "0", std::string(szGwScen) + " never dials node");
    }
}

void TestHostileNodeHandshakes(HostileController& ctrl) {
    fprintf(stderr, "[quic] 3. Hostile node handshake, proof-downgrade, mod-negotiation & 0xAF/compression...\n");

    struct NodeCase { const char* szScen; bool bOwner; std::vector<int32_t> aAllow; bool bMustNotSendProof; const char* szMustName; };
    const NodeCase aCases[] = {
        {"preface_close", false, {XP_REASON_TICKET, XP_REASON_CLOSED}, true, nullptr},
        {"preface_garbage", false, {XP_REASON_PROTOCOL}, true, nullptr},
        {"preface_early_af01", false, {XP_REASON_PROTOCOL}, true, nullptr},
        {"preface_oversized", false, {XP_REASON_PROTOCOL}, true, nullptr},
        {"d2rx_bad_magic", false, {XP_REASON_PROTOCOL}, true, nullptr},
        {"d2rx_bad_kind", false, {XP_REASON_PROTOCOL}, true, nullptr},
        {"d2rx_bad_status", false, {XP_REASON_PROTOCOL}, true, nullptr},
        {"d2rx_missing_wide_stats", false, {XP_REASON_CLIENT_TOO_OLD}, true, nullptr},
        {"d2rx_missing_realm_proof", false, {XP_REASON_CLIENT_TOO_OLD}, true, nullptr},
        {"d2rx_unexpected_shared_stash", false, {XP_REASON_CLIENT_TOO_OLD}, true, nullptr},
        {"d2rx_bad_build", false, {XP_REASON_CLIENT_TOO_OLD}, true, nullptr},
        {"d2rx_bad_save_ver", false, {XP_REASON_CLIENT_TOO_OLD}, true, nullptr},
        {"d2rx_unknown_flags", false, {XP_REASON_CLIENT_TOO_OLD}, true, nullptr},
        {"d2rx_truncated", false, {XP_REASON_TICKET, XP_REASON_CLOSED, XP_REASON_LOST, XP_REASON_PROTOCOL}, true, nullptr},
        {"d2rx_reject_selection", false, {XP_REASON_CLIENT_TOO_OLD}, true, nullptr},
        {"d2rx_corrupt_accept", false, {XP_REASON_PROTOCOL}, true, nullptr},
        // Proof-type downgrade & skip attacks
        {"ed_downgrade_owner_to_device", false, {XP_REASON_PROTOCOL}, true, nullptr},
        {"ed_downgrade_device_to_owner", true, {XP_REASON_PROTOCOL}, true, nullptr},
        {"ed_skip_to_e9", false, {XP_REASON_PROTOCOL}, true, nullptr},
        {"ed_skip_to_af", false, {XP_REASON_PROTOCOL}, true, nullptr},
        // Malformed 0xED
        {"ed_bad_version", false, {XP_REASON_PROTOCOL}, true, nullptr},
        {"ed_bad_flags", false, {XP_REASON_PROTOCOL}, true, nullptr},
        {"ed_ttl_zero", false, {XP_REASON_PROTOCOL}, true, nullptr},
        {"ed_ttl_over_300", false, {XP_REASON_PROTOCOL}, true, nullptr},
        {"ed_truncated_nonce", false, {XP_REASON_CLOSED, XP_REASON_LOST, XP_REASON_PROTOCOL}, true, nullptr},
        {"ed_eof_before_challenge", false, {XP_REASON_CLOSED, XP_REASON_LOST}, true, nullptr},
        {"ed_bogus_result", false, {XP_REASON_PROTOCOL}, false, nullptr},
        {"ed_reject_expired", false, {XP_REASON_TICKET}, false, nullptr},
        {"ed_reject_invalid", false, {XP_REASON_SEAT_PROOF}, false, nullptr},
        // Hostile 0xE9..0xEB mod negotiation
        {"mod_unknown_required", false, {XP_REASON_MODS}, false, "unknown-hostile-mod"},
        {"mod_wrong_version", false, {XP_REASON_MODS}, false, "player-pages"},
        {"mod_dev_menu", false, {XP_REASON_MODS}, false, "dev-menu"},
        {"mod_dup_channel", false, {XP_REASON_PROTOCOL}, false, nullptr},
        {"mod_dup_id", false, {XP_REASON_PROTOCOL}, false, nullptr},
        {"mod_channel_zero", false, {XP_REASON_PROTOCOL}, false, nullptr},
        {"mod_malformed_utf8", false, {XP_REASON_PROTOCOL}, false, nullptr},
        {"mod_oversized_manifest", false, {XP_REASON_PROTOCOL}, false, nullptr},
        {"mod_eb_refuse", false, {XP_REASON_MODS}, false, nullptr},
        {"mod_eb_corrupt", false, {XP_REASON_PROTOCOL}, false, nullptr},
        {"mod_eof_before_manifest", false, {XP_REASON_CLOSED, XP_REASON_LOST}, false, nullptr},
        // Hostile 0xAF greeting
        {"af_truncated", false, {XP_REASON_CLOSED, XP_REASON_LOST, XP_REASON_NO_ANSWER, XP_REASON_PROTOCOL}, false, nullptr},
        {"af_wrong_first_opcode", false, {XP_REASON_PROTOCOL}, false, nullptr},
    };

    for (const auto& c : aCases) {
        auto m = ctrl.Cmd(std::string("PAIR good ") + c.szScen + (c.bOwner ? " owner=1" : ""));
        Check(m["_status"] == "OK", std::string("PAIR ") + c.szScen);
        std::string sDir = MakeDataDir();
        Check(OpenClient(m["gw_addr"], m["gw_fp"], sDir) && StartSignIn(c.bOwner), std::string("sign_in ") + c.szScen);
        Check(WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPENING).state == XP_STATE_OPEN, std::string("bnet ") + c.szScen);
        Check(DoRealmJoinToGame(true), std::string("join ") + c.szScen);
        PushAllXplayTables();
        Check(xp_open_channel(XP_CHANNEL_GAME) == XP_OK, std::string("open_game ") + c.szScen);
        xp_channel_info info = WaitStateNot(XP_CHANNEL_GAME, XP_STATE_OPENING);
        bool bOk = std::find(c.aAllow.begin(), c.aAllow.end(), info.reason) != c.aAllow.end();
        Check(info.state == XP_STATE_ENDED && bOk,
              std::string("node ") + c.szScen + " -> state=" + std::to_string(info.state) + " reason=" + std::to_string(info.reason));
        xp_close();
        auto st = ctrl.Cmd("STOP " + m["id"]);
        if (c.bMustNotSendProof) {
            Check(st["node_proof"] == "0", std::string("node ") + c.szScen + " client NEVER sent proof");
        }
        if (c.szMustName) {
            Check(st["ea_refusal"].find(c.szMustName) != std::string::npos,
                  std::string("node ") + c.szScen + " 0xEA refusal names " + c.szMustName + " (got " + st["ea_refusal"] + ")");
        }
    }

    // core-bag-rows: xplay-net accepts it in 0xEA (game/tests.rs:147,573) and drops its 0xEC messages before the engine.
    {
        auto m = ctrl.Cmd("PAIR good mod_core_bag_rows");
        std::string sDir = MakeDataDir();
        Check(OpenClient(m["gw_addr"], m["gw_fp"], sDir) && StartSignIn(false), "core_bag_rows sign_in");
        Check(WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPENING).state == XP_STATE_OPEN, "core_bag_rows bnet");
        Check(DoRealmJoinToGame(true), "core_bag_rows join");
        PushAllXplayTables();
        Check(xp_open_channel(XP_CHANNEL_GAME) == XP_OK, "core_bag_rows open game");
        xp_channel_info info = WaitStateNot(XP_CHANNEL_GAME, XP_STATE_OPENING);
        Check(info.state == XP_STATE_OPEN, "core-bag-rows accepted in 0xEA -> game OPEN");
        Bytes aF;
        Check(RecvOne(XP_CHANNEL_GAME, aF, nullptr, 3000) && aF == Bytes({0xAF, 0x00}), "core_bag_rows AF 00");
        Bytes a68(37, 0); a68[0] = 0x68;
        xp_send(XP_CHANNEL_GAME, a68.data(), (uint32_t)a68.size());
        Bytes a6B = {0x6B};
        xp_send(XP_CHANNEL_GAME, a6B.data(), 1);
        Check(RecvOne(XP_CHANNEL_GAME, aF, nullptr, 3000) && aF == Bytes({0x04}), "core-bag-rows 0xEC dropped before engine, only [0x04] received");
        xp_close();
        (void)ctrl.Cmd("STOP " + m["id"]);
    }

    // Post-AF compression failures must strictly end with XP_REASON_PROTOCOL while stream stays open.
    for (const char* szScen : {"af_bad_mode_02", "af_bad_mode_20", "af_corrupt_custom_table", "af_decompression_bomb", "af_corrupt_huffman", "af_zero_len_compressed"}) {
        auto m = ctrl.Cmd(std::string("PAIR good ") + szScen);
        std::string sDir = MakeDataDir();
        Check(OpenClient(m["gw_addr"], m["gw_fp"], sDir) && StartSignIn(false), std::string("comp ") + szScen);
        Check(WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPENING).state == XP_STATE_OPEN, std::string("comp bnet ") + szScen);
        Check(DoRealmJoinToGame(true), std::string("comp join ") + szScen);
        PushAllXplayTables();
        Check(xp_open_channel(XP_CHANNEL_GAME) == XP_OK, std::string("comp open ") + szScen);
        xp_channel_info info = WaitStateNot(XP_CHANNEL_GAME, XP_STATE_OPENING);
        if (info.state == XP_STATE_OPEN) {
            Bytes aF;
            if (RecvOne(XP_CHANNEL_GAME, aF, nullptr, 1500)) {
                Check(aF == Bytes({0xAF, 0x00}), std::string(szScen) + " emitted only AF 00 before failing");
                Bytes a68(37, 0); a68[0] = 0x68;
                xp_send(XP_CHANNEL_GAME, a68.data(), (uint32_t)a68.size());
                Bytes a6B = {0x6B};
                xp_send(XP_CHANNEL_GAME, a6B.data(), 1);
            }
            info = WaitStateNot(XP_CHANNEL_GAME, XP_STATE_OPEN, 5000);
        }
        Check(info.state == XP_STATE_ENDED && info.reason == XP_REASON_PROTOCOL,
              std::string("comp ") + szScen + " -> XP_REASON_PROTOCOL (got state=" + std::to_string(info.state) +
                  " reason=" + std::to_string(info.reason) + ")");
        xp_close();
        (void)ctrl.Cmd("STOP " + m["id"]);
    }
}

void TestHostileInGameStreamsAndRecovery(HostileController& ctrl) {
    fprintf(stderr, "[quic] 4. Hostile in-game S2C, items (0x9C/0x9D), 0xEC pages over QUIC + clean recovery...\n");

    auto StartGame = [&](const std::string& sNodeScen, std::map<std::string, std::string>& mOut) -> bool {
        mOut = ctrl.Cmd("PAIR good " + sNodeScen);
        if (mOut["_status"] != "OK") return false;
        std::string sDir = MakeDataDir();
        if (!OpenClient(mOut["gw_addr"], mOut["gw_fp"], sDir) || !StartSignIn(false)) return false;
        if (WaitStateNot(XP_CHANNEL_BNET, XP_STATE_OPENING).state != XP_STATE_OPEN) return false;
        if (!DoRealmJoinToGame(true)) return false;
        PushAllXplayTables();
        if (xp_open_channel(XP_CHANNEL_GAME) != XP_OK) return false;
        if (WaitStateNot(XP_CHANNEL_GAME, XP_STATE_OPENING).state != XP_STATE_OPEN) return false;
        Bytes aAf;
        if (!RecvOne(XP_CHANNEL_GAME, aAf, nullptr, 3000) || aAf != Bytes({0xAF, 0x00})) return false;
        Bytes a68(37, 0); a68[0] = 0x68;
        if (xp_send(XP_CHANNEL_GAME, a68.data(), (uint32_t)a68.size()) != XP_OK) return false;
        Bytes a6B = {0x6B};
        if (xp_send(XP_CHANNEL_GAME, a6B.data(), 1) != XP_OK) return false;
        return true;
    };

    // 4a. Forbidden opcodes (0x2B, 0xB3, 0xE5, 0xE6) and unknown 0xEC channel 0 over real QUIC -> NEVER reach engine!
    for (const auto& [szName, aBytes] : std::vector<std::pair<const char*, Bytes>>{
             {"forbidden_0x2b", [&] { Bytes b(16, 0); b[0] = 0x2B; return b; }()},
             {"forbidden_0xb3", {0xB3, 4, 1, 4, 0, 0, 0, 1, 2, 3, 4}},
             {"forbidden_0xe5", {0xE5, 0, 0}},
             {"forbidden_0xe6", {0xE6, 0, 0}},
             {"unknown_ec_ch0", {0xEC, 0, 0, 2, 0, 1, 2}},
             {"oversized_ec", [&] { Bytes b(5 + 225, 0); b[0] = 0xEC; b[1] = 107; b[3] = 225; return b; }()},
         }) {
        std::map<std::string, std::string> m;
        Check(StartGame("interactive_game", m), std::string("start game for ") + szName);
        ctrl.Cmd("SEND_GAME_COMP " + m["id"] + " " + ToHex(aBytes));
        // Also send a sentinel [0x04] behind it so if it were dropped instead of ending channel we would see [0x04]
        ctrl.Cmd("SEND_GAME_COMP " + m["id"] + " 04");
        Bytes aGot;
        int32_t nRc = 0;
        bool bGot = RecvOne(XP_CHANNEL_GAME, aGot, &nRc, 2000);
        if (bGot) {
            // 0xB3 may be skipped by translator (Rule::Refuse) without passing to engine -> only sentinel [0x04] may arrive!
            Check(aGot == Bytes({0x04}), std::string(szName) + " never reached engine (got opcode " + std::to_string(aGot[0]) + ")");
        } else {
            xp_channel_info info = WaitStateNot(XP_CHANNEL_GAME, XP_STATE_OPEN, 3000);
            Check(info.state == XP_STATE_ENDED && (info.reason == XP_REASON_PROTOCOL || info.reason == XP_REASON_NOT_TRANSLATABLE),
                  std::string(szName) + " ended channel safely (reason=" + std::to_string(info.reason) + ")");
        }
        xp_close();
        (void)ctrl.Cmd("STOP " + m["id"]);
    }

    // 4b. Unknown non-zero 0xEC channel (ch=99) dropped silently, sentinel [0x04] arrives cleanly
    {
        std::map<std::string, std::string> m;
        Check(StartGame("interactive_game", m), "start game unknown_ec_ch99");
        ctrl.Cmd("SEND_GAME_MOD " + m["id"] + " 99 01020304");
        ctrl.Cmd("SEND_GAME_COMP " + m["id"] + " 04");
        Bytes aGot;
        Check(RecvOne(XP_CHANNEL_GAME, aGot, nullptr, 3000) && aGot == Bytes({0x04}), "unknown 0xEC ch99 dropped silently");
        xp_close();
        (void)ctrl.Cmd("STOP " + m["id"]);
    }

    // 4c. Crafted 0x5B variants over QUIC with explicit per-variant assertions (no silent break).
    {
        auto Make5B = [](const std::string& sTag, const std::string& sName, int nNuls) {
            Bytes a(34, 0);
            a[0] = 0x5B;
            a[3] = 2;
            memcpy(a.data() + 8, "Peer", 5);
            a.insert(a.end(), sTag.begin(), sTag.end());
            if (nNuls >= 1) a.push_back(0);
            a.insert(a.end(), sName.begin(), sName.end());
            if (nNuls >= 2) a.push_back(0);
            uint16_t w = (uint16_t)a.size();
            a[1] = (uint8_t)(w & 0xFF); a[2] = (uint8_t)(w >> 8);
            return a;
        };
        struct Case5B { const char* szName; Bytes aPkt; bool bExpectDeliver; bool bExpectProtocol; };
        const Case5B a5B[] = {
            {"valid_2str", Make5B("TG", "Guild", 2), true, false},
            {"overlong_tag_name", Make5B("LONGTAG", std::string(35, 'G'), 2), false, false},
            {"missing_second_nul", Make5B("TG", "NoSecondNul", 1), false, false},
            {"missing_both_nuls", Make5B("NoNuls", "", 0), false, false},
            {"short_declared_len", [] { Bytes b(34, 0); b[0] = 0x5B; b[1] = 10; b[2] = 0; return b; }(), false, true},
        };
        for (const auto& c : a5B) {
            std::map<std::string, std::string> m;
            Check(StartGame("interactive_game", m), std::string("start game 0x5B ") + c.szName);
            ctrl.Cmd("SEND_GAME_COMP " + m["id"] + " " + ToHex(c.aPkt));
            if (!c.bExpectProtocol) {
                ctrl.Cmd("SEND_GAME_COMP " + m["id"] + " 04");
            }
            if (c.bExpectDeliver) {
                Bytes aGot;
                Check(RecvOne(XP_CHANNEL_GAME, aGot, nullptr, 3000) && !aGot.empty() && aGot[0] == 0x5B,
                      std::string("0x5B ") + c.szName + " delivered to client");
                if (!aGot.empty() && aGot[0] == 0x5B) {
                    Check(D2Net::SRC::RealmGame::WrongFrame(aGot.data(), (uint32_t)aGot.size(), true) == nullptr,
                          std::string("0x5B ") + c.szName + " passes RealmGame::WrongFrame");
                    Check(FeedGameFrameToEngine(aGot), std::string("0x5B ") + c.szName + " dispatched cleanly to SCmdPlayerJoined");
                }
                Bytes aSent;
                Check(RecvOne(XP_CHANNEL_GAME, aSent, nullptr, 3000) && aSent == Bytes({0x04}),
                      std::string("0x5B ") + c.szName + " followed by sentinel [0x04]");
            } else if (c.bExpectProtocol) {
                xp_channel_info info = WaitStateNot(XP_CHANNEL_GAME, XP_STATE_OPEN, 4000);
                Check(info.state == XP_STATE_ENDED && info.reason == XP_REASON_PROTOCOL,
                      std::string("0x5B ") + c.szName + " -> XP_REASON_PROTOCOL (got " + std::to_string(info.reason) + ")");
            } else {
                Bytes aGot;
                Check(RecvOne(XP_CHANNEL_GAME, aGot, nullptr, 3000) && aGot == Bytes({0x04}),
                      std::string("0x5B ") + c.szName + " skipped by xplay-world, only sentinel [0x04] received");
            }
            xp_close();
            (void)ctrl.Cmd("STOP " + m["id"]);
        }
        Check(g_nDispPlayerJoined5B >= 1, "SCmdPlayerJoined reached via QUIC (" + std::to_string(g_nDispPlayerJoined5B) + ")");
    }

    // 4d. Crafted 0x9C/0x9D D2R item bitstreams over real QUIC -> Rust xplay -> real 1.14d SCmdItemEx/SCmdItemAction!
    {
        auto mItems = ctrl.Cmd("ITEMS");
        Check(mItems["_status"] == "OK", "fetched crafted D2R item vectors");
        const auto IsMustDeliver = [](const std::string& sName, uint8_t& nWantOp) -> bool {
            if (sName == "valid_compact_ring" || sName == "d2r_only_stats_filtered" || sName == "max_len_valid_item") {
                nWantOp = 0x9C;
                return true;
            }
            if (sName == "valid_9d_stored_ring") {
                nWantOp = 0x9D;
                return true;
            }
            return false;
        };
        std::istringstream iss(mItems["_extra"]);
        std::string sTok;
        while (iss >> sTok) {
            size_t nCol = sTok.find(':');
            if (nCol == std::string::npos) continue;
            std::string sName = sTok.substr(0, nCol);
            std::string sHex = sTok.substr(nCol + 1);
            std::map<std::string, std::string> m;
            Check(StartGame("interactive_game", m), "start game item " + sName);
            ctrl.Cmd("SEND_GAME_COMP " + m["id"] + " " + sHex);
            ctrl.Cmd("SEND_GAME_COMP " + m["id"] + " 04");
            uint8_t nWantOp = 0;
            if (IsMustDeliver(sName, nWantOp)) {
                Bytes aGot;
                Check(RecvOne(XP_CHANNEL_GAME, aGot, nullptr, 3000) && !aGot.empty() && aGot[0] == nWantOp,
                      "item " + sName + " translated & delivered opcode " + std::to_string(nWantOp));
                if (!aGot.empty() && aGot[0] == nWantOp) {
                    Check(aGot.size() <= 252, "item " + sName + " output <= 252B");
                    Check(D2Net::SRC::RealmGame::WrongFrame(aGot.data(), (uint32_t)aGot.size(), true) == nullptr,
                          "item " + sName + " output passes RealmGame::WrongFrame");
                    InstallUnits();
                    Check(FeedGameFrameToEngine(aGot), "item " + sName + " dispatched cleanly to engine SCmd handler");
                }
                Bytes aSent;
                Check(RecvOne(XP_CHANNEL_GAME, aSent, nullptr, 3000) && aSent == Bytes({0x04}),
                      "item " + sName + " followed by sentinel [0x04]");
            } else {
                Bytes aGot;
                int32_t nRc = 0;
                if (RecvOne(XP_CHANNEL_GAME, aGot, &nRc, 2000)) {
                    Check(D2Net::SRC::RealmGame::WrongFrame(aGot.data(), (uint32_t)aGot.size(), true) == nullptr,
                          "hostile item " + sName + " output passes RealmGame::WrongFrame");
                    if (aGot[0] == 0x9C || aGot[0] == 0x9D) {
                        Check(aGot.size() <= 252, "hostile item " + sName + " output <= 252B");
                    }
                    FeedGameFrameToEngine(aGot);
                } else {
                    xp_channel_info info = WaitStateNot(XP_CHANNEL_GAME, XP_STATE_OPEN, 3000);
                    Check(info.state == XP_STATE_ENDED &&
                              (info.reason == XP_REASON_PROTOCOL || info.reason == XP_REASON_NOT_TRANSLATABLE),
                          "hostile item " + sName + " ended channel safely (reason=" + std::to_string(info.reason) + ")");
                }
            }
            xp_close();
            (void)ctrl.Cmd("STOP " + m["id"]);
        }
        Check(g_nDispItem9C >= 3, "SCmdItemEx (0x9C) reached via QUIC (" + std::to_string(g_nDispItem9C) + ")");
        Check(g_nDispItem9D >= 1, "SCmdItemAction (0x9D) reached via QUIC (" + std::to_string(g_nDispItem9D) + ")");
    }

    // 4e. Valid and hostile 0xEC player-pages frames over real QUIC -> ExtraPages::HandleMessage!
    {
        // Positive flow: Welcome + Layout + Move -> MoveDone over real QUIC!
        std::map<std::string, std::string> m;
        Check(StartGame("interactive_game_pages", m), "start game pages_valid_flow");
        Check(xp_has_player_pages() == 1, "pages_valid_flow has_player_pages == 1");
        D2Client::UI::ExtraPages::Reset();
        D2Net::SRC::RealmLink::SetActive(true);
        Bytes aWel(22, 0); aWel[0] = 101; aWel[2] = 1; aWel[4] = 0; aWel[5] = 1; memcpy(aWel.data() + 6, "0.1.0", 5);
        Bytes aLay = {103, 0, 0, 1, 1, 6, 16, 16, 6, 'C', 'h', 'a', 'r', 'm', 's', 1, 0, 0, 10, 6};
        ctrl.Cmd("SEND_GAME_MOD " + m["id"] + " " + m["pages_ch"] + " " + ToHex(aWel));
        ctrl.Cmd("SEND_GAME_MOD " + m["id"] + " " + m["pages_ch"] + " " + ToHex(aLay));
        Bytes aGotW, aGotL;
        Check(RecvOne(XP_CHANNEL_GAME, aGotW, nullptr, 3000) && aGotW.size() >= 7 && aGotW[0] == 0xEC && aGotW[5] == 101,
              "0xEC Welcome arrived over QUIC");
        if (!aGotW.empty()) FeedGameFrameToEngine(aGotW);
        Check(RecvOne(XP_CHANNEL_GAME, aGotL, nullptr, 3000) && aGotL.size() >= 7 && aGotL[0] == 0xEC && aGotL[5] == 103,
              "0xEC Layout arrived over QUIC");
        if (!aGotL.empty()) FeedGameFrameToEngine(aGotL);
        Check(D2Client::UI::ExtraPages::IsReady(), "ExtraPages::IsReady() true after QUIC Welcome + Layout");

        // Send Move (seq=1, guid=30, page=6, x=0, y=0) on XP_PAGES_CHANNEL, receive matching MoveDone!
        Bytes aMove = {0xEC, (uint8_t)XP_PAGES_CHANNEL, 0, 13, 0, 2, 0, 1, 0, 0, 0, 30, 0, 0, 0, 6, 0, 0};
        Check(xp_send(XP_CHANNEL_GAME, aMove.data(), (uint32_t)aMove.size()) == XP_OK, "xp_send valid 0xEC Move");
        Bytes aDone = {102, 0, 1, 0, 0, 0, 30, 0, 0, 0, 0, 6, 0, 0};
        ctrl.Cmd("SEND_GAME_MOD " + m["id"] + " " + m["pages_ch"] + " " + ToHex(aDone));
        Bytes aGotD;
        Check(RecvOne(XP_CHANNEL_GAME, aGotD, nullptr, 3000) && aGotD.size() >= 7 && aGotD[0] == 0xEC && aGotD[5] == 102,
              "0xEC MoveDone arrived over QUIC");
        if (!aGotD.empty()) FeedGameFrameToEngine(aGotD);
        D2Client::UI::ExtraPages::Reset();
        xp_close();
        (void)ctrl.Cmd("STOP " + m["id"]);
        Check(g_nDispPagesWelcome >= 1 && g_nDispPagesLayout >= 1 && g_nDispPagesMoveDone >= 1,
              "ExtraPages::HandleMessage reached for Welcome+Layout+MoveDone over QUIC");
    }
    {
        // Bad Welcome verdict=1 -> xp_has_player_pages() becomes 0 cleanly without crashing
        std::map<std::string, std::string> m;
        Check(StartGame("interactive_game_pages", m), "start game pages_refused");
        Check(xp_has_player_pages() == 1, "has_player_pages starts 1");
        Bytes aWel(22, 0); aWel[0] = 101; aWel[2] = 1; aWel[4] = 1; aWel[5] = 0; memcpy(aWel.data() + 6, "0.1.0", 5);
        ctrl.Cmd("SEND_GAME_MOD " + m["id"] + " " + m["pages_ch"] + " " + ToHex(aWel));
        ctrl.Cmd("SEND_GAME_COMP " + m["id"] + " 04");
        Bytes aGot;
        Check(RecvOne(XP_CHANNEL_GAME, aGot, nullptr, 3000) && aGot == Bytes({0x04}), "refusing Welcome not forwarded to engine");
        Check(xp_has_player_pages() == 0, "has_player_pages turned 0 after refusing Welcome");
        xp_close();
        (void)ctrl.Cmd("STOP " + m["id"]);
    }

    const std::vector<std::pair<const char*, std::vector<Bytes>>> aHostilePages = {
        {"welcome_layout_0", {[] { Bytes b(22, 0); b[0]=101; b[2]=1; b[4]=0; b[5]=0; memcpy(b.data()+6,"0.1.0",5); return b; }()}},
        {"welcome_bad_verdict_99", {[] { Bytes b(22, 0); b[0]=101; b[2]=1; b[4]=99; b[5]=1; memcpy(b.data()+6,"0.1.0",5); return b; }()}},
        {"welcome_nonprintable", {[] { Bytes b(22, 0); b[0]=101; b[2]=1; b[4]=0; b[5]=1; b[6]=0x01; return b; }()}},
        {"layout_before_welcome", {{103, 0, 0, 1, 1, 6, 16, 16, 1, 'C', 1, 0, 0, 10, 6}}},
        {"layout_gap_index_1", {
            [] { Bytes b(22, 0); b[0]=101; b[2]=1; b[4]=0; b[5]=2; memcpy(b.data()+6,"0.1.0",5); return b; }(),
            {103, 0, 1, 2, 1, 6, 16, 16, 1, 'C', 1, 0, 0, 10, 6}
        }},
        {"layout_oob_cols_17", {
            [] { Bytes b(22, 0); b[0]=101; b[2]=1; b[4]=0; b[5]=1; memcpy(b.data()+6,"0.1.0",5); return b; }(),
            {103, 0, 0, 1, 1, 6, 17, 16, 1, 'C', 1, 0, 0, 10, 6}
        }},
        {"layout_oob_rect", {
            [] { Bytes b(22, 0); b[0]=101; b[2]=1; b[4]=0; b[5]=1; memcpy(b.data()+6,"0.1.0",5); return b; }(),
            {103, 0, 0, 1, 1, 6, 16, 16, 1, 'C', 1, 10, 0, 10, 6}
        }},
        {"layout_dup_page", {
            [] { Bytes b(22, 0); b[0]=101; b[2]=1; b[4]=0; b[5]=1; memcpy(b.data()+6,"0.1.0",5); return b; }(),
            {103, 0, 0, 1, 2, 6, 16, 16, 1, 'A', 0, 6, 16, 16, 1, 'B', 0}
        }},
        {"movedone_unsolicited", {
            [] { Bytes b(22, 0); b[0]=101; b[2]=1; b[4]=0; b[5]=1; memcpy(b.data()+6,"0.1.0",5); return b; }(),
            {103, 0, 0, 1, 1, 6, 16, 16, 1, 'C', 1, 0, 0, 10, 6},
            {102, 0, 77, 0, 0, 0, 1, 0, 0, 0, 0, 6, 0, 0}
        }},
        {"movedone_bad_result_8", {
            [] { Bytes b(22, 0); b[0]=101; b[2]=1; b[4]=0; b[5]=1; memcpy(b.data()+6,"0.1.0",5); return b; }(),
            {103, 0, 0, 1, 1, 6, 16, 16, 1, 'C', 1, 0, 0, 10, 6},
            {102, 0, 1, 0, 0, 0, 1, 0, 0, 0, 8, 6, 0, 0}
        }},
    };
    for (const auto& [szName, aPayloads] : aHostilePages) {
        std::map<std::string, std::string> m;
        Check(StartGame("interactive_game_pages", m), std::string("pages ") + szName);
        for (const Bytes& aP : aPayloads) {
            ctrl.Cmd("SEND_GAME_MOD " + m["id"] + " " + m["pages_ch"] + " " + ToHex(aP));
        }
        xp_channel_info info = WaitStateNot(XP_CHANNEL_GAME, XP_STATE_OPEN, 4000);
        Check(info.state == XP_STATE_ENDED && info.reason == XP_REASON_PROTOCOL,
              std::string("pages ") + szName + " -> XP_REASON_PROTOCOL (got " + std::to_string(info.reason) + ")");
        xp_close();
        (void)ctrl.Cmd("STOP " + m["id"]);
    }

    // 4f. Clean disconnect & full recovery after hostile server kills/corrupts channels
    {
        std::map<std::string, std::string> mBad;
        Check(StartGame("interactive_game", mBad), "recovery: hostile game start");
        ctrl.Cmd("SEND_GAME_RAW " + mBad["id"] + " 0000");
        xp_channel_info info = WaitStateNot(XP_CHANNEL_GAME, XP_STATE_OPEN, 4000);
        Check(info.state == XP_STATE_ENDED, "recovery: hostile stream ended channel");
        Check(xp_close_channel(XP_CHANNEL_GAME) == XP_OK, "recovery: xp_close_channel(GAME)");
        Check(xp_close() == XP_OK, "recovery: xp_close()");
        (void)ctrl.Cmd("STOP " + mBad["id"]);

        // Now open a completely clean session right after the hostile teardown
        std::map<std::string, std::string> mGood;
        Check(StartGame("interactive_game", mGood), "recovery: clean subsequent xp_open + sign_in + join + game");
        ctrl.Cmd("SEND_GAME_COMP " + mGood["id"] + " 04");
        Bytes aGot;
        Check(RecvOne(XP_CHANNEL_GAME, aGot, nullptr, 3000) && aGot == Bytes({0x04}), "recovery: clean game receives [0x04]");
        Bytes aLeave = {0x69};
        Check(xp_send(XP_CHANNEL_GAME, aLeave.data(), 1) == XP_OK, "recovery: sends 0x69 cleanly");
        Check(xp_close_channel(XP_CHANNEL_GAME) == XP_OK, "recovery: close game");
        Check(xp_close() == XP_OK, "recovery: final xp_close");
        (void)ctrl.Cmd("STOP " + mGood["id"]);
    }
    Check(g_nEscapedHalts == 0, "QUIC suite caused 0 escaped halts");
}

}  // namespace

struct D2GfxDataStrc;

extern "C" {
void __wrap_D2CRASH_ReportHalt(int nLine, void*) {
    if (Fog::Src::ErrorManager::gpfnHostHalt) return;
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
    fprintf(stderr, "[quic] xp_build_info = %s\n", szInfo ? szInfo : "(null)");
    Check(szInfo && strncmp(szInfo, "stub", 4) != 0, "real Rust xplay linked (not stub)");
    const uint32_t nMethods = xp_sign_in_methods();
    Check((nMethods & (1u << XP_SIGN_IN_INVITE)) && (nMethods & (1u << XP_SIGN_IN_OWNER_FILE)),
          "real Rust xplay supports invite + owner-file");

    const char* szBin = getenv("D2_HOSTILE_SERVER_BIN");
    const char* szReq = getenv("D2_HOSTILE_SERVER_REQUIRED");
    const bool bRequired = szReq && strcmp(szReq, "1") == 0;
    if (!szBin || !*szBin || access(szBin, X_OK) != 0) {
        if (bRequired) {
            fprintf(stderr, "FAIL: D2_HOSTILE_SERVER_REQUIRED=1 but D2_HOSTILE_SERVER_BIN not set or not executable\n");
            return 1;
        }
        fprintf(stderr, "SKIP: D2_HOSTILE_SERVER_BIN not set or not executable\n");
        return 0;
    }
    std::string sBin(szBin);

    InitEngineState();
    HostileController ctrl;
    if (!ctrl.Start(sBin)) {
        fprintf(stderr, "FAIL: could not spawn %s\n", sBin.c_str());
        return 1;
    }

    TestGatewayHandshakes(ctrl);
    TestHostilePostLoginBnetAndMcp(ctrl);
    TestHostileNodeHandshakes(ctrl);
    TestHostileInGameStreamsAndRecovery(ctrl);

    ctrl.Quit();
    Bnclient::Shutdown();
    fprintf(stderr, "[quic] reach: SCmdItemEx(0x9C)=%d SCmdItemAction(0x9D)=%d SCmdPlayerJoined(0x5B)=%d ExtraPages(Welcome=%d,Layout=%d,MoveDone=%d)\n",
            g_nDispItem9C, g_nDispItem9D, g_nDispPlayerJoined5B, g_nDispPagesWelcome, g_nDispPagesLayout, g_nDispPagesMoveDone);
    fprintf(stderr, "d2_realm_e2e_safe_hostile_quic_test: %d checks, %d failed\n", g_nChecks, g_nFailures);
    fflush(nullptr);
    RemoveHome();
    return g_nFailures ? 1 : 0;
}
