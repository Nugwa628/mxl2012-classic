// SPDX-License-Identifier: AGPL-3.0-or-later
// Extra lines on the HUD and the automap (HudExtras.h).
#include "Source/D2Client/UI/HudExtras.h"

#include "Source/D2Headers/d2_platform.h"

#if D2_BACKEND_POSIX

#include <time.h>

#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/UI/Automap.data.h"
#include "Source/D2Client/UI/HudExtras.Rules.h"
#include "Source/D2Client/UI/Path.h"
#include "Source/D2Client/UI/ui.h"
#include "Source/D2Lang/D2Lang.h"
#include "Source/D2Win/Src/D2WinFont.h"
#include "Source/StormMac/Win32Posix/Win32PosixPad.h"

namespace D2Client::UI::HudExtras {

namespace {

namespace Pad = ::Win32Posix::Pad;

constexpr int kFont16 = 1;
constexpr int kGold = 4;
constexpr int kLineHeight = 0x10;
constexpr int kMargin = 0x10;
constexpr int kBaseline = 0x18;
constexpr int kMaxLines = 2;

struct Lines {
    uint16_t awLine[kMaxLines][64];
    int nLines;
};

void Add(Lines* pLines, const char* szText) {
    D2Lang::toUnicode(pLines->awLine[pLines->nLines++], const_cast<char*>(szText), 64);
}

Lines BuildLines() {
    const Pad::Settings& tSettings = Pad::GetSettings();
    Lines tLines = {};
    if (tSettings.bClock) {
        const time_t nNow = time(nullptr);
        tm tLocal = {};
#ifdef _WIN32
        const bool bKnown = localtime_s(&tLocal, &nNow) == 0;
#else
        const bool bKnown = localtime_r(&nNow, &tLocal) != nullptr;
#endif
        char szClock[8];
        Rules::FormatClock(bKnown ? tLocal.tm_hour : -1, tLocal.tm_min, szClock, sizeof(szClock));
        Add(&tLines, szClock);
    }
    if (tSettings.bShowFps) {
        char szStats[64];
        snprintf(szStats, sizeof(szStats), "FPS %u  Ping %u", static_cast<unsigned>(GAME::Rendering::fps), static_cast<unsigned>(GAME::Game::GetPing()));
        Add(&tLines, szStats);
    }
    return tLines;
}

// Right aligned, the first line's baseline at nY. The font is selected.
void DrawLines(Lines* pLines, int nY) {
    for (int i = 0; i < pLines->nLines; i++) {
        const int nWidth = D2Win::Src::D2WinFont::DrawText0(pLines->awLine[i]);
        D2Win::Src::D2WinFont::D2WinFontDrawText(pLines->awLine[i], SpellSel::WindowSizeX - nWidth - kMargin, nY + i * kLineHeight, kGold, 0);
    }
}

// The touch controls as game pixels; how many.
int ListObstacles(Rules::Rect* pRects) {
    Pad::TouchControl aControls[Pad::kMaxTouchControls];
    const int nControls = Pad::GetTouchControls(aControls, Pad::kMaxTouchControls);
    int nWidth, nHeight;
    if (nControls == 0 || !Pad::GetGameSize(&nWidth, &nHeight) || nWidth <= 0 || nHeight <= 0) {
        return 0;
    }
    const float fScaleX = static_cast<float>(ui::ScreenSizeX) / static_cast<float>(nWidth);
    const float fScaleY = static_cast<float>(Inv::ScreenSizeY) / static_cast<float>(nHeight);
    int nRects = 0;
    for (int i = 0; i < nControls; i++) {
        const Pad::TouchControl& t = aControls[i];
        float fLeft = 0.0f, fTop = 0.0f, fRight = 0.0f, fBottom = 0.0f;
        Pad::WindowToGame(t.fX - t.fHalfWidth, t.fY - t.fHalfHeight, &fLeft, &fTop);  // false outside the picture, still written
        Pad::WindowToGame(t.fX + t.fHalfWidth, t.fY + t.fHalfHeight, &fRight, &fBottom);
        pRects[nRects++] = {static_cast<int>(fLeft * fScaleX), static_cast<int>(fTop * fScaleY),
                            static_cast<int>(fRight * fScaleX) + 1, static_cast<int>(fBottom * fScaleY) + 1};
    }
    return nRects;
}

// Draws the lines right-aligned below any touch controls unless a right panel covers that corner.
// Returns the Y offset below the last drawn line, or nBaseline if skipped.
int DrawBlock(Lines* pLines, int nBaseline) {
    const uint32_t eBorderType = Path::DrawGetTypeOfBorder();
    if (pLines->nLines == 0 || eBorderType == 1 || eBorderType == 3) {
        return nBaseline;
    }
    int nWidest = 0;
    for (int i = 0; i < pLines->nLines; i++) {
        const int nWidth = D2Win::Src::D2WinFont::DrawText0(pLines->awLine[i]);
        nWidest = nWidth > nWidest ? nWidth : nWidest;
    }
    const int nRight = SpellSel::WindowSizeX - kMargin;
    const Rules::Rect tBlock = {nRight - nWidest, nBaseline - kLineHeight, nRight, nBaseline + (pLines->nLines - 1) * kLineHeight};
    Rules::Rect aObstacles[Pad::kMaxTouchControls];
    const int nObstacles = ListObstacles(aObstacles);
    const int nDrawY = nBaseline + Rules::PlaceBelowObstacles(tBlock, aObstacles, nObstacles);
    DrawLines(pLines, nDrawY);
    return nDrawY + pLines->nLines * kLineHeight;
}

}  // namespace

void Draw() {
    if (ui::GetUIFlag(UI_AUTOMAP)) {  // the automap draws its own right column
        return;
    }
    Lines tLines = BuildLines();
    if (tLines.nLines == 0) {
        return;
    }
    const int nPrevFont = D2Win::Src::D2WinFont::SetAndReturnLastFont(kFont16);
    DrawBlock(&tLines, kBaseline);
    D2Win::Src::D2WinFont::SetAndReturnLastFont(nPrevFont);
}

void ToggleStats() {
    Pad::Settings tSettings = Pad::GetSettings();
    tSettings.bShowFps = !tSettings.bShowFps;
    if (!Pad::SaveSettings(tSettings)) {
        fprintf(stderr, "Win32Posix: cannot save the FPS and ping switch\n");
    }
}

// The automap has selected its font; its right column goes on below the last line, honoring touch obstacles and right panels.
void DrawAutomapClock() {
    Lines tLines = BuildLines();
    Automap::AUTOMAP_TextHeightOffset = DrawBlock(&tLines, Automap::AUTOMAP_TextHeightOffset);
}

}  // namespace D2Client::UI::HudExtras

#else

namespace D2Client::UI::HudExtras {

void Draw() {}

void ToggleStats() {}

void DrawAutomapClock() {}

}  // namespace D2Client::UI::HudExtras

#endif  // D2_BACKEND_POSIX
