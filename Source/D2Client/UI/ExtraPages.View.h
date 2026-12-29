// Where the charm page's panel, squares, buttons and gold zone lie for a screen size. Pure: no game header.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "Source/D2Headers/d2_platform.h"

#if D2_BACKEND_POSIX

#include <algorithm>
#include <stdio.h>

namespace D2Client::UI::ExtraPages {

constexpr int kViewCell = 29;
constexpr int kViewPageColumns = 16;
constexpr int kViewPageRows = 16;
constexpr int kViewGoldColumns = 10;
constexpr int kViewGoldRows = 6;
constexpr int kViewButtonSize = 32;
constexpr int kCharmsButtonWidth = 78;
constexpr int kCharmsButtonHeight = 30;

struct ViewRect {
    int nLeft = 0;
    int nTop = 0;
    int nRight = 0;
    int nBottom = 0;

    constexpr int Width() const { return nRight - nLeft; }
    constexpr int Height() const { return nBottom - nTop; }
    constexpr bool Empty() const { return nLeft >= nRight || nTop >= nBottom; }
    constexpr bool Contains(int nX, int nY) const {
        return nX >= nLeft && nX < nRight && nY >= nTop && nY < nBottom;
    }
    constexpr bool Overlaps(const ViewRect& tOther) const {
        return !Empty() && !tOther.Empty() && nLeft < tOther.nRight && tOther.nLeft < nRight &&
               nTop < tOther.nBottom && tOther.nTop < nBottom;
    }
};

struct ViewLayout {
    ViewRect rcPanel;
    ViewRect rcGrid;
    int nViewColumns = 0;
    int nViewRows = 0;
    int nMaxScrollX = 0;
    int nMaxScrollY = 0;
    ViewRect rcClose;
    ViewRect rcLeft;
    ViewRect rcRight;
    ViewRect rcUp;
    ViewRect rcDown;
    ViewRect rcButton;
    int nTitleX = 0;
    int nTitleBaseY = 0;
    int nHintsY = 0;
    int nNoteX = 0;
    int nNoteBaseY = 0;
    bool bNoteCentred = false;
    int nRangeX = 0;
    int nRangeBaseY = 0;
};

inline ViewRect RectAt(int nX, int nY, int nWidth, int nHeight) {
    return {nX, nY, nX + nWidth, nY + nHeight};
}

inline ViewLayout LayoutFor(int nScreenWidth, int nScreenHeight) {
    ViewLayout t = {};
    if (nScreenWidth >= 1068 && nScreenHeight >= 600) {
        const int nX = 52, nY = 3;
        t.rcPanel = RectAt(nX, nY, 482, 548);
        t.nViewColumns = 16;
        t.nViewRows = 16;
        t.rcGrid = RectAt(nX + 9, nY + 36, t.nViewColumns * kViewCell, t.nViewRows * kViewCell);
        t.rcClose = RectAt(nX + 441, nY + 506, kViewButtonSize, kViewButtonSize);
        t.rcButton = RectAt(752, 448, kCharmsButtonWidth, kCharmsButtonHeight);
        t.nTitleX = nX + 241;
        t.nTitleBaseY = nY + 22;
        t.nHintsY = nY + 16;
        t.nNoteX = nX + 86;
        t.nNoteBaseY = nY + 524;
        t.bNoteCentred = false;
    } else if (nScreenWidth >= 800 && nScreenHeight >= 600) {
        const int nX = 0, nY = 3;
        t.rcPanel = RectAt(nX, nY, 400, 548);
        t.nViewColumns = 12;
        t.nViewRows = 16;
        t.rcGrid = RectAt(nX + 26, nY + 36, t.nViewColumns * kViewCell, t.nViewRows * kViewCell);
        t.rcLeft = RectAt(nX + 128, nY + 508, kViewButtonSize, kViewButtonSize);
        t.rcRight = RectAt(nX + 312, nY + 508, kViewButtonSize, kViewButtonSize);
        t.rcClose = RectAt(nX + 358, nY + 508, kViewButtonSize, kViewButtonSize);
        t.rcButton = RectAt(614, 448, kCharmsButtonWidth, kCharmsButtonHeight);
        t.nTitleX = nX + 200;
        t.nTitleBaseY = nY + 22;
        t.nHintsY = nY + 16;
        t.nRangeX = nX + 236;
        t.nRangeBaseY = nY + 528;
    } else {
        t.rcPanel = RectAt(0, 0, 320, 432);
        t.nViewColumns = 10;
        t.nViewRows = 10;
        t.rcGrid = RectAt(15, 34, t.nViewColumns * kViewCell, t.nViewRows * kViewCell);
        t.rcLeft = RectAt(132, 388, kViewButtonSize, kViewButtonSize);
        t.rcRight = RectAt(168, 388, kViewButtonSize, kViewButtonSize);
        t.rcUp = RectAt(204, 388, kViewButtonSize, kViewButtonSize);
        t.rcDown = RectAt(240, 388, kViewButtonSize, kViewButtonSize);
        t.rcClose = RectAt(278, 388, kViewButtonSize, kViewButtonSize);
        t.rcButton = RectAt(338, 12, kCharmsButtonWidth, kCharmsButtonHeight);
        t.nTitleX = 160;
        t.nTitleBaseY = 22;
        t.nHintsY = 17;
        t.nRangeX = 160;
        t.nRangeBaseY = 346;
        t.nNoteX = 160;
        t.nNoteBaseY = 366;
        t.bNoteCentred = true;
    }
    t.nMaxScrollX = std::max(0, kViewPageColumns - t.nViewColumns);
    t.nMaxScrollY = std::max(0, kViewPageRows - t.nViewRows);
    return t;
}

inline void ClampScroll(const ViewLayout& tLayout, int* pnScrollX, int* pnScrollY) {
    if (pnScrollX) {
        *pnScrollX = std::clamp(*pnScrollX, 0, tLayout.nMaxScrollX);
    }
    if (pnScrollY) {
        *pnScrollY = std::clamp(*pnScrollY, 0, tLayout.nMaxScrollY);
    }
}

inline bool ScrollToSquare(const ViewLayout& tLayout, int nColumn, int nRow, int* pnScrollX, int* pnScrollY) {
    if (!pnScrollX || !pnScrollY || nColumn < 0 || nColumn >= kViewPageColumns || nRow < 0 || nRow >= kViewPageRows) {
        return false;
    }
    int nSX = *pnScrollX, nSY = *pnScrollY;
    ClampScroll(tLayout, &nSX, &nSY);
    if (nColumn < nSX) {
        nSX = nColumn;
    } else if (nColumn >= nSX + tLayout.nViewColumns) {
        nSX = nColumn - tLayout.nViewColumns + 1;
    }
    if (nRow < nSY) {
        nSY = nRow;
    } else if (nRow >= nSY + tLayout.nViewRows) {
        nSY = nRow - tLayout.nViewRows + 1;
    }
    ClampScroll(tLayout, &nSX, &nSY);
    const bool bChanged = nSX != *pnScrollX || nSY != *pnScrollY;
    *pnScrollX = nSX;
    *pnScrollY = nSY;
    return bChanged;
}

inline bool PointToSquare(const ViewLayout& tLayout, int nScrollX, int nScrollY, int nX, int nY, int* pnColumn, int* pnRow) {
    if (!tLayout.rcGrid.Contains(nX, nY)) {
        return false;
    }
    ClampScroll(tLayout, &nScrollX, &nScrollY);
    const int nCol = nScrollX + (nX - tLayout.rcGrid.nLeft) / kViewCell;
    const int nRow = nScrollY + (nY - tLayout.rcGrid.nTop) / kViewCell;
    if (nCol < 0 || nCol >= kViewPageColumns || nRow < 0 || nRow >= kViewPageRows) {
        return false;
    }
    if (pnColumn) {
        *pnColumn = nCol;
    }
    if (pnRow) {
        *pnRow = nRow;
    }
    return true;
}

// Matches sUpdateItemUnderCursor and PanelLogic::PlaceStart so mouse and controller place multi-cell items on the same square.
inline bool PointToPlacement(const ViewLayout& tLayout, int nScrollX, int nScrollY, int nX, int nY, int nItemWidth, int nItemHeight,
                             int* pnColumn, int* pnRow) {
    if (!tLayout.rcGrid.Contains(nX, nY) || nItemWidth <= 0 || nItemHeight <= 0) {
        return false;
    }
    ClampScroll(tLayout, &nScrollX, &nScrollY);
    const auto Axis = [](int nRel, int nSize, int nViewCells) {
        int nCell = nSize % 2 == 0 ? (nRel + (nSize * kViewCell) / 4) / kViewCell : nRel / kViewCell;
        if (nSize == nViewCells) {
            nCell = nViewCells / 2;
        }
        if (nSize > 1) {
            nCell -= nSize / 2;
        }
        return std::clamp(nCell, 0, std::max(0, nViewCells - nSize));
    };
    const int nLocalCol = Axis(nX - tLayout.rcGrid.nLeft, nItemWidth, tLayout.nViewColumns);
    const int nLocalRow = Axis(nY - tLayout.rcGrid.nTop, nItemHeight, tLayout.nViewRows);
    const int nCol = nScrollX + nLocalCol;
    const int nRow = nScrollY + nLocalRow;
    if (nCol < 0 || nCol + nItemWidth > kViewPageColumns || nRow < 0 || nRow + nItemHeight > kViewPageRows) {
        return false;
    }
    if (pnColumn) {
        *pnColumn = nCol;
    }
    if (pnRow) {
        *pnRow = nRow;
    }
    return true;
}

inline ViewRect SquareRectUnclipped(const ViewLayout& tLayout, int nScrollX, int nScrollY, int nColumn, int nRow, int nWidth = 1,
                                    int nHeight = 1) {
    ClampScroll(tLayout, &nScrollX, &nScrollY);
    const int nLeft = tLayout.rcGrid.nLeft + (nColumn - nScrollX) * kViewCell;
    const int nTop = tLayout.rcGrid.nTop + (nRow - nScrollY) * kViewCell;
    return {nLeft, nTop, nLeft + nWidth * kViewCell, nTop + nHeight * kViewCell};
}

inline ViewRect SquareRect(const ViewLayout& tLayout, int nScrollX, int nScrollY, int nColumn, int nRow, int nWidth = 1,
                           int nHeight = 1) {
    if (nWidth <= 0 || nHeight <= 0) {
        return {};
    }
    const ViewRect rc = SquareRectUnclipped(tLayout, nScrollX, nScrollY, nColumn, nRow, nWidth, nHeight);
    const ViewRect rcClip = {std::max(rc.nLeft, tLayout.rcGrid.nLeft), std::max(rc.nTop, tLayout.rcGrid.nTop),
                             std::min(rc.nRight, tLayout.rcGrid.nRight), std::min(rc.nBottom, tLayout.rcGrid.nBottom)};
    return rcClip.Empty() ? ViewRect{} : rcClip;
}

inline ViewRect GoldZoneRect(const ViewLayout& tLayout, int nScrollX, int nScrollY) {
    return SquareRect(tLayout, nScrollX, nScrollY, 0, 0, kViewGoldColumns, kViewGoldRows);
}

inline int FormatScrollRange(const ViewLayout& tLayout, int nScrollX, int nScrollY, char* szOut, int nSize) {
    if (!szOut || nSize <= 0) {
        return 0;
    }
    ClampScroll(tLayout, &nScrollX, &nScrollY);
    if (tLayout.nMaxScrollX == 0 && tLayout.nMaxScrollY == 0) {
        szOut[0] = '\0';
        return 0;
    }
    if (tLayout.nMaxScrollY == 0) {
        return snprintf(szOut, static_cast<size_t>(nSize), "Columns %d to %d of %d", nScrollX + 1,
                        nScrollX + tLayout.nViewColumns, kViewPageColumns);
    }
    return snprintf(szOut, static_cast<size_t>(nSize), "Cols %d-%d  Rows %d-%d of %d", nScrollX + 1,
                    nScrollX + tLayout.nViewColumns, nScrollY + 1, nScrollY + tLayout.nViewRows, kViewPageColumns);
}

}  // namespace D2Client::UI::ExtraPages

#endif  // D2_BACKEND_POSIX
