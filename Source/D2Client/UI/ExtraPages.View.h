// Pure layout, hit testing, bonus wrapping and scrollbar rules for the charm panel (ExtraPages.Panel.cpp). No game headers.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <stdint.h>

#include <algorithm>
#include <vector>

namespace D2Client::UI::ExtraPages {

// Panel dimensions and local coordinates (matching approved v2 design).
constexpr int kViewPanelWidth = 320;
constexpr int kViewPanelHeight = 432;
constexpr int kViewGridPanelHeight = 351;  // 115 header + 177 grid + 59 bottom band
constexpr int kViewCell = 29;
constexpr int kViewCols = 10;
constexpr int kViewRows = 6;
constexpr int kViewGridX = 16;
constexpr int kViewGridY = 117;
constexpr int kViewTitleX = 161;
constexpr int kViewTitleBaseY = 64;

constexpr int kViewPageBtnSize = 24;
constexpr int kViewPageGridX = 230, kViewPageGridY = 87;
constexpr int kViewPageStatsX = 254, kViewPageStatsY = 87;
constexpr int kViewListModeX = 282, kViewListModeY = 87;

constexpr int kViewCloseBtnSize = 32;
constexpr int kViewGridCloseX = 275, kViewGridCloseY = 302;
constexpr int kViewStatsCloseX = 275, kViewStatsCloseY = 383;

constexpr int kViewBonusBoxX = 20, kViewBonusBoxY = 115, kViewBonusBoxW = 282, kViewBonusBoxH = 251;
constexpr int kViewBonusTextX = 27, kViewBonusFirstBaseY = 131, kViewBonusLineH = 12;
constexpr int kViewBonusVisibleLines = 20;
constexpr int kViewBonusTextMaxW = 259;  // 27..286, clear of the scrollbar track at x=290

constexpr int kViewScrollTrackX = 290, kViewScrollTrackY = 120, kViewScrollTrackW = 6, kViewScrollTrackH = 240;
constexpr int kViewScrollHitPadX = 4, kViewScrollHitPadY = 2;
constexpr int kViewScrollMinThumbH = 16;

constexpr int kViewInvBtnX = 272, kViewInvBtnY = 386, kViewInvBtnSize = 32;
constexpr int kViewSmallInvBtnX = 374, kViewSmallInvBtnY = 392, kViewSmallInvBtnSize = 24;

struct ViewRect {
    int nLeft = 0, nTop = 0, nRight = 0, nBottom = 0;

