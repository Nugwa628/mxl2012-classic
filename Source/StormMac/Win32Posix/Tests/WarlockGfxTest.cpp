// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Headers/d2_platform.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "Source/D2Client/D2GfxDataStrc.h"
#include "Source/D2Client/Engine/WarlockGfx.h"
#include "Source/D2Common/D2CharStatsTxt.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2DynamicPathStrc.h"
#include "Source/D2Common/D2InventoryStrc.h"
#include "Source/D2Common/D2MissilesTxt.h"
#include "Source/D2Common/D2SkillStrc.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitDataItemStrc.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/ItemTbls.h"
#include "Source/D2Common/DataTbls/WarlockTbls.h"
#include "Source/D2Common/Inventory/Inventory.h"
#include "Source/D2Common/Stats/StatsEx.h"
#include "Source/D2Headers/D2UnitAccess.h"
#include "Source/D2Headers/d2_enums.h"
#include "Source/D2gfx/Src/D2GFX.h"
#include "Source/Fog/Fog.h"

namespace WarlockGfx = D2Client::ENGINE::WarlockGfx;
namespace WarlockTbls = D2Common::DATATBLS::WarlockTbls;
using D2Common::DATATBLS::MonsterTbls::sgtDataTable;
using WarlockTbls::FileHeader;
using WarlockTbls::MissileX;
using WarlockTbls::OverlayX;
using WarlockTbls::SkillX;

namespace {

int s_nChecks = 0;
int s_nFailures = 0;
const char* s_szCase = "";

void Check(bool bOk, const std::string& sWhat) {
    ++s_nChecks;
    if (!bOk) {
        ++s_nFailures;
        fprintf(stderr, "FAIL: %s: %s\n", s_szCase, sWhat.c_str());
    }
}

std::unordered_map<std::string, std::vector<uint8_t>> s_mapVirtualFiles;
std::set<std::string> s_setOverlayFiles;
uint32_t s_nMockFrameCount = 16;

struct DrawCall {
    std::string sFilename;
    eD2UnitType eUnitType;
    uint32_t dwFlags;
    uint32_t nUnitToken;
    int32_t nOverlayId;
    int32_t nDirection;
    int32_t nFrameNumber;
    int32_t nX;
    int32_t nY;
    uint32_t dwColor;
    DRAWMODE eDrawMode;
};

std::vector<DrawCall> s_aDraws;
std::vector<int32_t> s_aAddedOverlays;
std::set<int32_t> s_setActiveOverlays;

std::string NormalizePath(const char* szPath) {
    std::string sOut;
    if (!szPath) {
        return sOut;
    }
    for (const char* p = szPath; *p; ++p) {
        char c = *p == '/' ? '\\' : *p;
        if (c >= 'A' && c <= 'Z') {
            c = (char)(c + 32);
        }
        sOut.push_back(c);
    }
    return sOut;
}

template <typename T>
void PutSidecar(const char* szName, const std::vector<T>& aRows) {
    const FileHeader tHdr = { WarlockTbls::FILE_MAGIC, WarlockTbls::FILE_VERSION, (uint32_t)sizeof(T), (uint32_t)aRows.size() };
    std::vector<uint8_t> aBuf(sizeof(tHdr) + aRows.size() * sizeof(T));
    memcpy(aBuf.data(), &tHdr, sizeof(tHdr));
    if (!aRows.empty()) {
        memcpy(aBuf.data() + sizeof(tHdr), aRows.data(), aRows.size() * sizeof(T));
    }
    s_mapVirtualFiles[NormalizePath((std::string("DATA\\GLOBAL\\EXCEL\\") + szName + ".bin").c_str())] = std::move(aBuf);
}

void PutTextFile(const char* szPath, const std::string& sText) {
    s_mapVirtualFiles[NormalizePath(szPath)] = std::vector<uint8_t>(sText.begin(), sText.end());
}

uint32_t MakeCode(const char* sz) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        const uint8_t b = (sz && sz[i]) ? (uint8_t)sz[i] : (uint8_t)' ';
        v |= ((uint32_t)b) << (8 * i);
    }
    return v;
}

}  // namespace

