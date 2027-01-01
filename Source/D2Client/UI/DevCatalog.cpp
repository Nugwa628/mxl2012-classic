// SPDX-License-Identifier: AGPL-3.0-or-later
// The dev menu's catalog parser (DevCatalog.h); which rows count matches d2-mod's parse_catalog, since indices go on the wire.
#include "Source/D2Client/UI/DevCatalog.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace D2Client::UI::DevCatalog {

namespace {

std::vector<std::string_view> Split(std::string_view sLine, char cBy) {
    std::vector<std::string_view> aOut;
    for (;;) {
        const size_t nAt = sLine.find(cBy);
        aOut.push_back(sLine.substr(0, nAt));
        if (nAt == std::string_view::npos) {
            return aOut;
        }
        sLine.remove_prefix(nAt + 1);
    }
}

int ToInt(std::string_view s, int nFallback) {
    if (s.empty() || s.size() > 11 || s[0] == ' ' || s[0] == '\t') {
        return nFallback;
    }
    const std::string sCopy(s);
    char* pEnd = nullptr;
    errno = 0;
    const long long n = std::strtoll(sCopy.c_str(), &pEnd, 10);
    if (errno != 0 || pEnd == sCopy.c_str() || pEnd != sCopy.c_str() + sCopy.size() || n < INT_MIN || n > INT_MAX) {
        return nFallback;
    }
    return static_cast<int>(n);
}

std::string CapLabel(std::string_view s) {
    return std::string(s.substr(0, (std::min)(s.size(), kMaxLabelBytes)));
}

int CountRunes(std::string_view sRunes) {
    int nRunes = 0;
    while (!sRunes.empty()) {
        const size_t nComma = sRunes.find(',');
        nRunes++;
        sRunes.remove_prefix(nComma == std::string_view::npos ? sRunes.size() : nComma + 1);
    }
    return nRunes;
}

Catalog Failed(Status eStatus) {
    Catalog t;
    t.eStatus = eStatus;
    return t;
}

}  // namespace

Catalog Parse(std::string_view sText) {
    Catalog t;
    bool bHeader = false;
    while (!sText.empty()) {
        const size_t nEnd = sText.find('\n');
        std::string_view sLine = sText.substr(0, nEnd);
        sText.remove_prefix(nEnd == std::string_view::npos ? sText.size() : nEnd + 1);
        if (!sLine.empty() && sLine.back() == '\r') {
            sLine.remove_suffix(1);
        }
        if (sLine.empty()) {
            continue;
        }
        const std::vector<std::string_view> f = Split(sLine, '\t');
        if (f[0] == "#devmenu") {
            if (f.size() != 4 || ToInt(f[1], -1) != kFormat || f[2] != kHash || ToInt(f[3], -1) != kSockProperty) {
                return Failed(Status::VersionMismatch);
            }
            bHeader = true;
        } else if (f[0] == "I" && f.size() >= 7 && f[2].size() <= 4) {
            if (f[1].size() == 1 && std::strchr("USCQB", f[1][0])) {
                t.aItems.push_back({f[1][0], CapLabel(f[6]), f.size() > 7 ? CapLabel(f[7]) : std::string()});
            }
        } else if (f[0] == "K" && f.size() >= 5 && f[1].size() <= 4) {
            const int nRunes = CountRunes(f[3]);
            if (nRunes < 1 || nRunes > 6) {
                return Failed(Status::Malformed);
            }
            t.aKits.push_back({std::string(f[1]), nRunes, CapLabel(f[4])});
        } else if (f[0] == "L" && f.size() >= 6) {
            const int nId = ToInt(f[1], -1);
            if (nId > 0) {
                t.aLevels.push_back({nId, ToInt(f[2], 0), CapLabel(f[5])});
            }
        } else if (f[0] == "U" && f.size() >= 5) {
            const int nId = ToInt(f[1], -1), nEntry = ToInt(f[2], -1);
            if (nId > 0 && nEntry > 0) {
                t.aUbers.push_back({nEntry, ToInt(f[3], 0), CapLabel(f[4])});
            }
        }
    }
    if (!bHeader || t.aItems.empty() || t.aLevels.empty()) {
        return Failed(Status::Malformed);
    }
    t.eStatus = Status::Loaded;
    return t;
}

std::vector<std::string> SearchPaths(const std::vector<std::string>& aDirs) {
    std::vector<std::string> aSeen;
    std::vector<std::string> aPaths;
    for (std::string sDir : aDirs) {
        while (sDir.size() > 1 && (sDir.back() == '/' || sDir.back() == '\\')) {
            sDir.pop_back();
        }
        if (sDir.empty() || std::find(aSeen.begin(), aSeen.end(), sDir) != aSeen.end()) {
            continue;
        }
        aSeen.push_back(sDir);
        aPaths.push_back(sDir + "/devmenu/catalog.tsv");
        aPaths.push_back(sDir + "/data/devmenu/catalog.tsv");
    }
    return aPaths;
}

Catalog Load(const std::vector<std::string>& aPaths) {
    for (const std::string& sPath : aPaths) {
        FILE* pFile = fopen(sPath.c_str(), "rb");
        if (!pFile) {
            continue;
        }
        std::string sText;
        char aChunk[65536];
        bool bBad = false;
        while (sText.size() <= kMaxBytes) {
            const size_t nGot = fread(aChunk, 1, sizeof(aChunk), pFile);
            if (nGot > 0) {
                sText.append(aChunk, nGot);
            }
            if (nGot < sizeof(aChunk)) {
                bBad = ferror(pFile) != 0;
                break;
            }
        }
        fclose(pFile);
        return bBad || sText.size() > kMaxBytes ? Failed(Status::Malformed) : Parse(sText);
    }
    return Failed(Status::NotFound);
}

}  // namespace D2Client::UI::DevCatalog
