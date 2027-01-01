// SPDX-License-Identifier: AGPL-3.0-or-later

#include "xplay/stub/world.h"

#include <cstring>
#include <utility>

#include "xplay/include/d2_xplay_client.h"

namespace xpstub {

namespace {

constexpr uint32_t kPlayerGuid = 1;
constexpr uint8_t kUnitTypePlayer = 0;
constexpr uint8_t kUnitTypeNoNpc = 6;
constexpr uint8_t kAct1 = 0;
constexpr uint16_t kTownAreaAct1 = 1;
constexpr uint32_t kArenaFlagsExpansion = 0x00100004u;
constexpr uint32_t kPortalFlagsAct1 = 0x00000001u;
constexpr uint32_t kNoSkillOwner = 0xFFFFFFFFu;
constexpr uint16_t kNoParty = 0xFFFFu;

constexpr uint16_t kSkillAttack = 0;
constexpr uint16_t kSkillKick = 1;

constexpr uint8_t kStatStrength = 0;
constexpr uint8_t kStatEnergy = 1;
constexpr uint8_t kStatDexterity = 2;
constexpr uint8_t kStatVitality = 3;
constexpr uint8_t kStatHitpoints = 6;
constexpr uint8_t kStatMaxHp = 7;
constexpr uint8_t kStatMana = 8;
constexpr uint8_t kStatMaxMana = 9;
constexpr uint8_t kStatStamina = 10;
constexpr uint8_t kStatMaxStamina = 11;
constexpr uint8_t kStatLevel = 12;
constexpr uint8_t kStatExperience = 13;
constexpr uint8_t kStatGold = 14;
constexpr uint8_t kStatNextExp = 30;

constexpr uint16_t kInitLife = 50;
constexpr uint16_t kInitMana = 20;
constexpr uint16_t kInitStamina = 100;

constexpr uint16_t kPagesProtocol = 1;
constexpr uint16_t kPagesMsgMove = 2;
constexpr uint16_t kPagesMsgWelcome = 101;
constexpr uint16_t kPagesMsgMoveDone = 102;
constexpr uint16_t kPagesMsgLayout = 103;
constexpr uint8_t kPagesVerdictAccepted = 0;
constexpr uint8_t kPagesMoveNotFound = 4;
constexpr uint8_t kCharmPageId = 6;
constexpr uint8_t kCharmPageCols = 16;
constexpr uint8_t kCharmPageRows = 16;
constexpr uint8_t kCharmRectX = 0;
constexpr uint8_t kCharmRectY = 0;
constexpr uint8_t kCharmRectW = 10;
constexpr uint8_t kCharmRectH = 6;

// Seed and Act 1 town rooms/spawn found by running the engine with -seed 12345.
constexpr uint32_t kMapSeed = 12345u;
constexpr uint32_t kObjectSeed = 2337785264u;
constexpr uint16_t kSpawnX = 5653;
constexpr uint16_t kSpawnY = 5918;

struct TownRoom {
    uint16_t nTileX;
    uint16_t nTileY;
    uint8_t nArea;
};

constexpr TownRoom kTownRooms[] = {
    {1128, 1176, 1},
    {1120, 1168, 2},
    {1120, 1176, 1},
    {1128, 1168, 2},
    {1120, 1184, 1},
    {1136, 1168, 2},
    {1136, 1176, 1},
    {1128, 1184, 1},
    {1136, 1184, 1},
};

void PutU16(uint8_t* pDst, uint16_t nVal) {
    pDst[0] = static_cast<uint8_t>(nVal & 0xFFu);
    pDst[1] = static_cast<uint8_t>((nVal >> 8) & 0xFFu);
}

void PutU32(uint8_t* pDst, uint32_t nVal) {
    pDst[0] = static_cast<uint8_t>(nVal & 0xFFu);
    pDst[1] = static_cast<uint8_t>((nVal >> 8) & 0xFFu);
    pDst[2] = static_cast<uint8_t>((nVal >> 16) & 0xFFu);
    pDst[3] = static_cast<uint8_t>((nVal >> 24) & 0xFFu);
}

uint16_t GetU16(const uint8_t* pSrc) {
    return static_cast<uint16_t>(pSrc[0]) | static_cast<uint16_t>(static_cast<uint16_t>(pSrc[1]) << 8);
}

uint32_t GetU32(const uint8_t* pSrc) {
    return static_cast<uint32_t>(pSrc[0]) |
           (static_cast<uint32_t>(pSrc[1]) << 8) |
           (static_cast<uint32_t>(pSrc[2]) << 16) |
           (static_cast<uint32_t>(pSrc[3]) << 24);
}

class BitWriter {
public:
    BitWriter(uint8_t* pBuf, uint32_t nBytes) : m_pBuf(pBuf), m_nCapBits(nBytes * 8u) {
        std::memset(pBuf, 0, nBytes);
    }

