// SPDX-License-Identifier: AGPL-3.0-or-later
#include "xplay/stub/realm.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace xpstub {
namespace {

constexpr char kRealm[] = "Stub";
constexpr uint8_t kWarlock = 7;
constexpr uint16_t kHardcore = 0x04, kExpansion = 0x20, kLadder = 0x40;

// Results of the realm's answers.
enum : uint32_t {
    kOk = 0,
    kCharExists = 0x14,
    kCharBadName = 0x15,
    kGameBadName = 0x1e,
    kGameExists = 0x1f,
    kWrongPassword = 0x29,
    kNoSuchGame = 0x2a,
    kNoSuchHero = 0x46,
    kNoSuchHeroToDelete = 0x49,
    kLogonFailed = 0x7a,
    kExpansionAlready = 0x7c,
};

struct Out {
    std::vector<uint8_t> a;
    Out& U8(uint32_t n) { a.push_back((uint8_t)n); return *this; }
    Out& U16(uint32_t n) { return U8(n).U8(n >> 8); }
    Out& U32(uint32_t n) { return U16(n).U16(n >> 16); }
    Out& Text(const std::string& s) { a.insert(a.end(), s.begin(), s.end()); return U8(0); }
};

// Reads past the end give 0 and make bGood false.
struct In {
    const uint8_t* p;
    uint32_t n;
    bool bGood = true;
    uint32_t U8() {
        if (!n) return bGood = false, 0;
        --n;
        return *p++;
    }
    uint32_t U16() { uint32_t a = U8(); return a | U8() << 8; }
    uint32_t U32() { uint32_t a = U16(); return a | U16() << 16; }
    std::string Text() {
        std::string s;
        while (uint32_t c = U8()) s += (char)c;
        return s;
    }
};

bool Same(const std::string& a, const std::string& b) {
    auto Low = [](char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return Low(x) == Low(y); });
}

bool HeroName(const std::string& s) {
    auto Letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    size_t nMarks = 0;
    for (char c : s) {
        if (c == '-' || c == '_') ++nMarks;
        else if (!Letter(c)) return false;
    }
    return s.size() >= 2 && s.size() <= 15 && nMarks <= 1 && Letter(s.front()) && Letter(s.back());
}

// What the character screen draws a hero from; no zero byte inside.
std::string Looks(const Hero& t, size_t nHeroes) {
    std::string s;
    auto U14 = [&](uint32_t n) { s += (char)(0x80 | (n & 0x7f)); s += (char)(0x80 | (n >> 7 & 0x7f)); };
    U14((uint32_t)nHeroes);
    s.append(11, '\xff');
    s += (char)(t.nClass + 1);
    s.append(11, '\xff');
    s += (char)t.nLevel;
    U14(t.nFlags);
    U14(0);
    s += t.nFlags & kLadder ? '\x01' : '\xff';
    s.append(2, '\xff');
    return s;
}

void Bnet(uint8_t nId, Out t, const Realm::Emit& fnEmit) {
    Out tFrame;
    tFrame.U8(0xff).U8(nId).U16((uint32_t)t.a.size() + 4);
    tFrame.a.insert(tFrame.a.end(), t.a.begin(), t.a.end());
    fnEmit(tFrame.a.data(), (uint32_t)tFrame.a.size());
}

void Chat(uint32_t nEvent, const std::string& sWho, const std::string& sText, const Realm::Emit& fnEmit) {
    Bnet(0x0f, Out().U32(nEvent).U32(0).U32(0).U32(0).U32(0).U32(0).Text(sWho).Text(sText), fnEmit);
}

}  // namespace

Realm::Realm()
    : m_atHeroes{{"Stubby", 1, 30, kExpansion},
                 {"Novice", 0, 1, kExpansion},
                 {"Hardy", 4, 85, kExpansion | kHardcore},
                 {"Hexer", kWarlock, 42, kExpansion}},
      m_atGames{{"stub", "", "", 0}, {"locked", "key", "with a password", 0x2000}} {}

void Realm::SignIn(const std::string& sAccount) {
    m_sAccount = sAccount;
    const char* sz = getenv("D2_XPLAY_STUB_CLASS7");
    m_bClass7 = sz && !strcmp(sz, "1");
}

void Realm::Begin() {
    m_tChosen.reset();
}

