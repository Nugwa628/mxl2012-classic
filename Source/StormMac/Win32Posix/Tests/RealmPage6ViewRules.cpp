// Pure unit tests for the charm panel's geometry, hit squares, wrapping and scrollbar rules (ExtraPages.View.h).
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Client/UI/ExtraPages.View.h"
#include "Source/StormMac/Win32Posix/Tests/PadTest.h"

#include <string>
#include <vector>

using namespace D2Client::UI::ExtraPages;

int g_nPadChecks;
int g_nPadFailures;

namespace {

std::vector<uint16_t> ToWide(const std::string& s) {
    std::vector<uint16_t> a(s.size() + 1, 0);
    for (size_t i = 0; i < s.size(); i++) {
        a[i] = static_cast<uint8_t>(s[i]);
    }
    return a;
}

std::string FromWide(const std::vector<uint16_t>& a) {
    std::string s;
    for (uint16_t c : a) {
        if (c == 0) {
            break;
        }
        s.push_back(static_cast<char>(c));
    }
    return s;
}

bool SameRect(const ViewRect& a, int l, int t, int r, int b) {
    return a.nLeft == l && a.nTop == t && a.nRight == r && a.nBottom == b;
}

void TestPlaces() {
    // 640x480 Grid: no border frame, stone below the grid, 24x24 inv button at (374, 392).
    const ViewLayout t640G = LayoutFor(640, 480, false);
    PAD_CHECK(!t640G.bHasBorder && t640G.bSmallInvButton && !t640G.bStatsPage);
    PAD_CHECK(SameRect(t640G.rcPanel, 0, 0, 320, 432));
    PAD_CHECK(SameRect(t640G.rcGrid, 16, 117, 306, 291));
    PAD_CHECK(SameRect(t640G.rcPageGrid, 230, 87, 254, 111));
    PAD_CHECK(SameRect(t640G.rcPageStats, 254, 87, 278, 111));
    PAD_CHECK(t640G.rcListMode.Empty() && t640G.rcBonusBox.Empty());
    PAD_CHECK(SameRect(t640G.rcClose, 274, 386, 306, 418));
    PAD_CHECK(SameRect(t640G.rcInvButton, 374, 392, 398, 416));
    PAD_CHECK(t640G.nTitleX == 161 && t640G.nTitleBaseY == 64);

    // 640x480 Bonuses: full 320x432, bonus box (16,117)-(306,368), list button (282,87), close (274,386).
    const ViewLayout t640S = LayoutFor(640, 480, true);
    PAD_CHECK(t640S.bStatsPage && !t640S.bHasBorder && t640S.bSmallInvButton);
    PAD_CHECK(SameRect(t640S.rcPanel, 0, 0, 320, 432));
    PAD_CHECK(t640S.rcGrid.Empty());
    PAD_CHECK(SameRect(t640S.rcBonusBox, 16, 117, 306, 368));
    PAD_CHECK(SameRect(t640S.rcScrollTrack, 290, 120, 296, 360));
    PAD_CHECK(SameRect(t640S.rcListMode, 282, 87, 306, 111));
    PAD_CHECK(SameRect(t640S.rcClose, 274, 386, 306, 418));
    PAD_CHECK(t640S.nBonusTextX == 27 && t640S.nBonusFirstBaseY == 131);

    // 800x600 Grid: border frame at (80,60), full 320x432, 32x32 inv button at (672,446).
    const ViewLayout t800G = LayoutFor(800, 600, false);
    PAD_CHECK(t800G.bHasBorder && !t800G.bSmallInvButton);
    PAD_CHECK(SameRect(t800G.rcPanel, 80, 60, 400, 492));
    PAD_CHECK(SameRect(t800G.rcGrid, 96, 177, 386, 351));
    PAD_CHECK(SameRect(t800G.rcPageGrid, 310, 147, 334, 171));
    PAD_CHECK(SameRect(t800G.rcPageStats, 334, 147, 358, 171));
    PAD_CHECK(SameRect(t800G.rcClose, 354, 446, 386, 478));
    PAD_CHECK(SameRect(t800G.rcInvButton, 672, 446, 704, 478));

    // Wide 1068x600 Grid: offset +134 -> panel at (214,60), inv button at (534+272=806, 446).
    const ViewLayout tWideG = LayoutFor(1068, 600, false);
    PAD_CHECK(tWideG.bHasBorder && !tWideG.bSmallInvButton);
    PAD_CHECK(SameRect(tWideG.rcPanel, 214, 60, 534, 492));
    PAD_CHECK(SameRect(tWideG.rcGrid, 230, 177, 520, 351));
    PAD_CHECK(SameRect(tWideG.rcInvButton, 806, 446, 838, 478));

    // Wide 1068x600 Bonuses: list mode at (214+282=496, 60+87=147).
    const ViewLayout tWideS = LayoutFor(1068, 600, true);
    PAD_CHECK(SameRect(tWideS.rcListMode, 496, 147, 520, 171));
    PAD_CHECK(SameRect(tWideS.rcBonusBox, 230, 177, 520, 428));
}

void TestGridPixels() {
    for (int w : {640, 800, 1068}) {
        const int h = w == 640 ? 480 : 600;
        const auto grid = LayoutFor(w, h, false);
        const auto stats = LayoutFor(w, h, true);
        PAD_CHECK(grid.rcPanel.nRight == w / 2);
        const auto local = PanelAt(0, 0, false);
        const auto rc = local.rcGrid.Offset(grid.nPanelX, grid.nPanelY);
        PAD_CHECK(SameRect(grid.rcGrid, rc.nLeft, rc.nTop, rc.nRight, rc.nBottom));
        PAD_CHECK(SameRect(stats.rcClose, grid.rcClose.nLeft, grid.rcClose.nTop, grid.rcClose.nRight, grid.rcClose.nBottom));
        PAD_CHECK(grid.rcPageStats.nBottom <= grid.rcGrid.nTop);
        PAD_CHECK(stats.rcListMode.nBottom <= stats.rcBonusBox.nTop);
        int col = -1, row = -1;
        for (int y = -1; y <= 6 * 29; ++y) {
            for (int x = -1; x <= 10 * 29; ++x) {
                const int px = grid.rcGrid.nLeft + x, py = grid.rcGrid.nTop + y;
                const bool inside = x >= 0 && x < 290 && y >= 0 && y < 174;
                PAD_CHECK(PointToSquare(grid, px, py, &col, &row) == inside);
                PAD_CHECK(!PointToSquare(stats, px, py, &col, &row));
                if (inside) {
                    PAD_CHECK(col == x / 29 && row == y / 29);
                    PAD_CHECK(SquareRect(grid, col, row).Contains(px, py));
                }
                PAD_CHECK(PointToPlacement(grid, px, py, 2, 3, &col, &row) == inside);
                if (inside) {
                    PAD_CHECK(SquareRect(grid, col, row, 2, 3).Contains(px, py));
                }
            }
        }
    }
}

void TestHitSquaresAndPlacement() {
    const ViewLayout t = LayoutFor(800, 600, false);
    // Strict 10x6 bounds: never accept col==10 or row==6 or items straddling outside.
    PAD_CHECK(IsInsideCharmGrid(0, 0, 1, 1) && IsInsideCharmGrid(9, 5, 1, 1) && IsInsideCharmGrid(8, 4, 2, 2));
    PAD_CHECK(!IsInsideCharmGrid(-1, 0) && !IsInsideCharmGrid(0, -1) && !IsInsideCharmGrid(10, 0) && !IsInsideCharmGrid(0, 6));
    PAD_CHECK(!IsInsideCharmGrid(9, 0, 2, 1) && !IsInsideCharmGrid(0, 5, 1, 2) && !IsInsideCharmGrid(12, 2, 1, 1));
    PAD_CHECK(!IsInsideCharmGrid(0, 0, 0, 1) && !IsInsideCharmGrid(0, 0, 1, 0));

    // SquareRect exact pixels and boundary rejections.
    PAD_CHECK(SameRect(SquareRect(t, 0, 0, 1, 1), 96, 177, 125, 206));
    PAD_CHECK(SameRect(SquareRect(t, 6, 0, 2, 2), 96 + 6 * 29, 177, 96 + 8 * 29, 177 + 2 * 29));
    PAD_CHECK(SameRect(SquareRect(t, 9, 5, 1, 1), 357, 322, 386, 351));
    PAD_CHECK(SquareRect(t, 10, 0, 1, 1).Empty() && SquareRect(t, 0, 6, 1, 1).Empty() && SquareRect(t, 9, 5, 2, 1).Empty());

    // PointToSquare: edges inclusive on top-left, exclusive on bottom-right.
    int nC = -1, nR = -1;
    PAD_CHECK(PointToSquare(t, 96, 177, &nC, &nR) && nC == 0 && nR == 0);
    PAD_CHECK(PointToSquare(t, 124, 205, &nC, &nR) && nC == 0 && nR == 0);
    PAD_CHECK(PointToSquare(t, 125, 206, &nC, &nR) && nC == 1 && nR == 1);
    PAD_CHECK(PointToSquare(t, 385, 350, &nC, &nR) && nC == 9 && nR == 5);
    PAD_CHECK(!PointToSquare(t, 95, 177, &nC, &nR) && !PointToSquare(t, 96, 176, &nC, &nR));
    PAD_CHECK(!PointToSquare(t, 386, 350, &nC, &nR) && !PointToSquare(t, 385, 351, &nC, &nR));

    // PointToPlacement: clamps 2x2 and 1x2 items cleanly inside 10x6.
    PAD_CHECK(PointToPlacement(t, 96, 177, 2, 2, &nC, &nR) && nC == 0 && nR == 0);
    PAD_CHECK(PointToPlacement(t, 385, 350, 2, 2, &nC, &nR) && nC == 8 && nR == 4);
    PAD_CHECK(PointToPlacement(t, 385, 350, 1, 2, &nC, &nR) && nC == 9 && nR == 4);
    PAD_CHECK(!PointToPlacement(t, 96, 177, 11, 1, &nC, &nR) && !PointToPlacement(t, 96, 177, 1, 7, &nC, &nR));
    PAD_CHECK(!PointToPlacement(t, 95, 177, 1, 1, &nC, &nR));

    // Stats page has no grid.
    const ViewLayout tStats = LayoutFor(800, 600, true);
    PAD_CHECK(SquareRect(tStats, 0, 0).Empty() && !PointToSquare(tStats, 96, 177, &nC, &nR));
}

void TestWrapping() {
    // Monospace fake font: 10 px per character.
    const auto Measure10 = [](const uint16_t* wsz) { return WideLength(wsz) * 10; };

    // Short line stays whole.
    {
        std::vector<WrappedBonusLine> a;
        const auto w = ToWide("+35 to Strength");
        WrapBonusLine(2, w.data(), 200, Measure10, a);
        PAD_CHECK(a.size() == 1 && a[0].eKind == 2 && FromWide(a[0].aText) == "+35 to Strength");
    }
    // Empty line emits one empty line.
    {
        std::vector<WrappedBonusLine> a;
        const auto w = ToWide("");
        WrapBonusLine(4, w.data(), 100, Measure10, a);
        PAD_CHECK(a.size() == 1 && a[0].eKind == 4 && FromWide(a[0].aText).empty());
    }
    // Wide line wraps at space and indents continuation by two spaces.
    {
        std::vector<WrappedBonusLine> a;
        const auto w = ToWide("40% Better Chance of Getting Magic Items");
        // 22 chars max -> "40% Better Chance of" (20), then "  Getting Magic Items" (21).
        WrapBonusLine(2, w.data(), 220, Measure10, a);
        PAD_CHECK(a.size() == 2);
        PAD_CHECK(FromWide(a[0].aText) == "40% Better Chance of");
        PAD_CHECK(FromWide(a[1].aText) == "  Getting Magic Items");
        PAD_CHECK(a[0].eKind == 2 && a[1].eKind == 2);
    }
    // Multiple wraps keep 2-space indent on every continuation row and respect max width.
    {
        std::vector<WrappedBonusLine> a;
        const auto w = ToWide("alpha beta gamma delta epsilon zeta");
        WrapBonusLine(3, w.data(), 120, Measure10, a);
        PAD_CHECK(a.size() >= 3);
        PAD_CHECK(FromWide(a[0].aText) == "alpha beta");
        for (size_t i = 1; i < a.size(); i++) {
            const std::string s = FromWide(a[i].aText);
            PAD_CHECK(s.size() >= 2 && s[0] == ' ' && s[1] == ' ');
            PAD_CHECK(Measure10(a[i].aText.data()) <= 120);
        }
    }
    // Single unbroken token wider than max width breaks cleanly without looping forever.
    {
        std::vector<WrappedBonusLine> a;
        const auto w = ToWide("Supercalifragilistic");
        WrapBonusLine(0, w.data(), 80, Measure10, a);
        PAD_CHECK(a.size() == 3);
        PAD_CHECK(FromWide(a[0].aText) == "Supercal");
        PAD_CHECK(FromWide(a[1].aText) == "  ifragi");
        PAD_CHECK(FromWide(a[2].aText) == "  listic");
    }
}

void TestScrollLimits() {
    const ViewLayout t = LayoutFor(800, 600, true);
    const ViewRect rcTrack = t.rcScrollTrack;

    // 20 or fewer lines: no scroll, empty thumb.
    PAD_CHECK(MaxBonusScroll(0) == 0 && MaxBonusScroll(20) == 0 && MaxBonusScroll(21) == 1 && MaxBonusScroll(45) == 25);
    PAD_CHECK(ClampBonusScroll(-5, 30) == 0 && ClampBonusScroll(0, 30) == 0 && ClampBonusScroll(10, 30) == 10 && ClampBonusScroll(99, 30) == 10);
    PAD_CHECK(ScrollThumbRect(rcTrack, 0, 20).Empty());

    // 40 lines: thumb half of track (120px), top at scroll=0, bottom at scroll=20.
    const ViewRect rcTop = ScrollThumbRect(rcTrack, 0, 40);
    const ViewRect rcBot = ScrollThumbRect(rcTrack, 20, 40);
    PAD_CHECK(!rcTop.Empty() && rcTop.nTop == rcTrack.nTop && rcTop.Height() == 120);
    PAD_CHECK(!rcBot.Empty() && rcBot.nBottom == rcTrack.nBottom && rcBot.Height() == 120);

    // Very long list: thumb height clamped to minimum kViewScrollMinThumbH.
    const ViewRect rcTiny = ScrollThumbRect(rcTrack, 0, 1000);
    PAD_CHECK(rcTiny.Height() == kViewScrollMinThumbH);

    // Dragging thumb: top -> 0, middle -> 10, bottom -> 20, clamped beyond track ends.
    PAD_CHECK(ScrollFromThumbDrag(rcTrack, rcTop.Height(), rcTrack.nTop, 0, 40) == 0);
    PAD_CHECK(ScrollFromThumbDrag(rcTrack, rcTop.Height(), rcTrack.nTop - 50, 0, 40) == 0);
    PAD_CHECK(ScrollFromThumbDrag(rcTrack, rcTop.Height(), rcTrack.nTop + 60, 0, 40) == 10);
    PAD_CHECK(ScrollFromThumbDrag(rcTrack, rcTop.Height(), rcTrack.nBottom, 0, 40) == 20);

    // Track click above/below thumb pages cleanly and clamps.
    const ViewRect rcMid = ScrollThumbRect(rcTrack, 10, 50);
    PAD_CHECK(ScrollTrackStep(rcMid, rcTrack.nTop, 10, 50) == 0);
    PAD_CHECK(ScrollTrackStep(rcMid, rcTrack.nBottom - 1, 10, 50) == 29);
    PAD_CHECK(ScrollTrackStep(rcMid, rcMid.nTop + 2, 10, 50) == 10);
}

}  // namespace

int main() {
    TestPlaces();
    TestGridPixels();
    TestHitSquaresAndPlacement();
    TestWrapping();
    TestScrollLimits();
    printf("RealmPage6ViewRules: %d checks, %d failed\n", g_nPadChecks, g_nPadFailures);
    return g_nPadFailures ? 1 : 0;
}
