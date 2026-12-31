// The scripted library's chat server and realm: heroes and games that live as long as the program.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "xplay/stub/script.h"

namespace xpstub {

struct Hero {
    std::string sName;
    uint8_t nClass;  // 7: Warlock, only in D2R
    uint8_t nLevel;
    uint16_t nFlags;
};

class Realm {
public:
    using Emit = std::function<void(const uint8_t* pBytes, uint32_t nBytes)>;

    Realm();
    void SignIn(const std::string& sAccount);
    // As of the last sign-in: D2_XPLAY_STUB_CLASS7=1 lets the player create and choose a Warlock.
    bool Class7() const { return m_bClass7; }
    // The realm channel is new: no hero is chosen.
    void Begin();
    // Whole messages as xp_send takes them.
    void OnBnet(const uint8_t* pBytes, uint32_t nBytes, const Emit& fnEmit);
    void OnRealm(const uint8_t* pBytes, uint32_t nBytes, const Script& tScript, const Emit& fnEmit);
    // The hero of the last good join, once.
    std::optional<Hero> TakeJoined();

private:
    struct Game {
        std::string sName, sPassword, sText;
        uint32_t nDifficulty;
    };
    Hero* FindHero(const std::string& sName);
    Game* FindGame(const std::string& sName);

    std::string m_sAccount;
    std::vector<Hero> m_atHeroes;
    std::vector<Game> m_atGames;
    std::optional<Hero> m_tChosen, m_tJoined;
    uint16_t m_nToken = 0;
    bool m_bClass7 = false;
};

}  // namespace xpstub
