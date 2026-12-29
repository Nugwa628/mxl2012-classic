// A game on the realm: XP_CHANNEL_GAME of the realm library where Client.cpp and Server.cpp have a socket. Ours, not reconstructed.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "Source/D2Headers/d2_platform.h"

#include <cstdint>

namespace D2Net::SRC::RealmGame {

// Why the last game ended. It stays until the next connection of any kind; no reason (0) while a game runs and after one the player left.
struct End {
    int32_t nReason;   // XP_REASON_*
    uint32_t nDetail;
    uint32_t nGame;    // another number for each connection
};

}  // namespace D2Net::SRC::RealmGame

#if D2_HOST_CHECKS

#include <atomic>

#include "xplay/include/d2_xplay_client.h"

namespace D2Net::SRC::RealmGame {

inline std::atomic<bool> gbOurs{false}, gbOpen{false};  // written by RealmGame.cpp alone

// The connection from ConnectToServer to ShutdownConnection goes over the realm. RealmLink is asked once, at its start.
inline bool IsOurs() { return gbOurs.load(std::memory_order_acquire); }
// The channel was opened: what a socket other than -1 says elsewhere.
inline bool IsOpen() { return gbOpen.load(std::memory_order_acquire); }

End GetEnd();

// The game is over for this reason, unless there is one already: the connection counts as gone and the server is let go.
void Finish(int32_t nReason, uint32_t nDetail = 0);
// The same for something broken; the rule's name goes into the log.
void Fault(const char* szRule);
// The server has said goodbye in the game's own way. The channel's end may still bring a better reason.
void NoteGoodbye();

// ---- for Client.cpp ----

struct Frame {
    uint32_t nSize;
    uint8_t aBytes[XP_MAX_GAME_FRAME];
};
// The rule a frame breaks, or null: the two queues and those who read them can take it. bStarted: AF 00 has come before.
const char* WrongFrame(const uint8_t* pBytes, uint32_t nBytes, bool bStarted);

// Whether the library has all the tables of the game that comes next; if not, its channel isn't opened: the library would still
// have the last game's. Before each connection.
void NoteTables(bool bSent);

void Begin();  // a new connection; from here on IsOurs() is right
void Open();   // on the connecting thread: returns once the channel is open or has ended, or Close was called
// On the reading thread, until the end. pfnQueue takes frames in their order; false: too many wait.
void Read(bool (*pfnQueue)(const Frame* pFrames, int nFrames));
// The number of bytes taken, 0 for none.
uint32_t Send(const uint8_t* pBytes, uint32_t nBytes);
void Close();   // both threads end soon; join them
void Closed();  // they have ended

}  // namespace D2Net::SRC::RealmGame

#else

namespace D2Net::SRC::RealmGame {

inline bool IsOurs() { return false; }
inline bool IsOpen() { return false; }
inline End GetEnd() { return {}; }

}  // namespace D2Net::SRC::RealmGame

#endif  // D2_HOST_CHECKS
