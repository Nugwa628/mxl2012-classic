// SPDX-License-Identifier: AGPL-3.0-or-later
// The dev menu's lists, layout and input state without the game (DevMenu.cpp draws it and sends what it returns).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Source/D2Client/UI/DevCatalog.h"
#include "Source/D2Client/UI/ExtraPages.View.h"
#include "Source/D2Client/UI/ModWire.Rules.h"

namespace D2Client::UI::DevMenu {

using Rect = ExtraPages::ViewRect;

enum class Tab { Items, Travel, Character, Unlocks, Quests };
constexpr int kTabCount = 5;
inline constexpr const char* kTabNames[kTabCount] = {"Items", "Travel", "Character", "Unlocks", "Quests"};

enum Category { kAll, kUniques, kSets, kCharms, kQuestItems, kBases, kRunewords, kCategoryCount };
inline constexpr const char* kCategoryNames[kCategoryCount] = {"All", "Uniques", "Sets", "Charms", "Quest", "Bases", "Runewords"};

constexpr int kRowH = 20;
constexpr int kMaxSearch = 40;
constexpr int kDragSlop = 6;
inline constexpr const char* kQuestWarning = "Sure? Completes quests on this difficulty. Rewards are not guaranteed.";

struct Row {
    enum Kind { kHeader, kItem, kKit, kUber, kArea };
    Kind eKind = kHeader;
    uint16_t nIndex = 0;  // the wire's index or level id
    std::string sText;
};

inline std::string Lower(std::string_view s) {
    std::string sOut(s);
    for (char& c : sOut) {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    }
    return sOut;
}

// Every word of the query is somewhere in the text, whatever the case.
inline bool Matches(std::string_view sText, std::string_view sQuery) {
    const std::string sHay = Lower(sText), sWords = Lower(sQuery);
    for (size_t nAt = 0; nAt < sWords.size();) {
        const size_t nStart = sWords.find_first_not_of(" \t", nAt);
        if (nStart == std::string::npos) {
            break;
        }
        const size_t nEnd = (std::min)(sWords.find_first_of(" \t", nStart), sWords.size());
        if (sHay.find(sWords.substr(nStart, nEnd - nStart)) == std::string::npos) {
            return false;
        }
        nAt = nEnd;
    }
    return true;
}

inline std::vector<Row> ItemRows(const DevCatalog::Catalog& tCatalog, int nCategory, std::string_view sQuery) {
    static constexpr char aLetters[] = {0, 'U', 'S', 'C', 'Q', 'B', 0};
    std::vector<Row> aRows;
    for (size_t i = 0; i < tCatalog.aItems.size() && i <= 0xFFFF && nCategory != kRunewords; i++) {
        const DevCatalog::Item& t = tCatalog.aItems[i];
        if (nCategory != kAll && t.cCategory != aLetters[nCategory]) {
            continue;
        }
        std::string sText = t.sTag.empty() ? t.sName : t.sName + " - " + t.sTag;
        if (Matches(sText, sQuery)) {
            aRows.push_back({Row::kItem, static_cast<uint16_t>(i), std::move(sText)});
        }
    }
    for (size_t i = 0; i < tCatalog.aKits.size() && i <= 0xFFFF && (nCategory == kAll || nCategory == kRunewords); i++) {
        const DevCatalog::Kit& t = tCatalog.aKits[i];
        std::string sText = "[Kit] " + t.sName + ": " + t.sBase + " + " + std::to_string(t.nRunes) + " runes";
        if (Matches(sText, sQuery)) {
            aRows.push_back({Row::kKit, static_cast<uint16_t>(i), std::move(sText)});
        }
    }
    return aRows;
}

inline std::vector<Row> TravelRows(const DevCatalog::Catalog& tCatalog, std::string_view sQuery) {
    std::vector<Row> aUbers, aAreas;
    for (size_t i = 0; i < tCatalog.aUbers.size() && i <= 0xFFFF; i++) {
        const DevCatalog::Uber& t = tCatalog.aUbers[i];
        std::string sEntry = "area " + std::to_string(t.nEntry);
        for (const DevCatalog::Level& tLevel : tCatalog.aLevels) {
            if (tLevel.nId == t.nEntry) {
                sEntry = tLevel.sName;
                break;
            }
        }
        std::string sText = t.sName + " (" + sEntry + ")" + (t.nHow == 1 ? " [portal]" : "");
        if (Matches(sText, sQuery)) {
            aUbers.push_back({Row::kUber, static_cast<uint16_t>(i), std::move(sText)});
        }
    }
    for (const DevCatalog::Level& t : tCatalog.aLevels) {
        if (t.nId <= 0xFFFF && Matches(t.sName, sQuery)) {
            aAreas.push_back({Row::kArea, static_cast<uint16_t>(t.nId), t.sName});
        }
    }
    std::vector<Row> aRows;
    if (!aUbers.empty()) {
        aRows.push_back({Row::kHeader, 0, "Ubers"});
        aRows.insert(aRows.end(), aUbers.begin(), aUbers.end());
    }
    if (!aAreas.empty()) {
        aRows.push_back({Row::kHeader, 0, "Areas"});
        aRows.insert(aRows.end(), aAreas.begin(), aAreas.end());
    }
    return aRows;
}

struct Layout {
    Rect box, status, primary, close;
    Rect aTabs[kTabCount];
    Rect aCategories[kCategoryCount];  // Items only
    Rect search, list, track;          // Items and Travel
    Rect minus, level, plus;           // Character
    Rect confirm, cancel;              // Quests, while asked
    int nVisibleRows = 0;
};

inline Layout ComputeLayout(int nScreenW, int nScreenH, Tab eTab) {
    Layout t;
    const int nW = (std::min)(620, nScreenW - 20), nH = (std::min)(440, nScreenH - 20);
    const int x = (nScreenW - nW) / 2, y = (nScreenH - nH) / 2, l = x + 10, r = x + nW - 10, nInner = r - l;
    t.box = {x, y, x + nW, y + nH};
    for (int i = 0; i < kTabCount; i++) {
        t.aTabs[i] = {l + i * nInner / kTabCount, y + 8, l + (i + 1) * nInner / kTabCount - 2, y + 36};
    }
    t.primary = {l, y + nH - 84, l + 240, y + nH - 56};
    t.close = {r - 100, y + nH - 84, r, y + nH - 56};
    t.status = {l, y + nH - 50, r, y + nH - 8};
    if (eTab == Tab::Items || eTab == Tab::Travel) {
        int nTop = y + 42;
        if (eTab == Tab::Items) {
            for (int i = 0; i < kCategoryCount; i++) {
                t.aCategories[i] = {l + i * nInner / kCategoryCount, nTop, l + (i + 1) * nInner / kCategoryCount - 2, nTop + 28};
            }
            nTop += 34;
        }
        t.search = {l, nTop, r, nTop + 28};
        nTop += 34;
        t.nVisibleRows = (std::max)(1, (y + nH - 90 - nTop) / kRowH);
        t.list = {l, nTop, r - 12, nTop + t.nVisibleRows * kRowH};
        t.track = {r - 10, nTop, r, t.list.nBottom};
    } else if (eTab == Tab::Character) {
        t.minus = {l + 170, y + 80, l + 198, y + 108};
        t.level = {l + 204, y + 80, l + 284, y + 108};
        t.plus = {l + 290, y + 80, l + 318, y + 108};
    } else if (eTab == Tab::Quests) {
        const int nMid = x + nW / 2;
        t.confirm = {nMid - 150, y + 170, nMid - 10, y + 198};
        t.cancel = {nMid + 10, y + 170, nMid + 150, y + 198};
    }
    return t;
}

enum class Focus { None, Search, Level };

// The pad's commands of one step (the menu directions repeat while held).
struct PadInput {
    bool bPrevTab = false, bNextTab = false, bLeft = false, bRight = false, bUp = false, bDown = false, bSelect = false, bBack = false;
};

// Every call that can send returns the frame to send; none ever makes the set-stat request.
struct Model {
    bool bOpen = false;
    bool bTouch = false;  // text boxes get the focus by a tap alone
    Tab eTab = Tab::Items;
    int nCategory = kAll;
    Focus eFocus = Focus::None;
    std::string sSearch;
    std::string sLevel;
    std::string sStatus;
    std::string sCatalogDir;  // where the hint says to put the file
    const DevCatalog::Catalog* pCatalog = nullptr;
    int nMaxLevel = 120;
    std::vector<Row> aRows;
    int nSelected = -1;
    int nScroll = 0;
    bool bAsking = false;  // the quests' Confirm / Cancel
    bool bOnCancel = false;
    bool bDragging = false;
    bool bDragOnTrack = false;
    bool bDragMoved = false;
    bool bSwallowClick = false;  // the click that a finger's drag ends in
    int nDragStartY = 0, nDragStartScroll = 0, nDragGrabY = 0, nDragThumbH = 0;

