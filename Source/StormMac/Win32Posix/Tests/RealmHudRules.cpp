// SPDX-License-Identifier: AGPL-3.0-or-later
// Tests of D2Client/UI/HudExtras.Rules.h and D2Client/UI/Hireables.Rules.h.
#include <stdio.h>
#include <string.h>

#include "Source/D2Client/UI/Hireables.Rules.h"
#include "Source/D2Client/UI/HudExtras.Rules.h"

using namespace D2Client::UI::HudExtras::Rules;
namespace Portrait = D2Client::UI::Hireables::Rules;

namespace {

int s_nChecks;
int s_nFailures;

#define CHECK(bCondition)                                          \
    do {                                                           \
        ++s_nChecks;                                               \
        if (!(bCondition)) {                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #bCondition); \
            ++s_nFailures;                                         \
        }                                                          \
    } while (false)

bool Clock(int nHour, int nMinute, const char* szWant) {
    char szOut[8];
    FormatClock(nHour, nMinute, szOut, sizeof(szOut));
    return strcmp(szOut, szWant) == 0;
}

bool Area(const char* szName, int nLevel, size_t nRoom, const char* szWant) {
    uint16_t awName[64] = {};
    uint16_t awOut[64];
    for (size_t i = 0; szName[i]; ++i) {
        awName[i] = static_cast<uint16_t>(szName[i]);
    }
    FormatAreaName(awName, nLevel, awOut, nRoom);
    size_t i = 0;
    for (; szWant[i]; ++i) {
        if (awOut[i] != static_cast<uint16_t>(szWant[i])) {
            return false;
        }
    }
    return awOut[i] == 0;
}

// Stand-in for Font6: 8 px for 'W', 6 px for every other glyph.
int32_t MeasureName(const uint16_t* wszName) {
    int32_t nWidth = 0;
    for (; *wszName; ++wszName) {
        nWidth += *wszName == 'W' ? 8 : 6;
    }
    return nWidth;
}

bool Name(const char* szName, int32_t nMaxWidth, const char* szWant) {
    uint16_t awName[32] = {};
    for (size_t i = 0; szName[i]; ++i) {
        awName[i] = static_cast<uint16_t>(szName[i]);
    }
    const int32_t nWidth = Portrait::TruncateNameToWidth(awName, 32, nMaxWidth, MeasureName);
    size_t i = 0;
    for (; szWant[i]; ++i) {
        if (awName[i] != static_cast<uint16_t>(szWant[i])) {
            return false;
        }
    }
    return awName[i] == 0 && nWidth == MeasureName(awName);
}

void TestPortraitNames() {
    CHECK(Name("XplayExpBarb", Portrait::kDefaultNameMaxWidth, "XplayExpBar"));
    CHECK(Name("XplayExpBarb", Portrait::kPartyNameMaxWidth, "XplayExpBarb"));
    CHECK(Name("XplayExpBarb123", Portrait::kPartyNameMaxWidth, "XplayExpBarb123"));
    CHECK(Name("WWWWWWWWWWWWWWW", Portrait::kPartyNameMaxWidth, "WWWWWWWWWWWW"));
    CHECK(Name("XplayExpBarb {CLAN}", Portrait::kPartyNameMaxWidth, "XplayExpBarb {CL"));

    CHECK(Name("", Portrait::kPartyNameMaxWidth, ""));
    CHECK(Name("Barb", 0, ""));
    CHECK(Name("W", 7, ""));

    CHECK(Portrait::TruncateNameToWidth(nullptr, 32, Portrait::kPartyNameMaxWidth, MeasureName) == 0);

    uint16_t awOne[2] = {'A', 'B'};
    CHECK(Portrait::TruncateNameToWidth(awOne, 1, Portrait::kPartyNameMaxWidth, MeasureName) == 0);
    CHECK(awOne[0] == 0 && awOne[1] == 'B');

    uint16_t awOpen[5] = {'A', 'B', 'C', 'D', 'E'};
    CHECK(Portrait::TruncateNameToWidth(awOpen, 4, Portrait::kPartyNameMaxWidth, MeasureName) == 18);
    CHECK(awOpen[3] == 0 && awOpen[4] == 'E');

    CHECK(Portrait::PlaceCenteredPortraitNameX(Portrait::kPortraitStartX, 40) == 17);
    CHECK(Portrait::PlaceCenteredPortraitNameX(Portrait::kPortraitStartX, 74) == 0);
    CHECK(Portrait::PlaceCenteredPortraitNameX(Portrait::kPortraitStartX, 96) == 0);

    for (int k = 0; k + 2 < 8; ++k) {
        const int32_t nWidth = Portrait::kPartyNameMaxWidth;
        const int32_t nPortrait = Portrait::kPortraitStartX + k * Portrait::kPortraitStepX;
        const int32_t nEnd = Portrait::PlaceCenteredPortraitNameX(nPortrait, nWidth) + nWidth;
        const int32_t nNext = Portrait::PlaceCenteredPortraitNameX(nPortrait + 2 * Portrait::kPortraitStepX, nWidth);
        CHECK(nNext - nEnd >= (k == 0 ? 5 : 16));
    }
}

}  // namespace

int main() {
    TestPortraitNames();

    CHECK(Clock(0, 0, "00:00"));
    CHECK(Clock(9, 5, "09:05"));
    CHECK(Clock(23, 59, "23:59"));
    CHECK(Clock(24, 0, "--:--"));
    CHECK(Clock(-1, 0, "--:--"));
    CHECK(Clock(12, 60, "--:--"));
    CHECK(Clock(12, -1, "--:--"));

    CHECK(Area("Rogue Encampment", 0, 64, "Rogue Encampment"));
    CHECK(Area("Rogue Encampment", -3, 64, "Rogue Encampment"));
    CHECK(Area("Blood Moor", 1, 64, "Blood Moor (Level 1)"));
    CHECK(Area("Worldstone Keep", 85, 64, "Worldstone Keep (Level 85)"));
    CHECK(Area("Blood Moor", 67, 13, "Blood Moor ("));
    CHECK(Area("Blood Moor", 67, 1, ""));

    const Rect tBlock = {700, 8, 784, 40};
    CHECK(PlaceBelowObstacles(tBlock, nullptr, 0) == 0);
    const Rect aAway[] = {{0, 0, 200, 100}, {700, 40, 784, 80}, {600, 0, 700, 60}};  // touching is no overlap
    CHECK(PlaceBelowObstacles(tBlock, aAway, 3) == 0);
    const Rect aButton[] = {{740, 4, 790, 50}};
    CHECK(PlaceBelowObstacles(tBlock, aButton, 1) == 42);
    // The second button down the column is met only after the first has pushed the block, whatever the order.
    const Rect aColumn[] = {{740, 60, 790, 100}, {740, 4, 790, 50}};
    const int nShift = PlaceBelowObstacles(tBlock, aColumn, 2);
    CHECK(nShift == 92);
    for (const Rect& t : aColumn) {
        CHECK(!(tBlock.nTop + nShift < t.nBottom && tBlock.nBottom + nShift > t.nTop));
    }

    printf("%d checks, %d failures\n", s_nChecks, s_nFailures);
    return s_nFailures ? 1 : 0;
}
