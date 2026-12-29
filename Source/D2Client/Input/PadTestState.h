// SPDX-License-Identifier: AGPL-3.0-or-later

// The snapshot of the `realmstate` test step as JSON (PadTestCall.cpp reads the game, this writes it). No game header. Ours, not reconstructed.
#pragma once

#include <stdint.h>
#include <stdio.h>
#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include <atomic>
#endif

#include <string>
#include <vector>

#include "Source/D2Client/UI/ExtraPages.View.h"

namespace D2Client::Input::TestHooks {

enum Tab { kTabClosed, kTabGrid, kTabBonuses };

struct StateItem {
    int nId = 0;
    std::string sCode;
    int nX = 0, nY = 0, nW = 1, nH = 1, nQuality = 0;
    bool bCounting = false;
};
struct GroundItem {
    int nId;
    std::string sCode;
    int nX, nY;
    bool bTargetable;
};
struct OtherPlayer {
    int nId;
    std::string sName;
    int nX, nY, nArea;
};
struct RealmState {
    bool bInGame = false, bRealmActive = false, bPageReady = false, bPageShown = false, bByCharm = false, bCursor = false;
    std::string sPlayerName;
    int nArea = 0, nX = 0, nY = 0;
    Tab eTab = kTabClosed;
    std::vector<StateItem> aPageItems;  // all of page 6: only those in the 10x6 are written
    std::vector<StateItem> aBag;
    std::vector<std::string> aSum, aByCharm;  // UTF-8
    StateItem tCursor;
    std::vector<GroundItem> aGround;
    std::vector<OtherPlayer> aPlayers;
};

inline std::string Utf8(const char16_t* wsz) {
    std::string s;
    while (*wsz) {
        uint32_t n = *wsz++;
        if (n >= 0xd800 && n < 0xdc00 && *wsz >= 0xdc00 && *wsz < 0xe000) {
            n = 0x10000 + ((n - 0xd800) << 10) + (*wsz++ - 0xdc00);
        } else if (n >= 0xd800 && n < 0xe000) {
            n = 0xfffd;
        }
        const int nMore = n < 0x80 ? 0 : n < 0x800 ? 1 : n < 0x10000 ? 2 : 3;
        static const uint8_t kLead[] = {0, 0xc0, 0xe0, 0xf0};
        s += static_cast<char>(kLead[nMore] | (n >> (6 * nMore)));
        for (int i = nMore - 1; i >= 0; i--) {
            s += static_cast<char>(0x80 | ((n >> (6 * i)) & 0x3f));
        }
    }
    return s;
}

// bBytes: the game's 8-bit text (a name), where a high byte is one character; otherwise s is UTF-8 already.
inline std::string Quote(const std::string& s, bool bBytes = false) {
    std::string t = "\"";
    for (const char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            t += '\\';
            t += c;
        } else if (u < 0x20 || (bBytes && u >= 0x7f)) {
            char a[8];
            snprintf(a, sizeof(a), "\\u%04x", u);
            t += a;
        } else {
            t += c;
        }
    }
    return t + "\"";
}

inline const char* Bool(bool b) { return b ? "true" : "false"; }

template <class T, class Fn>
std::string List(const std::vector<T>& a, Fn fn) {
    std::string s = "[";
    for (const T& t : a) {
        const std::string sOne = fn(t);
        if (!sOne.empty()) {
            s += (s.size() > 1 ? "," : "") + sOne;
        }
    }
    return s + "]";
}

inline std::string Place(int nX, int nY) { return ",\"x\":" + std::to_string(nX) + ",\"y\":" + std::to_string(nY); }

inline std::string Head(const StateItem& t) { return "{\"id\":" + std::to_string(t.nId) + ",\"code\":" + Quote(t.sCode, true); }

inline std::string Sized(const StateItem& t) {
    return Head(t) + Place(t.nX, t.nY) + ",\"w\":" + std::to_string(t.nW) + ",\"h\":" + std::to_string(t.nH) + ",\"quality\":" + std::to_string(t.nQuality);
}