Hero* Realm::FindHero(const std::string& sName) {
    for (Hero& t : m_atHeroes) {
        if (Same(t.sName, sName)) return &t;
    }
    return nullptr;
}

Realm::Game* Realm::FindGame(const std::string& sName) {
    for (Game& t : m_atGames) {
        if (Same(t.sName, sName)) return &t;
    }
    return nullptr;
}

std::optional<Hero> Realm::TakeJoined() {
    std::optional<Hero> t;
    t.swap(m_tJoined);
    return t;
}

void Realm::OnBnet(const uint8_t* pBytes, uint32_t nBytes, const Emit& fnEmit) {
    In t{pBytes + 4, nBytes - 4};
    switch (pBytes[1]) {
    case 0x0a:
        Bnet(0x0a, Out().Text(m_sAccount).Text("PX2D").Text(m_sAccount), fnEmit);
        break;
    case 0x0b:
        Bnet(0x0b, Out().Text("Diablo II").U8(0), fnEmit);
        break;
    case 0x0c: {
        t.U32();
        std::string sChannel = t.Text();
        Chat(7, m_sAccount, sChannel.empty() ? "Diablo II" : sChannel, fnEmit);
        Chat(1, m_sAccount, "PX2D", fnEmit);
        break;
    }
    case 0x0e:
        Chat(0x12, m_sAccount, "stub: " + t.Text().substr(0, 200), fnEmit);
        break;
    case 0x33: {
        uint32_t nRequest = t.U32(), nUnknown = t.U32();
        Bnet(0x33, Out().U32(nRequest).U32(nUnknown).U32(0).U32(0).Text(t.Text()), fnEmit);
        break;
    }
    case 0x3e: {
        Out o;
        o.U32(1).U32(0).U32(1).U32(0);
        o.U8(198).U8(18).U8(0).U8(1).U8(6113 >> 8).U8(6113 & 0xff).U16(0);
        for (int i = 0; i < 12; ++i) o.U32(0);
        Bnet(0x3e, o.Text(m_sAccount), fnEmit);
        break;
    }
    case 0x40:
        Bnet(0x40, Out().U32(0).U32(1).U32(1).Text(kRealm).Text("Scripted realm"), fnEmit);
        break;
    case 0x46:
        Bnet(0x46, Out().U8(0).U32(0).U32(0).U32(0), fnEmit);
        break;
    }
}

