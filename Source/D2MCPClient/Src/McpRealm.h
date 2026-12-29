// The realm's characters and games in place of the MCP socket: xplay/include/d2_xplay_client.h, XP_CHANNEL_REALM. Ours, not reconstructed.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include "Source/D2Headers/d2_platform.h"
#include "Source/D2Net/Src/RealmLink.h"

struct D2BNetClientCallbacksStrc;

namespace D2MCPClient::McpRealm {

using pfnLogonCancelled = BOOL(__stdcall*)();
// Main thread: SID_LOGONREALMEX and its answer; without the realm it is asked once. pfnCancelled: of the window that waits, or null without one.
uint32_t* LogonRealm(D2BNetClientCallbacksStrc* pBnet, char* szRealm, pfnLogonCancelled pfnCancelled);

#if D2_BACKEND_POSIX

enum class Verdict { Use, Drop, Broken };

// XP_REASON_* of a connection that ended by itself, else 0. It stays until the next connection, also after FreeMCP.
int32_t EndReason(uint32_t* pnDetail = nullptr);
// Main thread, without a connection: the reason belongs to a session that is over.
void Forget();

// Main thread, before the connection's thread starts and to end it: Close, then wait for the thread, then Closed.
void Begin();
void Close();
void Closed();
// The connection's thread: opens the channel, says who we are and waits for the answer. Its result is D2GSJoinResult.
uint32_t Connect(uint32_t* pState);

bool IsConnected();
// Main thread: at most one frame. False without a connection.
bool ReadOne();
// The size, or below 0.
int32_t Send(const char* pFrame, uint32_t nSize);
Verdict CheckFrame(uint8_t* pFrame, uint32_t* pnSize);

#else

inline void Forget() {}
inline void Begin() {}
inline void Close() {}
inline void Closed() {}
inline uint32_t Connect(uint32_t*) { return 0; }
inline bool IsConnected() { return false; }
inline bool ReadOne() { return false; }
inline int32_t Send(const char*, uint32_t) { return -1; }

#endif  // D2_BACKEND_POSIX

}  // namespace D2MCPClient::McpRealm