    bool CatalogOk() const { return pCatalog && pCatalog->eStatus == DevCatalog::Status::Loaded; }
    bool IsList() const { return eTab == Tab::Items || eTab == Tab::Travel; }
    Layout Lay(int nW, int nH) const { return ComputeLayout(nW, nH, eTab); }

    std::string CatalogHint() const {
        if (!IsList() || CatalogOk()) {
            return {};
        }
        const DevCatalog::Status e = pCatalog ? pCatalog->eStatus : DevCatalog::Status::NotFound;
        if (e == DevCatalog::Status::VersionMismatch) {
            return "catalog.tsv is for another version (expected #devmenu 4 88e531b8d1f1e9cb 133).";
        }
        if (e == DevCatalog::Status::Malformed) {
            return "catalog.tsv is damaged or larger than 8 MiB.";
        }
        const std::string sDir = sCatalogDir.empty() ? std::string("devmenu/catalog.tsv") : sCatalogDir + "/devmenu/";
        return "Item and area list not found. Copy catalog.tsv to " + sDir;
    }

    void Open(const DevCatalog::Catalog* pList, int nMax, bool bIsTouch, int nVisibleRows) {
        bOpen = true;
        bTouch = bIsTouch;
        pCatalog = pList;
        nMaxLevel = nMax > 0 ? (std::min)(nMax, 255) : 120;
        bAsking = false;
        bDragging = bSwallowClick = false;
        SetTab(eTab, nVisibleRows);
    }

