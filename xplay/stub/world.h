// The scripted library's game: what a 1.14d client gets from the join to the leave, for 60 seconds. Made up, no copy of a server.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// No lock, no thread, no clock: stub.cpp calls it under its own lock and gives the time.
#pragma once

#include <cstdint>
#include <functional>

namespace xpstub {

struct WorldPlan {
    uint8_t nClass = 0;            // 0..6
    char szName[16] = {};
    uint32_t nSeconds = 60;        // how long the world goes on by itself; then the server ends the game
    bool bCharmPage = true;        // Welcome, Layout and the answers to Move
    bool bDevMenu = false;
    bool bVendorRefresh = false;
    bool bBeltRefill = false;
};

class World {
public:
    // One whole 1.14d server message, at most 512 bytes, in the engine's order.
    using Emit = std::function<void(const uint8_t* pBytes, uint32_t nBytes)>;

    World(const WorldPlan& tPlan, Emit fnEmit);

    // The channel is open: AF 00.
    void Begin(uint32_t nNowMs);
    // A message of the client that stub.cpp has let through (known id, right length).
    void OnClient(const uint8_t* pBytes, uint32_t nBytes, uint32_t nNowMs);
    // Every 40 ms or so. False when the game is over: nothing more comes.
    bool Step(uint32_t nNowMs);
    // Whether the game has the optional mod of this channel.
    bool Has(uint16_t nChannel) const;

private:
    void EmitFrame(const uint8_t* pBytes, uint32_t nBytes);
    void EmitHandshake();
    void EmitWorld();
    void EmitCharmWelcomeAndLayout();
    void EmitCharmMoveDone(uint32_t nSeq, uint32_t nGuid, uint8_t nResult, uint8_t nPage, uint8_t nX, uint8_t nY);
    void EmitEnd();
    void EmitMod(uint16_t nChannel, const uint8_t* pPayload, uint16_t nSize);
    void OnOptionalMod(uint16_t nChannel, const uint8_t* pPayload, uint16_t nSize);

    WorldPlan m_tPlan;
    Emit m_fnEmit;
    bool m_bBegun = false;
    bool m_bJoined = false;
    bool m_bInWorld = false;
    bool m_bEnded = false;
    bool m_bBeltOn = false;
    uint32_t m_nGeneration = 0;
    uint32_t m_nStartMs = 0;
    uint8_t m_nClass = 0;
    char m_szName[16] = {};
};

}  // namespace xpstub
