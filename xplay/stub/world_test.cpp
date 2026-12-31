// SPDX-License-Identifier: AGPL-3.0-or-later

#include "xplay/stub/world.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "xplay/include/d2_xplay_client.h"

namespace {

using Frame = std::vector<uint8_t>;

// Mirror of NET_D2GS_CLIENT_INCOMING_SIZE from D2Net/Src/Server.cpp (0x2B disabled for realm).
constexpr int kClientIncomingSize[181] = {
    0x1,  0x8,  0x1,  0xc,  0x1,  0x1,  0x1,  0x6,  0x6,  0xb,  0x6,  0x6,  0x9,  0xd,  0xc,  0x10,
    0x10, 0x8,  0x1a, 0xe,  0x12, 0xb,  -1,   0x0,  0xf,  0x2,  0x2,  0x3,  0x5,  0x3,  0x4,  0x6,
    0xa,  0xc,  0xc,  0xd,  0x5a, 0x5a, -1,   0x28, 0x67, 0x61, 0xf,  0x0,  0x8,  0x0,  0x0,  0x0,
    0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  -1,   0x8,
    0xd,  0x0,  0x6,  0x0,  0x0,  0xd,  0x0,  0xb,  0xb,  0x0,  0x0,  0x0,  0x10, 0x11, 0x7,  0x1,
    0xf,  0xe,  0x2a, 0xa,  0x3,  0x0,  0x0,  0xe,  0x7,  0x1a, 0x28, -1,   0x5,  0x6,  0x26, 0x5,
    0x7,  0x2,  0x7,  0x15, 0x0,  0x7,  0x7,  0x10, 0x15, 0xc,  0xc,  0x10, 0x10, 0xa,  0x1,  0x1,
    0x1,  0x1,  0x1,  0x20, 0xa,  0xd,  0x6,  0x2,  0x15, 0x6,  0xd,  0x8,  0x6,  0x12, 0x5,  0xa,
    0x0,  0x14, 0x1d, 0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x2,  0x6,  0x6,  0xb,  0x7,  0xa,  0x21,
    0xd,  0x1a, 0x6,  0x8,  -1,   0xd,  0x9,  0x1,  0x7,  0x10, 0x11, 0x7,  -1,   -1,   0x7,  0x8,
    0xa,  0x7,  0x8,  0x18, 0x3,  0x8,  -1,   0x7,  -1,   0x7,  -1,   0x7,  -1,   0x0,  -1,   -1,
    0x1,  0x0,  0x35, -1,   0x5
};

uint16_t ReadU16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

void PutU16(uint8_t* p, uint16_t n) {
    p[0] = static_cast<uint8_t>(n & 0xFFu);
    p[1] = static_cast<uint8_t>((n >> 8) & 0xFFu);
}

void PutU32(uint8_t* p, uint32_t n) {
    p[0] = static_cast<uint8_t>(n & 0xFFu);
    p[1] = static_cast<uint8_t>((n >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((n >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((n >> 24) & 0xFFu);
}

int ExpectedFrameLength(const uint8_t* p, size_t nSize) {
    if (!p || nSize == 0 || nSize > XP_MAX_GAME_FRAME) {
        return 0;
    }
    const uint8_t nOp = p[0];
    if (nOp == 0xECu) {
        if (nSize < XP_PAGES_HEADER) {
            return 0;
        }
        const uint16_t nChannel = ReadU16(p + 1);
        const uint16_t nPayload = ReadU16(p + 3);
        const bool bKnown = nChannel == XP_PAGES_CHANNEL || (nChannel >= XP_DEVMENU_CHANNEL && nChannel <= XP_BELT_REFILL_CHANNEL);
        if (!bKnown || nPayload > XP_PAGES_MAX_PAYLOAD) {
            return 0;
        }
        return static_cast<int>(XP_PAGES_HEADER + nPayload);
    }
    if (nOp >= 0xB5u) {
        return 0;
    }
    const int nTable = kClientIncomingSize[nOp];
    if (nTable == 0) {
        return 0;
    }
    if (nTable > 0) {
        return nTable;
    }
    switch (nOp) {
        case 0x16u:
            return nSize >= 13u ? static_cast<int>(ReadU16(p + 1)) : 0;
        case 0x26u: {
            if (nSize < 12u) {
                return 0;
            }
            const void* pEnd1 = std::memchr(p + 10, 0, nSize - 10u);
            if (!pEnd1) {
                return 0;
            }
            const size_t nOff2 = static_cast<size_t>(static_cast<const uint8_t*>(pEnd1) - p) + 1u;
            const void* pEnd2 = std::memchr(p + nOff2, 0, nSize - nOff2);
            if (!pEnd2) {
                return 0;
            }
            return static_cast<int>(static_cast<const uint8_t*>(pEnd2) - p) + 1;
        }
        case 0x3Eu:
            return nSize >= 2u ? static_cast<int>(p[1]) : 0;
        case 0x5Bu: {
            if (nSize < 34u) {
                return 0;
            }
            const int nLen = static_cast<int>(ReadU16(p + 1));
            if (nLen < 36 || static_cast<size_t>(nLen) > nSize) {
                return 0;
            }
            const void* pEnd1 = std::memchr(p + 34, 0, static_cast<size_t>(nLen - 34));
            if (!pEnd1) {
                return 0;
            }
            const size_t nOff2 = static_cast<size_t>(static_cast<const uint8_t*>(pEnd1) - p) + 1u;
            if (nOff2 >= static_cast<size_t>(nLen) || !std::memchr(p + nOff2, 0, static_cast<size_t>(nLen) - nOff2)) {
                return 0;
            }
            return nLen;
        }
        case 0x94u:
            return nSize >= 9u ? 3 * (static_cast<int>(p[1]) + 2) : 0;
        case 0x9Cu:
        case 0x9Du:
            return nSize >= 3u ? static_cast<int>(p[2]) : 0;
        case 0xA6u:
            return nSize >= 4u ? static_cast<int>(ReadU16(p + 2)) : 0;
        case 0xA8u:
        case 0xAAu:
            return nSize >= 7u ? static_cast<int>(p[6]) : 0;
        case 0xACu:
            return nSize >= 13u ? static_cast<int>(p[12]) : 0;
        case 0xAEu: {
            if (nSize < 3u) {
                return 0;
            }
            uint16_t nData = ReadU16(p + 1);
            if (nData > 0x1FDu) {
                nData = 0;
            }
            return static_cast<int>(nData) + 3;
        }
        case 0xAFu:
            return nSize >= 2u ? (p[1] == 0 ? 2 : static_cast<int>(p[1]) + 1) : 0;
        case 0xB3u:
            return nSize >= 8u ? static_cast<int>(p[1]) + 7 : 0;
        default:
            return 0;
    }
}

bool CheckFrame(const Frame& aFrame) {
    const int nExpected = ExpectedFrameLength(aFrame.data(), aFrame.size());
    return nExpected > 0 && static_cast<size_t>(nExpected) == aFrame.size() && aFrame.size() <= XP_MAX_GAME_FRAME;
}

int g_nFailures = 0;

void Expect(bool bCond, const char* szMsg) {
    if (!bCond) {
        std::fprintf(stderr, "FAIL: %s\n", szMsg);
        ++g_nFailures;
    }
}

Frame MakeJoin(const char* szName, uint8_t nClass) {
    Frame a(37, 0);
    a[0] = 0x68u;
    a[7] = nClass;
    PutU32(a.data() + 8, 14u);
    PutU32(a.data() + 12, 0xED5DCC50u);
    PutU32(a.data() + 16, 0x91A519B6u);
    const size_t nLen = std::strlen(szName);
    std::memcpy(a.data() + 21, szName, nLen < 15u ? nLen : 15u);
    return a;
}

Frame MakePing(uint32_t nTick) {
    Frame a(13, 0);
    a[0] = 0x6Du;
    PutU32(a.data() + 1, nTick);
    return a;
}

Frame MakeCharmMove(uint16_t nChannel, uint32_t nSeq, uint32_t nGuid, uint8_t nPage, uint8_t nX, uint8_t nY) {
    Frame a(XP_PAGES_HEADER + 13, 0);
    a[0] = 0xECu;
    PutU16(a.data() + 1, nChannel);
    PutU16(a.data() + 3, 13u);
    PutU16(a.data() + XP_PAGES_HEADER + 0, 2u);
    PutU32(a.data() + XP_PAGES_HEADER + 2, nSeq);
    PutU32(a.data() + XP_PAGES_HEADER + 6, nGuid);
    a[XP_PAGES_HEADER + 10] = nPage;
    a[XP_PAGES_HEADER + 11] = nX;
    a[XP_PAGES_HEADER + 12] = nY;
    return a;
}

int FindFirstOp(const std::vector<Frame>& aFrames, uint8_t nOp) {
    for (size_t i = 0; i < aFrames.size(); ++i) {
        if (!aFrames[i].empty() && aFrames[i][0] == nOp) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void CheckAllFramesValid(const std::vector<Frame>& aFrames, const char* szContext) {
    for (size_t i = 0; i < aFrames.size(); ++i) {
        if (!CheckFrame(aFrames[i])) {
            std::fprintf(stderr, "FAIL: %s frame %zu op 0x%02x len %zu invalid\n",
                         szContext, i, aFrames[i].empty() ? 0 : aFrames[i][0], aFrames[i].size());
            ++g_nFailures;
        }
    }
}

void TestLengthCheckerSelfTest() {
    Expect(CheckFrame({0xAFu, 0x00u}), "AF 00 valid");
    Expect(!CheckFrame({0xAFu, 0x00u, 0x00u}), "AF 00 with extra byte rejected");
    Expect(!CheckFrame({0x01u, 0x00u, 0x00u}), "cut 0x01 rejected");
    Expect(!CheckFrame({0x8Fu, 0x00u}), "cut 0x8F rejected");
    Expect(!CheckFrame({0xB5u}), "opcode >= 0xB5 rejected");
    Expect(!CheckFrame({0x2Bu, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}), "0x2B rejected");
    Frame aBadEc(XP_PAGES_HEADER + 4, 0);
    aBadEc[0] = 0xECu;
    PutU16(aBadEc.data() + 1, static_cast<uint16_t>(XP_PAGES_CHANNEL));
    PutU16(aBadEc.data() + 3, 5u);
    Expect(!CheckFrame(aBadEc), "mismatched 0xEC size rejected");
}

void TestFull60sScriptWithCharmPage() {
    std::vector<Frame> aFrames;
    xpstub::WorldPlan tPlan;
    tPlan.nClass = 1;
    std::memcpy(tPlan.szName, "Tester", 7);
    tPlan.nSeconds = 60;
    tPlan.bCharmPage = true;

    xpstub::World tWorld(tPlan, [&](const uint8_t* p, uint32_t n) {
        aFrames.emplace_back(p, p + n);
    });

    tWorld.Begin(1000);
    CheckAllFramesValid(aFrames, "begin");
    Expect(aFrames.size() == 1 && aFrames[0] == Frame({0xAFu, 0x00u}), "Begin emits AF 00");

    aFrames.clear();
    const Frame aJoin = MakeJoin("Tester", 1);
    tWorld.OnClient(aJoin.data(), static_cast<uint32_t>(aJoin.size()), 1040);
    CheckAllFramesValid(aFrames, "0x68");
    Expect(aFrames.size() == 3, "0x68 emits 3 frames");
    if (aFrames.size() == 3) {
        Expect(aFrames[0][0] == 0x01u && aFrames[0][1] == 0x00u && aFrames[0][6] == 0x01u, "0x01 normal expansion");
        Expect(aFrames[1][0] == 0x00u, "0x00 after 0x01");
        Expect(aFrames[2][0] == 0x02u, "0x02 after 0x00");
    }

    aFrames.clear();
    const uint8_t aEnter[1] = {0x6Bu};
    tWorld.OnClient(aEnter, sizeof(aEnter), 1080);
    CheckAllFramesValid(aFrames, "0x6B");

    const int i59 = FindFirstOp(aFrames, 0x59u);
    const int iAA = FindFirstOp(aFrames, 0xAAu);
    const int i94 = FindFirstOp(aFrames, 0x94u);
    const int i0B = FindFirstOp(aFrames, 0x0Bu);
    const int i5F = FindFirstOp(aFrames, 0x5Fu);
    const int i1D = FindFirstOp(aFrames, 0x1Du);
    const int i23 = FindFirstOp(aFrames, 0x23u);
    const int i03 = FindFirstOp(aFrames, 0x03u);
    const int i53 = FindFirstOp(aFrames, 0x53u);
    const int i07 = FindFirstOp(aFrames, 0x07u);
    const int i15 = FindFirstOp(aFrames, 0x15u);
    const int i7E = FindFirstOp(aFrames, 0x7Eu);
    const int i95 = FindFirstOp(aFrames, 0x95u);
    const int i04 = FindFirstOp(aFrames, 0x04u);
    const int i5B = FindFirstOp(aFrames, 0x5Bu);
    const int iEC = FindFirstOp(aFrames, 0xECu);

    Expect(i59 >= 0 && iAA > i59 && i94 > iAA && i0B > i94, "0x59 -> 0xAA -> 0x94 -> 0x0B order");
    Expect(i5F > i0B && i1D > i5F && i23 > i1D, "0x0B -> 0x5F -> stats -> 0x23 order");
    Expect(i03 > i23 && i53 > i03 && i07 > i53, "0x03 -> 0x53 -> 0x07 order");
    Expect(i15 > i07 && i7E > i15 && i95 > i7E && i04 > i95 && i5B > i04, "0x07 -> 0x15 -> 0x7E -> 0x95 -> 0x04 -> 0x5B order");
    Expect(iEC > i04, "0xEC charm frames after 0x04");

    int nEcCount = 0;
    for (size_t i = 0; i < aFrames.size(); ++i) {
        if (aFrames[i][0] == 0xECu) {
            ++nEcCount;
            Expect(ReadU16(aFrames[i].data() + 1) == static_cast<uint16_t>(XP_PAGES_CHANNEL), "0xEC channel matches header");
            const uint8_t* pPayload = aFrames[i].data() + XP_PAGES_HEADER;
            if (nEcCount == 1) {
                Expect(ReadU16(aFrames[i].data() + 3) == 22u, "Welcome payload 22 B");
                Expect(ReadU16(pPayload + 0) == 101u && ReadU16(pPayload + 2) == 1u && pPayload[4] == 0u && pPayload[5] == 1u,
                       "Welcome verdict 0, 1 layout frame");
            } else if (nEcCount == 2) {
                Expect(ReadU16(pPayload + 0) == 103u && pPayload[2] == 0u && pPayload[3] == 1u && pPayload[4] == 1u,
                       "Layout header 0/1 count 1");
                Expect(pPayload[5] == 6u && pPayload[6] == 16u && pPayload[7] == 16u, "Layout page 6, 16x16");
                const uint8_t nNameLen = pPayload[8];
                const uint8_t* pRects = pPayload + 9 + nNameLen;
                Expect(pRects[0] == 1u && pRects[1] == 0u && pRects[2] == 0u && pRects[3] == 10u && pRects[4] == 6u,
                       "Layout single rect 0,0,10,6");
            }
        }
    }
    Expect(nEcCount == 2, "exactly Welcome + 1 Layout emitted");

    aFrames.clear();
    const Frame aMove = MakeCharmMove(static_cast<uint16_t>(XP_PAGES_CHANNEL), 7u, 0xCAFEBABEu, 6u, 3u, 4u);
    tWorld.OnClient(aMove.data(), static_cast<uint32_t>(aMove.size()), 1120);
    CheckAllFramesValid(aFrames, "0xEC Move");
    Expect(aFrames.size() == 1 && aFrames[0][0] == 0xECu, "Move emits 1 MoveDone");
    if (aFrames.size() == 1 && aFrames[0].size() == XP_PAGES_HEADER + 14) {
        const uint8_t* p = aFrames[0].data() + XP_PAGES_HEADER;
        Expect(ReadU16(p + 0) == 102u && ReadU32(p + 2) == 7u && ReadU32(p + 6) == 0xCAFEBABEu &&
               p[10] == 4u && p[11] == 6u && p[12] == 3u && p[13] == 4u,
               "MoveDone echoes seq, guid, result=4, page, x, y");
    }

    int nPongs = 0;
    bool bEnded = false;
    uint32_t nEndTime = 0;
    for (uint32_t nNow = 1040; nNow <= 62000; nNow += 40) {
        aFrames.clear();
        if ((nNow - 1000) % 5000 == 0) {
            const Frame aPing = MakePing(nNow);
            tWorld.OnClient(aPing.data(), static_cast<uint32_t>(aPing.size()), nNow);
            CheckAllFramesValid(aFrames, "ping");
            if (nNow < 61000) {
                Expect(aFrames.size() == 1 && aFrames[0][0] == 0x8Fu && aFrames[0].size() == 33u, "0x6D gets 33-byte 0x8F");
                ++nPongs;
            }
            aFrames.clear();
        }
        if (nNow == 5000 || nNow == 10000) {
            uint8_t aWalk[5] = {static_cast<uint8_t>(nNow == 5000 ? 0x01u : 0x03u), 0, 0, 0, 0};
            PutU16(aWalk + 1, 5658);
            PutU16(aWalk + 3, 5915);
            tWorld.OnClient(aWalk, sizeof(aWalk), nNow);
            uint8_t aWalkUnit[9] = {static_cast<uint8_t>(nNow == 5000 ? 0x02u : 0x04u), 0, 0, 0, 0, 1, 0, 0, 0};
            tWorld.OnClient(aWalkUnit, sizeof(aWalkUnit), nNow);
            CheckAllFramesValid(aFrames, "walk/run");
            aFrames.clear();
        }
        const bool bAlive = tWorld.Step(nNow);
        CheckAllFramesValid(aFrames, "step");
        if (!bAlive) {
            bEnded = true;
            nEndTime = nNow;
            Expect(aFrames.size() == 3 && aFrames[0][0] == 0x05u && aFrames[1][0] == 0x06u && aFrames[2][0] == 0xB0u,
                   "60s expiry emits 0x05, 0x06, 0xB0");
            break;
        }
        Expect(aFrames.empty(), "no stray frames during quiet step");
    }
    Expect(bEnded && nEndTime == 61000u, "ended at 60 s");
    Expect(nPongs == 11, "11 pings answered before 60 s");

    aFrames.clear();
    Expect(!tWorld.Step(61040), "Step stays false after end");
    const Frame aLatePing = MakePing(61040);
    tWorld.OnClient(aLatePing.data(), static_cast<uint32_t>(aLatePing.size()), 61040);
    Expect(aFrames.empty(), "nothing emitted after end");
}

void TestClientLeaveAndNoCharmPage() {
    std::vector<Frame> aFrames;
    xpstub::WorldPlan tPlan;
    tPlan.nClass = 0;
    tPlan.nSeconds = 60;
    tPlan.bCharmPage = false;

    xpstub::World tWorld(tPlan, [&](const uint8_t* p, uint32_t n) {
        aFrames.emplace_back(p, p + n);
    });

    tWorld.Begin(500);
    const Frame aJoin = MakeJoin("SoloHero", 0);
    tWorld.OnClient(aJoin.data(), static_cast<uint32_t>(aJoin.size()), 540);
    const uint8_t aEnter[1] = {0x6Bu};
    tWorld.OnClient(aEnter, sizeof(aEnter), 580);
    const Frame aMove = MakeCharmMove(static_cast<uint16_t>(XP_PAGES_CHANNEL), 1u, 99u, 6u, 0u, 0u);
    tWorld.OnClient(aMove.data(), static_cast<uint32_t>(aMove.size()), 620);
    const Frame aPing = MakePing(660);
    tWorld.OnClient(aPing.data(), static_cast<uint32_t>(aPing.size()), 660);
    CheckAllFramesValid(aFrames, "no-charm-page");
    Expect(FindFirstOp(aFrames, 0xECu) == -1, "bCharmPage=false emits zero 0xEC frames");
    Expect(FindFirstOp(aFrames, 0x8Fu) >= 0, "bCharmPage=false still answers 0x6D");

    aFrames.clear();
    const uint8_t aLeave[1] = {0x69u};
    tWorld.OnClient(aLeave, sizeof(aLeave), 700);
    CheckAllFramesValid(aFrames, "0x69 leave");
    Expect(aFrames.size() == 3 && aFrames[0][0] == 0x05u && aFrames[1][0] == 0x06u && aFrames[2][0] == 0xB0u,
           "0x69 emits 0x05, 0x06, 0xB0");
    aFrames.clear();
    tWorld.OnClient(aLeave, sizeof(aLeave), 740);
    Expect(!tWorld.Step(740), "Step returns false after 0x69");
    Expect(aFrames.empty(), "duplicate 0x69 emits nothing");
}

void TestOddAndCutClientMessages() {
    std::vector<Frame> aFrames;
    xpstub::WorldPlan tPlan;
    tPlan.nClass = 99;
    tPlan.nSeconds = 10;
    tPlan.bCharmPage = true;

    xpstub::World tWorld(tPlan, [&](const uint8_t* p, uint32_t n) {
        aFrames.emplace_back(p, p + n);
    });

    const Frame aJoin = MakeJoin("Wrap", 2);
    tWorld.OnClient(aJoin.data(), static_cast<uint32_t>(aJoin.size()), 0);
    Expect(aFrames.empty(), "OnClient before Begin ignored");

    const uint32_t nStart = 0xFFFFF000u;
    tWorld.Begin(nStart);
    aFrames.clear();

    tWorld.OnClient(nullptr, 0, nStart);
    tWorld.OnClient(aJoin.data(), 0, nStart);
    tWorld.OnClient(aJoin.data(), 1, nStart);
    tWorld.OnClient(aJoin.data(), 36, nStart);
    Frame aLongJoin = aJoin;
    aLongJoin.push_back(0);
    tWorld.OnClient(aLongJoin.data(), static_cast<uint32_t>(aLongJoin.size()), nStart);
    const uint8_t aEarlyEnter[1] = {0x6Bu};
    tWorld.OnClient(aEarlyEnter, 1, nStart);
    Expect(aFrames.empty(), "cut/long 0x68 and early 0x6B ignored");

    tWorld.OnClient(aJoin.data(), static_cast<uint32_t>(aJoin.size()), nStart + 40u);
    Expect(aFrames.size() == 3, "valid 0x68 works after cut ones");
    aFrames.clear();
    tWorld.OnClient(aJoin.data(), static_cast<uint32_t>(aJoin.size()), nStart + 80u);
    Expect(aFrames.empty(), "duplicate 0x68 ignored");

    const uint8_t aBadEnter[2] = {0x6Bu, 0x00u};
    tWorld.OnClient(aBadEnter, 2, nStart + 80u);
    Expect(aFrames.empty(), "oversized 0x6B ignored");

    tWorld.OnClient(aEarlyEnter, 1, nStart + 120u);
    CheckAllFramesValid(aFrames, "clamped class world");
    const int i59 = FindFirstOp(aFrames, 0x59u);
    Expect(i59 >= 0 && aFrames[static_cast<size_t>(i59)][5] < 7u, "out-of-range class clamped < 7");
    aFrames.clear();

    tWorld.OnClient(aEarlyEnter, 1, nStart + 160u);
    const uint8_t aCutPing[12] = {0x6Du};
    tWorld.OnClient(aCutPing, sizeof(aCutPing), nStart + 160u);
    const uint8_t aCutWalk[4] = {0x01u, 1, 2, 3};
    tWorld.OnClient(aCutWalk, sizeof(aCutWalk), nStart + 160u);
    const uint8_t aCutWalkUnit[8] = {0x02u, 0, 0, 0, 0, 1, 0, 0};
    tWorld.OnClient(aCutWalkUnit, sizeof(aCutWalkUnit), nStart + 160u);
    const uint8_t aBadLeave[2] = {0x69u, 0x00u};
    tWorld.OnClient(aBadLeave, sizeof(aBadLeave), nStart + 160u);
    const uint8_t aCutEc[4] = {0xECu, static_cast<uint8_t>(XP_PAGES_CHANNEL), 0, 13};
    tWorld.OnClient(aCutEc, sizeof(aCutEc), nStart + 160u);
    const Frame aWrongChanEc = MakeCharmMove(static_cast<uint16_t>(XP_PAGES_CHANNEL + 1), 1u, 1u, 6u, 0u, 0u);
    tWorld.OnClient(aWrongChanEc.data(), static_cast<uint32_t>(aWrongChanEc.size()), nStart + 160u);
    Frame aWrongMsgEc = MakeCharmMove(static_cast<uint16_t>(XP_PAGES_CHANNEL), 1u, 1u, 6u, 0u, 0u);
    PutU16(aWrongMsgEc.data() + XP_PAGES_HEADER, 99u);
    tWorld.OnClient(aWrongMsgEc.data(), static_cast<uint32_t>(aWrongMsgEc.size()), nStart + 160u);
    const uint8_t aOddOp[4] = {0x67u, 1, 2, 3};
    tWorld.OnClient(aOddOp, sizeof(aOddOp), nStart + 160u);
    const uint8_t aUnknownOp[1] = {0xFFu};
    tWorld.OnClient(aUnknownOp, sizeof(aUnknownOp), nStart + 160u);
    Expect(aFrames.empty(), "all odd, cut, duplicate, and unknown messages ignored");

    Expect(tWorld.Step(nStart + 9960u), "still alive before wraparound timeout");
    Expect(!tWorld.Step(nStart + 10000u), "wraparound timeout ends cleanly");
    CheckAllFramesValid(aFrames, "wraparound end");
    Expect(aFrames.size() == 3 && aFrames[0][0] == 0x05u && aFrames[1][0] == 0x06u && aFrames[2][0] == 0xB0u,
           "wraparound end sequence");
}

void TestWarlockKeepsItsClass() {
    std::vector<Frame> aFrames;
    xpstub::WorldPlan tPlan;
    tPlan.nClass = 7;
    tPlan.bCharmPage = false;
    xpstub::World tWorld(tPlan, [&](const uint8_t* p, uint32_t n) { aFrames.emplace_back(p, p + n); });
    tWorld.Begin(0);
    const Frame aJoin = MakeJoin("Hexer", 7);
    tWorld.OnClient(aJoin.data(), static_cast<uint32_t>(aJoin.size()), 20);
    const uint8_t aEnter[1] = {0x6Bu};
    tWorld.OnClient(aEnter, sizeof(aEnter), 30);
    const int i59 = FindFirstOp(aFrames, 0x59u);
    const int i5B = FindFirstOp(aFrames, 0x5Bu);
    Expect(i59 >= 0 && aFrames[i59][5] == 7u, "0x59 carries class 7");
    Expect(i5B >= 0 && aFrames[i5B][7] == 7u, "0x5B carries class 7");
}

void TestOptionalMods() {
    for (const bool bOn : {false, true}) {
        std::vector<Frame> aFrames;
        xpstub::WorldPlan tPlan;
        tPlan.bCharmPage = false;
        tPlan.bDevMenu = tPlan.bVendorRefresh = tPlan.bBeltRefill = bOn;
        xpstub::World tWorld(tPlan, [&](const uint8_t* p, uint32_t n) { aFrames.emplace_back(p, p + n); });
        Expect(tWorld.Has(XP_DEVMENU_CHANNEL) == bOn && tWorld.Has(XP_BELT_REFILL_CHANNEL) == bOn, "Has follows the plan");
        Expect(!tWorld.Has(XP_PAGES_CHANNEL) && !tWorld.Has(7), "Has knows the optional mods only");

        tWorld.Begin(0);
        const Frame aAsk = {0xECu, XP_BELT_REFILL_CHANNEL, 0, 1, 0, 2};
        aFrames.clear();
        tWorld.OnClient(aAsk.data(), static_cast<uint32_t>(aAsk.size()), 10);
        Expect(aFrames.empty(), "no answer before the world");
        const Frame aJoin = MakeJoin("Modder", 1);
        tWorld.OnClient(aJoin.data(), static_cast<uint32_t>(aJoin.size()), 20);
        const uint8_t aEnter[1] = {0x6Bu};
        tWorld.OnClient(aEnter, sizeof(aEnter), 30);
        aFrames.clear();
        tWorld.OnClient(aAsk.data(), static_cast<uint32_t>(aAsk.size()), 40);
        CheckAllFramesValid(aFrames, "optional mod");
        Expect(aFrames == (bOn ? std::vector<Frame>{{0xECu, XP_BELT_REFILL_CHANNEL, 0, 2, 0, 0x81u, 0}} : std::vector<Frame>{}),
               "belt query answered when on");
    }
}

}  // namespace

int main() {
    TestLengthCheckerSelfTest();
    TestFull60sScriptWithCharmPage();
    TestClientLeaveAndNoCharmPage();
    TestOddAndCutClientMessages();
    TestOptionalMods();
    TestWarlockKeepsItsClass();
    if (g_nFailures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_nFailures);
        return 1;
    }
    std::printf("world_test: OK\n");
    return 0;
}