    void Close() {
        bOpen = bAsking = bDragging = false;
        eFocus = Focus::None;
    }

    void Reset() {
        Close();
        sStatus.clear();
    }

    void Refilter(int nVisibleRows) {
        aRows.clear();
        if (CatalogOk() && IsList()) {
            aRows = eTab == Tab::Items ? ItemRows(*pCatalog, nCategory, sSearch) : TravelRows(*pCatalog, sSearch);
        }
        nScroll = 0;
        nSelected = -1;
        Move(1, nVisibleRows);
    }

    void SetTab(Tab e, int nVisibleRows) {
        eTab = e;
        bAsking = bDragging = false;
        eFocus = Focus::None;
        if (!bTouch) {
            eFocus = IsList() ? Focus::Search : eTab == Tab::Character ? Focus::Level : Focus::None;
        }
        Refilter(nVisibleRows);
    }

    // To the next row that can be chosen; headers are passed over.
    void Move(int nBy, int nVisibleRows) {
        const int nCount = static_cast<int>(aRows.size()), nStep = nBy < 0 ? -1 : 1;
        int nAt = nSelected < 0 && nStep > 0 ? -1 : nSelected;
        for (int i = nAt + nStep; i >= 0 && i < nCount; i += nStep) {
            if (aRows[i].eKind != Row::kHeader) {
                nSelected = i;
                break;
            }
        }
        if (nSelected < 0 || nVisibleRows <= 0) {
            return;
        }
        const int nTop = nSelected > 0 && aRows[nSelected - 1].eKind == Row::kHeader ? nSelected - 1 : nSelected;
        nScroll = (std::min)(nScroll, nTop);
        nScroll = (std::max)(nScroll, nSelected - nVisibleRows + 1);
    }

    void Scroll(int nBy, int nVisibleRows) {
        nScroll = ExtraPages::ClampBonusScroll(nScroll + nBy, static_cast<int>(aRows.size()), nVisibleRows);
    }

    int Level() const { return sLevel.empty() ? 0 : std::clamp(std::atoi(sLevel.c_str()), 1, nMaxLevel); }

    void StepLevel(int nBy) { sLevel = std::to_string(std::clamp(sLevel.empty() ? 1 : Level() + nBy, 1, nMaxLevel)); }

    bool PrimaryEnabled() const {
        switch (eTab) {
            case Tab::Items:
            case Tab::Travel: return CatalogOk() && nSelected >= 0;
            case Tab::Character: return !sLevel.empty();
            case Tab::Unlocks: return true;
            case Tab::Quests: return !bAsking;
        }
        return false;
    }

