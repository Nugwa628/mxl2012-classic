// Unit tests for ExtraPages.View.h and 256-item grid snapping.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Client/Input/PanelLogic.h"
#include "Source/D2Client/UI/ExtraPages.View.h"
#include "Source/StormMac/Win32Posix/Tests/PadTest.h"

#include <initializer_list>
#include <string.h>

int g_nPadChecks;
int g_nPadFailures;

namespace {

using namespace D2Client::UI::ExtraPages;
namespace Pad = Win32Posix::Pad;

bool SameRect(const ViewRect& a, int l, int t, int r, int b) {
    return a.nLeft == l && a.nTop == t && a.nRight == r && a.nBottom == b;
}

void TestWide1068x600() {
    const ViewLayout t = LayoutFor(1068, 600);
    PAD_CHECK(SameRect(t.rcPanel, 52, 3, 534, 551));
    PAD_CHECK(t.rcPanel.Width() == 482 && t.rcPanel.Height() == 548);
    PAD_CHECK(t.nViewColumns == 16 && t.nViewRows == 16);
    PAD_CHECK(SameRect(t.rcGrid, 61, 39, 525, 503));
    PAD_CHECK(t.rcGrid.Width() == 16 * 29 && t.rcGrid.Height() == 16 * 29);
    PAD_CHECK(t.nMaxScrollX == 0 && t.nMaxScrollY == 0);
    PAD_CHECK(t.rcLeft.Empty() && t.rcRight.Empty() && t.rcUp.Empty() && t.rcDown.Empty());
    PAD_CHECK(SameRect(t.rcClose, 493, 509, 525, 541));
    PAD_CHECK(SameRect(t.rcButton, 752, 448, 830, 478));
    PAD_CHECK(t.nTitleX == 293 && t.nTitleBaseY == 25);
    PAD_CHECK(t.nNoteX == 138 && t.nNoteBaseY == 527 && !t.bNoteCentred);
    PAD_CHECK(t.nRangeX == 0);

    const ViewRect rcGold = GoldZoneRect(t, 0, 0);
    PAD_CHECK(SameRect(rcGold, 61, 39, 61 + 10 * 29, 39 + 6 * 29));

    char szRange[64] = "x";
    PAD_CHECK(FormatScrollRange(t, 0, 0, szRange, sizeof szRange) == 0 && szRange[0] == '\0');
}

void TestNarrow800x600() {
    const ViewLayout t = LayoutFor(800, 600);
    PAD_CHECK(SameRect(t.rcPanel, 0, 3, 400, 551));
    PAD_CHECK(t.rcPanel.Width() == 400 && t.rcPanel.Height() == 548);
    PAD_CHECK(t.nViewColumns == 12 && t.nViewRows == 16);
    PAD_CHECK(SameRect(t.rcGrid, 26, 39, 374, 503));
    PAD_CHECK(t.rcGrid.Width() == 12 * 29 && t.rcGrid.Height() == 16 * 29);
    PAD_CHECK(t.nMaxScrollX == 4 && t.nMaxScrollY == 0);
    PAD_CHECK(SameRect(t.rcLeft, 128, 511, 160, 543));
    PAD_CHECK(SameRect(t.rcRight, 312, 511, 344, 543));
    PAD_CHECK(t.rcUp.Empty() && t.rcDown.Empty());
    PAD_CHECK(SameRect(t.rcClose, 358, 511, 390, 543));
    PAD_CHECK(SameRect(t.rcButton, 614, 448, 692, 478));
    PAD_CHECK(t.nTitleX == 200 && t.nTitleBaseY == 25);
    PAD_CHECK(t.nRangeX == 236 && t.nRangeBaseY == 531);

    char szRange[64];
    PAD_CHECK(FormatScrollRange(t, 0, 0, szRange, sizeof szRange) > 0);
    PAD_CHECK(strcmp(szRange, "Columns 1 to 12 of 16") == 0);
    PAD_CHECK(FormatScrollRange(t, 4, 0, szRange, sizeof szRange) > 0);
    PAD_CHECK(strcmp(szRange, "Columns 5 to 16 of 16") == 0);

    for (int nScroll = 0; nScroll <= 4; nScroll++) {
        const ViewRect rcGold = GoldZoneRect(t, nScroll, 0);
        PAD_CHECK(SameRect(rcGold, 26, 39, 26 + (10 - nScroll) * 29, 39 + 6 * 29));
    }
}

void TestClassic640x480() {
    const ViewLayout t = LayoutFor(640, 480);
    PAD_CHECK(SameRect(t.rcPanel, 0, 0, 320, 432));
    PAD_CHECK(t.nViewColumns == 10 && t.nViewRows == 10);
    PAD_CHECK(t.rcGrid.Width() == 10 * 29 && t.rcGrid.Height() == 10 * 29);
    PAD_CHECK(t.nMaxScrollX == 6 && t.nMaxScrollY == 6);
    PAD_CHECK(!t.rcLeft.Empty() && !t.rcRight.Empty() && !t.rcUp.Empty() && !t.rcDown.Empty());
    PAD_CHECK(!t.rcClose.Empty() && !t.rcButton.Empty());

    // Nothing on the charm panel lies under the life ball or the control bar.
    const ViewRect rcLifeOrb = {0, 380, 118, 480};
    const ViewRect rcControlBar = {0, 432, 640, 480};
    const ViewRect aParts[] = {t.rcGrid, t.rcLeft, t.rcRight, t.rcUp, t.rcDown, t.rcClose};
    for (const ViewRect& rc : aParts) {
        PAD_CHECK(rc.nLeft >= t.rcPanel.nLeft && rc.nRight <= t.rcPanel.nRight);
        PAD_CHECK(rc.nTop >= t.rcPanel.nTop && rc.nBottom <= t.rcPanel.nBottom);
        PAD_CHECK(!rc.Overlaps(rcLifeOrb));
        PAD_CHECK(!rc.Overlaps(rcControlBar));
    }
    // Text baselines also stay clear of the life orb and control bar.
    PAD_CHECK(t.nRangeBaseY < rcLifeOrb.nTop);
    PAD_CHECK(t.nNoteBaseY < rcLifeOrb.nTop);

    // Gold zone clipped by both axes.
    PAD_CHECK(GoldZoneRect(t, 0, 0).Width() == 10 * 29 && GoldZoneRect(t, 0, 0).Height() == 6 * 29);
    PAD_CHECK(GoldZoneRect(t, 4, 3).Width() == 6 * 29 && GoldZoneRect(t, 4, 3).Height() == 3 * 29);
    PAD_CHECK(GoldZoneRect(t, 6, 0).Width() == 4 * 29 && GoldZoneRect(t, 6, 0).Height() == 6 * 29);
    PAD_CHECK(GoldZoneRect(t, 0, 6).Empty());
    PAD_CHECK(GoldZoneRect(t, 6, 6).Empty());

    char szRange[64];
    PAD_CHECK(FormatScrollRange(t, 0, 0, szRange, sizeof szRange) > 0);
    PAD_CHECK(strstr(szRange, "1") != nullptr && strstr(szRange, "10") != nullptr && strstr(szRange, "16") != nullptr);
}

void TestRoundTripAndScroll() {
    const struct {
        int w, h;
    } aSizes[] = {{1068, 600}, {800, 600}, {640, 480}};

    for (const auto& s : aSizes) {
        const ViewLayout t = LayoutFor(s.w, s.h);
        int sx = -5, sy = 99;
        ClampScroll(t, &sx, &sy);
        PAD_CHECK(sx == 0 && sy == t.nMaxScrollY);
        sx = 99;
        sy = -3;
        ClampScroll(t, &sx, &sy);
        PAD_CHECK(sx == t.nMaxScrollX && sy == 0);

        for (int nSX : {0, t.nMaxScrollX}) {
            for (int nSY : {0, t.nMaxScrollY}) {
                for (int nRow = nSY; nRow < nSY + t.nViewRows; nRow++) {
                    for (int nCol = nSX; nCol < nSX + t.nViewColumns; nCol++) {
                        const ViewRect rc = SquareRect(t, nSX, nSY, nCol, nRow);
                        PAD_CHECK(rc.Width() == 29 && rc.Height() == 29);
                        int c = -1, r = -1;
                        PAD_CHECK(PointToSquare(t, nSX, nSY, rc.nLeft, rc.nTop, &c, &r) && c == nCol && r == nRow);
                        PAD_CHECK(PointToSquare(t, nSX, nSY, rc.nRight - 1, rc.nBottom - 1, &c, &r) && c == nCol && r == nRow);
                    }
                }
                int c = -1, r = -1;
                PAD_CHECK(!PointToSquare(t, nSX, nSY, t.rcGrid.nLeft - 1, t.rcGrid.nTop, &c, &r));
                PAD_CHECK(!PointToSquare(t, nSX, nSY, t.rcGrid.nRight, t.rcGrid.nTop, &c, &r));
                PAD_CHECK(!PointToSquare(t, nSX, nSY, t.rcGrid.nLeft, t.rcGrid.nTop - 1, &c, &r));
                PAD_CHECK(!PointToSquare(t, nSX, nSY, t.rcGrid.nLeft, t.rcGrid.nBottom, &c, &r));
            }
        }
    }

    // Partially scrolled multi-cell item clips to grid.
    const ViewLayout t800 = LayoutFor(800, 600);
    const ViewRect rcHalf = SquareRect(t800, 0, 0, 11, 2, 2, 2);
    PAD_CHECK(SameRect(rcHalf, 26 + 11 * 29, 39 + 2 * 29, 26 + 12 * 29, 39 + 4 * 29));
    PAD_CHECK(SquareRect(t800, 0, 0, 12, 0, 1, 1).Empty());

    // ScrollToSquare reveals off-view squares by minimal step and ignores out-of-range.
    const ViewLayout t640 = LayoutFor(640, 480);
    int sx = 0, sy = 0;
    PAD_CHECK(!ScrollToSquare(t640, 0, 0, &sx, &sy) && sx == 0 && sy == 0);
    PAD_CHECK(!ScrollToSquare(t640, 9, 9, &sx, &sy) && sx == 0 && sy == 0);
    PAD_CHECK(ScrollToSquare(t640, 10, 9, &sx, &sy) && sx == 1 && sy == 0);
    PAD_CHECK(ScrollToSquare(t640, 15, 15, &sx, &sy) && sx == 6 && sy == 6);
    PAD_CHECK(ScrollToSquare(t640, 5, 5, &sx, &sy) && sx == 5 && sy == 5);
    PAD_CHECK(!ScrollToSquare(t640, -1, 0, &sx, &sy) && sx == 5 && sy == 5);
    PAD_CHECK(!ScrollToSquare(t640, 16, 0, &sx, &sy) && sx == 5 && sy == 5);
}

void TestPlacementMatchesSnapPlaces() {
    const ViewLayout t = LayoutFor(800, 600);
    const D2Client::Input::GridShape tShape = {t.rcGrid.nLeft, t.rcGrid.nTop, kViewCell, kViewCell, t.nViewColumns, t.nViewRows};
    const struct {
        int w, h;
    } aSizes[] = {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 3}, {2, 4}};

