// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Client/Game/WarlockWire.h"

#if D2_HOST_CHECKS

#include <cstring>
#include <unordered_map>

#include "Source/D2Client/Game/HostMessages.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Headers/d2_enums.h"
#include "xplay/include/d2_xplay_client.h"

namespace D2Client::GAME::SCmd {
void ApplyUnitStateOn(uint8_t nUnitType, uint32_t nUnitGUID, uint16_t nStateId);
void ApplyUnitStateOnWithStats(uint8_t nUnitType, uint32_t nUnitGUID, uint16_t nStateId, const uint8_t* pBitStream, int nBitStreamBytes);
void ApplyUnitStateOff(uint8_t nUnitType, uint32_t nUnitGUID, uint16_t nStateId);
}  // namespace D2Client::GAME::SCmd

namespace D2Client::GAME::WarlockWire {

namespace {

constexpr uint16_t kWideStateMin = 255;
constexpr uint8_t kStateTransforms = 0x20;
constexpr int kMaxRosterPerFrame = 24;
constexpr int kRosterHeadLen = 7;
constexpr int kRosterEntryLen = 10;

struct WireState {
    std::unordered_map<uint32_t, Roster> aRosters;
    std::unordered_map<uint32_t, std::vector<Minion>> aPending;
    std::unordered_map<uint32_t, uint32_t> aLastSerial;
    SuccessFn pfnSuccess = nullptr;
};

WireState& State() {
    static WireState s_tState;
    return s_tState;
}

uint16_t U16(const uint8_t* p) { return (uint16_t)(p[0] | (uint16_t)p[1] << 8); }

uint32_t U32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool ValidWideState(uint8_t nUnitType, uint16_t nState) {
    const D2DataTableTxtStrc* pTables = D2Common::ITEMS::Items::sgptDataTable;
    if (!pTables || nState < kWideStateMin || (int)nState >= pTables->nTxtStatesSize) {
        return false;
    }
    if (nUnitType == UNIT_PLAYER || nUnitType == UNIT_MONSTER) {
        return true;
    }
    if (nUnitType != UNIT_ITEM || !pTables->pTxtStates) {
        return false;
    }
    const D2StatesTxt& tState = pTables->pTxtStates[nState];
    return tState.setfunc <= 0 && tState.remfunc <= 0 && !(tState.aFlagBytes[0] & kStateTransforms);
}

bool ValidMonster(uint16_t nMonster) {
    const D2DataTableTxtStrc* pTables = D2Common::ITEMS::Items::sgptDataTable;
    return !pTables || pTables->nTxtMonStatsSize <= 0 || (int)nMonster < pTables->nTxtMonStatsSize;
}

bool ValidSkill(uint16_t nSkill) {
    const D2DataTableTxtStrc* pTables = D2Common::ITEMS::Items::sgptDataTable;
    return !pTables || pTables->nTxtSkillsCount <= 0 || (int)nSkill < pTables->nTxtSkillsCount;
}

void HandleRoster(const uint8_t* p, int n) {
    if (n < kRosterHeadLen) {
        HostMessages::Fault("scmd.warlock");
        return;
    }
    const uint32_t nOwner = U32(p);
    const int nCount = p[4];
    const uint8_t nFirst = p[5];
    const uint8_t nLast = p[6];
    if (nCount > kMaxRosterPerFrame || n != kRosterHeadLen + nCount * kRosterEntryLen || nFirst > 1 || nLast > 1) {
        HostMessages::Fault("scmd.warlock");
        return;
    }
    WireState& t = State();
    std::vector<Minion> aBatch;
    aBatch.reserve((size_t)nCount);
    for (int i = 0; i < nCount; ++i) {
        const uint8_t* q = p + kRosterHeadLen + i * kRosterEntryLen;
        const uint16_t nMonster = U16(q + 4);
        const uint16_t nSkill = U16(q + 6);
        const uint8_t nBound = q[9];
        if (!ValidMonster(nMonster) || !ValidSkill(nSkill) || nBound > 1) {
            HostMessages::Fault("scmd.warlock");
            return;
        }
        aBatch.push_back({U32(q), nMonster, nSkill, q[8], nBound});
    }
    if (nFirst) {
        t.aPending[nOwner] = std::move(aBatch);
    } else {
        auto it = t.aPending.find(nOwner);
        if (it == t.aPending.end()) {
            HostMessages::Fault("scmd.warlock");
            return;
        }
        it->second.insert(it->second.end(), aBatch.begin(), aBatch.end());
    }
    if (nLast) {
        auto it = t.aPending.find(nOwner);
        Roster& rCommitted = t.aRosters[nOwner];
        rCommitted.nOwner = nOwner;
        rCommitted.aMinions = it != t.aPending.end() ? std::move(it->second) : std::vector<Minion>{};
        t.aPending.erase(nOwner);
    }
}

void HandleSuccess(const uint8_t* p, int n) {
    if (n != 14) {
        HostMessages::Fault("scmd.warlock");
        return;
    }
    const uint32_t nOwner = U32(p);
    const uint16_t nSkill = U16(p + 4);
    const uint32_t nSerial = U32(p + 6);
    const uint32_t nTarget = U32(p + 10);
    if (!ValidSkill(nSkill) || nSerial == 0) {
        HostMessages::Fault("scmd.warlock");
        return;
    }
    WireState& t = State();
    uint32_t& rLast = t.aLastSerial[nOwner];
    if (nSerial <= rLast) {
        return;
    }
    rLast = nSerial;
    if (t.pfnSuccess) {
        t.pfnSuccess({nOwner, nSkill, nSerial, nTarget});
    }
}

}  // namespace

void Handle(const uint8_t* pPayload, int nPayload) {
    if (!pPayload || nPayload < 1 || nPayload > XP_WARLOCK_MAX_PAYLOAD) {
        HostMessages::Fault("scmd.warlock");
        return;
    }
    const uint8_t nOp = pPayload[0];
    const uint8_t* p = pPayload + 1;
    const int n = nPayload - 1;
    switch (nOp) {
        case 0xA7:
            if (n != 7 || !ValidWideState(p[0], U16(p + 5))) {
                HostMessages::Fault("scmd.warlock");
                return;
            }
            SCmd::ApplyUnitStateOn(p[0], U32(p + 1), U16(p + 5));
            return;
        case 0xA8:
            if (n < 9 || !ValidWideState(p[0], U16(p + 5))) {
                HostMessages::Fault("scmd.warlock");
                return;
            }
            SCmd::ApplyUnitStateOnWithStats(p[0], U32(p + 1), U16(p + 5), p + 7, n - 7);
            return;
        case 0xA9:
            if (n != 7 || !ValidWideState(p[0], U16(p + 5))) {
                HostMessages::Fault("scmd.warlock");
                return;
            }
            SCmd::ApplyUnitStateOff(p[0], U32(p + 1), U16(p + 5));
            return;
        case 0xE1:
            HandleRoster(p, n);
            return;
        case 0xE2:
            HandleSuccess(p, n);
            return;
        default:
            HostMessages::Fault("scmd.warlock");
            return;
    }
}

void ResetGame() {
    WireState& t = State();
    t.aRosters.clear();
    t.aPending.clear();
    t.aLastSerial.clear();
}

void RemoveOwner(uint32_t nOwner) {
    WireState& t = State();
    t.aRosters.erase(nOwner);
    t.aPending.erase(nOwner);
    t.aLastSerial.erase(nOwner);
}

const Roster* RosterOf(uint32_t nOwner) {
    const WireState& t = State();
    const auto it = t.aRosters.find(nOwner);
    return it != t.aRosters.end() ? &it->second : nullptr;
}

void OnSuccess(SuccessFn pfn) { State().pfnSuccess = pfn; }

}  // namespace D2Client::GAME::WarlockWire

#endif
