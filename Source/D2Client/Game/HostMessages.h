// What a Wi-Fi game takes from its host, and a realm game from its server: every message is looked at before the original code gets it. Ours, not reconstructed.
#pragma once

#if D2_HOST_CHECKS

#include <cstdint>

namespace D2Client::GAME::HostMessages {

// The game's server is a realm's.
bool IsRealm();
// Somebody else's program sends the messages: a realm's server or a Wi-Fi host. The host's own client counts too.
bool HasForeignHost();

// With such a host: the game ends with this step, and the answer is true. Otherwise false, and the original goes on as it always did.
bool Fault(const char* szRule);
bool Stopped();
const char* StoppedBy();  // the rule, or null
// A new connection.
void Reset();

// A realm's message for one of its mods: number, channel, length, then as many bytes.
constexpr uint8_t kModMessage = 0xec;
// Gives the message at the start of these bytes to its mod, and answers its size. 0: it is cut or too long, and the fault is noted, or the game has ended.
int HandleModMessage(const uint8_t* pBytes, int nBytes);

// False: the message would halt the game or lead it out of its tables; the fault is noted.
bool Accepts(const uint8_t* pBytes);

// The message changes the player at play, whose own kept messages came before it: death, then the life that revives only the dead.
bool ComesAfterKept(const uint8_t* pBytes);

struct HostItem {
    uint32_t nFlags;
    int nMode;           // eD2ItemAnimMode
    int nX, nY;
    int nPage;           // -1 on none, or when it lies on the ground
    int nBodyLoc;
    int nClass;
};
// The rule an item's bytes break, or null: the original's readers can take them.
const char* WrongItem(const uint8_t* pStream, int nBytes, HostItem* pItem);

// A rune word's name comes as the number of any text of the game, a speech too.
bool IsName(uint16_t nText);

// Calls a handler. A halt nobody foresaw ends the game instead of the app.
void Handle(void (*pfn)(void*, void*), void* pFirst, void* pSecond);
// The same for messages kept for a unit, which the world's step hands out: the whole step ends with them.
void StepWorld(void(__stdcall* pfnStep)());

}  // namespace D2Client::GAME::HostMessages

#define D2_HOST_FAULT(szRule, ...)                       \
    if (::D2Client::GAME::HostMessages::Fault(szRule)) { \
      return __VA_ARGS__;                                \
    }
#else
#define D2_HOST_FAULT(szRule, ...)
#endif
