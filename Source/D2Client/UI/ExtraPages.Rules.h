// The charm page's messages, what fits where, and when each step of a move may be sent. No game header here.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The bytes are those of the server's "player-pages" in 0xEC: EC, channel u16, size u16, payload.
// Times are the game's own ticks of 40 ms.
#pragma once

#include "Source/D2Headers/d2_platform.h"

#if D2_BACKEND_POSIX

#include <stdint.h>
#include <string.h>

#include <array>
#include <vector>

#include "xplay/include/d2_xplay_client.h"

namespace D2Client::UI::ExtraPages::Rules {

constexpr uint8_t kMessage = 0xec;
constexpr uint16_t kChannel = XP_PAGES_CHANNEL;
constexpr int kHead = XP_PAGES_HEADER;
constexpr int kMostPayload = XP_PAGES_MAX_PAYLOAD;
constexpr uint16_t kProtocol = 1;
constexpr int kVersionBytes = 16;

constexpr uint16_t kIdMove = 2, kIdWelcome = 101, kIdMoveDone = 102, kIdLayout = 103;

enum Result : uint8_t {
    kMoved = 0,
    kSwapped = 1,
    kNotWelcome = 2,
    kUnknownPage = 3,
    kNotFound = 4,
    kOutOfBounds = 5,
    kDenied = 6,
    kTooFast = 7,
    kUnsupported = 9,
};
constexpr bool IsResult(int n) { return (n >= kMoved && n <= kTooFast) || n == kUnsupported; }
constexpr bool IsDone(uint8_t nResult) { return nResult == kMoved || nResult == kSwapped; }

struct MoveMessage {
    uint32_t nSeq = 0, nGuid = 0;
    uint8_t nPage = 0, nX = 0, nY = 0;
};
constexpr int kMoveBytes = kHead + 13;

inline std::array<uint8_t, kMoveBytes> WriteMove(const MoveMessage& t) {
    std::array<uint8_t, kMoveBytes> a = {kMessage, (uint8_t)kChannel, 0, kMoveBytes - kHead, 0, (uint8_t)kIdMove, 0};
    for (int i = 0; i < 4; i++) {
        a[7 + i] = (uint8_t)(t.nSeq >> 8 * i);
        a[11 + i] = (uint8_t)(t.nGuid >> 8 * i);
    }
    a[15] = t.nPage, a[16] = t.nX, a[17] = t.nY;
    return a;
}

// Never reads past the end: what isn't there is 0, and the whole message is then broken.
class Reader {
public:
    Reader(const uint8_t* p, int n) : m_p(p), m_n(n) {}
    uint32_t Read(int nBytes) {
        if (nBytes > m_n) {
            m_bCut = true;
            m_n = 0;
            return 0;
        }
        uint32_t n = 0;
        for (int i = 0; i < nBytes; i++) {
            n |= (uint32_t)m_p[i] << 8 * i;
        }
        m_p += nBytes, m_n -= nBytes;
        return n;
    }
    void Skip(int nBytes) {
        m_bCut |= nBytes > m_n;
        nBytes = nBytes > m_n ? m_n : nBytes;
        m_p += nBytes, m_n -= nBytes;
    }
    // Printable, and its end inside the field.
    bool Version() {
        bool bEnds = false, bGood = m_n >= kVersionBytes;
        for (int i = 0; i < kVersionBytes && bGood && !bEnds; i++) {
            bEnds = !m_p[i];
            bGood = bEnds || (m_p[i] >= 0x20 && m_p[i] < 0x7f);
        }
        Skip(kVersionBytes);
        return bGood && bEnds;
    }
    bool IsWhole() const { return !m_bCut && !m_n; }
    bool IsCut() const { return m_bCut; }

private:
    const uint8_t* m_p;
    int m_n;
    bool m_bCut = false;
};

// What the server has told about its pages since the connection began.
class Session {
public:
    // One payload of Welcome or Layout. Null when it was good, else what is wrong with it: then there is no page until the next Welcome.
    const char* Take(const uint8_t* p, int n) {
        Reader t(p, n);
        const char* szWrong = t.Read(2) == kIdWelcome ? Welcome(t) : Layout(t);
        if (szWrong) {
            m_szWhyNot = szWrong;
            m_nFrames = m_nNext = 0;
        }
        return szWrong;
    }
    // Page 6 is there, whole, as this client knows it.
    bool IsReady() const { return !m_szWhyNot; }
    const char* WhyNot() const { return m_szWhyNot; }
    // No layout is on its way.
    bool IsSettled() const { return m_nNext == m_nFrames; }

private:
    const char* Welcome(Reader& t) {
        const uint32_t nProtocol = t.Read(2), nVerdict = t.Read(1), nFrames = t.Read(1);
        const bool bVersion = t.Version();
        *this = Session();
        if (!t.IsWhole() || !bVersion) {
            return "a broken Welcome";
        }
        if (nProtocol != kProtocol || nVerdict) {
            return "the server has refused";
        }
        m_nFrames = (int)nFrames;
        m_szWhyNot = nFrames ? "the layout is not whole yet" : "the server has no pages";
        return nullptr;
    }
    const char* Layout(Reader& t) {
        const int nIndex = (int)t.Read(1), nTotal = (int)t.Read(1), nCount = (int)t.Read(1);
        if (t.IsCut() || !m_nFrames || nTotal != m_nFrames || nIndex != m_nNext) {
            return "a layout out of its order";
        }
        for (int i = 0; i < nCount && !t.IsCut(); i++) {
            const int nPage = (int)t.Read(1), nColumns = (int)t.Read(1), nRows = (int)t.Read(1);
            t.Skip((int)t.Read(1));
            const int nRects = (int)t.Read(1);
            uint32_t nRect = 0;
            for (int k = 0; k < nRects; k++) {
                nRect = t.Read(4);
            }
            if (t.IsCut()) {
                break;
            }
            if (m_aSeen[nPage]) {
                return "a page twice";
            }
            m_aSeen[nPage] = true;
            if (nPage == 6) {
                m_bPage = nColumns == 16 && nRows == 16 && nRects == 1 && nRect == (10u << 16 | 6u << 24);
                m_szPage = m_bPage ? nullptr : "the charm page has another size";
            }
        }
        if (!t.IsWhole()) {
            return "a broken layout";
        }
        if (++m_nNext == m_nFrames) {
            m_szWhyNot = m_szPage;
        }
        return nullptr;
    }