    void Put(uint32_t nVal, uint32_t nBits) {
        for (uint32_t i = 0; i < nBits && m_nBit < m_nCapBits; ++i) {
            if ((nVal >> i) & 1u) {
                m_pBuf[m_nBit >> 3] |= static_cast<uint8_t>(1u << (m_nBit & 7u));
            }
            ++m_nBit;
        }
    }

private:
    uint8_t* m_pBuf;
    uint32_t m_nCapBits;
    uint32_t m_nBit = 0;
};

void CopySafeName(char (&aDst)[16], const char* pSrc, uint32_t nMaxLen) {
    std::memset(aDst, 0, sizeof(aDst));
    uint32_t nOut = 0;
    for (uint32_t i = 0; i < nMaxLen && nOut < 15 && pSrc[i] != '\0'; ++i) {
        const uint8_t c = static_cast<uint8_t>(pSrc[i]);
        if (c >= 0x20u && c < 0x7Fu) {
            aDst[nOut++] = static_cast<char>(c);
        }
    }
    if (nOut == 0) {
        std::memcpy(aDst, "Hero", 5);
    }
}

}  // namespace

World::World(const WorldPlan& tPlan, Emit fnEmit)
    : m_tPlan(tPlan), m_fnEmit(std::move(fnEmit)) {
    m_nClass = (m_tPlan.nClass <= 7u) ? m_tPlan.nClass : 0u;
    if (m_tPlan.szName[0] != '\0') {
        CopySafeName(m_szName, m_tPlan.szName, sizeof(m_tPlan.szName));
    }
}

void World::EmitFrame(const uint8_t* pBytes, uint32_t nBytes) {
    if (!m_fnEmit || !pBytes || nBytes == 0 || nBytes > XP_MAX_GAME_FRAME) {
        return;
    }
    m_fnEmit(pBytes, nBytes);
}

void World::Begin(uint32_t nNowMs) {
    if (m_bBegun || m_bEnded) {
        return;
    }
    m_bBegun = true;
    m_nStartMs = nNowMs;
    const uint8_t aConnect[2] = {0xAFu, 0x00u};
    EmitFrame(aConnect, sizeof(aConnect));
}

void World::EmitHandshake() {
    uint8_t aFlags[8] = {};
    aFlags[0] = 0x01u;
    aFlags[1] = 0x00u;
    PutU32(aFlags + 2, kArenaFlagsExpansion);
    aFlags[6] = 0x01u;
    aFlags[7] = 0x00u;
    EmitFrame(aFlags, sizeof(aFlags));

    const uint8_t aInitDone[1] = {0x00u};
    EmitFrame(aInitDone, sizeof(aInitDone));

    const uint8_t aLoadOk[1] = {0x02u};
    EmitFrame(aLoadOk, sizeof(aLoadOk));
}

void World::EmitWorld() {
    uint8_t aCreatePlayer[26] = {};
    aCreatePlayer[0] = 0x59u;
    PutU32(aCreatePlayer + 1, kPlayerGuid);
    aCreatePlayer[5] = m_nClass;
    std::memcpy(aCreatePlayer + 6, m_szName, 16);
    PutU16(aCreatePlayer + 22, 0);
    PutU16(aCreatePlayer + 24, 0);
    EmitFrame(aCreatePlayer, sizeof(aCreatePlayer));

    uint8_t aStates[8] = {};
    aStates[0] = 0xAAu;
    aStates[1] = kUnitTypePlayer;
    PutU32(aStates + 2, kPlayerGuid);
    aStates[6] = static_cast<uint8_t>(sizeof(aStates));
    aStates[7] = 0xFFu;
    EmitFrame(aStates, sizeof(aStates));

    uint8_t aHoverClear[6] = {};
    aHoverClear[0] = 0x76u;
    aHoverClear[1] = kUnitTypePlayer;
    PutU32(aHoverClear + 2, kPlayerGuid);
    EmitFrame(aHoverClear, sizeof(aHoverClear));

    uint8_t aBaseSkills[12] = {};
    aBaseSkills[0] = 0x94u;
    aBaseSkills[1] = 2u;
    PutU32(aBaseSkills + 2, kPlayerGuid);
    PutU16(aBaseSkills + 6, kSkillAttack);
    aBaseSkills[8] = 1u;
    PutU16(aBaseSkills + 9, kSkillKick);
    aBaseSkills[11] = 1u;
    EmitFrame(aBaseSkills, sizeof(aBaseSkills));

    uint8_t aHandshake[6] = {};
    aHandshake[0] = 0x0Bu;
    aHandshake[1] = kUnitTypePlayer;
    PutU32(aHandshake + 2, kPlayerGuid);
    EmitFrame(aHandshake, sizeof(aHandshake));

    uint8_t aPortalFlags[5] = {};
    aPortalFlags[0] = 0x5Fu;
    PutU32(aPortalFlags + 1, kPortalFlagsAct1);
    EmitFrame(aPortalFlags, sizeof(aPortalFlags));

    auto EmitStatByte = [&](uint8_t nStat, uint8_t nVal) {
        const uint8_t aPkt[3] = {0x1Du, nStat, nVal};
        EmitFrame(aPkt, sizeof(aPkt));
    };
    auto EmitStatWord = [&](uint8_t nStat, uint16_t nVal) {
        uint8_t aPkt[4] = {0x1Eu, nStat, 0, 0};
        PutU16(aPkt + 2, nVal);
        EmitFrame(aPkt, sizeof(aPkt));
    };
    auto EmitStatDword = [&](uint8_t nStat, uint32_t nVal) {
        uint8_t aPkt[6] = {0x1Fu, nStat, 0, 0, 0, 0};
        PutU32(aPkt + 2, nVal);
        EmitFrame(aPkt, sizeof(aPkt));
    };

    EmitStatByte(kStatStrength, 20u);
    EmitStatByte(kStatEnergy, 15u);
    EmitStatByte(kStatDexterity, 20u);
    EmitStatByte(kStatVitality, 20u);
    EmitStatWord(kStatHitpoints, static_cast<uint16_t>(kInitLife << 8));
    EmitStatWord(kStatMaxHp, static_cast<uint16_t>(kInitLife << 8));
    EmitStatWord(kStatMana, static_cast<uint16_t>(kInitMana << 8));
    EmitStatWord(kStatMaxMana, static_cast<uint16_t>(kInitMana << 8));
    EmitStatWord(kStatStamina, static_cast<uint16_t>(kInitStamina << 8));
    EmitStatWord(kStatMaxStamina, static_cast<uint16_t>(kInitStamina << 8));
    EmitStatByte(kStatLevel, 1u);
    EmitStatDword(kStatExperience, 0u);
    EmitStatDword(kStatGold, 0u);
    EmitStatWord(kStatNextExp, 500u);

    auto EmitSetSkill = [&](uint8_t nHand, uint16_t nSkill) {
        uint8_t aPkt[13] = {};
        aPkt[0] = 0x23u;
        aPkt[1] = kUnitTypePlayer;
        PutU32(aPkt + 2, kPlayerGuid);
        aPkt[6] = nHand;
        PutU16(aPkt + 7, nSkill);
        PutU32(aPkt + 9, kNoSkillOwner);
        EmitFrame(aPkt, sizeof(aPkt));
    };
    EmitSetSkill(1u, kSkillAttack);
    EmitSetSkill(0u, kSkillAttack);

    uint8_t aQuestInfo[103] = {};
    aQuestInfo[0] = 0x28u;
    aQuestInfo[1] = kUnitTypeNoNpc;
    EmitFrame(aQuestInfo, sizeof(aQuestInfo));

    uint8_t aGameQuestInfo[97] = {};
    aGameQuestInfo[0] = 0x29u;
    EmitFrame(aGameQuestInfo, sizeof(aGameQuestInfo));

    uint8_t aQuestLog[42] = {};
    aQuestLog[0] = 0x52u;
    EmitFrame(aQuestLog, sizeof(aQuestLog));

    uint8_t aQuestPicks[38] = {};
    aQuestPicks[0] = 0x5Eu;
    EmitFrame(aQuestPicks, sizeof(aQuestPicks));

    uint8_t aLoadAct[12] = {};
    aLoadAct[0] = 0x03u;
    aLoadAct[1] = kAct1;
    PutU32(aLoadAct + 2, kMapSeed);
    PutU16(aLoadAct + 6, kTownAreaAct1);
    PutU32(aLoadAct + 8, kObjectSeed);
    EmitFrame(aLoadAct, sizeof(aLoadAct));

    uint8_t aActTimer[10] = {};
    aActTimer[0] = 0x53u;
    EmitFrame(aActTimer, sizeof(aActTimer));

    for (const TownRoom& tRoom : kTownRooms) {
        uint8_t aRoomAdd[6] = {};
        aRoomAdd[0] = 0x07u;
        PutU16(aRoomAdd + 1, tRoom.nTileX);
        PutU16(aRoomAdd + 3, tRoom.nTileY);
        aRoomAdd[5] = tRoom.nArea;
        EmitFrame(aRoomAdd, sizeof(aRoomAdd));
    }

    uint8_t aReassign[11] = {};
    aReassign[0] = 0x15u;
    aReassign[1] = kUnitTypePlayer;
    PutU32(aReassign + 2, kPlayerGuid);
    PutU16(aReassign + 6, kSpawnX);
    PutU16(aReassign + 8, kSpawnY);
    aReassign[10] = 1u;
    EmitFrame(aReassign, sizeof(aReassign));

    uint8_t aLoadCofs[5] = {};
    aLoadCofs[0] = 0x7Eu;
    EmitFrame(aLoadCofs, sizeof(aLoadCofs));

    uint8_t aVitals[13] = {};
    BitWriter tBits(aVitals, sizeof(aVitals));
    tBits.Put(0x95u, 8);
    tBits.Put(kInitLife, 15);
    tBits.Put(kInitMana, 15);
    tBits.Put(kInitStamina, 15);
    tBits.Put(kSpawnX, 16);
    tBits.Put(kSpawnY, 16);
    tBits.Put(0u, 8);
    tBits.Put(0u, 8);
    EmitFrame(aVitals, sizeof(aVitals));

    const uint8_t aStartAct[1] = {0x04u};
    EmitFrame(aStartAct, sizeof(aStartAct));

    // Trailing 2 NUL bytes terminate both guild tag and guild name read by SCmdPlayerJoined.
    uint8_t aRoster[36] = {};
    aRoster[0] = 0x5Bu;
    PutU16(aRoster + 1, static_cast<uint16_t>(sizeof(aRoster)));
    PutU32(aRoster + 3, kPlayerGuid);
    aRoster[7] = m_nClass;
    std::memcpy(aRoster + 8, m_szName, 16);
    PutU16(aRoster + 24, 1u);
    PutU16(aRoster + 26, kNoParty);
    EmitFrame(aRoster, sizeof(aRoster));

    if (m_tPlan.bCharmPage) {
        EmitCharmWelcomeAndLayout();
    }
}

void World::EmitCharmWelcomeAndLayout() {
    uint8_t aWelcome[XP_PAGES_HEADER + 22] = {};
    aWelcome[0] = 0xECu;
    PutU16(aWelcome + 1, static_cast<uint16_t>(XP_PAGES_CHANNEL));
    PutU16(aWelcome + 3, 22u);
    uint8_t* pW = aWelcome + XP_PAGES_HEADER;
    PutU16(pW + 0, kPagesMsgWelcome);
    PutU16(pW + 2, kPagesProtocol);
    pW[4] = kPagesVerdictAccepted;
    pW[5] = 1u;
    std::memcpy(pW + 6, "1.0.0", 6);
    EmitFrame(aWelcome, sizeof(aWelcome));

    constexpr char kPageName[] = "Charms";
    constexpr uint8_t kNameLen = 6u;
    constexpr uint16_t kLayoutPayloadLen = 5u + 4u + kNameLen + 1u + 4u;
    uint8_t aLayout[XP_PAGES_HEADER + kLayoutPayloadLen] = {};
    aLayout[0] = 0xECu;
    PutU16(aLayout + 1, static_cast<uint16_t>(XP_PAGES_CHANNEL));
    PutU16(aLayout + 3, kLayoutPayloadLen);
    uint8_t* pL = aLayout + XP_PAGES_HEADER;
    PutU16(pL + 0, kPagesMsgLayout);
    pL[2] = 0u;
    pL[3] = 1u;
    pL[4] = 1u;
    pL[5] = kCharmPageId;
    pL[6] = kCharmPageCols;
    pL[7] = kCharmPageRows;
    pL[8] = kNameLen;
    std::memcpy(pL + 9, kPageName, kNameLen);
    pL[9 + kNameLen] = 1u;
    pL[10 + kNameLen] = kCharmRectX;
    pL[11 + kNameLen] = kCharmRectY;
    pL[12 + kNameLen] = kCharmRectW;
    pL[13 + kNameLen] = kCharmRectH;
    EmitFrame(aLayout, sizeof(aLayout));
}

void World::EmitCharmMoveDone(uint32_t nSeq, uint32_t nGuid, uint8_t nResult, uint8_t nPage, uint8_t nX, uint8_t nY) {
    uint8_t aDone[XP_PAGES_HEADER + 14] = {};
    aDone[0] = 0xECu;
    PutU16(aDone + 1, static_cast<uint16_t>(XP_PAGES_CHANNEL));
    PutU16(aDone + 3, 14u);
    uint8_t* p = aDone + XP_PAGES_HEADER;
    PutU16(p + 0, kPagesMsgMoveDone);
    PutU32(p + 2, nSeq);
    PutU32(p + 6, nGuid);
    p[10] = nResult;
    p[11] = nPage;
    p[12] = nX;
    p[13] = nY;
    EmitFrame(aDone, sizeof(aDone));
}

bool World::Has(uint16_t nChannel) const {
    switch (nChannel) {
        case XP_DEVMENU_CHANNEL:
            return m_tPlan.bDevMenu;
        case XP_VENDOR_REFRESH_CHANNEL:
            return m_tPlan.bVendorRefresh;
        case XP_BELT_REFILL_CHANNEL:
            return m_tPlan.bBeltRefill;
        default:
            return false;
    }
}

void World::EmitMod(uint16_t nChannel, const uint8_t* pPayload, uint16_t nSize) {
    uint8_t aFrame[XP_PAGES_HEADER + XP_PAGES_MAX_PAYLOAD] = {};
    aFrame[0] = 0xECu;
    PutU16(aFrame + 1, nChannel);
    PutU16(aFrame + 3, nSize);
    std::memcpy(aFrame + XP_PAGES_HEADER, pPayload, nSize);
    EmitFrame(aFrame, XP_PAGES_HEADER + nSize);
}

// The payloads were checked by stub.cpp.
void World::OnOptionalMod(uint16_t nChannel, const uint8_t* pPayload, uint16_t nSize) {
    if (!Has(nChannel) || nSize == 0) {
        return;
    }
    if (nChannel == XP_DEVMENU_CHANNEL) {
        const uint8_t aReply[6] = {0x80u, pPayload[0], 0u, 2u, 'o', 'k'};
        EmitMod(nChannel, aReply, sizeof(aReply));
    } else if (nChannel == XP_VENDOR_REFRESH_CHANNEL && nSize == 5u) {
        uint8_t aReply[13] = {0x02u, 0u};
        std::memcpy(aReply + 2, pPayload + 1, 4);
        PutU16(aReply + 6, 12u);
        PutU32(aReply + 8, ++m_nGeneration);
        EmitMod(nChannel, aReply, sizeof(aReply));
    } else if (nChannel == XP_BELT_REFILL_CHANNEL) {
        if (pPayload[0] == 0x01u && nSize == 2u) {
            m_bBeltOn = pPayload[1] != 0u;
        }
        const uint8_t aReply[2] = {0x81u, static_cast<uint8_t>(m_bBeltOn ? 1u : 0u)};
        EmitMod(nChannel, aReply, sizeof(aReply));
    }
}

void World::EmitEnd() {
    if (m_bEnded) {
        return;
    }
    m_bEnded = true;
    const uint8_t aEndAct[1] = {0x05u};
    const uint8_t aEndGame[1] = {0x06u};
    const uint8_t aDisconnect[1] = {0xB0u};
    EmitFrame(aEndAct, sizeof(aEndAct));
    EmitFrame(aEndGame, sizeof(aEndGame));
    EmitFrame(aDisconnect, sizeof(aDisconnect));
}

void World::OnClient(const uint8_t* pBytes, uint32_t nBytes, uint32_t nNowMs) {
    (void)nNowMs;
    if (!m_bBegun || m_bEnded || !pBytes || nBytes == 0) {
        return;
    }

    switch (pBytes[0]) {
        case 0x68u:
            if (nBytes != 37u || m_bJoined) {
                return;
            }
            if (m_szName[0] == '\0') {
                CopySafeName(m_szName, reinterpret_cast<const char*>(pBytes + 21), 16);
            }
            m_bJoined = true;
            EmitHandshake();
            return;

        case 0x6Bu:
            if (nBytes != 1u || !m_bJoined || m_bInWorld) {
                return;
            }
            m_bInWorld = true;
            EmitWorld();
            return;

        case 0x6Du:
            if (nBytes != 13u) {
                return;
            }
            {
                uint8_t aPong[33] = {};
                aPong[0] = 0x8Fu;
                EmitFrame(aPong, sizeof(aPong));
            }
            return;

        case 0x69u:
            if (nBytes != 1u) {
                return;
            }
            EmitEnd();
            return;

        case 0x01u:
        case 0x03u:
            if (!m_bInWorld || nBytes != 5u) {
                return;
            }
            return;

        case 0x02u:
        case 0x04u:
            if (!m_bInWorld || nBytes != 9u) {
                return;
            }
            return;

        case 0xECu: {
            if (!m_bInWorld || nBytes < XP_PAGES_HEADER) {
                return;
            }
            const uint16_t nChannel = GetU16(pBytes + 1);
            const uint16_t nSize = GetU16(pBytes + 3);
            if (nSize > XP_PAGES_MAX_PAYLOAD || nBytes != static_cast<uint32_t>(XP_PAGES_HEADER) + nSize) {
                return;
            }
            if (nChannel != static_cast<uint16_t>(XP_PAGES_CHANNEL)) {
                OnOptionalMod(nChannel, pBytes + XP_PAGES_HEADER, nSize);
                return;
            }
            if (!m_tPlan.bCharmPage || nSize != 13u) {
                return;
            }
            const uint8_t* pPayload = pBytes + XP_PAGES_HEADER;
            if (GetU16(pPayload) != kPagesMsgMove) {
                return;
            }
            const uint32_t nSeq = GetU32(pPayload + 2);
            const uint32_t nGuid = GetU32(pPayload + 6);
            EmitCharmMoveDone(nSeq, nGuid, kPagesMoveNotFound, pPayload[10], pPayload[11], pPayload[12]);
            return;
        }

        default:
            return;
    }
}

bool World::Step(uint32_t nNowMs) {
    if (m_bEnded) {
        return false;
    }
    if (!m_bBegun) {
        return true;
    }
    const uint32_t nElapsedMs = nNowMs - m_nStartMs;
    if (static_cast<uint64_t>(nElapsedMs) >= static_cast<uint64_t>(m_tPlan.nSeconds) * 1000ull) {
        EmitEnd();
        return false;
    }
    return true;
}

}  // namespace xpstub