extern "C" {

int __wrap__ZN6D2Hell17CheckIfFileExistsEP17D2PoolManagerStrcPcPP13D2MPQFileStrci(
    D2PoolManagerStrc*, char* szPath, void** ppFile, int) {
    const std::string sNorm = NormalizePath(szPath);
    if (s_mapVirtualFiles.count(sNorm) || s_setOverlayFiles.count(sNorm)) {
        if (ppFile) {
            *ppFile = (void*)1;
        }
        return 1;
    }
    return 0;
}

int __wrap__ZN6D2Hell15D2FileCloseFileEP17D2PoolManagerStrcP13D2MPQFileStrc(D2PoolManagerStrc*, void*) {
    return 1;
}

void* __wrap__ZN6D2Hell24D2FileAllocAndLoadD2FileEP17D2PoolManagerStrcPcPjS2_i(
    D2PoolManagerStrc* pPool, char* szPath, uint32_t* pnSize, uint32_t*, int) {
    const std::string sNorm = NormalizePath(szPath);
    const auto it = s_mapVirtualFiles.find(sNorm);
    if (it == s_mapVirtualFiles.end()) {
        return nullptr;
    }
    const auto& aData = it->second;
    void* pBuf = Fog::Memory::AllocServerMemory(pPool, aData.size() ? aData.size() : 1, (char*)__FILE__, __LINE__, 0);
    if (!aData.empty()) {
        memcpy(pBuf, aData.data(), aData.size());
    }
    if (pnSize) {
        *pnSize = (uint32_t)aData.size();
    }
    return pBuf;
}

int __wrap__ZN5D2CMP3SRC11SpriteCache15GetOrLoadSpriteEP13D2GfxDataStrcii(D2GfxDataStrc* pGfxData, int, int) {
    if (!pGfxData || !pGfxData->szFilename) {
        return 0;
    }
    pGfxData->nFrameCount = s_nMockFrameCount;
    pGfxData->bLoaded = 1;
    return 1;
}

void __wrap__ZN5D2gfx5D2GFX9DrawImageEP13D2GfxDataStrciiijP28D2GamePalShiftGreenBloodStrc(
    D2GfxDataStrc* pGfxData, int32_t nX, int32_t nY, int32_t dwColor, uint32_t eDrawMode, D2GamePalShiftGreenBloodStrc*) {
    if (!pGfxData) {
        return;
    }
    s_aDraws.push_back({
        pGfxData->szFilename ? std::string(pGfxData->szFilename) : std::string(),
        pGfxData->eUnitType,
        pGfxData->dwFlags,
        pGfxData->nUnitToken,
        pGfxData->nOverlayId,
        pGfxData->nDirection,
        pGfxData->nFrameNumber,
        nX,
        nY,
        (uint32_t)dwColor,
        (DRAWMODE)eDrawMode,
    });
}

BOOL __wrap__ZN8D2Client6Engine3Gfx16HasOverlayOfTypeEP10D2UnitStrci(D2UnitStrc*, int32_t nOverlay) {
    return s_setActiveOverlays.count(nOverlay) ? TRUE : FALSE;
}

void __wrap__ZN8D2Client6Engine3Gfx16AddOverlayToUnitEP10D2UnitStrcjiijiii(
    D2UnitStrc* pUnit, uint32_t nOverlay, int32_t nOverlayType, int32_t nColorScale, uint32_t nValue0, int32_t nValue1, int32_t nValue2, int32_t nRandomMod) {
    int32_t nResolved = (int32_t)nOverlay;
    if (nOverlayType == 2) {
        nResolved = WarlockGfx::ResolveOverlayVariant(pUnit, nResolved);
    }
    s_aAddedOverlays.push_back(nResolved);
    s_setActiveOverlays.insert(nResolved);
    WarlockGfx::OnOverlayAdded(pUnit, nResolved, nOverlayType, nColorScale, nValue0, nValue1, nValue2, nRandomMod);
}

}  // extern "C"

