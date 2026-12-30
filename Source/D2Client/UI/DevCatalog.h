// SPDX-License-Identifier: AGPL-3.0-or-later
// The dev menu's item and area list (devmenu/catalog.tsv), read from the player's own files; row indices are the server's.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace D2Client::UI::DevCatalog {

constexpr int kFormat = 4;
constexpr const char* kHash = "88e531b8d1f1e9cb";
constexpr int kSockProperty = 133;
constexpr size_t kMaxBytes = 8 * 1024 * 1024;
constexpr size_t kMaxLabelBytes = 128;

enum class Status { NotFound, VersionMismatch, Malformed, Loaded };

struct Item {
    char cCategory = 'B';  // U S C Q B
    std::string sName;
    std::string sTag;
};

struct Kit {
    std::string sBase;
    int nRunes = 0;
    std::string sName;
};

struct Level {
    int nId = 0;
    int nAct = 0;
    std::string sName;
};

struct Uber {
    int nEntry = 0;
    int nHow = 0;  // 1: through a portal
    std::string sName;
};

struct Catalog {
    Status eStatus = Status::NotFound;
    std::vector<Item> aItems;
    std::vector<Kit> aKits;
    std::vector<Level> aLevels;
    std::vector<Uber> aUbers;
};

Catalog Parse(std::string_view sText);

// <dir>/devmenu/catalog.tsv then <dir>/data/devmenu/catalog.tsv of each non-empty directory, without repeats.
std::vector<std::string> SearchPaths(const std::vector<std::string>& aDirs);

// The first of the paths that exists decides the status.
Catalog Load(const std::vector<std::string>& aPaths);

}  // namespace D2Client::UI::DevCatalog
