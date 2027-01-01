// The loot filter's side of the game: what an item on the ground is, and which ones the player dropped.
#include "Source/D2Client/Input/PadGame.h"

#if D2_BACKEND_POSIX

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <algorithm>
#include <string>
#include <vector>

#include "Source/D2Client/Game/Sound.h"
#include "Source/D2Client/Input/AdvancedLootFilter.h"
#include "Source/D2Client/Input/LootRules.h"
#include "Source/D2Client/Sound/Sound.h"
#include "Source/D2Client/Sound/SoundHdr.h"
#include "Source/D2Client/UI/Text.h"
#include "Source/D2Client/Unit/CUnit.h"
#include "Source/D2Client/Unit/Player.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/ItemTbls.h"
#include "Source/D2Common/Dungeon/Dungeon.h"
#include "Source/D2Common/Inventory/Inventory.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/Stats/StatsEx.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Headers/D2UnitAccess.h"
#include "Source/D2Headers/d2_enums.h"

namespace D2Client::Input {

namespace {

// Where an item lies, and what it is.
struct GroundPlace {
    int nLevel = 0;  // 0: not seen on the ground yet, nX and nY are the player's at the drop
    int nX = 0;
    int nY = 0;
    int nClass = -1;  // -1: with the player again, no place
    int nQuality = 0;