    for (const auto& s : aSizes) {
        Pad::SnapItem aPlaces[256];
        const int nPlaces = D2Client::Input::ListGridPlaces(tShape, s.w, s.h, aPlaces, 256);
        PAD_CHECK(nPlaces == (t.nViewColumns - s.w + 1) * (t.nViewRows - s.h + 1));
        for (int i = 0; i < nPlaces; i++) {
            const int nMidX = (aPlaces[i].rc.nLeft + aPlaces[i].rc.nRight) / 2;
            const int nMidY = (aPlaces[i].rc.nTop + aPlaces[i].rc.nBottom) / 2;
            int nCol = -1, nRow = -1;
            PAD_CHECK(PointToPlacement(t, 2, 0, nMidX, nMidY, s.w, s.h, &nCol, &nRow));
            const int nExpCol = 2 + aPlaces[i].nId % t.nViewColumns;
            const int nExpRow = aPlaces[i].nId / t.nViewColumns;
            PAD_CHECK(nCol == nExpCol && nRow == nExpRow);
        }
    }
}

void Test256ItemsInGrid() {
    PAD_CHECK(D2Client::Input::kMaxGridItems >= 256);
    const ViewLayout t = LayoutFor(1068, 600);
    const D2Client::Input::GridShape tShape = {t.rcGrid.nLeft, t.rcGrid.nTop, kViewCell, kViewCell, 16, 16};
    D2Client::Input::GridItem aItems[256];
    int nListed = 0;
    for (int r = 0; r < 16; r++) {
        for (int c = 0; c < 16; c++) {
            if (nListed < D2Client::Input::kMaxGridItems) {
                aItems[nListed++] = {c, r, 1, 1};
            }
        }
    }
    PAD_CHECK(nListed == 256);
    Pad::SnapItem aOut[Pad::kMaxSnapItems];
    const int nOut = D2Client::Input::ListGrid(tShape, aItems, nListed, aOut, Pad::kMaxSnapItems);
    PAD_CHECK(nOut == 256);
    PAD_CHECK(aOut[255].nId == 255);
    PAD_CHECK(D2Client::Input::FindFreePlace(tShape, aItems, nListed, 1, 1) == -1);
}

}  // namespace

int main() {
    TestWide1068x600();
    TestNarrow800x600();
    TestClassic640x480();
    TestRoundTripAndScroll();
    TestPlacementMatchesSnapPlaces();
    Test256ItemsInGrid();
    printf("RealmPage6ViewTest.cpp: %d checks, %d failures\n", g_nPadChecks, g_nPadFailures);
    return g_nPadFailures ? 1 : 0;
}