inline std::string FormatRealmState(const RealmState& t) {
    static const char* const kTabs[] = {"closed", "grid", "bonuses"};
    const auto Line = [](const std::string& s) { return Quote(s); };
    std::string s = std::string("{\"in_game\":") + Bool(t.bInGame) + ",\"realm_active\":" + Bool(t.bRealmActive) +
                    ",\"player_name\":" + Quote(t.sPlayerName, true) + ",\"area\":" + std::to_string(t.nArea) + Place(t.nX, t.nY);
    s += std::string(",\"page6_ready\":") + Bool(t.bPageReady) + ",\"page6_shown\":" + Bool(t.bPageShown) + ",\"page6_tab\":\"" + kTabs[t.eTab] +
         "\",\"page6_by_charm\":" + Bool(t.bByCharm);
    s += ",\"page6_visible_items\":" + List(t.aPageItems, [](const StateItem& i) {
             return UI::ExtraPages::IsInsideCharmGrid(i.nX, i.nY, i.nW, i.nH) ? Sized(i) + ",\"counting\":" + Bool(i.bCounting) + "}" : std::string();
         });
    s += ",\"page6_bonuses_sum\":" + List(t.aSum, Line) + ",\"page6_bonuses_by_charm\":" + List(t.aByCharm, Line);
    s += ",\"bag_items\":" + List(t.aBag, [](const StateItem& i) { return Sized(i) + "}"; });
    s += ",\"cursor_item\":" + (t.bCursor ? Head(t.tCursor) + ",\"quality\":" + std::to_string(t.tCursor.nQuality) + "}" : std::string("null"));
    s += ",\"ground_items\":" + List(t.aGround, [](const GroundItem& i) {
             return "{\"id\":" + std::to_string(i.nId) + ",\"code\":" + Quote(i.sCode, true) + Place(i.nX, i.nY) + ",\"targetable\":" + Bool(i.bTargetable) + "}";
         });
    s += ",\"other_players\":" + List(t.aPlayers, [](const OtherPlayer& p) {
             return "{\"id\":" + std::to_string(p.nId) + ",\"name\":" + Quote(p.sName, true) + Place(p.nX, p.nY) + ",\"area\":" + std::to_string(p.nArea) + "}";
         });
    return s + "}";
}

// To a temporary file beside it, then renamed over it: a reader never sees half.
inline bool WriteAtomically(const std::string& sPath, const std::string& sText) {
#ifdef _WIN32
    const std::string sTemp = sPath + ".tmp";
    FILE* pFile = fopen(sTemp.c_str(), "wb");
    if (!pFile) {
        return false;
    }
    const bool bWritten = fwrite(sText.data(), 1, sText.size(), pFile) == sText.size();
    const bool bClosed = fclose(pFile) == 0;
    if (bWritten && bClosed) {
        remove(sPath.c_str());  // the CRT's rename replaces nothing
        if (rename(sTemp.c_str(), sPath.c_str()) == 0) {
            return true;
        }
    }
    remove(sTemp.c_str());
    return false;
#else
    static std::atomic<unsigned> s_nFiles{0};
    std::string sTemp;
    int nFile = -1;
    for (int i = 0; i < 16 && nFile < 0; i++) {
        sTemp = sPath + "." + std::to_string(getpid()) + "." + std::to_string(s_nFiles++) + ".tmp";
        nFile = ::openat(AT_FDCWD, sTemp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (nFile < 0 && errno != EEXIST) {
            break;
        }
    }
    if (nFile < 0) {
        return false;
    }
    size_t nDone = 0;
    while (nDone < sText.size()) {
        const ssize_t n = ::write(nFile, sText.data() + nDone, sText.size() - nDone);
        if (n > 0) {
            nDone += static_cast<size_t>(n);
        } else if (n == 0 || errno != EINTR) {
            break;
        }
    }
    const bool bClosed = ::close(nFile) == 0;
    if (nDone == sText.size() && bClosed && ::renameat(AT_FDCWD, sTemp.c_str(), AT_FDCWD, sPath.c_str()) == 0) {
        return true;
    }
    ::unlinkat(AT_FDCWD, sTemp.c_str(), 0);
    return false;
#endif
}

}  // namespace D2Client::Input::TestHooks