    const char* m_szWhyNot = "no Welcome yet";
    const char* m_szPage = "the server has no charm page";
    int m_nFrames = 0, m_nNext = 0;
    bool m_bPage = false;
    std::array<bool, 256> m_aSeen = {};
};

struct Square {
    int nX = 0, nY = 0;
};

// The squares of one page that are taken, by items or by moves on their way.
class Board {
public:
    Board(int nColumns, int nRows) : m_nColumns(nColumns), m_nRows(nRows), m_aTaken((size_t)(nColumns * nRows)) {}
    void Take(int nX, int nY, int nWidth, int nHeight) {
        for (int y = nY < 0 ? 0 : nY; y < nY + nHeight && y < m_nRows; y++) {
            for (int x = nX < 0 ? 0 : nX; x < nX + nWidth && x < m_nColumns; x++) {
                m_aTaken[(size_t)(y * m_nColumns + x)] = true;
            }
        }
    }
    bool IsFree(int nX, int nY, int nWidth, int nHeight) const {
        if (nX < 0 || nY < 0 || nWidth <= 0 || nHeight <= 0 || nX + nWidth > m_nColumns || nY + nHeight > m_nRows) {
            return false;
        }
        for (int i = 0; i < nWidth * nHeight; i++) {
            if (m_aTaken[(size_t)((nY + i / nWidth) * m_nColumns + nX + i % nWidth)]) {
                return false;
            }
        }
        return true;
    }
    // From the top, then from the left.
    bool FindRoom(int nWidth, int nHeight, Square* pt) const {
        for (int y = 0; y < m_nRows; y++) {
            for (int x = 0; x < m_nColumns; x++) {
                if (IsFree(x, y, nWidth, nHeight)) {
                    *pt = {x, y};
                    return true;
                }
            }
        }
        return false;
    }

private:
    int m_nColumns, m_nRows;
    std::vector<bool> m_aTaken;
};

// How often a Move may go out: the server lets 8 through at once and 8 a second, and this stays under it.
class Pace {
public:
    static constexpr int kAtOnce = 7, kPerSecond = 7, kTicksPerSecond = 25;
    bool May(uint32_t nTick) {
        const uint32_t nPassed = m_bRuns && nTick > m_nTick ? nTick - m_nTick : 0;
        m_nTick = nTick;
        m_bRuns = true;
        const uint32_t nFull = kAtOnce * kTicksPerSecond;
        m_nLeft = nPassed >= nFull || m_nLeft + nPassed * kPerSecond > nFull ? nFull : m_nLeft + nPassed * kPerSecond;
        return m_nLeft >= kTicksPerSecond;
    }
    void Sent() { m_nLeft -= m_nLeft >= kTicksPerSecond ? kTicksPerSecond : m_nLeft; }

private:
    uint32_t m_nLeft = kAtOnce * kTicksPerSecond, m_nTick = 0;
    bool m_bRuns = false;
};

constexpr uint32_t kLimitTicks = 50;  // for an answer, and the way there and back comes on top

// Where an item lies; nPage -1: in no page.
struct Spot {
    int nPage = -1, nX = 0, nY = 0;
    bool operator==(const Spot& t) const { return nPage == t.nPage && nX == t.nX && nY == t.nY; }
};

struct OpenMove {
    MoveMessage t;
    int nWidth = 1, nHeight = 1;
    uint32_t nSince = 0;
    Spot tFrom;
    bool bDone = false;  // the server has said yes
};

// The Moves that have no answer yet. One that gets none is forgotten: the item is where its own messages put it.
class OpenMoves {
public:
    static constexpr int kMost = 64;
    bool HasRoom() const { return m_a.size() < kMost; }
    // Its number. Only with room.
    uint32_t Add(uint32_t nGuid, int nPage, Square tTo, int nWidth, int nHeight, uint32_t nTick, Spot tFrom = {}) {
        m_nLast = m_nLast == UINT32_MAX ? 1 : m_nLast + 1;
        m_a.push_back({{m_nLast, nGuid, (uint8_t)nPage, (uint8_t)tTo.nX, (uint8_t)tTo.nY}, nWidth, nHeight, nTick, tFrom});
        return m_nLast;
    }
    // False for an answer to none of them.
    bool Answered(uint32_t nSeq, uint32_t nGuid) {
        for (size_t i = 0; i < m_a.size(); i++) {
            if (m_a[i].t.nSeq == nSeq && m_a[i].t.nGuid == nGuid) {
                m_a.erase(m_a.begin() + (ptrdiff_t)i);
                return true;
            }
        }
        return false;
    }
    // The server's yes. It comes after the item's own message; should it come first, the item stays blocked until that is here, else it could be sent twice.
    // False as above.
    bool Done(uint32_t nSeq, uint32_t nGuid, Spot tNow) {
        for (OpenMove& t : m_a) {
            if (t.t.nSeq == nSeq && t.t.nGuid == nGuid && t.tFrom == tNow) {
                t.bDone = true;
                return true;
            }
        }
        return Answered(nSeq, nGuid);
    }
    // Every frame. fnNow: where an item lies now.
    template <class Fn>
    void Arrived(Fn fnNow) {
        for (size_t i = m_a.size(); i-- > 0;) {
            if (m_a[i].bDone && !(fnNow(m_a[i].t.nGuid) == m_a[i].tFrom)) {
                m_a.erase(m_a.begin() + (ptrdiff_t)i);
            }
        }
    }
    void Step(uint32_t nTick, uint32_t nLagTicks) {
        for (size_t i = m_a.size(); i-- > 0;) {
            if (nTick < m_a[i].nSince || nTick - m_a[i].nSince >= kLimitTicks + nLagTicks) {
                m_a.erase(m_a.begin() + (ptrdiff_t)i);
            }
        }
    }
    bool Has(uint32_t nGuid) const {
        for (const OpenMove& t : m_a) {
            if (t.t.nGuid == nGuid) {
                return true;
            }
        }
        return false;
    }
    void TakeSquares(int nPage, Board* p) const {
        for (const OpenMove& t : m_a) {
            if (t.t.nPage == nPage) {
                p->Take(t.t.nX, t.t.nY, t.nWidth, t.nHeight);
            }
        }
    }
    int Count() const { return (int)m_a.size(); }

private:
    std::vector<OpenMove> m_a;
    uint32_t m_nLast = 0;
};

enum Lies : uint8_t {
    kOnPointer,
    kInBag,
    kOnPage,
    kElsewhere,  // or nowhere
};

enum HopStep : uint8_t {
    kHopIdle,
    kHopWait,
    kHopSendMove,  // to the page; Moved once it is sent
    kHopSendLift,  // out of the bag; Lifted once it is sent
    kHopDone,
    kHopLeft,  // the player has closed the inventory before the charm was lifted: it stays in the bag
    kHopOver,  // refused, too late or no longer possible: the item is where its own messages put it
};

// Between the pointer and the page the server knows no way but through the bag. Each command goes out when the item's own message
// has shown the last one done, and nothing is sent twice.
class Hop {
public:
    // 0x18 to the bag has gone out, the page comes next.
    void ToPage(uint32_t nTick) { Enter(kPlacing, nTick); }
    // A Move to the bag has gone out, the lift comes next.
    void ToPointer(uint32_t nTick) { Enter(kFetching, nTick); }
    // 0x1F has gone out: one command, and the only one that needs no place in the bag.
    void ToSwap(uint32_t nTick) { Enter(kSwapping, nTick); }
    void Moved(uint32_t nTick) { Enter(kMoving, nTick); }
    void Lifted(uint32_t nTick) { Enter(kLifting, nTick); }
    // The server's no to the Move of this item.
    void Refused() { m_bRefused = m_eState == kFetching || m_eState == kMoving; }
    void End() { m_eState = kIdle; }
    bool IsIdle() const { return m_eState == kIdle; }