namespace {

void TestPureNearestRadius() {
    s_szCase = "pure-nearest-radius";
    const int32_t aRadii[] = { 13, 15, 17 };
    const int32_t aRows[] = { 101, 102, 103 };
    Check(WarlockGfx::SelectNearestRadiusVariant(13, aRadii, aRows, 3, 100) == 101, "exact r13");
    Check(WarlockGfx::SelectNearestRadiusVariant(15, aRadii, aRows, 3, 100) == 102, "exact r15");
    Check(WarlockGfx::SelectNearestRadiusVariant(17, aRadii, aRows, 3, 100) == 103, "exact r17");
    Check(WarlockGfx::SelectNearestRadiusVariant(10, aRadii, aRows, 3, 100) == 101, "nearest lower below min");
    Check(WarlockGfx::SelectNearestRadiusVariant(12, aRadii, aRows, 3, 100) == 101, "nearest lower r12->r13");
    Check(WarlockGfx::SelectNearestRadiusVariant(18, aRadii, aRows, 3, 100) == 103, "nearest higher above max");
    Check(WarlockGfx::SelectNearestRadiusVariant(25, aRadii, aRows, 3, 100) == 103, "nearest higher r25->r17");
    Check(WarlockGfx::SelectNearestRadiusVariant(14, aRadii, aRows, 3, 100) == 102, "tie r14 picks larger r15");
    Check(WarlockGfx::SelectNearestRadiusVariant(16, aRadii, aRows, 3, 100) == 103, "tie r16 picks larger r17");

    const int32_t aAbyssRadii[] = { 6, 9, 11 };
    const int32_t aAbyssRows[] = { 201, 202, 203 };
    Check(WarlockGfx::SelectNearestRadiusVariant(7, aAbyssRadii, aAbyssRows, 3, 200) == 201, "r7 nearest lower r6");
    Check(WarlockGfx::SelectNearestRadiusVariant(8, aAbyssRadii, aAbyssRows, 3, 200) == 202, "r8 nearest higher r9");
    Check(WarlockGfx::SelectNearestRadiusVariant(10, aAbyssRadii, aAbyssRows, 3, 200) == 203, "tie r10 picks larger r11");

    Check(WarlockGfx::SelectNearestRadiusVariant(0, aRadii, aRows, 3, 100) == 100, "zero radius returns base");
    Check(WarlockGfx::SelectNearestRadiusVariant(-4, aRadii, aRows, 3, 100) == 100, "negative radius returns base");
    Check(WarlockGfx::SelectNearestRadiusVariant(15, nullptr, nullptr, 0, 100) == 100, "empty tiers returns base");
}

void LoadTestTables(const std::vector<std::string>& aMissileKeys, const std::vector<uint8_t>& aMissileVariants, bool bUseLinkTree) {
    WarlockGfx::OnTablesFreed();
    WarlockTbls::Free();
    s_mapVirtualFiles.clear();

    static D2SkillsTxt aSkills[WarlockTbls::WARLOCK_SKILLS];
    static D2ItemStatCostTxt aStats[WarlockTbls::WARLOCK_STATS];
    static D2StatesTxt aStates[WarlockTbls::WARLOCK_STATES];
    static D2MonStatsTxt aMons[WarlockTbls::WARLOCK_MONSTATS];
    static D2PetTypeTxt aPets[WarlockTbls::WARLOCK_PETTYPES];
    static D2MissilesTxt aMissiles[32];
    static D2OverlayTxt aOverlays[8];

    memset(aSkills, 0, sizeof(aSkills));
    memset(aStats, 0, sizeof(aStats));
    memset(aStates, 0, sizeof(aStates));
    memset(aMons, 0, sizeof(aMons));
    memset(aPets, 0, sizeof(aPets));
    memset(aMissiles, 0, sizeof(aMissiles));
    memset(aOverlays, 0, sizeof(aOverlays));

    aSkills[385].aurastate = 268;
    aSkills[386].aurastate = 270;
    aSkills[389].aurastate = 272;
    aSkills[1056].skill = 1056;
    aSkills[1056].cltstfunc = 59;
    aSkills[1056].cltdofunc = 103;
    aSkills[1057].skill = 1057;
    aSkills[1057].cltstfunc = 57;
    aSkills[1057].cltdofunc = 104;

    sgtDataTable.bUseTxt = 0;
    D2Common::ITEMS::Items::sgptDataTable = &sgtDataTable;
    sgtDataTable.pTxtSkills = aSkills;
    sgtDataTable.nTxtSkillsCount = WarlockTbls::WARLOCK_SKILLS;
    sgtDataTable.pTxtItemStatCost = aStats;
    sgtDataTable.nTxtItemStatCostSize = WarlockTbls::WARLOCK_STATS;
    sgtDataTable.pTxtStates = aStates;
    sgtDataTable.nTxtStatesSize = WarlockTbls::WARLOCK_STATES;
    sgtDataTable.pTxtStatesLink = nullptr;
    sgtDataTable.pTxtMonStats = aMons;
    sgtDataTable.nTxtMonStatsSize = WarlockTbls::WARLOCK_MONSTATS;
    sgtDataTable.pTxtPetType = aPets;
    sgtDataTable.nTxtPetTypeSize = WarlockTbls::WARLOCK_PETTYPES;
    sgtDataTable.pTxtMissiles = aMissiles;
    sgtDataTable.nTxtMissilesSize = (int32_t)aMissileKeys.size();
    sgtDataTable.pTxtOverlay = aOverlays;
    sgtDataTable.nTxtOverlaySize = 8;
    sgtDataTable.pSkillsCode = nullptr;
    sgtDataTable.nSkillsCodeSize = 0;
    sgtDataTable.pMissCode = nullptr;
    sgtDataTable.nMissCodeSize = 0;

    if (sgtDataTable.pTxtMissilesLink) {
        Fog::Src::Excel::FreeTxtLink(sgtDataTable.pTxtMissilesLink);
        sgtDataTable.pTxtMissilesLink = nullptr;
    }
    if (bUseLinkTree) {
        sgtDataTable.pTxtMissilesLink = Fog::Src::Excel::CreateTxtLinkStrc((char*)__FILE__, __LINE__);
        for (const std::string& sKey : aMissileKeys) {
            std::string sCopy = sKey;
            Fog::Src::Excel::ParseStringField(sgtDataTable.pTxtMissilesLink, sCopy.data());
        }
    } else {
        std::string sTxt = "Missile\tCelFile\r\n";
        for (size_t i = 0; i < aMissileKeys.size(); ++i) {
            if (i == 2) {
                sTxt += "Expansion\t\r\n";
            }
            sTxt += aMissileKeys[i] + "\tcel_" + aMissileKeys[i] + "\r\n";
        }
        PutTextFile("DATA\\GLOBAL\\EXCEL\\missiles.txt", sTxt);
    }

    std::vector<SkillX> aSkillsX(WarlockTbls::WARLOCK_SKILLS);
    for (auto& r : aSkillsX) {
        memset(&r, 0, sizeof(r));
        for (int32_t& c : r.Calc) c = -1;
        for (int16_t& s : r.PassiveStat) s = -1;
        for (int32_t& c : r.PassiveCalc) c = -1;
        r.LocalDelay = -1;
    }
    aSkillsX[385].VfxWeaponState = 1;
    aSkillsX[386].VfxWeaponState = 2;
    aSkillsX[389].VfxWeaponState = 4;

    std::vector<MissileX> aMissilesX(aMissileKeys.size());
    for (size_t i = 0; i < aMissilesX.size(); ++i) {
        memset(&aMissilesX[i], 0, sizeof(aMissilesX[i]));
        aMissilesX[i].RangeCalc = -1;
        aMissilesX[i].RadiusCalc = -1;
        aMissilesX[i].Under = -1;
        aMissilesX[i].Beam = -1;
        aMissilesX[i].DiedSound = -1;
        aMissilesX[i].Burn = -1;
        aMissilesX[i].Variants = i < aMissileVariants.size() ? aMissileVariants[i] : 0;
    }
    std::vector<OverlayX> aOverlaysX(8);
    for (auto& r : aOverlaysX) {
        memset(&r, 0, sizeof(r));
        r.Pair = -1;
    }

    PutSidecar("skillsx", aSkillsX);
    PutSidecar("missilesx", aMissilesX);
    PutSidecar("overlayx", aOverlaysX);

    WarlockTbls::LoadSkills(nullptr);
    WarlockTbls::LoadMissiles(nullptr);
    WarlockTbls::LoadOverlays(nullptr);
    WarlockTbls::Validate();
}

void TestResolveMissileRadiusModes() {
    const std::vector<std::string> aKeys = {
        "warlockapocalypse",
        "warlockapocalypse_r13",
        "warlockapocalypse_r15",
        "warlockapocalypse_r17",
        "abysscenter",
        "abysscenter_r6",
        "abysscenter_r9",
        "abysscenter_r11",
        "plainmissile",
        "notiersradius",
    };
    const std::vector<uint8_t> aVariants = { 8, 0, 0, 0, 8, 0, 0, 0, 0, 8 };

    for (int nMode = 0; nMode < 2; ++nMode) {
        const bool bUseLinkTree = (nMode == 0);
        s_szCase = bUseLinkTree ? "resolve-radius-linktree" : "resolve-radius-bin-txt-fallback";
        LoadTestTables(aKeys, aVariants, bUseLinkTree);
        Check(WarlockTbls::Present(), "WarlockTbls present");

        D2UnitStrc tMissile = {};
        D2UnitDataMissileStrc tMissileData = {};
        tMissile.eUnitType = UNIT_MISSILE;
        tMissile.pUnitData.pUnitDataMissile = &tMissileData;

        auto ResolveAt = [&](int32_t nBase, int16_t nRadius) {
            tMissile.nClassId = nBase;
            tMissileData.dwStreamMissileAndRange = ((uint32_t)(uint16_t)nRadius) << 16;
            return WarlockGfx::ResolveMissileVariant(&tMissile, nBase);
        };

        Check(ResolveAt(0, 13) == 1, "apoc exact r13");
        Check(ResolveAt(0, 15) == 2, "apoc exact r15");
        Check(ResolveAt(0, 17) == 3, "apoc exact r17");
        Check(ResolveAt(0, 11) == 1, "apoc nearest lower r11->r13");
        Check(ResolveAt(0, 14) == 2, "apoc tie r14->r15");
        Check(ResolveAt(0, 16) == 3, "apoc tie r16->r17");
        Check(ResolveAt(0, 22) == 3, "apoc nearest higher r22->r17");
        Check(ResolveAt(0, 0) == 0, "apoc radius 0 keeps base");

        Check(ResolveAt(4, 7) == 5, "abyss r7->r6 (nearest lower)");
        Check(ResolveAt(4, 8) == 6, "abyss r8->r9 (nearest higher)");
        Check(ResolveAt(4, 10) == 7, "abyss r10->r11 (tie picks larger)");

        Check(ResolveAt(8, 15) == 8, "non-radius missile keeps base");
        Check(ResolveAt(9, 15) == 9, "radius missile with no _rN tiers keeps base");
    }
}

void TestCleaveStemsAndHook() {
    s_szCase = "cleave-stems-48";
    const char* aHexNames[4] = { "", "_bane", "_siphon", "_purge" };
    const char* aWClassNames[6] = { "", "_1hs", "_1ht", "_2hs", "_2ht", "_stf" };
    const uint32_t aWClassCodes[6] = {
        MakeCode("hth "), MakeCode("1hs "), MakeCode("1ht "), MakeCode("2hs "), MakeCode("2ht "), MakeCode("stf ")
    };
    std::set<int32_t> setSlots;
    std::set<std::string> setStems;
    for (int h = 0; h < 4; ++h) {
        for (int w = 0; w < 6; ++w) {
            for (int b = 0; b < 2; ++b) {
                int32_t nSlot = -1;
                const char* szStem = WarlockGfx::FormatCleaveOverlayStem((uint8_t)h, aWClassCodes[w], b != 0, &nSlot);
                const std::string sExpected = std::string("cleave") + aHexNames[h] + aWClassNames[w] + (b ? "_back" : "");
                Check(szStem && sExpected == szStem, "stem " + sExpected);
                Check(nSlot >= 0 && nSlot < 48, "slot range");
                setSlots.insert(nSlot);
                setStems.insert(szStem);
            }
        }
    }
    Check(setSlots.size() == 48, "all 48 Cleave sprite slots unique");
    Check(setStems.size() == 48, "all 48 Cleave stems unique");
    int32_t nUpperSlot = -1;
    Check(std::string(WarlockGfx::FormatCleaveOverlayStem(1, MakeCode("1HS "), true, &nUpperSlot)) == "cleave_bane_1hs_back", "uppercase weapon code");
    Check(std::string(WarlockGfx::FormatCleaveOverlayStem(2, MakeCode("bow "), false, nullptr)) == "cleave_siphon", "non-melee falls back to default wclass");

    s_szCase = "cleave-draw-hook";
    LoadTestTables({ "m0" }, { 0 }, true);
    s_setOverlayFiles.clear();
    s_setOverlayFiles.insert(NormalizePath("DATA\\GLOBAL\\OVERLAYS\\cleave_bane_1hs.dcc"));
    s_setOverlayFiles.insert(NormalizePath("DATA\\GLOBAL\\OVERLAYS\\cleave_bane_1hs_back.dcc"));
    s_setOverlayFiles.insert(NormalizePath("DATA\\GLOBAL\\OVERLAYS\\cleave.dcc"));
    s_setOverlayFiles.insert(NormalizePath("DATA\\GLOBAL\\OVERLAYS\\cleave_back.dcc"));
    s_nMockFrameCount = 16;

    static D2ItemsTxt aItems[2];
    static D2CharStatsTxt aCharStats[8];
    memset(aItems, 0, sizeof(aItems));
    memset(aCharStats, 0, sizeof(aCharStats));
    for (int i = 0; i < 8; ++i) {
        memcpy(aCharStats[i].basewclass, "hth ", 4);
    }
    sgtDataTable.pTxtCharStats = aCharStats;
    sgtDataTable.nTxtCharStatsSize = 8;
    aItems[0].dwWClass = (int32_t)MakeCode("1hs ");
    aItems[0].wType = ITEMTYPE_Sword;
    aItems[0].bComponent = 5;
    D2Common::DATATBLS::ItemTbls::ItemsGetSize()->nSize = 2;
    D2Common::DATATBLS::ItemTbls::ItemsGetSize()->pItems = aItems;

    D2DynamicPathStrc tPath = {};
    tPath.nDirection = 6;
    D2UnitStrc tPlayer = {};
    tPlayer.eUnitType = UNIT_PLAYER;
    tPlayer.nClassId = 7;
    tPlayer.nUnitGUID = 77;
    tPlayer.pPath.pDynamicPath = &tPath;
    tPlayer.eAnimMode.ePlayerMode = eD2PlayerAnimMode_ns::Sequence;
    tPlayer.nSeqFrame = 7 << 8;
    (void)D2Common::Stats::StatsEx::AllocStatListEx(&tPlayer, 0, nullptr, nullptr);
    D2Common::DATATBLS::ItemStats::SetState(&tPlayer, (eD2States)268, 1);

    D2UnitStrc tWeapon = {};
    D2UnitDataItemStrc tWeaponData = {};
    tWeapon.eUnitType = UNIT_ITEM;
    tWeapon.nClassId = 0;
    tWeapon.nUnitGUID = 78;
    tWeapon.pUnitData.pUnitDataItem = &tWeaponData;
    D2InventoryStrc* pInv = D2Common::INVENTORY::Inventory::CreatePlayerInventory(nullptr, &tPlayer);
    tPlayer.pInventory = pInv;
    (void)D2Common::INVENTORY::Inventory::GetItemByGridOffset(pInv, 4);
    pInv->pGrids[0].pGridCells[4] = &tWeapon;

    D2SkillListStrc tSkillList = {};
    D2SkillStrc tCleaveSkill = {};
    tCleaveSkill.pRecord = &sgtDataTable.pTxtSkills[1056];
    tCleaveSkill.nLevel = 5;
    tSkillList.pCurrentSkill = &tCleaveSkill;
    tPlayer.pSkillsList = &tSkillList;

    s_aDraws.clear();
    WarlockGfx::DrawCleaveOverlay(&tPlayer, 0xFF808080u, true, 512, 300);
    WarlockGfx::DrawCleaveOverlay(&tPlayer, 0xFF808080u, false, 512, 300);
    Check(s_aDraws.size() == 2, "back + front Cleave draws emitted");
    if (s_aDraws.size() == 2) {
        Check(s_aDraws[0].sFilename == "cleave_bane_1hs_back", "back pass stem got=" + s_aDraws[0].sFilename);
        Check(s_aDraws[1].sFilename == "cleave_bane_1hs", "front pass stem got=" + s_aDraws[1].sFilename);
        Check(s_aDraws[0].eDrawMode == DRAW_LIGHTTRANSPARENT && s_aDraws[1].eDrawMode == DRAW_LIGHTTRANSPARENT, "DRAWMODE 3 additive");
        Check(s_aDraws[0].eUnitType == UNIT_COUNT && (s_aDraws[0].dwFlags & 2u), "overlay SpriteCache unit type + flag");
        Check(s_aDraws[0].nUnitToken == 0x434C5657u && s_aDraws[1].nUnitToken == 0x434C5657u, "isolated SpriteCache unit token");
        Check(s_aDraws[0].nOverlayId != s_aDraws[1].nOverlayId && s_aDraws[0].nOverlayId >= 0x40000, "disjoint overlay slot IDs");
        Check(s_aDraws[0].nFrameNumber == 7 && s_aDraws[1].nFrameNumber == 7, "sequence frame synced");
        Check(s_aDraws[0].nDirection == 6 && s_aDraws[1].nDirection == 6, "unit direction synced");
    }

    // Verify Lane A overlay.txt + overlayx.txt (variants=3 + pair) trigger via TriggerCleaveOverlay in .bin mode.
    s_szCase = "cleave-table-trigger-and-variants";
    {
        static D2OverlayTxt aCleaveOverlays[16];
        memset(aCleaveOverlays, 0, sizeof(aCleaveOverlays));
        sgtDataTable.pTxtOverlay = aCleaveOverlays;
        sgtDataTable.nTxtOverlaySize = 9;
        sgtDataTable.pTxtOverlayLink = nullptr;
        PutTextFile("DATA\\GLOBAL\\EXCEL\\overlay.txt",
                    "overlay\tFilename\r\n"
                    "warlock_cleave_cast\twarlock_cleave_cast\r\n"
                    "cleave\tcleave\r\n"
                    "cleave_back\tcleave_back\r\n"
                    "cleave_1hs\tcleave_1hs\r\n"
                    "cleave_1hs_back\tcleave_1hs_back\r\n"
                    "cleave_bane\tcleave_bane\r\n"
                    "cleave_bane_back\tcleave_bane_back\r\n"
                    "cleave_bane_1hs\tcleave_bane_1hs\r\n"
                    "cleave_bane_1hs_back\tcleave_bane_1hs_back\r\n");
        std::vector<OverlayX> aOverlaysX(9);
        for (auto& r : aOverlaysX) {
            memset(&r, 0, sizeof(r));
            r.Pair = -1;
        }
        aOverlaysX[1].Pair = 2;
        aOverlaysX[1].Variants = 3;
        aOverlaysX[3].Pair = 4;
        aOverlaysX[5].Pair = 6;
        aOverlaysX[7].Pair = 8;
        PutSidecar("overlayx", aOverlaysX);
        WarlockGfx::OnTablesFreed();
        WarlockTbls::LoadOverlays(nullptr);
        WarlockTbls::Validate();

        s_aAddedOverlays.clear();
        s_setActiveOverlays.clear();
        WarlockGfx::TriggerCleaveOverlay(&tPlayer);
        Check(s_aAddedOverlays.size() == 3, "warlock_cleave_cast + cleave_bane_1hs + cleave_bane_1hs_back");
        if (s_aAddedOverlays.size() == 3) {
            Check(s_aAddedOverlays[0] == 0, "added warlock_cleave_cast (row 0)");
            Check(s_aAddedOverlays[1] == 7, "resolved cleave -> cleave_bane_1hs (row 7), got=" + std::to_string(s_aAddedOverlays[1]));
            Check(s_aAddedOverlays[2] == 8, "paired cleave_bane_1hs_back (row 8), got=" + std::to_string(s_aAddedOverlays[2]));
        }
    }

    // Fallback when hex+wclass DCC is missing: siphon+1hs falls back to default cleave.dcc.
    D2Common::DATATBLS::ItemStats::SetState(&tPlayer, (eD2States)268, 0);
    D2Common::DATATBLS::ItemStats::SetState(&tPlayer, (eD2States)270, 1);
    s_aDraws.clear();
    WarlockGfx::DrawCleaveOverlay(&tPlayer, 0xFFFFFFFFu, false, 400, 250);
    Check(s_aDraws.size() == 1 && s_aDraws[0].sFilename == "cleave", "missing hex variant falls back to base cleave.dcc");

    // Non-Cleave skill or non-Sequence mode does not draw.
    tCleaveSkill.pRecord = &sgtDataTable.pTxtSkills[1057];
    s_aDraws.clear();
    WarlockGfx::DrawCleaveOverlay(&tPlayer, 0xFFFFFFFFu, false, 400, 250);
    Check(s_aDraws.empty(), "non-Cleave skill skips draw");

    tCleaveSkill.pRecord = &sgtDataTable.pTxtSkills[1056];
    tPlayer.eAnimMode.ePlayerMode = eD2PlayerAnimMode_ns::Neutral;
    WarlockGfx::DrawCleaveOverlay(&tPlayer, 0xFFFFFFFFu, false, 400, 250);
    Check(s_aDraws.empty(), "non-Sequence mode skips draw");

    D2Common::INVENTORY::Inventory::FreeInventory(pInv);
    tPlayer.pInventory = nullptr;
    D2Common::Stats::StatsEx::FreeStatListEx(tPlayer.pStatsEx);
    WarlockGfx::OnTablesFreed();
    WarlockTbls::Free();
    if (sgtDataTable.pTxtMissilesLink) {
        Fog::Src::Excel::FreeTxtLink(sgtDataTable.pTxtMissilesLink);
        sgtDataTable.pTxtMissilesLink = nullptr;
    }
}

}  // namespace

int main() {
    TestPureNearestRadius();
    TestResolveMissileRadiusModes();
    TestCleaveStemsAndHook();
    printf("WarlockGfxTest: %d checks, %d failures\n", s_nChecks, s_nFailures);
    return s_nFailures ? 1 : 0;
}