void Realm::OnRealm(const uint8_t* pBytes, uint32_t nBytes, const Script& tScript, const Emit& fnEmit) {
    In t{pBytes + 1, nBytes - 1};
    const uint8_t nId = pBytes[0];
    auto itScripted = tScript.tResults.find(nId);
    const uint32_t nScripted = itScripted == tScript.tResults.end() ? 0 : itScripted->second;
    // The script's result, else the rule's.
    auto Result = [&](uint32_t n) { return nScripted ? nScripted : t.bGood ? n : (uint32_t)kLogonFailed; };
    auto Send = [&](const Out& o) { fnEmit(o.a.data(), (uint32_t)o.a.size()); };
    Out o;
    o.U8(nId);
    switch (nId) {
    case 0x01:
        Send(o.U32(Result(kOk)));
        break;
    case 0x02: {
        uint32_t nClass = t.U32(), nFlags = t.U16();
        std::string sName = t.Text();
        uint32_t n = Result(!HeroName(sName) || nClass > kWarlock || (nClass == kWarlock && !m_bClass7) ? kCharBadName
                            : FindHero(sName) || m_atHeroes.size() >= 8 ? kCharExists : kOk);
        if (n == kOk) m_atHeroes.push_back({sName, (uint8_t)nClass, 1, (uint16_t)(nFlags & (kHardcore | kExpansion | kLadder))});
        Send(o.U32(n));
        break;
    }
    case 0x03: {
        uint32_t nRequest = t.U16(), nDifficulty = t.U32();
        t.U8(), t.U8(), t.U8();
        Game tGame;
        tGame.sName = t.Text();
        tGame.sPassword = t.Text();
        tGame.sText = t.Text().substr(0, 31);
        tGame.nDifficulty = nDifficulty & 0x3000;
        uint32_t n = Result(tGame.sName.empty() || tGame.sName.size() > 15 ? kGameBadName : FindGame(tGame.sName) ? kGameExists : kOk);
        if (n == kOk) {
            if (m_atGames.size() >= 20) m_atGames.erase(m_atGames.begin() + 2);
            m_atGames.push_back(tGame);
        }
        Send(o.U16(nRequest).U16(n == kOk ? ++m_nToken : 0).U16(0).U32(n));
        break;
    }
    case 0x04: {
        uint32_t nRequest = t.U16();
        std::string sGame = t.Text(), sPassword = t.Text();
        const Game* pGame = FindGame(sGame);
        uint32_t n = Result(!pGame ? kNoSuchGame : !m_tChosen ? kLogonFailed : pGame->sPassword != sPassword ? kWrongPassword : kOk);
        o.U16(nRequest).U16(n == kOk ? ++m_nToken : 0).U16(0);
        // An address that nobody dials; the engine only wants it not to be 0.
        if (n == kOk) o.U8(198).U8(18).U8(0).U8(1).U32(0x53545542);
        else o.U32(0).U32(0);
        if (n == kOk) m_tJoined = m_tChosen;
        else m_tJoined.reset();
        Send(o.U32(n));
        break;
    }
    case 0x05: {
        uint32_t nRequest = t.U16();
        t.U32();
        std::string sSearch = t.Text();
        uint32_t nIndex = 1;
        for (const Game& tGame : m_atGames) {
            if (tGame.sName.find(sSearch) == tGame.sName.npos) continue;
            Send(Out().U8(nId).U16(nRequest).U32(nIndex++).U8(1).U32(0x00000004 | tGame.nDifficulty).Text(tGame.sName).Text(tGame.sText));
        }
        Send(o.U16(nRequest).U32(0).U8(0).U32(0xfffffffe));
        break;
    }
    case 0x06: {
        uint32_t nRequest = t.U16();
        const Game* pGame = FindGame(t.Text());
        o.U16(nRequest);
        if (!pGame) {
            Send(o.U32(0xffffffff).U32(0).U32(0));
            break;
        }
        o.U32(0x00000004 | pGame->nDifficulty).U32(60).U8(1).U8(0xff).U8(8).U8(1);
        for (int i = 0; i < 16; ++i) o.U8(i ? 0 : 3);
        for (int i = 0; i < 16; ++i) o.U8(i ? 0 : 50);
        Send(o.Text(pGame->sText).Text("Somebody"));
        break;
    }
    case 0x07: {
        const Hero* pHero = FindHero(t.Text());
        uint32_t n = Result(!pHero ? kNoSuchHero : pHero->nClass == kWarlock && !m_bClass7 ? kLogonFailed : kOk);
        if (n == kOk && pHero) m_tChosen = *pHero;
        else m_tChosen.reset();
        Send(o.U32(n));
        break;
    }
    case 0x0a: {
        uint32_t nRequest = t.U16();
        const Hero* pHero = FindHero(t.Text());
        uint32_t n = Result(pHero ? kOk : kNoSuchHeroToDelete);
        if (n == kOk && pHero) m_atHeroes.erase(m_atHeroes.begin() + (pHero - m_atHeroes.data()));
        Send(o.U16(nRequest).U32(n));
        break;
    }
    case 0x11:
        Send(o.U8(t.U8()).U16(0).U16(0).U16(0));
        break;
    case 0x12:
        Send(o.U8(0).Text("A scripted realm: nothing here is real."));
        break;
    case 0x18: {
        Hero* pHero = FindHero(t.Text());
        uint32_t n = Result(!pHero ? kNoSuchHero : pHero->nFlags & kExpansion ? kExpansionAlready : kOk);
        if (n == kOk && pHero) pHero->nFlags |= kExpansion;
        Send(o.U32(n));
        break;
    }
    case 0x19: {
        uint32_t nAsked = t.U32(), nSent = std::min<uint32_t>(nAsked, (uint32_t)m_atHeroes.size());
        o.U16(std::min<uint32_t>(nAsked, 255)).U32((uint32_t)m_atHeroes.size()).U16(nSent);
        for (uint32_t i = 0; i < nSent; ++i) o.U32(0xffffffff).Text(m_atHeroes[i].sName).Text(Looks(m_atHeroes[i], m_atHeroes.size()));
        Send(o);
        break;
    }
    }
}

}  // namespace xpstub
