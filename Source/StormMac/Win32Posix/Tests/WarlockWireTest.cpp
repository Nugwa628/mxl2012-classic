// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Headers/d2_platform.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "Source/D2Client/Game/HostMessages.h"
#include "Source/D2Client/Game/ModChannels.h"
#include "Source/D2Client/Game/WarlockWire.h"
#include "Source/D2Client/UI/WarlockPetUI.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Headers/d2_enums.h"
#include "Source/D2Net/Src/RealmGame.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/StormMac/Win32Posix/Tests/PadTest.h"
#include "xplay/include/d2_xplay_client.h"

namespace HostMessages = D2Client::GAME::HostMessages;
namespace ModChannels = D2Client::GAME::ModChannels;
namespace WarlockWire = D2Client::GAME::WarlockWire;
namespace WarlockPetUI = D2Client::UI::WarlockPetUI;
namespace RealmGame = D2Net::SRC::RealmGame;

int g_nPadChecks = 0;
int g_nPadFailures = 0;

// Weak fallback so this test links during parallel lane development before Lane 1's Items.cpp lands.
namespace D2Common::ITEMS {
__attribute__((weak)) int32_t __stdcall ITEMSGetEffectiveReqPercent(D2UnitStrc*, D2UnitStrc*) { return 0; }
}  // namespace D2Common::ITEMS

namespace {

struct FakeUnit {
    D2UnitStrc tUnit{};
    int nOverlay = -1;
};

struct StateLog {
    std::vector<std::pair<uint32_t, int>> aSet;
    std::vector<std::pair<uint32_t, int>> aSetFunc;
    std::vector<std::pair<uint32_t, int>> aRemFunc;
    std::vector<std::pair<uint32_t, int>> aRemove;
    struct StatAdd {
        uint32_t nUnit;
        int nState;
        int nStat;
        int nVal;
        uint32_t nParam;
    };
    std::vector<StatAdd> aStats;
    std::vector<std::pair<uint32_t, int>> aOverlays;
};

StateLog s_tLog;
std::unordered_map<uint64_t, FakeUnit*> s_aUnits;
std::vector<WarlockWire::SuccessEvent> s_aSuccesses;

uint64_t UnitKey(uint32_t nGuid, int nType) { return ((uint64_t)(uint32_t)nType << 32) | nGuid; }

void PutUnit(FakeUnit* pFake, uint32_t nGuid, eD2UnitType eType) {
    memset(&pFake->tUnit, 0, sizeof(pFake->tUnit));
    pFake->tUnit.eUnitType = eType;
    pFake->tUnit.nUnitGUID = nGuid;
    pFake->nOverlay = -1;
    s_aUnits[UnitKey(nGuid, (int)eType)] = pFake;
}

void EraseUnit(uint32_t nGuid, eD2UnitType eType) { s_aUnits.erase(UnitKey(nGuid, (int)eType)); }

FakeUnit* FindFake(D2UnitStrc* pUnit) {
    if (!pUnit) {
        return nullptr;
    }
    auto it = s_aUnits.find(UnitKey(pUnit->nUnitGUID, (int)pUnit->eUnitType));
    return it != s_aUnits.end() ? it->second : nullptr;
}

void RecordSuccess(const WarlockWire::SuccessEvent& tEv) { s_aSuccesses.push_back(tEv); }

std::vector<uint8_t> MakeModFrame(uint16_t nChannel, const std::vector<uint8_t>& aPayload) {
    std::vector<uint8_t> aOut;
    aOut.reserve(XP_PAGES_HEADER + aPayload.size());
    aOut.push_back(HostMessages::kModMessage);
    aOut.push_back((uint8_t)(nChannel & 0xFF));
    aOut.push_back((uint8_t)(nChannel >> 8));
    aOut.push_back((uint8_t)(aPayload.size() & 0xFF));
    aOut.push_back((uint8_t)(aPayload.size() >> 8));
    aOut.insert(aOut.end(), aPayload.begin(), aPayload.end());
    return aOut;
}

void PushU16(std::vector<uint8_t>& a, uint16_t v) {
    a.push_back((uint8_t)(v & 0xFF));
    a.push_back((uint8_t)(v >> 8));
}

void PushU32(std::vector<uint8_t>& a, uint32_t v) {
    a.push_back((uint8_t)(v & 0xFF));
    a.push_back((uint8_t)((v >> 8) & 0xFF));
    a.push_back((uint8_t)((v >> 16) & 0xFF));
    a.push_back((uint8_t)((v >> 24) & 0xFF));
}

struct BitWriter {
    std::vector<uint8_t> aBytes;
    int nBitPos = 0;