    bool operator==(const GroundPlace&) const = default;
};

struct DroppedItem {
    int nGUID;
    GroundPlace tPlace;
};

constexpr int kDropReach = 10;  // tiles from the player: the server looks for a free one

std::vector<DroppedItem> s_aDropped;
AdvancedLootScript s_tAdvancedScript;
bool s_bAdvancedLoaded = false;
std::string s_sAdvancedSource;
std::string s_sAdvancedError;
std::vector<int> s_aAlertedGUIDs;
std::vector<int> s_aSoundedGUIDs;
bool s_bHoverLocked = false;

void EnsureAdvancedLoaded() {
    if (s_bAdvancedLoaded) {
        return;
    }
    s_bAdvancedLoaded = true;
    const char* szDataDir = getenv("D2_XPLAY_DATA_DIR");
    AdvancedLootScript::LoadFromDataDir(szDataDir, &s_tAdvancedScript, &s_sAdvancedSource, &s_sAdvancedError);
}

std::string TrimFourCC(uint32_t dwCode) {
    char sz[5] = {
        static_cast<char>(dwCode & 0xFFu),
        static_cast<char>((dwCode >> 8) & 0xFFu),
        static_cast<char>((dwCode >> 16) & 0xFFu),
        static_cast<char>((dwCode >> 24) & 0xFFu),
        '\0',
    };
    int nLen = 4;
    while (nLen > 0 && (sz[nLen - 1] == ' ' || sz[nLen - 1] == '\0')) {
        --nLen;
    }
    return std::string(sz, static_cast<size_t>(nLen));
}

std::string TrimTypeCode(const char aCode[4]) {
    int nLen = 4;
    while (nLen > 0 && (aCode[nLen - 1] == ' ' || aCode[nLen - 1] == '\0')) {
        --nLen;
    }
    return std::string(aCode, static_cast<size_t>(nLen));
}

const char* QualityName(int nQuality) {
    switch (nQuality) {
        case kQualityLow: return "lowQuality";
        case kQualityNormal: return "normal";
        case kQualitySuperior: return "hiQuality";
        case kQualityMagic: return "magic";
        case kQualitySet: return "set";
        case kQualityRare: return "rare";
        case kQualityUnique: return "unique";
        case kQualityCrafted: return "crafted";
        case kQualityTempered: return "tempered";
        default: return nullptr;
    }
}

void CollectCategories(int nStartType, std::vector<std::string>* paOut, std::vector<int>* paVisited) {
    if (nStartType <= 0 || paVisited->size() >= 32) {
        return;
    }
    if (std::find(paVisited->begin(), paVisited->end(), nStartType) != paVisited->end()) {
        return;
    }
    D2ItemTypesTxt* pType = D2Common::ITEMS::Items::GetLine(nStartType);
    if (!pType) {
        return;
    }
    paVisited->push_back(nStartType);
    std::string sCode = TrimTypeCode(pType->code);
    if (!sCode.empty()) {
        paOut->push_back(std::move(sCode));
    }
    if (pType->equiv1 > 0) {
        CollectCategories(pType->equiv1, paOut, paVisited);
    }
    if (pType->equiv2 > 0) {
        CollectCategories(pType->equiv2, paOut, paVisited);
    }
}

std::string StripLeadingColorPrefix(const uint16_t* pwText) {
    if (!pwText) {
        return {};
    }
    while (pwText[0] == 0x00FFu && pwText[1] == 'c' && pwText[2] != 0) {
        pwText += 3;
    }
    return D2WideToUtf8(pwText);
}

bool DescribeAdvancedLoot(D2UnitStrc* pUnit, const uint16_t* wszDisplayName, AdvancedLootFacts* pFacts, bool* pbQuestOut) {
    using namespace D2Common::ITEMS::Items;
    const D2ItemsTxt* pRecord = D2Common::DATATBLS::ItemTbls::ItemsGetLine(UnitGetClass(pUnit));
    if (!pRecord || !pUnit->pUnitData.pUnitDataItem) {
        return false;
    }
    if (pbQuestOut) {
        *pbQuestOut = pRecord->bQuest != 0 || ITEMSIsA(pUnit, ITEMTYPE_Quest) != 0;
    }
    pFacts->sCode = TrimFourCC(static_cast<uint32_t>(pRecord->dwCode));
    const uint16_t* pwName = (wszDisplayName && *wszDisplayName) ? wszDisplayName : UNIT::CUnit::GetName(pUnit);
    pFacts->sName = StripLeadingColorPrefix(pwName);

    const int nQuality = GetItemQuality(pUnit);
    if (const char* szQuality = QualityName(nQuality)) {
        pFacts->sQuality = szQuality;
    }
    // SPDX-License-Identifier: AGPL-3.0-or-later AND GPL-3.0-only
    //
    // Portions adapted from Iblis-Engine
    //   https://github.com/CaptainLegbreak/Iblis-Engine
    //   Commit: 515014b13e92bceeda884da80eb01051983c8fb1
    //   Source: engine/patches/0214-loot-filter.patch
    //   Licensed under the GNU General Public License, version 3 (LICENSE-GPL-3.0.txt).
    //   See NOTICE for the D2MOO, Iblis-Codex, SDL and zlib notices.
    //
    if (pRecord->dwCode == pRecord->dwUltraCode && pRecord->dwUltraCode != 0) {
        pFacts->sTier = "elite";
    } else if (pRecord->dwCode == pRecord->dwUberCode && pRecord->dwUberCode != 0) {
        pFacts->sTier = "exceptional";
    } else {
        pFacts->sTier = "normal";
    }

    std::vector<int> aVisited;
    CollectCategories(pRecord->wType, &pFacts->aCategories, &aVisited);
    CollectCategories(pRecord->wType2, &pFacts->aCategories, &aVisited);

    const bool bSocketed = CheckItemFlag(pUnit, ITEMFLAG_SOCKETED, __LINE__, (char*)"LootFilter.cpp") != 0;
    const bool bEthereal = CheckItemFlag(pUnit, ITEMFLAG_ETHEREAL, __LINE__, (char*)"LootFilter.cpp") != 0;
    const bool bIdentified = CheckItemFlag(pUnit, ITEMFLAG_IDENTIFIED, __LINE__, (char*)"LootFilter.cpp") != 0;
    pFacts->bEthereal = bEthereal;
    pFacts->bIdentified = bIdentified;
    D2ItemTypesTxt* pTypeTxt = GetLine(pRecord->wType);
    pFacts->bEquipment = ITEMSIsA(pUnit, ITEMTYPE_Weapon) != 0 || ITEMSIsA(pUnit, ITEMTYPE_AnyArmor) != 0 ||
                         (pTypeTxt && pTypeTxt->body != 0);
    pFacts->nSockets = bSocketed ? static_cast<uint32_t>(std::max<int32_t>(
                                       0, D2Common::Stats::StatsEx::GetUnitStat(pUnit, UNITSTAT_item_numsockets, 0)))
                                 : 0u;
    const int32_t nIlvl = GetItemDataItemLevel(pUnit);
    if (nIlvl > 0) {
        pFacts->nLevel = static_cast<uint32_t>(nIlvl);
    }
    if (ITEMSIsA(pUnit, ITEMTYPE_Gold)) {
        const int32_t nGold = D2Common::Stats::StatsEx::GetUnitStat(pUnit, UNITSTAT_gold, 0);
        if (nGold > 0) {
            pFacts->nGold = static_cast<uint32_t>(nGold);
        }
    }
    if (bIdentified) {
        pFacts->fnLookupStat = [pUnit](uint16_t nStatId) -> std::optional<int64_t> {
            const int32_t nVal = D2Common::Stats::StatsEx::GetUnitStat(pUnit, static_cast<eD2UnitStat>(nStatId), 0);
            if (nVal == 0) {
                return std::nullopt;
            }
            return static_cast<int64_t>(nVal);
        };
    }
    return true;
}

void MaybeEmitAlert(D2UnitStrc* pItem, const AdvancedLootOutcome& tOut) {
    if (!tOut.bMatched || !tOut.sAlert.has_value() || tOut.sAlert->empty()) {
        return;
    }
    if (tOut.bShow.has_value() && !*tOut.bShow) {
        return;
    }
    const int nGUID = static_cast<int>(UnitGetId(pItem));
    if (std::find(s_aAlertedGUIDs.begin(), s_aAlertedGUIDs.end(), nGUID) != s_aAlertedGUIDs.end()) {
        return;
    }
    if (s_aAlertedGUIDs.size() >= 2048) {
        s_aAlertedGUIDs.erase(s_aAlertedGUIDs.begin(), s_aAlertedGUIDs.begin() + 512);
    }
    s_aAlertedGUIDs.push_back(nGUID);
    uint16_t wszAlert[256];
    Utf8ToD2Wide(*tOut.sAlert, wszAlert, sizeof(wszAlert) / sizeof(wszAlert[0]));
    int nColor = tOut.sColor.has_value() ? AdvancedColorIndex(tOut.sColor->c_str()) : -1;
    UI::Text::PrintGameString(wszAlert, static_cast<uint8_t>(nColor >= 0 ? nColor : 4));
}

eD2Sounds ResolveLootSoundId(const std::string& sSound) {
    if (sSound.empty()) {
        return SOUND_NONE;
    }
    // Strip optional .wav/.flac extension and directory prefix for sounds.txt / Filename matching.
    std::string sKey = sSound;
    const size_t nSlash = sKey.find_last_of("/\\");
    if (nSlash != std::string::npos) {
        sKey = sKey.substr(nSlash + 1);
    }
    const size_t nDot = sKey.find_last_of('.');
    if (nDot != std::string::npos) {
        sKey = sKey.substr(0, nDot);
    }
    if (sKey.empty()) {
        return SOUND_NONE;
    }

    auto sFindFilenameToken = [](const char* szToken) -> eD2Sounds {
        const int nCount = Sound::SoundHdr::GetTxtSoundsSize();
        const size_t nTokLen = strlen(szToken);
        for (int i = 1; i < nCount; ++i) {
            const D2SoundsTxt* pRow = Sound::SoundHdr::SoundsGetLineBySoundId(i);
            if (!pRow || !pRow->Filename[0]) {
                continue;
            }
            const char* pFile = pRow->Filename;
            for (const char* p = pFile; *p; ++p) {
                if (strncasecmp(p, szToken, nTokLen) == 0) {
                    return static_cast<eD2Sounds>(i);
                }
            }
        }
        return SOUND_NONE;
    };

    if (strcasecmp(sKey.c_str(), "item_gem") == 0) {
        return SOUND_ITEM_GEM;
    }
    if (strcasecmp(sKey.c_str(), "item_gold") == 0) {
        return SOUND_ITEM_GOLD;
    }
    if (strcasecmp(sKey.c_str(), "item_ring") == 0) {
        return SOUND_ITEM_RING;
    }
    if (strcasecmp(sKey.c_str(), "item_scroll") == 0) {
        return SOUND_ITEM_SCROLL;
    }
    if (strcasecmp(sKey.c_str(), "cursor_identify_item") == 0) {
        return SOUND_CURSOR_IDENTIFY_ITEM;
    }
    if (strcasecmp(sKey.c_str(), "item_rune") == 0) {
        const eD2Sounds eHit = sFindFilenameToken("rune");
        return eHit != SOUND_NONE ? eHit : SOUND_ITEM_GEM;
    }
    if (strcasecmp(sKey.c_str(), "item_charm") == 0) {
        const eD2Sounds eHit = sFindFilenameToken("charm");
        return eHit != SOUND_NONE ? eHit : SOUND_ITEM_RING;
    }
    if (strcasecmp(sKey.c_str(), "cursor_questdone") == 0) {
        const eD2Sounds eHit = sFindFilenameToken("questdone");
        return eHit != SOUND_NONE ? eHit : SOUND_CURSOR_LEVEL_UP;
    }
    return sFindFilenameToken(sKey.c_str());
}

void MaybePlayLootSound(D2UnitStrc* pItem, const AdvancedLootOutcome& tOut) {
    if (!tOut.bMatched || !tOut.sSound.has_value() || tOut.sSound->empty()) {
        return;
    }
    if (tOut.bShow.has_value() && !*tOut.bShow) {
        return;
    }
    const int nGUID = static_cast<int>(UnitGetId(pItem));
    if (std::find(s_aSoundedGUIDs.begin(), s_aSoundedGUIDs.end(), nGUID) != s_aSoundedGUIDs.end()) {
        return;
    }
    if (s_aSoundedGUIDs.size() >= 2048) {
        s_aSoundedGUIDs.erase(s_aSoundedGUIDs.begin(), s_aSoundedGUIDs.begin() + 512);
    }
    s_aSoundedGUIDs.push_back(nGUID);
    const eD2Sounds eSound = ResolveLootSoundId(*tOut.sSound);
    if (eSound != SOUND_NONE) {
        Sound::SoundPlaySound(eSound, nullptr, 0, 0, 0);
    }
}

bool IsOnGround(D2UnitStrc* pItem) {
    const int nMode = UnitGetMode(pItem);
    return nMode == eD2ItemAnimMode_ns::Ground || nMode == eD2ItemAnimMode_ns::Dropped;
}

GroundPlace PlaceOf(D2UnitStrc* pItem) {
    D2RoomStrc* pRoom = pItem && IsOnGround(pItem) ? D2Common::Units::UnitGetRoom(pItem) : nullptr;
    if (!pRoom) {
        return {};
    }
    return {static_cast<int>(D2Common::DUNGEON::Dungeon::DrlgRoomGetLevelIdFromRoom(pRoom)), D2Common::Units::GetXPosFromDynamicPathUnit(pItem),
            D2Common::Units::GetYPosFromDynamicPathUnit(pItem), static_cast<int>(UnitGetClass(pItem)), D2Common::ITEMS::Items::GetItemQuality(pItem)};
}

bool IsNearDrop(const GroundPlace& tDrop, const GroundPlace& tPlace) {
    return tDrop.nLevel == 0 && tDrop.nClass == tPlace.nClass && tDrop.nQuality == tPlace.nQuality && abs(tDrop.nX - tPlace.nX) <= kDropReach &&
           abs(tDrop.nY - tPlace.nY) <= kDropReach;
}

// The server saves an area left behind and makes its items anew, with new GUIDs: a dropped one is then known by its place.
bool IsDropped(int nItemGUID, D2UnitStrc* pItem) {
    for (const DroppedItem& tItem : s_aDropped) {
        if (tItem.nGUID == nItemGUID) {
            return true;
        }
    }
    const GroundPlace tPlace = s_aDropped.empty() ? GroundPlace{} : PlaceOf(pItem);
    if (!tPlace.nLevel) {
        return false;
    }
    bool bNear = false;
    for (DroppedItem& tItem : s_aDropped) {
        const bool bThere = tItem.tPlace == tPlace;
        if ((!bThere && !IsNearDrop(tItem.tPlace, tPlace)) || UNIT::CUnit::UnitGetFromId(tItem.nGUID, UNIT_ITEM)) {
            continue;
        }
        if (bThere) {
            tItem.nGUID = nItemGUID;
            return true;
        }
        bNear = true;
    }
    return bNear;
}

void Note(D2UnitStrc* pItem, D2UnitStrc* pPlayer) {
    const int nGUID = static_cast<int>(UnitGetId(pItem));
    const GroundPlace tPlace = {0, D2Common::Units::GetXPosFromDynamicPathUnit(pPlayer), D2Common::Units::GetYPosFromDynamicPathUnit(pPlayer),
                                static_cast<int>(UnitGetClass(pItem)), D2Common::ITEMS::Items::GetItemQuality(pItem)};
    for (DroppedItem& tItem : s_aDropped) {
        if (tItem.nGUID == nGUID) {
            tItem.tPlace = tPlace;
            return;
        }
    }
    s_aDropped.push_back({nGUID, tPlace});
}

// False when the client does not know enough about the item to judge it.
bool DescribeLoot(D2UnitStrc* pUnit, LootItem* pItem) {
    using namespace D2Common::ITEMS::Items;
    const D2ItemsTxt* pRecord = D2Common::DATATBLS::ItemTbls::ItemsGetLine(UnitGetClass(pUnit));
    if (!pRecord || !pUnit->pUnitData.pUnitDataItem) {
        return false;
    }
    pItem->nCode = static_cast<uint32_t>(pRecord->dwCode);
    pItem->nQuality = GetItemQuality(pUnit);
    pItem->bWeapon = ITEMSIsA(pUnit, ITEMTYPE_Weapon) != 0;
    pItem->bArmor = ITEMSIsA(pUnit, ITEMTYPE_AnyArmor) != 0;
    pItem->bSockets = CheckItemFlag(pUnit, ITEMFLAG_SOCKETED, __LINE__, (char*)"LootFilter.cpp") != 0;
    pItem->bEthereal = CheckItemFlag(pUnit, ITEMFLAG_ETHEREAL, __LINE__, (char*)"LootFilter.cpp") != 0;
    pItem->bRuneword = CheckItemFlag(pUnit, ITEMFLAG_RUNEWORD, __LINE__, (char*)"LootFilter.cpp") != 0;
    pItem->bQuest = pRecord->bQuest != 0 || ITEMSIsA(pUnit, ITEMTYPE_Quest);
    if (ITEMSIsA(pUnit, ITEMTYPE_Gold)) {
        pItem->nGold = static_cast<uint32_t>(D2Common::Stats::StatsEx::GetUnitStat(pUnit, UNITSTAT_gold, 0));
        return pItem->nGold != 0;
    }
    return true;
}

}  // namespace

bool IsItemHidden(D2UnitStrc* pItem) {
    if (!pItem || UnitGetType(pItem) != UNIT_ITEM) {
        return false;
    }
    if (!IsOnGround(pItem)) {
        return false;
    }
    const Pad::Settings& tSettings = Pad::GetSettings();
    if (tSettings.eLootFilter == kFilterOff || Pad::AreAllLabelsShown()) {
        return false;
    }
    if (tSettings.eLootFilter == kFilterMedianAdvanced) {
        EnsureAdvancedLoaded();
        AdvancedLootFacts tFacts;
        bool bQuest = false;
        if (!DescribeAdvancedLoot(pItem, nullptr, &tFacts, &bQuest) || bQuest) {
            return false;
        }
        const AdvancedLootOutcome tOut = s_tAdvancedScript.Evaluate(tFacts);
        if (!tOut.bMatched || !tOut.bShow.has_value() || *tOut.bShow) {
            return false;
        }
        return !IsDropped(static_cast<int>(UnitGetId(pItem)), pItem);
    }
    LootItem tItem;
    if (!DescribeLoot(pItem, &tItem) || IsLootShown(tItem, tSettings.eLootFilter, tSettings.tOwnLoot)) {
        return false;
    }
    // The name and the dropped ones last: only what would be hidden needs them.
    if (tItem.bWeapon || tItem.bArmor) {
        const uint16_t* pwName = UNIT::CUnit::GetName(pItem);
        if (!pwName || !*pwName || IsSacredName(pwName)) {
            return false;
        }
    }
    return !IsDropped(static_cast<int>(UnitGetId(pItem)), pItem);
}

void NoteDropped(D2UnitStrc* pItem) {
    namespace Inventory = D2Common::INVENTORY::Inventory;
    D2UnitStrc* pPlayer = UNIT::Player::GetPlayerUnitUI();
    if (!pItem || !pPlayer) {
        return;
    }
    Note(pItem, pPlayer);
    const D2ItemsTxt* pRecord = D2Common::DATATBLS::ItemTbls::ItemsGetLine(UnitGetClass(pItem));
    if (!pRecord || static_cast<uint32_t>(pRecord->dwCode) != LootCode("box")) {
        return;
    }
    // The server empties a dropped cube into the bag, and onto the ground when that is full.
    for (D2UnitStrc* pInside = Inventory::GetFirstItem(pPlayer->pInventory); pInside; pInside = Inventory::GetNextItem(pInside)) {
        if (D2Common::ITEMS::Items::GetContainingInventoryPage(pInside) == INVPAGE_CUBE) {
            Note(pInside, pPlayer);
        }
    }
}

void StepDropped() {
    for (DroppedItem& tItem : s_aDropped) {
        D2UnitStrc* pItem = UNIT::CUnit::UnitGetFromId(tItem.nGUID, UNIT_ITEM);
        if (!pItem) {
            continue;
        }
        if (IsOnGround(pItem)) {
            const GroundPlace tPlace = tItem.tPlace.nLevel ? GroundPlace{} : PlaceOf(pItem);
            if (tPlace.nLevel) {
                tItem.tPlace = tPlace;
            }
            continue;
        }
        const int nMode = UnitGetMode(pItem);
        const bool bInHand = nMode == eD2ItemAnimMode_ns::Cursor;
        const bool bInCube = nMode == eD2ItemAnimMode_ns::Container && D2Common::ITEMS::Items::GetContainingInventoryPage(pItem) == INVPAGE_CUBE;
        // In the hand or the cube without a level it is still on its way to the ground.
        if (tItem.tPlace.nLevel || (!bInHand && !bInCube)) {
            tItem.tPlace = {};
        }
    }
}

bool WasDropped(int nItemGUID) {
    return !s_aDropped.empty() && IsDropped(nItemGUID, UNIT::CUnit::UnitGetFromId(nItemGUID, UNIT_ITEM));
}

void ResetDropped() {
    s_aDropped.clear();
    s_aAlertedGUIDs.clear();
    s_aSoundedGUIDs.clear();
    s_bHoverLocked = false;
}

bool ReloadAdvancedLootFilter(char* szStatus, int nStatusSize) {
    s_bAdvancedLoaded = true;
    const char* szDataDir = getenv("D2_XPLAY_DATA_DIR");
    const bool bOk = AdvancedLootScript::LoadFromDataDir(szDataDir, &s_tAdvancedScript, &s_sAdvancedSource, &s_sAdvancedError);
    if (szStatus && nStatusSize > 0) {
        if (!s_sAdvancedError.empty()) {
            snprintf(szStatus, static_cast<size_t>(nStatusSize), "Loot filter error (%s); using %s (%zu rules)",
                     s_sAdvancedError.c_str(), s_sAdvancedSource.c_str(), s_tAdvancedScript.RuleCount());
        } else {
            snprintf(szStatus, static_cast<size_t>(nStatusSize), "Loot filter loaded: %s (%zu rules)",
                     s_sAdvancedSource.c_str(), s_tAdvancedScript.RuleCount());
        }
    }
    return bOk && s_sAdvancedError.empty();
}

bool FormatAdvancedLootLabel(D2UnitStrc* pItem, const uint16_t* wszCurrentLabel, uint16_t* wszOut, int nMaxChars, int* pnColorOverride) {
    if (pnColorOverride) {
        *pnColorOverride = -1;
    }
    if (!pItem || UnitGetType(pItem) != UNIT_ITEM || !IsOnGround(pItem)) {
        return false;
    }
    const Pad::Settings& tSettings = Pad::GetSettings();
    if (tSettings.eLootFilter != kFilterMedianAdvanced) {
        return false;
    }
    EnsureAdvancedLoaded();
    AdvancedLootFacts tFacts;
    if (!DescribeAdvancedLoot(pItem, wszCurrentLabel, &tFacts, nullptr)) {
        return false;
    }
    const AdvancedLootOutcome tOut = s_tAdvancedScript.Evaluate(tFacts);
    if (!tOut.bMatched) {
        return false;
    }
    MaybeEmitAlert(pItem, tOut);
    MaybePlayLootSound(pItem, tOut);
    if (pnColorOverride && tOut.sColor.has_value()) {
        const int nColor = AdvancedColorIndex(tOut.sColor->c_str());
        if (nColor >= 0) {
            *pnColorOverride = nColor;
        }
    }
    if (tOut.sName.has_value() && wszOut && nMaxChars > 1) {
        const int nLimit = (std::min)(nMaxChars, 124);
        Utf8ToD2Wide(*tOut.sName, wszOut, static_cast<size_t>(nLimit));
        return wszOut[0] != 0;
    }
    return false;
}

bool ShouldGlowGroundItem(D2UnitStrc* pItem) {
    if (!pItem || UnitGetType(pItem) != UNIT_ITEM || !IsOnGround(pItem)) {
        return false;
    }
    if (Pad::GetSettings().eLootFilter != kFilterMedianAdvanced) {
        return false;
    }
    EnsureAdvancedLoaded();
    AdvancedLootFacts tFacts;
    if (!DescribeAdvancedLoot(pItem, nullptr, &tFacts, nullptr)) {
        return false;
    }
    const AdvancedLootOutcome tOut = s_tAdvancedScript.Evaluate(tFacts);
    return tOut.bMatched && tOut.bGlow;
}

void HandleLootFilterChatCommand(const char* szArgs, char* szOut, int nOut) {
    if (!szOut || nOut <= 0) {
        return;
    }
    while (szArgs && (*szArgs == ' ' || *szArgs == '\t')) {
        ++szArgs;
    }
    Pad::Settings tSettings = Pad::GetSettings();
    if (!szArgs || !*szArgs) {
        EnsureAdvancedLoaded();
        snprintf(szOut, static_cast<size_t>(nOut),
                 "Loot filter: %s (%zu median rules, %s)\nUsage: /lootfilter off|hidejunk|goodstuff|median|myown|reload",
                 kLootFilters[tSettings.eLootFilter].szTitle, s_tAdvancedScript.RuleCount(), s_sAdvancedSource.c_str());
        return;
    }
    char szArg[64];
    size_t nLen = 0;
    while (szArgs[nLen] && szArgs[nLen] != ' ' && szArgs[nLen] != '\t' && nLen + 1 < sizeof(szArg)) {
        szArg[nLen] = szArgs[nLen];
        ++nLen;
    }
    szArg[nLen] = '\0';
    if (strcasecmp(szArg, "reload") == 0) {
        ReloadAdvancedLootFilter(szOut, nOut);
        return;
    }
    LootFilter eNext = kLootFilterCount;
    if (strcasecmp(szArg, "off") == 0) {
        eNext = kFilterOff;
    } else if (strcasecmp(szArg, "hidejunk") == 0) {
        eNext = kFilterHideJunk;
    } else if (strcasecmp(szArg, "goodstuff") == 0) {
        eNext = kFilterGoodStuff;
    } else if (strcasecmp(szArg, "median") == 0 || strcasecmp(szArg, "medianadvanced") == 0 || strcasecmp(szArg, "advanced") == 0) {
        eNext = kFilterMedianAdvanced;
    } else if (strcasecmp(szArg, "myown") == 0) {
        eNext = kFilterMyOwn;
    }
    if (eNext == kLootFilterCount) {
        snprintf(szOut, static_cast<size_t>(nOut),
                 "Unknown loot filter \"%s\". Use: off|hidejunk|goodstuff|median|myown|reload", szArg);
        return;
    }
    tSettings.eLootFilter = eNext;
    Pad::SaveSettings(tSettings);
    if (eNext == kFilterMedianAdvanced) {
        EnsureAdvancedLoaded();
        snprintf(szOut, static_cast<size_t>(nOut), "Loot filter set to Median (%zu rules, %s)",
                 s_tAdvancedScript.RuleCount(), s_sAdvancedSource.c_str());
    } else {
        snprintf(szOut, static_cast<size_t>(nOut), "Loot filter set to %s", kLootFilters[eNext].szTitle);
    }
}

bool IsHoverLocked() {
    return s_bHoverLocked;
}

void SetHoverLocked(bool bLocked) {
    s_bHoverLocked = bLocked;
}

void ToggleHoverLock() {
    s_bHoverLocked = !s_bHoverLocked;
}

}  // namespace D2Client::Input

#endif  // D2_BACKEND_POSIX