    // Every frame. bMay: alive, with nothing open that holds the inventory. bShown: the player sees the page. bOther: another item is on the pointer.
    // Without bShown nothing is lifted any more. A charm that is put down goes on: it is off the pointer, and only its place is still to come.
    HopStep Step(bool bMay, bool bShown, Lies eLies, bool bOther, uint32_t nTick, uint32_t nLagTicks) {
        if (m_eState == kIdle) {
            return kHopIdle;
        }
        const bool bLate = nTick < m_nSince || nTick - m_nSince >= kLimitTicks + nLagTicks;
        if (((m_eState == kMoving || m_eState == kSwapping) && eLies == kOnPage) || (m_eState == kLifting && eLies == kOnPointer)) {
            return Finish(kHopDone);
        }
        // In a swap the other item may come to the pointer before this one has left it.
        if (!bMay || (bOther && m_eState != kSwapping) || m_bRefused || bLate || eLies == kElsewhere) {
            return Finish(kHopOver);
        }
        if (m_eState == kFetching && !bShown) {
            return Finish(kHopLeft);
        }
        switch (m_eState) {
            case kPlacing:
                return eLies == kInBag ? kHopSendMove : eLies == kOnPointer ? kHopWait : Finish(kHopOver);
            case kFetching:
                return eLies == kInBag ? kHopSendLift : eLies == kOnPage ? kHopWait : Finish(kHopOver);
            case kMoving:
            case kLifting:
                return eLies == kInBag ? kHopWait : Finish(kHopOver);
            case kSwapping:
                return eLies == kOnPointer ? kHopWait : Finish(kHopOver);
            case kIdle:
                break;
        }
        return kHopIdle;
    }

private:
    enum State : uint8_t { kIdle, kPlacing, kMoving, kFetching, kLifting, kSwapping };

    void Enter(State eState, uint32_t nTick) {
        m_eState = eState;
        m_nSince = nTick;
        m_bRefused = false;
    }
    HopStep Finish(HopStep eStep) {
        End();
        return eStep;
    }

    State m_eState = kIdle;
    bool m_bRefused = false;
    uint32_t m_nSince = 0;
};

}  // namespace D2Client::UI::ExtraPages::Rules

#endif  // D2_BACKEND_POSIX