    void Write(uint32_t nVal, int nBits) {
        for (int i = 0; i < nBits; ++i) {
            const size_t nByte = (size_t)(nBitPos / 8);
            const int nBit = nBitPos % 8;
            if (nByte >= aBytes.size()) {
                aBytes.push_back(0);
            }
            if ((nVal >> i) & 1u) {
                aBytes[nByte] |= (uint8_t)(1u << nBit);
            }
            ++nBitPos;
        }
    }
};

std::vector<uint8_t> MakeStateOp(uint8_t nOp, uint8_t nUnitType, uint32_t nUnit, uint16_t nState) {
    std::vector<uint8_t> a;
    a.push_back(nOp);
    a.push_back(nUnitType);
    PushU32(a, nUnit);
    PushU16(a, nState);
    return a;
}

std::vector<uint8_t> MakeRosterPayload(uint32_t nOwner, const std::vector<WarlockWire::Minion>& aMinions, uint8_t nFirst, uint8_t nLast) {
    std::vector<uint8_t> a;
    a.push_back(0xE1);
    PushU32(a, nOwner);
    a.push_back((uint8_t)aMinions.size());
    a.push_back(nFirst);
    a.push_back(nLast);
    for (const auto& m : aMinions) {
        PushU32(a, m.nUnitId);
        PushU16(a, m.nMonster);
        PushU16(a, m.nSkill);
        a.push_back(m.nLevel);
        a.push_back(m.bBound);
    }
    return a;
}

std::vector<uint8_t> MakeSuccessPayload(uint32_t nOwner, uint16_t nSkill, uint32_t nSerial, uint32_t nTarget) {
    std::vector<uint8_t> a;
    a.push_back(0xE2);
    PushU32(a, nOwner);
    PushU16(a, nSkill);
    PushU32(a, nSerial);
    PushU32(a, nTarget);
    return a;
}

}  // namespace

extern "C" {

void __wrap__ZN5D2Net3SRC6Client12SetConnectedEi(int) {}

D2UnitStrc* __wrap__ZN8D2Client4UNIT5CUnit13UnitGetFromIdEij(int32_t nGuid, uint32_t eType) {
    auto it = s_aUnits.find(UnitKey((uint32_t)nGuid, (int)eType));
    return it != s_aUnits.end() ? &it->second->tUnit : nullptr;
}

void __wrap__ZN8D2Client4UNIT9PlrSkills20StatesSetStateOnUnitEP10D2UnitStrcj(D2UnitStrc* pUnit, uint32_t nState) {
    if (pUnit) {
        s_tLog.aSet.push_back({pUnit->nUnitGUID, (int)nState});
    }
}

void __wrap__ZN8D2Client4UNIT9PlrSkills21StatesDispatchSetFuncEP10D2UnitStrcj(D2UnitStrc* pUnit, uint32_t nState) {
    if (pUnit) {
        s_tLog.aSetFunc.push_back({pUnit->nUnitGUID, (int)nState});
    }
}

void __wrap__ZN8D2Client4UNIT9PlrSkills21StatesDispatchRemFuncEP10D2UnitStrcj(D2UnitStrc* pUnit, uint32_t nState) {
    if (pUnit) {
        s_tLog.aRemFunc.push_back({pUnit->nUnitGUID, (int)nState});
    }
}

void __wrap__ZN8D2Client4UNIT9PlrSkills19RemoveStateFromUnitEP10D2UnitStrcj(D2UnitStrc* pUnit, uint32_t nState) {
    if (pUnit) {
        s_tLog.aRemove.push_back({pUnit->nUnitGUID, (int)nState});
    }
}

D2StatListExStrc* __wrap__ZN8D2Client4UNIT9PlrSkills21D2GSHandleAddSTatUnitEP10D2UnitStrcP16D2StatListExStrcjjjj(
    D2UnitStrc* pUnit, D2StatListExStrc* pList, uint32_t nState, uint32_t nStat, uint32_t nVal, uint32_t nParam) {
    if (pUnit) {
        s_tLog.aStats.push_back({pUnit->nUnitGUID, (int)nState, (int)nStat, (int)nVal, nParam});
    }
    return pList;
}

BOOL __wrap__ZN8D2Client6Engine3Gfx16HasOverlayOfTypeEP10D2UnitStrci(D2UnitStrc* pUnit, int32_t nOverlay) {
    FakeUnit* pFake = FindFake(pUnit);
    return pFake && pFake->nOverlay == nOverlay ? TRUE : FALSE;
}

void __wrap__ZN8D2Client6Engine3Gfx16AddOverlayToUnitEP10D2UnitStrcjiijiii(
    D2UnitStrc* pUnit, uint32_t nOverlay, int32_t, int32_t, uint32_t, int32_t, int32_t, int32_t) {
    FakeUnit* pFake = FindFake(pUnit);
    if (pFake) {
        pFake->nOverlay = (int)nOverlay;
        s_tLog.aOverlays.push_back({pUnit->nUnitGUID, (int)nOverlay});
    }
}

}  // extern "C"

