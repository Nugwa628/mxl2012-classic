// The script of the scripted library: d2_xplay_stub.h says what the words mean.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace xpstub {

struct End {
    int32_t nReason = 0;
    uint32_t nDetail = 0;
};

struct Script {
    End atEnd[3];                       // how an opening ends; reason 0: it works
    End tCreateEnd;                     // the same for BNET opened by xp_create_account
    std::optional<uint32_t> anDrop[3];  // milliseconds after opening
    End atDrop[3];
    bool abHang[3] = {};
    uint32_t nDelayMs = 50;
    std::optional<uint32_t> nLimitMs;
    std::map<uint8_t, uint32_t> tResults;
    enum { kNoPages, kPages, kRefusedPages } ePages = kPages;
    uint32_t nSeconds = 60;
    bool bStall = false;
    bool bFault = false;
    bool bStrict = false;
    bool bDevMenu = false;
    bool bVendorRefresh = false;
    bool bBeltRefill = false;
};

std::optional<Script> ParseScript(std::string_view sWords);
// An account name that is a reason's name; case, spaces, hyphens and underscores don't matter. 0: none.
int32_t ReasonNamed(std::string_view sText);

}  // namespace xpstub