    const char* PrimaryName() const {
        static constexpr const char* aNames[kTabCount] = {"Spawn", "Travel", "Raise to level", "Unlock all waypoints", "Complete quests"};
        return aNames[static_cast<int>(eTab)];
    }

    std::optional<ModWire::Frame> Activate() {
        if (!bOpen || !PrimaryEnabled()) {
            return std::nullopt;
        }
        switch (eTab) {
            case Tab::Items:
            case Tab::Travel: {
                const Row& t = aRows[nSelected];
                if (t.eKind == Row::kItem || t.eKind == Row::kKit) {
                    return ModWire::EncodeSpawn(t.eKind == Row::kKit ? ModWire::SpawnKind::Kit : ModWire::SpawnKind::Item, t.nIndex);
                }
                return t.eKind == Row::kUber ? ModWire::EncodeTravelUber(t.nIndex) : ModWire::EncodeTravel(t.nIndex);
            }
            case Tab::Character:
                sLevel = std::to_string(Level());
                return ModWire::EncodeSetLevel(static_cast<uint8_t>(Level()));
            case Tab::Unlocks: return ModWire::EncodeUnlockWaypoints();
            case Tab::Quests:
                bAsking = true;
                bOnCancel = false;
                break;
        }
        return std::nullopt;
    }

    std::optional<ModWire::Frame> Confirm() {
        if (!bOpen || eTab != Tab::Quests || !bAsking) {
            return std::nullopt;
        }
        bAsking = false;
        return ModWire::EncodeCompleteQuests();
    }

    // Enter: ignore key autorepeat; when asking, honor bOnCancel instead of confirming.
    std::optional<ModWire::Frame> OnEnter(bool bRepeat) {
        if (!bOpen || bRepeat) {
            return std::nullopt;
        }
        if (bAsking) {
            if (bOnCancel) {
                Back();
                return std::nullopt;
            }
            return Confirm();
        }
        return Activate();
    }

    // Escape: the question first, then the panel.
    void Back() {
        if (bAsking) {
            bAsking = false;
        } else {
            Close();
        }
    }

    void Type(uint32_t c, int nVisibleRows) {
        if (eFocus == Focus::Search && c >= 0x20 && c < 0x7F && sSearch.size() < kMaxSearch) {
            sSearch += static_cast<char>(c);
            Refilter(nVisibleRows);
        } else if (eFocus == Focus::Level && c >= '0' && c <= '9' && sLevel.size() < 3) {
            sLevel += static_cast<char>(c);
            if (std::atoi(sLevel.c_str()) > nMaxLevel) {
                sLevel = std::to_string(nMaxLevel);
            }
        }
    }

    void Backspace(int nVisibleRows) {
        if (eFocus == Focus::Search && !sSearch.empty()) {
            sSearch.pop_back();
            Refilter(nVisibleRows);
        } else if (eFocus == Focus::Level && !sLevel.empty()) {
            sLevel.pop_back();
        }
    }

    // A whole click or tap at one place.
    std::optional<ModWire::Frame> Click(int nX, int nY, int nScreenW, int nScreenH) {
        const Layout t = Lay(nScreenW, nScreenH);
        if (!bOpen) {
            return std::nullopt;
        }
        if (bSwallowClick) {
            bSwallowClick = false;
            return std::nullopt;
        }
        for (int i = 0; i < kTabCount; i++) {
            if (t.aTabs[i].Contains(nX, nY)) {
                SetTab(static_cast<Tab>(i), ComputeLayout(nScreenW, nScreenH, static_cast<Tab>(i)).nVisibleRows);
                return std::nullopt;
            }
        }
        if (t.close.Contains(nX, nY)) {
            Close();
            return std::nullopt;
        }
        if (t.search.Contains(nX, nY)) {
            eFocus = Focus::Search;
            return std::nullopt;
        }
        if (t.level.Contains(nX, nY)) {
            eFocus = Focus::Level;
            return std::nullopt;
        }
        if (bTouch) {
            eFocus = Focus::None;
        }
        if (bAsking && t.confirm.Contains(nX, nY)) {
            return Confirm();
        }
        if (bAsking && t.cancel.Contains(nX, nY)) {
            bAsking = false;
            return std::nullopt;
        }
        if (t.primary.Contains(nX, nY)) {
            return Activate();
        }
        for (int i = 0; eTab == Tab::Items && i < kCategoryCount; i++) {
            if (t.aCategories[i].Contains(nX, nY)) {
                nCategory = i;
                Refilter(t.nVisibleRows);
                return std::nullopt;
            }
        }
        if (t.minus.Contains(nX, nY) || t.plus.Contains(nX, nY)) {
            StepLevel(t.plus.Contains(nX, nY) ? 1 : -1);
        }
        if (t.list.Contains(nX, nY)) {
            const int nRow = nScroll + (nY - t.list.nTop) / kRowH;
            if (nRow < static_cast<int>(aRows.size()) && aRows[nRow].eKind != Row::kHeader) {
                nSelected = nRow;
            }
        }
        return std::nullopt;
    }

