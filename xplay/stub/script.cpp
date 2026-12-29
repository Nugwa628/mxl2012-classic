// SPDX-License-Identifier: AGPL-3.0-or-later
#include "xplay/stub/script.h"

#include <charconv>

#include "xplay/include/d2_xplay_client.h"

namespace xpstub {
namespace {

struct Reason {
    const char* szName;
    int32_t nValue;
};

#define R(name) {#name, XP_REASON_##name}
constexpr Reason kReasons[] = {
    R(NONE),
    R(INTERNAL),
    R(PROTOCOL),
    R(CLOSED),
    R(LOST),
    R(NO_NETWORK),
    R(NO_ADDRESS),
    R(NO_ANSWER),
    R(CERTIFICATE),
    R(CLASSIC_OFF),
    R(CLIENT_TOO_OLD),
    R(UNAVAILABLE),
    R(BAD_CODE),
    R(BAD_PROOF),
    R(UNKNOWN_DEVICE),
    R(NAME_TAKEN),
    R(INVALID_NAME),
    R(RATE_LIMITED),
    R(BANNED),
    R(OWNER_PROOF_STALE),
    R(ACCOUNT_IN_USE),
    R(NOT_ALLOWED),
    R(TOO_MANY_DEVICES),
    R(BAD_PASSWORD),
    R(OWNER_FILE_BROKEN),
    R(OWNER_REFUSED),
    R(NO_SAVED_LOGIN),
    R(STORAGE),
    R(OWNER_FILE_OLD),
    R(OTHER_OWNER),
    R(LINKED),
    R(NO_ENDPOINT),
    R(TICKET),
    R(WARLOCK),
    R(AREA),
    R(MODS),
    R(SEAT_PROOF),
    R(GAME_FULL),
    R(GAME_OVER),
    R(REVOKED),
    R(NEEDS_EXPANSION),
    R(NOT_TRANSLATABLE),
    R(TOO_SLOW),
    R(PAGE),
};
#undef R

std::string Bare(std::string_view s) {
    std::string sOut;
    for (char c : s) {
        if (c >= 'a' && c <= 'z') sOut += (char)(c - 'a' + 'A');
        else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) sOut += c;
    }
    return sOut;
}

bool Number(std::string_view s, uint32_t* pn) {
    int nBase = 10;
    if (s.substr(0, 2) == "0x") {
        s.remove_prefix(2);
        nBase = 16;
    }
    auto t = std::from_chars(s.data(), s.data() + s.size(), *pn, nBase);
    return t.ec == std::errc() && t.ptr == s.data() + s.size();
}

bool Flag(std::string_view s, bool* pb) {
    *pb = s == "1";
    return s == "0" || s == "1";
}

// REASON[:DETAIL]
bool ReadEnd(std::string_view s, End* pEnd) {
    size_t nColon = s.find(':');
    if (nColon != s.npos && !Number(s.substr(nColon + 1), &pEnd->nDetail)) return false;
    s = s.substr(0, nColon);
    uint32_t nReason;
    for (const Reason& t : kReasons) {
        if (s == t.szName || (Number(s, &nReason) && (int32_t)nReason == t.nValue)) {
            pEnd->nReason = t.nValue;
            return true;
        }
    }
    return false;
}

int Channel(std::string_view s) {
    return s == "sign_in" || s == "bnet" ? XP_CHANNEL_BNET : s == "realm" ? XP_CHANNEL_REALM : s == "game" ? XP_CHANNEL_GAME : -1;
}

bool Word(std::string_view sKey, std::string_view s, Script* p) {
    uint32_t n = 0;
    if (int i = Channel(sKey); i >= 0 && sKey != "bnet") return ReadEnd(s, &p->atEnd[i]);
    if (sKey.substr(0, 5) == "drop_") {
        int i = Channel(sKey.substr(5));
        size_t nColon = s.find(':');
        if (i < 0 || nColon == s.npos || !Number(s.substr(0, nColon), &n) || !ReadEnd(s.substr(nColon + 1), &p->atDrop[i])) return false;
        p->anDrop[i] = n;
        return p->atDrop[i].nReason != XP_REASON_NONE;
    }
    if (sKey == "hang") {
        int i = Channel(s);
        if (i >= 0) p->abHang[i] = true;
        return i >= 0;
    }
    if (sKey.size() == 5 && sKey.substr(0, 3) == "mcp") {
        std::string sId = "0x" + std::string(sKey.substr(3));
        return Number(sId, &n) && Number(s, &p->tResults[(uint8_t)n]);
    }
    if (sKey == "pages") {
        p->ePages = s == "1" ? Script::kPages : s == "refused" ? Script::kRefusedPages : Script::kNoPages;
        return s == "0" || s == "1" || s == "refused";
    }
    if (sKey == "saved") {
        p->nSaved = s == "owner" ? XP_PRINCIPAL_OWNER : s == "invited" ? XP_PRINCIPAL_INVITED : XP_PRINCIPAL_NONE;
        return s == "none" || s == "owner" || s == "invited";
    }
    if (sKey == "limit") {
        p->nLimitMs = 0;
        return Number(s, &*p->nLimitMs);
    }
    if (sKey == "delay") return Number(s, &p->nDelayMs);
    if (sKey == "seconds") return Number(s, &p->nSeconds);
    if (sKey == "storage") return Flag(s, &p->bStorage);
    if (sKey == "owner_file") return Flag(s, &p->bOwnerFile);
    if (sKey == "stall") return Flag(s, &p->bStall);
    if (sKey == "fault") return Flag(s, &p->bFault);
    if (sKey == "strict") return Flag(s, &p->bStrict);
    return false;
}

}  // namespace

std::optional<Script> ParseScript(std::string_view sWords) {
    Script t;
    while (!sWords.empty()) {
        size_t nEnd = sWords.find(' ');
        std::string_view s = sWords.substr(0, nEnd);
        sWords = nEnd == sWords.npos ? "" : sWords.substr(nEnd + 1);
        if (s.empty()) continue;
        size_t nEqual = s.find('=');
        if (nEqual == s.npos || !Word(s.substr(0, nEqual), s.substr(nEqual + 1), &t)) return std::nullopt;
    }
    return t;
}

int32_t ReasonNamed(std::string_view sText) {
    std::string sBare = Bare(sText);
    for (const Reason& t : kReasons) {
        if (sBare == Bare(t.szName)) return t.nValue;
    }
    return XP_REASON_NONE;
}

}  // namespace xpstub