    constexpr int Width() const { return nRight - nLeft; }
    constexpr int Height() const { return nBottom - nTop; }
    constexpr bool Empty() const { return nRight <= nLeft || nBottom <= nTop; }
    constexpr bool Contains(int nX, int nY) const { return !Empty() && nX >= nLeft && nX < nRight && nY >= nTop && nY < nBottom; }
    constexpr ViewRect Offset(int nDX, int nDY) const { return {nLeft + nDX, nTop + nDY, nRight + nDX, nBottom + nDY}; }
};

struct ViewLayout {
    bool bHasBorder = false;
    bool bStatsPage = false;
    bool bSmallInvButton = false;
    int nPanelX = 0, nPanelY = 0;
    int nTitleX = 0, nTitleBaseY = 0;
    int nBonusTextX = 0, nBonusFirstBaseY = 0;
    ViewRect rcPanel;
    ViewRect rcGrid;
    ViewRect rcBonusBox;
    ViewRect rcScrollTrack;
    ViewRect rcScrollHit;
    ViewRect rcPageGrid;
    ViewRect rcPageStats;
    ViewRect rcListMode;
    ViewRect rcClose;
    ViewRect rcInvButton;
};

inline ViewLayout LayoutFor(int nScreenW, int nScreenH, bool bStatsPage) {
    ViewLayout t;
    t.bHasBorder = nScreenW >= 800 && nScreenH >= 600;
    t.bStatsPage = bStatsPage;
    t.bSmallInvButton = !t.bHasBorder;
    const int nWideOffset = t.bHasBorder ? (nScreenW - 800) / 2 : 0;
    const int nPX = t.bHasBorder ? 80 + nWideOffset : 0;
    const int nPY = t.bHasBorder ? 60 : 0;
    const int nInvX = nScreenW - nPX - kViewPanelWidth;
    const int nInvY = nPY;

    t.nPanelX = nPX;
    t.nPanelY = nPY;
    t.nTitleX = nPX + kViewTitleX;
    t.nTitleBaseY = nPY + kViewTitleBaseY;
    t.nBonusTextX = nPX + kViewBonusTextX;
    t.nBonusFirstBaseY = nPY + kViewBonusFirstBaseY;

    const int nPanelH = (bStatsPage || t.bHasBorder) ? kViewPanelHeight : kViewGridPanelHeight;
    t.rcPanel = {nPX, nPY, nPX + kViewPanelWidth, nPY + nPanelH};
    t.rcPageGrid = {nPX + kViewPageGridX, nPY + kViewPageGridY, nPX + kViewPageGridX + kViewPageBtnSize, nPY + kViewPageGridY + kViewPageBtnSize};
    t.rcPageStats = {nPX + kViewPageStatsX, nPY + kViewPageStatsY, nPX + kViewPageStatsX + kViewPageBtnSize, nPY + kViewPageStatsY + kViewPageBtnSize};

    if (bStatsPage) {
        t.rcListMode = {nPX + kViewListModeX, nPY + kViewListModeY, nPX + kViewListModeX + kViewPageBtnSize, nPY + kViewListModeY + kViewPageBtnSize};
        t.rcBonusBox = {nPX + kViewBonusBoxX, nPY + kViewBonusBoxY, nPX + kViewBonusBoxX + kViewBonusBoxW, nPY + kViewBonusBoxY + kViewBonusBoxH};
        t.rcScrollTrack = {nPX + kViewScrollTrackX, nPY + kViewScrollTrackY, nPX + kViewScrollTrackX + kViewScrollTrackW,
                           nPY + kViewScrollTrackY + kViewScrollTrackH};
        t.rcScrollHit = {t.rcScrollTrack.nLeft - kViewScrollHitPadX, t.rcScrollTrack.nTop - kViewScrollHitPadY,
                         t.rcScrollTrack.nRight + kViewScrollHitPadX, t.rcScrollTrack.nBottom + kViewScrollHitPadY};
        t.rcClose = {nPX + kViewStatsCloseX, nPY + kViewStatsCloseY, nPX + kViewStatsCloseX + kViewCloseBtnSize,
                     nPY + kViewStatsCloseY + kViewCloseBtnSize};
    } else {
        t.rcGrid = {nPX + kViewGridX, nPY + kViewGridY, nPX + kViewGridX + kViewCols * kViewCell, nPY + kViewGridY + kViewRows * kViewCell};
        t.rcClose = {nPX + kViewGridCloseX, nPY + kViewGridCloseY, nPX + kViewGridCloseX + kViewCloseBtnSize,
                     nPY + kViewGridCloseY + kViewCloseBtnSize};
    }

    if (t.bSmallInvButton) {
        t.rcInvButton = {kViewSmallInvBtnX, kViewSmallInvBtnY, kViewSmallInvBtnX + kViewSmallInvBtnSize, kViewSmallInvBtnY + kViewSmallInvBtnSize};
    } else {
        t.rcInvButton = {nInvX + kViewInvBtnX, nInvY + kViewInvBtnY, nInvX + kViewInvBtnX + kViewInvBtnSize, nInvY + kViewInvBtnY + kViewInvBtnSize};
    }
    return t;
}

inline bool IsInsideCharmGrid(int nCol, int nRow, int nW = 1, int nH = 1) {
    return nW > 0 && nH > 0 && nCol >= 0 && nRow >= 0 && nCol + nW <= kViewCols && nRow + nH <= kViewRows;
}

inline ViewRect SquareRect(const ViewLayout& tLayout, int nCol, int nRow, int nW = 1, int nH = 1) {
    if (tLayout.rcGrid.Empty() || !IsInsideCharmGrid(nCol, nRow, nW, nH)) {
        return {};
    }
    return {tLayout.rcGrid.nLeft + nCol * kViewCell, tLayout.rcGrid.nTop + nRow * kViewCell,
            tLayout.rcGrid.nLeft + (nCol + nW) * kViewCell, tLayout.rcGrid.nTop + (nRow + nH) * kViewCell};
}

inline bool PointToSquare(const ViewLayout& tLayout, int nX, int nY, int* pnCol, int* pnRow) {
    if (!tLayout.rcGrid.Contains(nX, nY)) {
        return false;
    }
    const int nCol = (nX - tLayout.rcGrid.nLeft) / kViewCell;
    const int nRow = (nY - tLayout.rcGrid.nTop) / kViewCell;
    if (!IsInsideCharmGrid(nCol, nRow)) {
        return false;
    }
    *pnCol = nCol;
    *pnRow = nRow;
    return true;
}

// Top-left cell for placing an item of size nItemW x nItemH centred on the cursor, clamped to the 10x6 grid.
inline bool PointToPlacement(const ViewLayout& tLayout, int nX, int nY, int nItemW, int nItemH, int* pnCol, int* pnRow) {
    if (!tLayout.rcGrid.Contains(nX, nY) || nItemW <= 0 || nItemH <= 0 || nItemW > kViewCols || nItemH > kViewRows) {
        return false;
    }
    const int nRelX = nX - tLayout.rcGrid.nLeft;
    const int nRelY = nY - tLayout.rcGrid.nTop;
    // Offset by half the item size so even-width/height items feel centred on the pointer (as D2 inventory does).
    int nCol = (nRelX - (nItemW - 1) * kViewCell / 2) / kViewCell;
    int nRow = (nRelY - (nItemH - 1) * kViewCell / 2) / kViewCell;
    if (nRelX < (nItemW - 1) * kViewCell / 2) {
        nCol = 0;
    }
    if (nRelY < (nItemH - 1) * kViewCell / 2) {
        nRow = 0;
    }
    nCol = std::clamp(nCol, 0, kViewCols - nItemW);
    nRow = std::clamp(nRow, 0, kViewRows - nItemH);
    *pnCol = nCol;
    *pnRow = nRow;
    return true;
}

// ---- bonus list wrapping ----

struct WrappedBonusLine {
    uint8_t eKind = 0;
    std::vector<uint16_t> aText;  // null-terminated UTF-16
};

inline int WideLength(const uint16_t* wsz) {
    if (!wsz) {
        return 0;
    }
    int n = 0;
    while (wsz[n] != 0) {
        n++;
    }
    return n;
}

// Wraps one UTF-16 line to nMaxWidth pixels at spaces; continuation rows are indented by two spaces.
// fnMeasure(const uint16_t* wszNullTerminated) -> width in pixels.
template <class MeasureFn>
void WrapBonusLine(uint8_t eKind, const uint16_t* wszIn, int nMaxWidth, MeasureFn fnMeasure, std::vector<WrappedBonusLine>& aOut) {
    const int nLen = WideLength(wszIn);
    if (nLen == 0) {
        WrappedBonusLine t;
        t.eKind = eKind;
        t.aText.push_back(0);
        aOut.push_back(std::move(t));
        return;
    }
    std::vector<uint16_t> aBuf;
    aBuf.reserve(static_cast<size_t>(nLen) + 4);
    int nPos = 0;
    bool bContinuation = false;
    while (nPos < nLen) {
        if (bContinuation) {
            while (nPos < nLen && wszIn[nPos] == static_cast<uint16_t>(' ')) {
                nPos++;
            }
            if (nPos >= nLen) {
                break;
            }
        }
        const auto Build = [&](int nCount) {
            aBuf.clear();
            if (bContinuation) {
                aBuf.push_back(static_cast<uint16_t>(' '));
                aBuf.push_back(static_cast<uint16_t>(' '));
            }
            for (int i = 0; i < nCount; i++) {
                aBuf.push_back(wszIn[nPos + i]);
            }
            aBuf.push_back(0);
        };
        const int nRem = nLen - nPos;
        Build(nRem);
        if (nMaxWidth <= 0 || fnMeasure(aBuf.data()) <= nMaxWidth) {
            aOut.push_back({eKind, aBuf});
            break;
        }
        // Binary search for the longest prefix that fits within nMaxWidth.
        int nLo = 1, nHi = nRem;
        while (nLo < nHi) {
            const int nMid = nLo + (nHi - nLo + 1) / 2;
            Build(nMid);
            if (fnMeasure(aBuf.data()) <= nMaxWidth) {
                nLo = nMid;
            } else {
                nHi = nMid - 1;
            }
        }
        // Prefer breaking at the last space within [1..nLo] (after any leading spaces on first row).
        int nLeadSpaces = 0;
        if (!bContinuation) {
            while (nLeadSpaces < nLo && wszIn[nPos + nLeadSpaces] == static_cast<uint16_t>(' ')) {
                nLeadSpaces++;
            }
        }
        int nBreak = -1;
        for (int i = nLo; i > nLeadSpaces; i--) {
            if (wszIn[nPos + i] == static_cast<uint16_t>(' ')) {
                nBreak = i;
                break;
            }
        }
        int nTake = nBreak > nLeadSpaces ? nBreak : nLo;
        // Trim trailing spaces on the emitted slice (unless the whole slice is spaces).
        int nEmit = nTake;
        while (nEmit > nLeadSpaces && wszIn[nPos + nEmit - 1] == static_cast<uint16_t>(' ')) {
            nEmit--;
        }
        if (nEmit == 0) {
            nEmit = nTake;
        }
        Build(nEmit);
        aOut.push_back({eKind, aBuf});
        nPos += nTake;
        bContinuation = true;
    }
}

// ---- scrollbar rules ----

inline int MaxBonusScroll(int nTotalLines, int nVisibleLines = kViewBonusVisibleLines) {
    return nTotalLines > nVisibleLines ? nTotalLines - nVisibleLines : 0;
}

inline int ClampBonusScroll(int nScroll, int nTotalLines, int nVisibleLines = kViewBonusVisibleLines) {
    return std::clamp(nScroll, 0, MaxBonusScroll(nTotalLines, nVisibleLines));
}

inline ViewRect ScrollThumbRect(const ViewRect& rcTrack, int nScroll, int nTotalLines, int nVisibleLines = kViewBonusVisibleLines) {
    const int nMax = MaxBonusScroll(nTotalLines, nVisibleLines);
    if (rcTrack.Empty() || nMax <= 0 || nVisibleLines <= 0) {
        return {};
    }
    const int nTrackH = rcTrack.Height();
    const int nThumbH = std::clamp(nTrackH * nVisibleLines / nTotalLines, std::min(kViewScrollMinThumbH, nTrackH), nTrackH);
    const int nClamped = std::clamp(nScroll, 0, nMax);
    const int nTravel = nTrackH - nThumbH;
    const int nTop = rcTrack.nTop + (nTravel > 0 ? (nTravel * nClamped + nMax / 2) / nMax : 0);
    return {rcTrack.nLeft, nTop, rcTrack.nRight, nTop + nThumbH};
}

inline int ScrollFromThumbDrag(const ViewRect& rcTrack, int nThumbH, int nDragY, int nGrabOffsetY, int nTotalLines,
                               int nVisibleLines = kViewBonusVisibleLines) {
    const int nMax = MaxBonusScroll(nTotalLines, nVisibleLines);
    const int nTravel = rcTrack.Height() - nThumbH;
    if (nMax <= 0 || nTravel <= 0) {
        return 0;
    }
    const int nRel = std::clamp(nDragY - nGrabOffsetY - rcTrack.nTop, 0, nTravel);
    return std::clamp((nRel * nMax + nTravel / 2) / nTravel, 0, nMax);
}

inline int ScrollTrackStep(const ViewRect& rcThumb, int nClickY, int nScroll, int nTotalLines, int nVisibleLines = kViewBonusVisibleLines) {
    if (rcThumb.Empty()) {
        return 0;
    }
    const int nPageStep = std::max(1, nVisibleLines - 1);
    if (nClickY < rcThumb.nTop) {
        return ClampBonusScroll(nScroll - nPageStep, nTotalLines, nVisibleLines);
    }
    if (nClickY >= rcThumb.nBottom) {
        return ClampBonusScroll(nScroll + nPageStep, nTotalLines, nVisibleLines);
    }
    return ClampBonusScroll(nScroll, nTotalLines, nVisibleLines);
}

}  // namespace D2Client::UI::ExtraPages