    // A button or finger held on the list or its scrollbar; true while it is ours.
    bool Drag(bool bDown, int nX, int nY, int nScreenW, int nScreenH) {
        const Layout t = Lay(nScreenW, nScreenH);
        if (!bOpen || !IsList()) {
            bDragging = false;
            return false;
        }
        if (!bDown) {
            const bool bWas = bDragging;
            bDragging = false;
            if (bWas) {
                bSwallowClick = bDragMoved;
            }
            return bWas;
        }
        const int nTotal = static_cast<int>(aRows.size());
        if (!bDragging) {
            bSwallowClick = false;
            const bool bOnTrack = t.track.Contains(nX, nY);
            if (!bOnTrack && !t.list.Contains(nX, nY)) {
                return false;
            }
            bDragging = true;
            bDragOnTrack = bOnTrack;
            bDragMoved = false;
            nDragStartY = nY;
            nDragStartScroll = nScroll;
            const Rect rcThumb = ExtraPages::ScrollThumbRect(t.track, nScroll, nTotal, t.nVisibleRows);
            nDragThumbH = rcThumb.Height();
            nDragGrabY = rcThumb.Contains(t.track.nLeft, nY) ? nY - rcThumb.nTop : nDragThumbH / 2;
        }
        bDragMoved = bDragMoved || std::abs(nY - nDragStartY) >= kDragSlop;
        if (bDragOnTrack) {
            nScroll = ExtraPages::ScrollFromThumbDrag(t.track, nDragThumbH, nY, nDragGrabY, nTotal, t.nVisibleRows);
        } else if (bDragMoved) {
            nScroll = ExtraPages::ClampBonusScroll(nDragStartScroll + (nDragStartY - nY) / kRowH, nTotal, t.nVisibleRows);
        }
        return true;
    }

    std::optional<ModWire::Frame> Pad(const PadInput& tIn, int nScreenW, int nScreenH) {
        if (!bOpen) {
            return std::nullopt;
        }
        if (tIn.bBack) {
            Back();
            return std::nullopt;
        }
        if (tIn.bPrevTab || tIn.bNextTab) {
            const Tab e = static_cast<Tab>((static_cast<int>(eTab) + (tIn.bNextTab ? 1 : kTabCount - 1)) % kTabCount);
            SetTab(e, ComputeLayout(nScreenW, nScreenH, e).nVisibleRows);
            eFocus = Focus::None;
            return std::nullopt;
        }
        const int nVisible = Lay(nScreenW, nScreenH).nVisibleRows;
        if (tIn.bLeft || tIn.bRight) {
            if (eTab == Tab::Items) {
                nCategory = (nCategory + (tIn.bRight ? 1 : kCategoryCount - 1)) % kCategoryCount;
                Refilter(nVisible);
            } else if (eTab == Tab::Character) {
                StepLevel(tIn.bRight ? 1 : -1);
            } else if (bAsking) {
                bOnCancel = !bOnCancel;
            }
        }
        if (tIn.bUp || tIn.bDown) {
            Move(tIn.bDown ? 1 : -1, nVisible);
        }
        if (tIn.bSelect) {
            if (!bAsking) {
                return Activate();
            }
            if (bOnCancel) {
                bAsking = false;
            } else {
                return Confirm();
            }
        }
        return std::nullopt;
    }

    bool HandleReply(const uint8_t* pPayload, int nBytes) {
        ModWire::DevReply t;
        if (!ModWire::DecodeDevReply(pPayload, nBytes, &t)) {
            return false;
        }
        sStatus = ModWire::DevReplyText(t);
        return true;
    }
};

}  // namespace D2Client::UI::DevMenu