int main() {
    static D2DataTableTxtStrc tTables{};
    static D2StatesTxt aStates[314]{};
    static D2ItemStatCostTxt aStats[511]{};
    static D2SkillsTxt aSkills[1078]{};

    memset(&tTables, 0, sizeof(tTables));
    memset(aStates, 0, sizeof(aStates));
    memset(aStats, 0, sizeof(aStats));
    memset(aSkills, 0, sizeof(aSkills));

    // State 310 has setfunc=1 (invalid on items); state 313 is clean.
    aStates[310].setfunc = 1;
    // Stat 509: signed 16-bit for A8 tests.
    aStats[509].sendBits = 16;
    aStats[509].sendParamBits = 0;
    // Skills 1044..1047 with Median overlay columns (Engorge/BloodBoil/Consume/BindDemon).
    aSkills[1044].skill = 1044;
    aSkills[1044].srvoverlay = 530;
    aSkills[1044].castoverlay = 531;
    aSkills[1045].skill = 1045;
    aSkills[1045].castoverlay = 532;
    aSkills[1046].skill = 1046;
    aSkills[1046].castoverlay = 533;
    aSkills[1047].skill = 1047;
    aSkills[1047].prgoverlay = 534;

    tTables.pTxtStates = aStates;
    tTables.nTxtStatesSize = 314;
    tTables.pTxtItemStatCost = aStats;
    tTables.nTxtItemStatCostSize = 511;
    tTables.pTxtSkills = aSkills;
    tTables.nTxtSkillsCount = 1078;
    tTables.nTxtMonStatsSize = 1825;
    D2Common::ITEMS::Items::sgptDataTable = &tTables;
    D2Net::SRC::RealmLink::SetActive(true);

    // 1. Channel limits & optional/send rules
    PAD_CHECK(ModChannels::MaxPayload(XP_WARLOCK_CHANNEL) == 255);
    PAD_CHECK(ModChannels::MaxPayload(XP_PAGES_CHANNEL) == 224);
    PAD_CHECK(ModChannels::MaxPayload(XP_DEVMENU_CHANNEL) == 224);
    PAD_CHECK(ModChannels::MaxPayload(XP_VENDOR_REFRESH_CHANNEL) == 224);
    PAD_CHECK(ModChannels::MaxPayload(XP_BELT_REFILL_CHANNEL) == 224);
    PAD_CHECK(ModChannels::MaxPayload(XP_STASHSEND_CHANNEL) == 224);
    PAD_CHECK(ModChannels::IsOptional(XP_WARLOCK_CHANNEL));
    PAD_CHECK(!ModChannels::Has(XP_WARLOCK_CHANNEL));
    const uint8_t aPing[1] = {0xE2};
    PAD_CHECK(!ModChannels::Send(XP_WARLOCK_CHANNEL, aPing, 1));

    // 2. Payload limits 224/225/255/256 on channel 12 vs other channels in BOTH RealmGame::WrongFrame and HostMessages::HandleModMessage
    for (size_t nLen : {(size_t)224, (size_t)225, (size_t)255}) {
        std::vector<uint8_t> aPay(nLen, 0);
        aPay[0] = 0xA8;
        aPay[1] = UNIT_PLAYER;
        aPay[6] = (uint8_t)(313 & 0xFF);
        aPay[7] = (uint8_t)(313 >> 8);
        // Put 9-bit 0x1FF terminator at start of stat stream (bytes 8..9).
        aPay[8] = 0xFF;
        aPay[9] = 0x01;
        auto aFrame = MakeModFrame(XP_WARLOCK_CHANNEL, aPay);
        PAD_CHECK(RealmGame::WrongFrame(aFrame.data(), (uint32_t)aFrame.size(), true) == nullptr);
        HostMessages::Reset();
        PAD_CHECK(HostMessages::HandleModMessage(aFrame.data(), (int)aFrame.size()) == (int)aFrame.size());
        PAD_CHECK(!HostMessages::Stopped());
    }
    {
        std::vector<uint8_t> aPay256(256, 0);
        aPay256[0] = 0xA8;
        auto aFrame256 = MakeModFrame(XP_WARLOCK_CHANNEL, aPay256);
        PAD_CHECK(RealmGame::WrongFrame(aFrame256.data(), (uint32_t)aFrame256.size(), true) != nullptr);
        HostMessages::Reset();
        PAD_CHECK(HostMessages::HandleModMessage(aFrame256.data(), (int)aFrame256.size()) == 0);
        PAD_CHECK(HostMessages::Stopped() && strcmp(HostMessages::StoppedBy(), "scmd.mod_size") == 0);
    }
    for (uint16_t nOther : {(uint16_t)XP_PAGES_CHANNEL, (uint16_t)XP_DEVMENU_CHANNEL, (uint16_t)XP_VENDOR_REFRESH_CHANNEL,
                            (uint16_t)XP_BELT_REFILL_CHANNEL, (uint16_t)XP_STASHSEND_CHANNEL}) {
        std::vector<uint8_t> aPay224(224, 1);
        auto aFrame224 = MakeModFrame(nOther, aPay224);
        PAD_CHECK(RealmGame::WrongFrame(aFrame224.data(), (uint32_t)aFrame224.size(), true) == nullptr);

        std::vector<uint8_t> aPay225(225, 1);
        auto aFrame225 = MakeModFrame(nOther, aPay225);
        PAD_CHECK(RealmGame::WrongFrame(aFrame225.data(), (uint32_t)aFrame225.size(), true) != nullptr);
        HostMessages::Reset();
        PAD_CHECK(HostMessages::HandleModMessage(aFrame225.data(), (int)aFrame225.size()) == 0);
        PAD_CHECK(HostMessages::Stopped() && strcmp(HostMessages::StoppedBy(), "scmd.mod_size") == 0);
    }

    // 3. State 313 on (0xA7), on with stats (0xA8), off (0xA9)
    FakeUnit tPlayer;
    PutUnit(&tPlayer, 42, UNIT_PLAYER);
    HostMessages::Reset();
    s_tLog = {};
    {
        auto aOn = MakeModFrame(XP_WARLOCK_CHANNEL, MakeStateOp(0xA7, UNIT_PLAYER, 42, 313));
        PAD_CHECK(HostMessages::HandleModMessage(aOn.data(), (int)aOn.size()) == (int)aOn.size());
        PAD_CHECK(!HostMessages::Stopped());
        PAD_CHECK(s_tLog.aSet.size() == 1 && s_tLog.aSet[0].first == 42 && s_tLog.aSet[0].second == 313);
        PAD_CHECK(s_tLog.aSetFunc.size() == 1 && s_tLog.aSetFunc[0].second == 313);
    }
    {
        auto aSet = MakeStateOp(0xA8, UNIT_PLAYER, 42, 313);
        BitWriter bw;
        bw.Write(509, 9);
        bw.Write(777, 16);
        bw.Write(0x1FF, 9);
        aSet.insert(aSet.end(), bw.aBytes.begin(), bw.aBytes.end());
        auto aFrame = MakeModFrame(XP_WARLOCK_CHANNEL, aSet);
        PAD_CHECK(HostMessages::HandleModMessage(aFrame.data(), (int)aFrame.size()) == (int)aFrame.size());
        PAD_CHECK(!HostMessages::Stopped());
        PAD_CHECK(s_tLog.aStats.size() == 1 && s_tLog.aStats[0].nUnit == 42 && s_tLog.aStats[0].nState == 313 &&
                  s_tLog.aStats[0].nStat == 509 && s_tLog.aStats[0].nVal == 777);
    }
    {
        auto aOff = MakeModFrame(XP_WARLOCK_CHANNEL, MakeStateOp(0xA9, UNIT_PLAYER, 42, 313));
        PAD_CHECK(HostMessages::HandleModMessage(aOff.data(), (int)aOff.size()) == (int)aOff.size());
        PAD_CHECK(!HostMessages::Stopped());
        PAD_CHECK(s_tLog.aRemFunc.size() == 1 && s_tLog.aRemFunc[0].second == 313);
        PAD_CHECK(s_tLog.aRemove.size() == 1 && s_tLog.aRemove[0].second == 313);
    }

    // 4. Invalid ops, sizes, unit types, states -> Fault("scmd.warlock")
    auto CheckWarlockFault = [](const std::vector<uint8_t>& aPayload) {
        HostMessages::Reset();
        auto aFrame = MakeModFrame(XP_WARLOCK_CHANNEL, aPayload);
        PAD_CHECK(HostMessages::HandleModMessage(aFrame.data(), (int)aFrame.size()) == 0);
        PAD_CHECK(HostMessages::Stopped() && strcmp(HostMessages::StoppedBy(), "scmd.warlock") == 0);
    };
    CheckWarlockFault({0x99});                                           // unknown op
    CheckWarlockFault({0xA7, UNIT_PLAYER, 1, 0, 0});                     // short A7
    CheckWarlockFault(MakeStateOp(0xA7, UNIT_PLAYER, 42, 254));          // narrow state on wide channel
    CheckWarlockFault(MakeStateOp(0xA7, UNIT_PLAYER, 42, 314));          // state OOB
    CheckWarlockFault(MakeStateOp(0xA7, UNIT_OBJECT, 42, 313));          // invalid unit type
    CheckWarlockFault(MakeStateOp(0xA7, UNIT_ITEM, 42, 310));            // item state with setfunc > 0
    CheckWarlockFault(MakeStateOp(0xA8, UNIT_PLAYER, 42, 313));          // A8 missing stat stream
    CheckWarlockFault(MakeSuccessPayload(42, 1044, 0, 0xFFFFFFFFu));     // E2 serial 0
    CheckWarlockFault(MakeSuccessPayload(42, 2000, 1, 0xFFFFFFFFu));     // E2 skill OOB

    // 5. E1 roster: single frame, multi-frame (25 pets), empty roster, bad continuation
    HostMessages::Reset();
    {
        std::vector<WarlockWire::Minion> aFirst24;
        for (uint32_t i = 0; i < 24; ++i) {
            aFirst24.push_back({1000 + i, 1822, 1044, (uint8_t)(i + 1), (uint8_t)(i == 0 ? 1 : 0)});
        }
        auto aF1 = MakeModFrame(XP_WARLOCK_CHANNEL, MakeRosterPayload(42, aFirst24, 1, 0));
        PAD_CHECK(HostMessages::HandleModMessage(aF1.data(), (int)aF1.size()) == (int)aF1.size());
        PAD_CHECK(WarlockWire::RosterOf(42) == nullptr);  // not committed until last=1

        std::vector<WarlockWire::Minion> aLast1 = {{1024, 1824, 1047, 20, 1}};
        auto aF2 = MakeModFrame(XP_WARLOCK_CHANNEL, MakeRosterPayload(42, aLast1, 0, 1));
        PAD_CHECK(HostMessages::HandleModMessage(aF2.data(), (int)aF2.size()) == (int)aF2.size());
        const WarlockWire::Roster* pRoster = WarlockWire::RosterOf(42);
        PAD_CHECK(pRoster != nullptr && pRoster->aMinions.size() == 25);
        PAD_CHECK(pRoster->aMinions[0].nUnitId == 1000 && pRoster->aMinions[0].bBound == 1);
        PAD_CHECK(pRoster->aMinions[24].nUnitId == 1024 && pRoster->aMinions[24].nLevel == 20 && pRoster->aMinions[24].bBound == 1);

        // Empty roster clears minions.
        auto aEmpty = MakeModFrame(XP_WARLOCK_CHANNEL, MakeRosterPayload(42, {}, 1, 1));
        PAD_CHECK(HostMessages::HandleModMessage(aEmpty.data(), (int)aEmpty.size()) == (int)aEmpty.size());
        pRoster = WarlockWire::RosterOf(42);
        PAD_CHECK(pRoster != nullptr && pRoster->aMinions.empty());

        // Continuation without first=1 faults.
        CheckWarlockFault(MakeRosterPayload(42, aLast1, 0, 1));
    }

    // 6. E2 skill success: dedup, two owners, owner leave, reset, and WarlockPetUI overlay fallback
    HostMessages::Reset();
    s_aSuccesses.clear();
    WarlockWire::OnSuccess(RecordSuccess);
    {
        auto SendE2 = [](uint32_t nOwner, uint16_t nSkill, uint32_t nSerial, uint32_t nTarget) {
            auto aFrame = MakeModFrame(XP_WARLOCK_CHANNEL, MakeSuccessPayload(nOwner, nSkill, nSerial, nTarget));
            return HostMessages::HandleModMessage(aFrame.data(), (int)aFrame.size());
        };
        PAD_CHECK(SendE2(42, 1044, 5, 900) > 0);
        PAD_CHECK(s_aSuccesses.size() == 1);
        // Equal and older serial ignored.
        PAD_CHECK(SendE2(42, 1044, 5, 900) > 0);
        PAD_CHECK(SendE2(42, 1044, 3, 900) > 0);
        PAD_CHECK(s_aSuccesses.size() == 1);
        // Higher serial accepted.
        PAD_CHECK(SendE2(42, 1045, 6, 0xFFFFFFFFu) > 0);
        PAD_CHECK(s_aSuccesses.size() == 2);
        // Second owner starts independently at serial 1.
        PAD_CHECK(SendE2(99, 1046, 1, 0xFFFFFFFFu) > 0);
        PAD_CHECK(s_aSuccesses.size() == 3);
        // Owner 42 leaves -> serial 1 accepted again for owner 42.
        WarlockWire::RemoveOwner(42);
        PAD_CHECK(SendE2(42, 1047, 1, 0xFFFFFFFFu) > 0);
        PAD_CHECK(s_aSuccesses.size() == 4);
        // New game reset -> serial 1 accepted again for owner 99.
        HostMessages::Reset();
        PAD_CHECK(SendE2(99, 1046, 1, 0xFFFFFFFFu) > 0);
        PAD_CHECK(s_aSuccesses.size() == 5);
    }

    // 7. WarlockPetUI overlay resolution & target/caster fallback
    HostMessages::Reset();
    WarlockPetUI::ResetStats();
    WarlockPetUI::Register();
    s_tLog.aOverlays.clear();
    FakeUnit tMonster;
    PutUnit(&tMonster, 900, UNIT_MONSTER);
    tPlayer.nOverlay = -1;
    {
        auto SendE2 = [](uint32_t nOwner, uint16_t nSkill, uint32_t nSerial, uint32_t nTarget) {
            auto aFrame = MakeModFrame(XP_WARLOCK_CHANNEL, MakeSuccessPayload(nOwner, nSkill, nSerial, nTarget));
            return HostMessages::HandleModMessage(aFrame.data(), (int)aFrame.size());
        };
        // Known target -> overlay on target (Engorge -> srvoverlay 530).
        PAD_CHECK(SendE2(42, 1044, 1, 900) > 0);
        PAD_CHECK(s_tLog.aOverlays.size() == 1 && s_tLog.aOverlays[0].first == 900 && s_tLog.aOverlays[0].second == 530);

        // u32::MAX target -> overlay on owner (Blood Boil -> castoverlay 532).
        PAD_CHECK(SendE2(42, 1045, 2, 0xFFFFFFFFu) > 0);
        PAD_CHECK(s_tLog.aOverlays.size() == 2 && s_tLog.aOverlays[1].first == 42 && s_tLog.aOverlays[1].second == 532);

        // Consumed/absent target -> overlay on owner if not already present (Consume -> castoverlay 533).
        EraseUnit(900, UNIT_MONSTER);
        PAD_CHECK(SendE2(42, 1046, 3, 900) > 0);
        PAD_CHECK(s_tLog.aOverlays.size() == 3 && s_tLog.aOverlays[2].first == 42 && s_tLog.aOverlays[2].second == 533);

        // Owner already has overlay 533 -> suppressed (not added twice).
        PAD_CHECK(SendE2(42, 1046, 4, 900) > 0);
        PAD_CHECK(s_tLog.aOverlays.size() == 3);

        // Bind Demon (prgoverlay 534) on absent target -> overlay 534 on owner.
        PAD_CHECK(SendE2(42, 1047, 5, 901) > 0);
        PAD_CHECK(s_tLog.aOverlays.size() == 4 && s_tLog.aOverlays[3].first == 42 && s_tLog.aOverlays[3].second == 534);

        // Unknown owner & unknown target -> skipped and counted.
        PAD_CHECK(SendE2(777, 1044, 1, 0xFFFFFFFFu) > 0);
        PAD_CHECK(s_tLog.aOverlays.size() == 4 && WarlockPetUI::SkippedSuccessCount() == 1);
    }
    WarlockPetUI::Unregister();

    D2Common::ITEMS::Items::sgptDataTable = nullptr;
    printf("WarlockWireTest: %d checks, %d failures\n", g_nPadChecks, g_nPadFailures);
    return g_nPadFailures ? 1 : 0;
}
