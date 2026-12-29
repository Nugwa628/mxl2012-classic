// The charm page's panel on the screen (ExtraPages.h), drawn from the player's own game files. Ours, not reconstructed.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Client/UI/ExtraPages.h"

#if D2_BACKEND_POSIX

#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "Source/D2CMP/Src/CelCmp.h"
#include "Source/D2Client/Core/Archive.h"
#include "Source/D2Client/D2Client.globals.h"
#include "Source/D2Client/D2GfxDataStrc.h"
#include "Source/D2Client/Engine/Cursor.h"
#include "Source/D2Client/Engine/Gfx.h"
#include "Source/D2Client/Game/Game.h"
#include "Source/D2Client/Game/Select.h"
#include "Source/D2Client/Sound/Sound.h"
#include "Source/D2Client/UI/Dialog.h"
#include "Source/D2Client/UI/ExtraPages.View.h"
#include "Source/D2Client/UI/Inv.data.h"
#include "Source/D2Client/UI/Inv.h"
#include "Source/D2Client/UI/Path.h"
#include "Source/D2Client/UI/Text.h"
#include "Source/D2Client/UI/ui.h"
#include "Source/D2Client/Unit/Item.h"
#include "Source/D2Client/Unit/Player.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/ItemTbls.h"
#include "Source/D2Common/Inventory/Inventory.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/Stats/StatsEx.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Common/Units/Units.inline.h"
#include "Source/D2Headers/D2UnitAccess.h"
#include "Source/D2Headers/d2_enums.h"
#include "Source/D2Lang/D2Lang.h"
#include "Source/D2Win/D2Win.h"
#include "Source/D2gfx/D2gfx.public.h"
#include "Source/Fog/Fog.h"
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"

#define D2_ALLOC_AT(size, szFile, nLine) Fog::Memory::AllocClientMemory((size), (szFile), (nLine), 0)

namespace D2Client::UI::Inv {
// Inv.cpp's helpers for this panel.
void SetHoveredItem(D2UnitStrc* pItem, int nCenterX, int nTopY, int nBottomY);
D2UnitStrc* GetHoveredItem();
}  // namespace D2Client::UI::Inv

namespace D2Client::UI::ExtraPages {

namespace Pad = ::Win32Posix::Pad;
namespace Font = D2Win::Src::D2WinFont;
namespace Palette = D2Win::Src::D2WinPalette;

namespace {

constexpr int kFont8 = 0, kFont16 = 1;
constexpr int kWhite = 0, kBlue = 3, kGold = 4, kGrey = 5;
constexpr int kKeyShift = 0x10, kKeyCtrl = 0x11;
constexpr uint32_t kVkPageUp = 0x21, kVkPageDown = 0x22, kVkI = 0x49;
constexpr int kButtonBlank = 0, kButtonClose = 10;
constexpr int kInGrid = 1;

constexpr const char* kSettingsSection = "Charms";

// Stand-in BonusLine / ListBonuses until page6c lands ExtraPages.Bonuses.cpp on realm-client.
struct StandInBonusLine {
    enum Kind : uint8_t { kName, kNameOff, kBonus, kBonusOff, kMuted };
    Kind eKind;
    uint16_t wsz[128];
};

constexpr uint32_t ItemCode(const char (&sz)[5]) {
    return static_cast<uint32_t>(static_cast<uint8_t>(sz[0])) | (static_cast<uint32_t>(static_cast<uint8_t>(sz[1])) << 8) |
           (static_cast<uint32_t>(static_cast<uint8_t>(sz[2])) << 16) | (static_cast<uint32_t>(static_cast<uint8_t>(sz[3])) << 24);
}

// ---- palette-indexed image builder ----

struct Picture {
    int nWidth = 0, nHeight = 0;
    std::vector<int16_t> aPixels;  // -1: transparent

    Picture() = default;
    Picture(int w, int h) : nWidth(w), nHeight(h), aPixels(static_cast<size_t>(w) * h, -1) {}
    int16_t& At(int x, int y) { return aPixels[static_cast<size_t>(y) * nWidth + x]; }
    int16_t At(int x, int y) const { return aPixels[static_cast<size_t>(y) * nWidth + x]; }
};

struct Rect {
    int x0, y0, x1, y1;
};

constexpr Rect kFullFrames[4] = {{0, 0, 256, 256}, {256, 0, 320, 256}, {0, 256, 256, 432}, {256, 256, 320, 432}};
constexpr Rect kGridPlainFrames[4] = {{0, 0, 256, 256}, {256, 0, 320, 256}, {0, 256, 256, kViewGridPanelHeight}, {256, 256, 320, kViewGridPanelHeight}};

void FillRect(Picture& t, int x0, int y0, int x1, int y1, int16_t nColor) {
    const int nLX = std::max(0, x0), nRX = std::min(t.nWidth, x1);
    const int nTY = std::max(0, y0), nBY = std::min(t.nHeight, y1);
    for (int y = nTY; y < nBY; y++) {
        for (int x = nLX; x < nRX; x++) {
            t.At(x, y) = nColor;
        }
    }
}

void DrawPixel(Picture& t, int x, int y, int16_t nColor) {
    if (x >= 0 && y >= 0 && x < t.nWidth && y < t.nHeight) {
        t.At(x, y) = nColor;
    }
}

void DrawHLine(Picture& t, int x0, int x1, int y, int16_t nColor) {
    for (int x = x0; x <= x1; x++) {
        DrawPixel(t, x, y, nColor);
    }
}

void DrawVLine(Picture& t, int x, int y0, int y1, int16_t nColor) {
    for (int y = y0; y <= y1; y++) {
        DrawPixel(t, x, y, nColor);
    }
}

void DrawOutline(Picture& t, int x0, int y0, int x1, int y1, int16_t nColor) {
    DrawHLine(t, x0, x1, y0, nColor);
    DrawHLine(t, x0, x1, y1, nColor);
    DrawVLine(t, x0, y0, y1, nColor);
    DrawVLine(t, x1, y0, y1, nColor);
}

void DrawThickLine(Picture& t, int x0, int y0, int x1, int y1, int16_t nColor) {
    const int nDX = std::abs(x1 - x0), nDY = std::abs(y1 - y0);
    const int nSteps = std::max(nDX, nDY);
    if (nSteps == 0) {
        DrawPixel(t, x0, y0, nColor);
        return;
    }
    for (int i = 0; i <= nSteps; i++) {
        const int x = x0 + (x1 - x0) * i / nSteps;
        const int y = y0 + (y1 - y0) * i / nSteps;
        DrawPixel(t, x, y, nColor);
        if (nDX >= nDY) {
            DrawPixel(t, x, y + 1, nColor);
        } else {
            DrawPixel(t, x + 1, y, nColor);
        }
    }
}

void Paste(Picture& tTo, const Picture& tFrom, Rect rc, int nX, int nY, bool bFlipX = false, bool bFlipY = false) {
    for (int y = rc.y0; y < rc.y1; y++) {
        for (int x = rc.x0; x < rc.x1; x++) {
            const int nToX = nX + (bFlipX ? rc.x1 - 1 - x : x - rc.x0);
            const int nToY = nY + (bFlipY ? rc.y1 - 1 - y : y - rc.y0);
            if (x < 0 || y < 0 || x >= tFrom.nWidth || y >= tFrom.nHeight || nToX < 0 || nToY < 0 || nToX >= tTo.nWidth ||
                nToY >= tTo.nHeight) {
                continue;
            }
            if (const int16_t n = tFrom.At(x, y); n >= 0) {
                tTo.At(nToX, nToY) = n;
            }
        }
    }
}

void PasteScaled(Picture& tTo, const Picture& tFrom, Rect rcSrc, Rect rcDst, bool bFlipY = false) {
    const int nSW = rcSrc.x1 - rcSrc.x0, nSH = rcSrc.y1 - rcSrc.y0;
    const int nDW = rcDst.x1 - rcDst.x0, nDH = rcDst.y1 - rcDst.y0;
    if (nSW <= 0 || nSH <= 0 || nDW <= 0 || nDH <= 0) {
        return;
    }
    for (int dy = 0; dy < nDH; dy++) {
        const int sy = rcSrc.y0 + (bFlipY ? (nSH - 1 - dy * nSH / nDH) : (dy * nSH / nDH));
        const int ty = rcDst.y0 + dy;
        if (sy < 0 || sy >= tFrom.nHeight || ty < 0 || ty >= tTo.nHeight) {
            continue;
        }
        for (int dx = 0; dx < nDW; dx++) {
            const int sx = rcSrc.x0 + dx * nSW / nDW;
            const int tx = rcDst.x0 + dx;
            if (sx < 0 || sx >= tFrom.nWidth || tx < 0 || tx >= tTo.nWidth) {
                continue;
            }
            if (const int16_t n = tFrom.At(sx, sy); n >= 0) {
                tTo.At(tx, ty) = n;
            }
        }
    }
}

// 9-slice stretch matching draw2.py nine(s, w, h, c=4).
Picture NineSlice(const Picture& tSrc, Rect rcSrc, int nW, int nH, int nC = 4) {
    Picture tOut(nW, nH);
    const int axSrc[4] = {rcSrc.x0, rcSrc.x0 + nC, rcSrc.x1 - nC, rcSrc.x1};
    const int aySrc[4] = {rcSrc.y0, rcSrc.y0 + nC, rcSrc.y1 - nC, rcSrc.y1};
    const int axDst[4] = {0, nC, nW - nC, nW};
    const int ayDst[4] = {0, nC, nH - nC, nH};
    for (int iy = 0; iy < 3; iy++) {
        for (int ix = 0; ix < 3; ix++) {
            PasteScaled(tOut, tSrc, {axSrc[ix], aySrc[iy], axSrc[ix + 1], aySrc[iy + 1]},
                        {axDst[ix], ayDst[iy], axDst[ix + 1], ayDst[iy + 1]});
        }
    }
    return tOut;
}

Picture Decode(const DC6* pImage, int nFrame) {
    const DC6Block* pBlock = pImage->pBlocks[nFrame];
    Picture t(pBlock->nWidth, pBlock->nHeight);
    const uint8_t* p = reinterpret_cast<const uint8_t*>(pBlock->data);
    const uint8_t* const pEnd = p + pBlock->nLength;
    for (int x = 0, y = t.nHeight - 1; p < pEnd && y >= 0;) {
        const int n = *p++;
        if (n == 0x80) {
            x = 0;
            y--;
        } else if (n & 0x80) {
            x += n & 0x7f;
        } else {
            for (int i = 0; i < n && p < pEnd; i++, x++, p++) {
                if (x < t.nWidth) {
                    t.At(x, y) = *p;
                }
            }
        }
    }
    return t;
}

void AddInt(std::vector<uint8_t>& a, int32_t n) {
    for (int i = 0; i < 4; i++) {
        a.push_back(static_cast<uint8_t>(static_cast<uint32_t>(n) >> 8 * i));
    }
}

std::vector<uint8_t> EncodeBlock(const Picture& t, Rect rc) {
    std::vector<uint8_t> aData;
    for (int y = rc.y1 - 1; y >= rc.y0; y--) {
        for (int x = rc.x0; x < rc.x1;) {
            const bool bEmpty = t.At(x, y) < 0;
            int n = 1;
            while (n < 0x7f && x + n < rc.x1 && (t.At(x + n, y) < 0) == bEmpty) {
                n++;
            }
            aData.push_back(static_cast<uint8_t>(bEmpty ? 0x80 | n : n));
            for (int k = 0; !bEmpty && k < n; k++) {
                aData.push_back(static_cast<uint8_t>(t.At(x + k, y)));
            }
            x += n;
        }
        aData.push_back(0x80);
    }
    std::vector<uint8_t> aBlock;
    const int32_t aHead[] = {0, rc.x1 - rc.x0, rc.y1 - rc.y0, 0, 0, 0, 0, static_cast<int32_t>(aData.size())};
    for (const int32_t n : aHead) {
        AddInt(aBlock, n);
    }
    aBlock.insert(aBlock.end(), aData.begin(), aData.end());
    aBlock.insert(aBlock.end(), 3, 0xee);
    return aBlock;
}

DC6* FinalizeDC6(const std::vector<std::vector<uint8_t>>& aBlocks, const char* szName) {
    std::vector<uint8_t> aFile;
    const int32_t nFrames = static_cast<int32_t>(aBlocks.size());
    for (const int32_t n : {6, 1, 0, static_cast<int32_t>(0xeeeeeeee), 1, nFrames}) {
        AddInt(aFile, n);
    }
    size_t nAt = aFile.size() + static_cast<size_t>(nFrames) * 4;
    for (const auto& a : aBlocks) {
        AddInt(aFile, static_cast<int32_t>(nAt));
        nAt += a.size();
    }
    for (const auto& a : aBlocks) {
        aFile.insert(aFile.end(), a.begin(), a.end());
    }
    void* pFile = D2_ALLOC_AT(aFile.size(), __FILE__, __LINE__);
    memcpy(pFile, aFile.data(), aFile.size());
    DC6* pImage = nullptr;
    char szFile[] = "ExtraPages.Panel.cpp";
    D2CMP::SRC::CelCmp::FixupPointersAndPrepare(static_cast<DC6*>(pFile), &pImage, szFile, __LINE__, -1, const_cast<char*>(szName));
    return pImage;
}

// Check existence first because ImageLoadDC6Ex halts on a missing file.
DC6* LoadDC6(const std::string& sName) {
    std::string sFile = "DATA\\GLOBAL\\" + sName + ".dc6";
    D2MPQFileStrc* pFile = nullptr;
    if (!Fog::Source::SFile::SFileOpenFileThunk(sFile.data(), &pFile)) {
        return nullptr;
    }
    Fog::Source::SFile::ErrorManagerFCloseFile(pFile);
    sFile.resize(sFile.size() - 4);
    return Core::Archive::ImageLoadDC6Ex(sFile.data(), 0);
}

bool LoadPanel4(const char* szName, Picture* pt) {
    DC6* p = LoadDC6(szName);
    const bool bGood = p && p->nFrames >= 4;
    for (int i = 0; bGood && i < 4; i++) {
        const Picture t = Decode(p, i);
        Paste(*pt, t, {0, 0, t.nWidth, t.nHeight}, kFullFrames[i].x0, kFullFrames[i].y0);
    }
    Core::Archive::DC6FreeAndDelete(p);
    return bGood;
}

// Crops transparent border and scales to fit within nMax x nMax, preserving aspect ratio.
Picture ScaleSpriteToFit(const Picture& tSrc, int nMax) {
    int x0 = tSrc.nWidth, y0 = tSrc.nHeight, x1 = 0, y1 = 0;
    for (int y = 0; y < tSrc.nHeight; y++) {
        for (int x = 0; x < tSrc.nWidth; x++) {
            if (tSrc.At(x, y) >= 0) {
                x0 = std::min(x0, x);
                y0 = std::min(y0, y);
                x1 = std::max(x1, x + 1);
                y1 = std::max(y1, y + 1);
            }
        }
    }
    if (x1 <= x0 || y1 <= y0) {
        return {};
    }
    const int nW = x1 - x0, nH = y1 - y0;
    const double fScale = std::min({1.0, static_cast<double>(nMax) / nW, static_cast<double>(nMax) / nH});
    const int nOutW = std::max(1, static_cast<int>(std::lround(nW * fScale)));
    const int nOutH = std::max(1, static_cast<int>(std::lround(nH * fScale)));
    Picture tOut(nOutW, nOutH);
    PasteScaled(tOut, tSrc, {x0, y0, x1, y1}, {0, 0, nOutW, nOutH});
    return tOut;
}

Picture LoadCharmSprite() {
    static constexpr uint32_t kCodes[] = {ItemCode("a56 "), ItemCode("a55 "), ItemCode("cm1 "), ItemCode("cm2 "), ItemCode("cm3 ")};
    for (const uint32_t dwCode : kCodes) {
        int nClassId = -1;
        D2ItemsTxt* pTxt = D2Common::DATATBLS::ItemTbls::ConvertItemCodeToClassIdAndGetItemsTxtLine(dwCode, &nClassId);
        if (pTxt && pTxt->szInvFile[0]) {
            if (DC6* p = LoadDC6(std::string("items\\") + pTxt->szInvFile)) {
                Picture t = p->nFrames > 0 ? Decode(p, 0) : Picture();
                Core::Archive::DC6FreeAndDelete(p);
                if (t.nWidth > 0 && t.nHeight > 0) {
                    return t;
                }
            }
        }
    }
    return {};
}

// ---- state ----

struct Art {
    DC6* pGridBorder = nullptr;  // 320x432 (4 frames): grid + stone below
    DC6* pGridPlain = nullptr;   // 320x351 (4 frames): grid open below (640x480)
    DC6* pStats = nullptr;       // 320x432 (4 frames): bonus box
    DC6* pSmallBtns = nullptr;   // 8 frames of 24x24: grid off/on, stats off/on, sum, by, charm off/on
    DC6* pLargeInvBtn = nullptr; // 2 frames of 32x32: buysellbtn 0/1 + charm icon
    bool bLoaded = false;
    bool bFailed = false;
};

Art s_tArt;
bool s_bSettingsLoaded = false;
bool s_bOpen = true;
Page s_ePage = kPageGrid;
bool s_bByCharm = false;
bool s_bButtonOption = true;

bool s_bMove = false;
bool s_bPressed = false;
Target s_tPressed = {};
bool s_bExclusionOwned = false;
int s_nBonusScroll = 0;
int s_nWheelAccum = 0;
bool s_bDraggingScroll = false;
int s_nDragGrabY = 0;
int s_nDragThumbH = kViewScrollMinThumbH;

bool s_bTouchDragging = false;
bool s_bTouchDragOnTrack = false;
int s_nTouchDragStartY = 0;
int s_nTouchDragStartScroll = 0;

std::vector<WrappedBonusLine> s_aWrapped;
std::vector<StandInBonusLine> s_aStandIn;

// ---- settings persistence ----

void EnsureSettingsLoaded() {
    if (s_bSettingsLoaded) {
        return;
    }
    s_bSettingsLoaded = true;
    const char* szIni = POSIX_SettingsFile();
    if (!szIni || !*szIni) {
        return;
    }
    s_bOpen = GetPrivateProfileIntA(kSettingsSection, "Open", 1, szIni) != 0;
    s_ePage = GetPrivateProfileIntA(kSettingsSection, "Page", 0, szIni) != 0 ? kPageBonuses : kPageGrid;
    s_bByCharm = GetPrivateProfileIntA(kSettingsSection, "ByCharm", 0, szIni) != 0;
    s_bButtonOption = GetPrivateProfileIntA(kSettingsSection, "Button", 1, szIni) != 0;
}

void SaveSettingBool(const char* szKey, bool bVal) {
    const char* szIni = POSIX_SettingsFile();
    if (szIni && *szIni) {
        WritePrivateProfileStringA(kSettingsSection, szKey, bVal ? "1" : "0", szIni);
    }
}

// ---- art building ----

Picture MakeB24Base(bool bOn, uint8_t nGold, uint8_t nGrey, uint8_t nBgOn, uint8_t nBgOff) {
    Picture t(kViewPageBtnSize, kViewPageBtnSize);
    FillRect(t, 0, 0, kViewPageBtnSize, kViewPageBtnSize, bOn ? nGold : nGrey);
    FillRect(t, 1, 1, kViewPageBtnSize - 1, kViewPageBtnSize - 1, bOn ? nBgOn : nBgOff);
    return t;
}

DC6* MakeSmallButtons(const Picture& tCharmSprite) {
    const uint8_t nGold = Palette::GetColorFromCurrentPallete(191, 169, 105);
    const uint8_t nMuted = Palette::GetColorFromCurrentPallete(140, 120, 72);
    const uint8_t nGrey = Palette::GetColorFromCurrentPallete(120, 120, 116);
    const uint8_t nBgOn = Palette::GetColorFromCurrentPallete(40, 34, 22);
    const uint8_t nBgOff = Palette::GetColorFromCurrentPallete(14, 13, 12);
    const uint8_t nBlueDot = Palette::GetColorFromCurrentPallete(90, 120, 210);

    std::vector<std::vector<uint8_t>> aBlocks;
    const auto Push = [&](const Picture& t) { aBlocks.push_back(EncodeBlock(t, {0, 0, kViewPageBtnSize, kViewPageBtnSize})); };

    // 0, 1: grid off, grid on
    for (const bool bOn : {false, true}) {
        Picture t = MakeB24Base(bOn, nGold, nGrey, nBgOn, nBgOff);
        for (int i = 0; i < 4; i++) {
            DrawVLine(t, 5 + i * 5, 6, 16, nGold);
        }
        for (int i = 0; i < 3; i++) {
            DrawHLine(t, 5, 20, 6 + i * 5, nGold);
        }
        Push(t);
    }
    // 2, 3: stats off, stats on
    for (const bool bOn : {false, true}) {
        Picture t = MakeB24Base(bOn, nGold, nGrey, nBgOn, nBgOff);
        DrawOutline(t, 6, 4, 17, 19, nMuted);
        for (int k = 0; k < 4; k++) {
            DrawHLine(t, 8, 15 - 2 * (k % 2), 7 + 3 * k, nGold);
        }
        Push(t);
    }
    // 4: sum (sigma)
    {
        Picture t = MakeB24Base(false, nGold, nGrey, nBgOn, nBgOff);
        DrawThickLine(t, 17, 6, 7, 6, nGold);
        DrawThickLine(t, 7, 6, 12, 11, nGold);
        DrawThickLine(t, 12, 11, 7, 17, nGold);
        DrawThickLine(t, 7, 17, 17, 17, nGold);
        Push(t);
    }
    // 5: by charm (bullet list)
    {
        Picture t = MakeB24Base(false, nGold, nGrey, nBgOn, nBgOff);
        for (int k = 0; k < 3; k++) {
            FillRect(t, 5, 5 + 5 * k, 8, 8 + 5 * k, nBlueDot);
            DrawHLine(t, 10, 18, 6 + 5 * k, nGold);
        }
        Push(t);
    }
    // 6, 7: 24x24 charm button (normal, pressed) for 640x480
    const Picture tSmallCharm = ScaleSpriteToFit(tCharmSprite, 18);
    for (const bool bPressed : {false, true}) {
        Picture t = MakeB24Base(bPressed, nGold, nGrey, nBgOn, nBgOff);
        if (tSmallCharm.nWidth > 0) {
            const int nOX = (kViewPageBtnSize - tSmallCharm.nWidth) / 2 + (bPressed ? 1 : 0);
            const int nOY = (kViewPageBtnSize - tSmallCharm.nHeight) / 2 + (bPressed ? 1 : 0);
            Paste(t, tSmallCharm, {0, 0, tSmallCharm.nWidth, tSmallCharm.nHeight}, nOX, nOY);
        } else {
            DrawOutline(t, 7, 7, 16, 16, nGold);
        }
        Push(t);
    }
    return FinalizeDC6(aBlocks, "charms small buttons");
}

DC6* MakeLargeInvButton(const Picture& tCharmSprite) {
    DC6* pBtn = ui::GetBuySellBtnDC6();
    if (!pBtn || pBtn->nFrames < 2) {
        return nullptr;
    }
    const Picture tCharm = ScaleSpriteToFit(tCharmSprite, 26);
    const uint8_t nGold = Palette::GetColorFromCurrentPallete(191, 169, 105);
    std::vector<std::vector<uint8_t>> aBlocks;
    for (int i = 0; i < 2; i++) {
        Picture t = Decode(pBtn, kButtonBlank + i);
        if (tCharm.nWidth > 0) {
            const int nOX = (t.nWidth - tCharm.nWidth) / 2 + i;
            const int nOY = (t.nHeight - tCharm.nHeight) / 2 + i;
            Paste(t, tCharm, {0, 0, tCharm.nWidth, tCharm.nHeight}, nOX, nOY);
        } else {
            DrawOutline(t, 9, 9, t.nWidth - 10, t.nHeight - 10, nGold);
        }
        aBlocks.push_back(EncodeBlock(t, {0, 0, t.nWidth, t.nHeight}));
    }
    return FinalizeDC6(aBlocks, "charms inv button");
}

bool EnsureArt() {
    if (s_tArt.bLoaded) {
        return true;
    }
    if (s_tArt.bFailed) {
        return false;
    }
    Picture tStash(kViewPanelWidth, kViewPanelHeight);
    Picture tStone(kViewPanelWidth, kViewPanelHeight);
    if (!LoadPanel4("ui\\panel\\tradestash", &tStash) || !LoadPanel4("ui\\menu\\questbackground", &tStone)) {
        s_tArt.bFailed = true;
        return false;
    }
    const uint8_t nDark = Palette::GetColorFromCurrentPallete(10, 9, 8);

    // Base body: tradestash with middle area blackened and header coin erased.
    Picture tBody = tStash;
    FillRect(tBody, 17, 83, 305, 370, nDark);
    Paste(tBody, tStash, {150, 18, 161, 45}, 90, 18);

    // Grid panel with border (320x432): tiled quest stone below y=351 (darkened at draw time).
    Picture tGridBorder(kViewPanelWidth, kViewPanelHeight);
    for (int k = 0; k < 3; k++) {
        PasteScaled(tGridBorder, tStone, {4, 34, 316, 222}, {0, 188 * k, kViewPanelWidth, 188 * (k + 1)}, k % 2 != 0);
    }
    Paste(tGridBorder, tBody, {0, 0, kViewPanelWidth, 115}, 0, 0);
    Paste(tGridBorder, tStash, {0, 196, kViewPanelWidth, 373}, 0, 115);
    Paste(tGridBorder, tStash, {0, 373, kViewPanelWidth, kViewPanelHeight}, 0, 292);

    // Grid panel without border (640x480): 320x351, open below.
    Picture tGridPlain(kViewPanelWidth, kViewGridPanelHeight);
    Paste(tGridPlain, tGridBorder, {0, 0, kViewPanelWidth, kViewGridPanelHeight}, 0, 0);

    // Stats panel (320x432): body + 9-sliced bonus box at (20,115) size 282x251.
    Picture tStats = tBody;
    const Picture tBox = NineSlice(tStash, {72, 46, 250, 69}, kViewBonusBoxW, kViewBonusBoxH, 4);
    Paste(tStats, tBox, {0, 0, kViewBonusBoxW, kViewBonusBoxH}, kViewBonusBoxX, kViewBonusBoxY);

    std::vector<std::vector<uint8_t>> aBorderBlocks, aPlainBlocks, aStatsBlocks;
    for (int i = 0; i < 4; i++) {
        aBorderBlocks.push_back(EncodeBlock(tGridBorder, kFullFrames[i]));
        aPlainBlocks.push_back(EncodeBlock(tGridPlain, kGridPlainFrames[i]));
        aStatsBlocks.push_back(EncodeBlock(tStats, kFullFrames[i]));
    }
    s_tArt.pGridBorder = FinalizeDC6(aBorderBlocks, "charms grid panel");
    s_tArt.pGridPlain = FinalizeDC6(aPlainBlocks, "charms grid panel 640");
    s_tArt.pStats = FinalizeDC6(aStatsBlocks, "charms stats panel");

    const Picture tCharmSprite = LoadCharmSprite();
    s_tArt.pSmallBtns = MakeSmallButtons(tCharmSprite);
    s_tArt.pLargeInvBtn = MakeLargeInvButton(tCharmSprite);

    if (!s_tArt.pGridBorder || !s_tArt.pGridPlain || !s_tArt.pStats || !s_tArt.pSmallBtns) {
        FreeResources();
        s_tArt.bFailed = true;
        return false;
    }
    s_tArt.bLoaded = true;
    return true;
}

// ---- helpers ----

ViewLayout CurrentLayout() {
    EnsureSettingsLoaded();
    return LayoutFor(ui::ScreenSizeX, Inv::ScreenSizeY, s_ePage == kPageBonuses);
}

bool HasLeftPanel() {
    static const eD2UIvars kLeft[] = {UI_STASH,       UI_CUBE,        UI_NPCSHOP,    UI_MPTRADE,    UI_ANVIL,
                                      UI_STATSCREEN,  UI_QUESTSCREEN, UI_QUESTSCROLL, UI_WAYPOINT,   UI_PARTYSCREEN,
                                      UI_MERCINV,     UI_RECIPESCROLL, UI_GUILDVAULT, UI_0x1D,       UI_STEEGSTONE,
                                      UI_0x20,        UI_ESCMENU,     UI_CONFIG,     UI_HELPSCREEN, UI_MSGLOG};
    for (const eD2UIvars eFlag : kLeft) {
        if (ui::GetUIFlag(eFlag)) {
            return true;
        }
    }
    return Inv::g_nCurrentInventoryPage != 0;
}

D2UnitStrc* Player() { return UNIT::Player::GetPlayerUnitUI(); }

D2UnitStrc* HandItem() {
    D2UnitStrc* pPlayer = Player();
    return pPlayer && pPlayer->pInventory ? D2Common::INVENTORY::Inventory::INVENTORYGetHandItem(pPlayer->pInventory) : nullptr;
}

void ItemSize(D2UnitStrc* pItem, int* pnW, int* pnH) {
    uint8_t nW = 1, nH = 1;
    D2Common::ITEMS::Items::GetItemsTxtWidthAndHeight(pItem, reinterpret_cast<char*>(&nW), reinterpret_cast<char*>(&nH), "", 0);
    *pnW = nW;
    *pnH = nH;
}

Pad::PadRect ToPadRect(const ViewRect& rc) { return {rc.nLeft, rc.nTop, rc.nRight, rc.nBottom}; }

bool IsInPadRect(const Pad::PadRect& rc, int nX, int nY) {
    return nX >= rc.nLeft && nX < rc.nRight && nY >= rc.nTop && nY < rc.nBottom;
}

bool IsKeyDown(int nKey) { return (GetAsyncKeyState(nKey) & 0x8000) != 0; }

void UpdateBorderForInventory() {
    if (!ui::GetUIFlag(UI_INVENTORY) || HasLeftPanel()) {
        return;
    }
    Path::TypeOfUiOverlayOverWorld(IsShown() ? 3 : 1);
}

void UpdateExclusion(bool bActive, const ViewRect& rcPanel) {
    const bool bBlocked = Dialog::GetDialogCounter() != 0 || Text::IsScrollingTextActive() != 0;
    if (bActive && !bBlocked) {
        RECT rc = {rcPanel.nLeft - 1, rcPanel.nTop - 1, rcPanel.nRight, rcPanel.nBottom};
        GAME::Select::SetExclusionRect(&rc);
        s_bExclusionOwned = true;
    } else if (s_bExclusionOwned) {
        if (!bBlocked) {
            GAME::Select::SetExclusionRect(nullptr);
        }
        s_bExclusionOwned = false;
    }
}

void DrawFrameAt(DC6* pImage, int nFrame, int nX, int nY, DRAWMODE eMode = DRAW_SOLID) {
    if (!pImage || nFrame < 0 || nFrame >= pImage->nFrames || !pImage->pBlocks[nFrame]) {
        return;
    }
    D2GfxDataStrc t = {};
    t.pDC6 = pImage;
    t.nFrameNumber = nFrame;
    D2gfx::D2GFX::DrawImage(&t, nX, nY + pImage->pBlocks[nFrame]->nHeight - 1, -1, eMode, nullptr);
}

enum Align { kLeft, kCentre, kRight };

void Widen(const std::string& s, uint16_t* wsz, size_t nCap) {
    if (nCap == 0) {
        return;
    }
    std::string sCopy = s.substr(0, nCap - 1);
    memset(wsz, 0, nCap * sizeof(uint16_t));
    D2Lang::Unicode::UNISYS::win2Unicode(wsz, sCopy.data(), static_cast<int>(nCap - 1));
}

void DrawTextAt(const char* sz, int nX, int nBase, int nColor, int nFont, Align eAlign = kLeft) {
    uint16_t wsz[256];
    Widen(sz, wsz, 256);
    const int nOld = Font::SetAndReturnLastFont(nFont);
    const int nWidth = eAlign == kLeft ? 0 : Font::DrawText0(wsz);
    Font::D2WinFontDrawText(wsz, nX - (eAlign == kCentre ? nWidth / 2 : nWidth), nBase, nColor, 0);
    Font::SetAndReturnLastFont(nOld);
}

void DrawRectBorder(const ViewRect& rc, uint8_t nColor) {
    RECT r = {rc.nLeft, rc.nTop, rc.nRight, rc.nBottom};
    D2gfx::D2GFX::DrawRectEx(&r, nColor);
}

void DrawPadHighlight(const ViewRect& rc) {
    if (rc.Empty()) {
        return;
    }
    const uint8_t nHl = Palette::GetColorFromCurrentPallete(255, 240, 184);
    DrawRectBorder({rc.nLeft - 1, rc.nTop - 1, rc.nRight, rc.nBottom}, nHl);
    DrawRectBorder({rc.nLeft, rc.nTop, rc.nRight - 1, rc.nBottom - 1}, nHl);
}

bool IsHeld(TargetKind eKind, int nCode = 0) { return s_bPressed && s_tPressed.eKind == eKind && s_tPressed.nCode == nCode; }

bool TargetAt(int nX, int nY, Target* pt) {
    Target aTargets[kMaxTargets];
    const int nTargets = ListTargets(aTargets, kMaxTargets);
    for (int i = 0; i < nTargets; i++) {
        if (IsInPadRect(aTargets[i].rc, nX, nY)) {
            *pt = aTargets[i];
            return true;
        }
    }
    return false;
}

D2UnitStrc* BagItemAt(int nX, int nY) {
    Inv::InitializeiInventoryPages();
    const D2GridScreenCoordinates& t = Inv::pInventoryGridScreenCoordinated;
    if (nX < t.nPixelLeft || nY < t.nTop || !t.nCellWidth || !t.nCellHeight) {
        return nullptr;
    }
    const int nCol = (nX - t.nPixelLeft) / t.nCellWidth;
    const int nRow = (nY - t.nTop) / t.nCellHeight;
    // Inventory::GetUnitAndXAndY accepts nCol == nGridCols, so check strict bounds ourselves.
    if (nCol < 0 || nRow < 0 || nCol >= t.nGridCols || nRow >= t.nGridRows) {
        return nullptr;
    }
    D2UnitStrc* pPlayer = Player();
    if (!pPlayer || !pPlayer->pInventory) {
        return nullptr;
    }
    const int nRecord = D2Common::Units::GetInventoryRecordId(pPlayer, 0, GAME::Game::CheckExpansion());
    int nItemX = 0, nItemY = 0;
    return D2Common::INVENTORY::Inventory::GetUnitAndXAndY(pPlayer->pInventory, nCol, nRow, &nItemX, &nItemY, nRecord, 0);
}

// ---- stand-in bonus listing (replaced when page6c lands ListBonuses) ----

void AppendW(uint16_t* wszDst, size_t nCap, const char* szAscii) {
    size_t nLen = 0;
    while (nLen < nCap && wszDst[nLen]) {
        nLen++;
    }
    for (size_t i = 0; szAscii[i] && nLen + 1 < nCap; i++) {
        wszDst[nLen++] = static_cast<uint8_t>(szAscii[i]);
    }
    if (nLen < nCap) {
        wszDst[nLen] = 0;
    }
}

void CopyFirstLine(const uint16_t* wszIn, uint16_t* wszOut, size_t nCap) {
    size_t i = 0;
    while (wszIn[i] && wszIn[i] != '\n' && wszIn[i] != '\r' && i + 1 < nCap) {
        wszOut[i] = wszIn[i];
        i++;
    }
    wszOut[i] = 0;
}

int StandInListBonuses(bool bByCharm, const StandInBonusLine** ppLines) {
    s_aStandIn.clear();
    D2UnitStrc* pPlayer = Player();
    if (!pPlayer || !pPlayer->pInventory) {
        *ppLines = nullptr;
        return 0;
    }
    struct CharmEntry {
        D2UnitStrc* pItem;
        int nRow, nCol;
        bool bCounting;
    };
    std::vector<CharmEntry> aCharms;
    for (D2UnitStrc* pNode = D2Common::INVENTORY::Inventory::GetFirstItem(pPlayer->pInventory); pNode;
         pNode = D2Common::INVENTORY::Inventory::GetNextItem(pNode)) {
        D2UnitStrc* pItem = D2Common::INVENTORY::Inventory::GetCarriedItem(pNode);
        if (!pItem || D2Common::INVENTORY::Inventory::ItemGetItemDataD2InventoryGridType(pNode) != kInGrid ||
            D2Common::ITEMS::Items::GetContainingInventoryPage(pItem) != kPage) {
            continue;
        }
        const int nCol = D2Common::Units::GetXPosFromDynamicPathUnit(pItem);
        const int nRow = D2Common::Units::GetYPosFromDynamicPathUnit(pItem);
        int nW = 1, nH = 1;
        ItemSize(pItem, &nW, &nH);
        if (!IsInsideCharmGrid(nCol, nRow, nW, nH)) {
            continue;  // items outside 10x6 are never shown
        }
        aCharms.push_back({pItem, nRow, nCol, IsCounting(pItem)});
    }
    std::sort(aCharms.begin(), aCharms.end(), [](const CharmEntry& a, const CharmEntry& b) {
        return a.nRow != b.nRow ? a.nRow < b.nRow : a.nCol < b.nCol;
    });

    if (bByCharm) {
        for (const CharmEntry& t : aCharms) {
            uint16_t wszRaw[128] = {};
            Inv::GetItemName(t.pItem, wszRaw, 128);
            StandInBonusLine tName = {};
            tName.eKind = t.bCounting ? StandInBonusLine::kName : StandInBonusLine::kNameOff;
            CopyFirstLine(wszRaw, tName.wsz, 128);
            if (!t.bCounting) {
                AppendW(tName.wsz, 128, " (inactive)");
            }
            s_aStandIn.push_back(tName);
            StandInBonusLine tStat = {};
            tStat.eKind = t.bCounting ? StandInBonusLine::kBonus : StandInBonusLine::kBonusOff;
            Widen(t.bCounting ? "  Active charm bonus" : "  Inactive charm bonus", tStat.wsz, 128);
            s_aStandIn.push_back(tStat);
        }
    } else {
        int nActive = 0;
        for (const CharmEntry& t : aCharms) {
            if (!t.bCounting) {
                continue;
            }
            nActive++;
            uint16_t wszRaw[128] = {};
            Inv::GetItemName(t.pItem, wszRaw, 128);
            StandInBonusLine tLine = {};
            tLine.eKind = StandInBonusLine::kBonus;
            CopyFirstLine(wszRaw, tLine.wsz, 128);
            s_aStandIn.push_back(tLine);
        }
        if (nActive == 0 && !aCharms.empty()) {
            StandInBonusLine tLine = {};
            tLine.eKind = StandInBonusLine::kMuted;
            Widen("No active charm bonuses", tLine.wsz, 128);
            s_aStandIn.push_back(tLine);
        }
    }
    if (s_aStandIn.empty()) {
        StandInBonusLine tEmpty = {};
        tEmpty.eKind = StandInBonusLine::kMuted;
        Widen("No active charms", tEmpty.wsz, 128);
        s_aStandIn.push_back(tEmpty);
    }
    *ppLines = s_aStandIn.data();
    return static_cast<int>(s_aStandIn.size());
}

void RefreshWrappedBonuses() {
    s_aWrapped.clear();
    const StandInBonusLine* pLines = nullptr;
    const int nLines = StandInListBonuses(s_bByCharm, &pLines);
    const int nOldFont = Font::SetAndReturnLastFont(kFont8);
    const auto Measure = [](const uint16_t* wsz) { return Font::DrawText0(const_cast<uint16_t*>(wsz)); };
    for (int i = 0; i < nLines; i++) {
        WrapBonusLine(static_cast<uint8_t>(pLines[i].eKind), pLines[i].wsz, kViewBonusTextMaxW, Measure, s_aWrapped);
    }
    Font::SetAndReturnLastFont(nOldFont);
    s_nBonusScroll = ClampBonusScroll(s_nBonusScroll, static_cast<int>(s_aWrapped.size()));
}

int ColorOfBonusKind(uint8_t eKind) {
    switch (static_cast<StandInBonusLine::Kind>(eKind)) {
        case StandInBonusLine::kName:
            return kGold;
        case StandInBonusLine::kBonus:
            return kBlue;
        case StandInBonusLine::kNameOff:
        case StandInBonusLine::kBonusOff:
        case StandInBonusLine::kMuted:
            return kGrey;
    }
    return kGrey;
}

// ---- drawing ----

void DrawItems(const ViewLayout& tLayout) {
    D2UnitStrc* pPlayer = Player();
    if (!pPlayer || !pPlayer->pInventory) {
        return;
    }
    D2UnitStrc* pHand = HandItem();
    D2UnitStrc* pHovered = pHand ? nullptr : Inv::GetHoveredItem();
    const uint8_t nGreyTint = Palette::GetColorFromCurrentPallete(128, 128, 128);

    D2GridScreenCoordinates tCoords = {};
    tCoords.nGridCols = kViewCols;
    tCoords.nGridRows = kViewRows;
    tCoords.nPixelLeft = tLayout.rcGrid.nLeft;
    tCoords.nRight = tLayout.rcGrid.nRight;
    tCoords.nTop = tLayout.rcGrid.nTop;
    tCoords.nBottom = tLayout.rcGrid.nBottom;
    tCoords.nCellWidth = kViewCell;
    tCoords.nCellHeight = kViewCell;

    for (D2UnitStrc* pNode = D2Common::INVENTORY::Inventory::GetFirstItem(pPlayer->pInventory); pNode;
         pNode = D2Common::INVENTORY::Inventory::GetNextItem(pNode)) {
        D2UnitStrc* pItem = D2Common::INVENTORY::Inventory::GetCarriedItem(pNode);
        if (!pItem || D2Common::INVENTORY::Inventory::ItemGetItemDataD2InventoryGridType(pNode) != kInGrid ||
            D2Common::ITEMS::Items::GetContainingInventoryPage(pItem) != kPage) {
            continue;
        }
        const int nCol = D2Common::Units::GetXPosFromDynamicPathUnit(pItem);
        const int nRow = D2Common::Units::GetYPosFromDynamicPathUnit(pItem);
        int nW = 1, nH = 1;
        ItemSize(pItem, &nW, &nH);
        const ViewRect rc = SquareRect(tLayout, nCol, nRow, nW, nH);
        if (rc.Empty()) {
            continue;  // items outside 10x6 are never drawn
        }
        const bool bBlocked = D2Common::ITEMS::Items::CheckItemFlag(pItem, ITEMFLAG_CURSOR, 0, "") ||
                              UNIT::PlayerIsUnInterruptable(pItem) || IsWaiting(pItem) ||
                              !D2Common::ITEMS::Items::CheckIfItemIsNotBrokenAndNotDisabled(pItem);
        if (bBlocked) {
            Engine::Gfx::DrawSolidRectExBySize(rc.nLeft, rc.nTop, rc.Width(), rc.Height(), Inv::gaInvHighlightColors[0], DRAW_VERYTRANSPARENT);
        } else if (pItem == pHovered) {
            Engine::Gfx::DrawSolidRectExBySize(rc.nLeft, rc.nTop, rc.Width(), rc.Height(), Inv::gaInvHighlightColors[1], DRAW_VERYTRANSPARENT);
        } else if (!IsCounting(pItem)) {
            Engine::Gfx::DrawSolidRectExBySize(rc.nLeft + 1, rc.nTop + 1, rc.Width() - 2, rc.Height() - 2, nGreyTint, DRAW_TRANSPARENT);
        } else if (!D2Common::ITEMS::Items::CheckItemFlag(pItem, ITEMFLAG_IDENTIFIED, 0, "")) {
            Engine::Gfx::DrawSolidRectExBySize(rc.nLeft, rc.nTop, rc.Width(), rc.Height(), Inv::gaInvHighlightColors[4], DRAW_VERYTRANSPARENT);
        } else {
            Engine::Gfx::DrawSolidRectExBySize(rc.nLeft, rc.nTop, rc.Width(), rc.Height(), Inv::gaInvHighlightColors[2], DRAW_VERYTRANSPARENT);
        }
        Engine::Gfx::DrawItemGfx(pItem, rc.nLeft, rc.nTop);
        if (pItem == pHovered && D2Common::ITEMS::Items::GetItemsTxtHasInv(pItem) && D2Common::ITEMS::Items::GetMaxSockCount(pItem) > 0 &&
            D2Common::ITEMS::Items::CheckItemFlag(pItem, ITEMFLAG_SOCKETED, 0, "")) {
            Inv::DrawSocketedItems(pItem, &tCoords, rc.nLeft, rc.nTop);
        }
    }

    const int nMouseX = Cursor::GetMouseX(), nMouseY = Cursor::GetMouseY();
    if (pHand && !IsUnderWay() && tLayout.rcGrid.Contains(nMouseX, nMouseY)) {
        int nW = 1, nH = 1;
        ItemSize(pHand, &nW, &nH);
        int nCol = 0, nRow = 0;
        if (PointToPlacement(tLayout, nMouseX, nMouseY, nW, nH, &nCol, &nRow)) {
            const Place ePlace = WhatFits(pHand, nCol, nRow);
            const int nColor = ePlace == kPlaceFree ? 1 : ePlace == kPlaceSwap ? 3 : 0;
            const ViewRect rcPlace = SquareRect(tLayout, nCol, nRow, nW, nH);
            if (!rcPlace.Empty()) {
                Engine::Gfx::DrawSolidRectExBySize(rcPlace.nLeft, rcPlace.nTop, rcPlace.Width(), rcPlace.Height(), Inv::gaInvHighlightColors[nColor],
                                                   DRAW_VERYTRANSPARENT);
            }
        }
    } else if (!pHand && Pad::ActiveDevice() == Pad::kDevicePad && tLayout.rcGrid.Contains(nMouseX, nMouseY)) {
        ViewRect rcFocus = {};
        if (D2UnitStrc* pItem = ItemAt(nMouseX, nMouseY)) {
            int nW = 1, nH = 1;
            ItemSize(pItem, &nW, &nH);
            rcFocus = SquareRect(tLayout, D2Common::Units::GetXPosFromDynamicPathUnit(pItem), D2Common::Units::GetYPosFromDynamicPathUnit(pItem),
                                 nW, nH);
        } else {
            int nCol = 0, nRow = 0;
            if (PointToSquare(tLayout, nMouseX, nMouseY, &nCol, &nRow)) {
                rcFocus = SquareRect(tLayout, nCol, nRow);
            }
        }
        DrawPadHighlight(rcFocus);
    }
}

void DrawBonuses(const ViewLayout& tLayout) {
    RefreshWrappedBonuses();
    const int nTotal = static_cast<int>(s_aWrapped.size());
    const int nOldFont = Font::SetAndReturnLastFont(kFont8);
    const int nShow = std::min(kViewBonusVisibleLines, std::max(0, nTotal - s_nBonusScroll));
    for (int i = 0; i < nShow; i++) {
        const WrappedBonusLine& tLine = s_aWrapped[static_cast<size_t>(s_nBonusScroll + i)];
        Font::D2WinFontDrawText(const_cast<uint16_t*>(tLine.aText.data()), tLayout.nBonusTextX, tLayout.nBonusFirstBaseY + kViewBonusLineH * i,
                                ColorOfBonusKind(tLine.eKind), 0);
    }
    Font::SetAndReturnLastFont(nOldFont);

    if (nTotal > kViewBonusVisibleLines) {
        const uint8_t nTrackColor = Palette::GetColorFromCurrentPallete(30, 26, 20);
        const uint8_t nThumbColor = Palette::GetColorFromCurrentPallete(150, 125, 80);
        Engine::Gfx::DrawSolidRectExBySize(tLayout.rcScrollTrack.nLeft, tLayout.rcScrollTrack.nTop, tLayout.rcScrollTrack.Width(),
                                           tLayout.rcScrollTrack.Height(), nTrackColor, DRAW_SOLID);
        const ViewRect rcThumb = ScrollThumbRect(tLayout.rcScrollTrack, s_nBonusScroll, nTotal);
        if (!rcThumb.Empty()) {
            Engine::Gfx::DrawSolidRectExBySize(rcThumb.nLeft, rcThumb.nTop, rcThumb.Width(), rcThumb.Height(), nThumbColor, DRAW_SOLID);
        }
    }
}

void DrawInventoryButton(const ViewLayout& tLayout) {
    if (!IsButtonShown() || !EnsureArt()) {
        return;
    }
    const bool bHeld = IsHeld(kTargetButton, 0);
    if (tLayout.bSmallInvButton) {
        DrawFrameAt(s_tArt.pSmallBtns, bHeld ? 7 : 6, tLayout.rcInvButton.nLeft, tLayout.rcInvButton.nTop);
    } else if (s_tArt.pLargeInvBtn) {
        DrawFrameAt(s_tArt.pLargeInvBtn, bHeld ? 1 : 0, tLayout.rcInvButton.nLeft, tLayout.rcInvButton.nTop);
    }
    if (Pad::ActiveDevice() == Pad::kDevicePad && tLayout.rcInvButton.Contains(Cursor::GetMouseX(), Cursor::GetMouseY())) {
        DrawPadHighlight(tLayout.rcInvButton);
    }
}

void DrawPanel4(DC6* pPanel, const Rect (&aFrames)[4], int nX, int nY) {
    for (int i = 0; i < 4; i++) {
        DrawFrameAt(pPanel, i, nX + aFrames[i].x0, nY + aFrames[i].y0);
    }
}

}  // namespace

// ---- public panel interface (ExtraPages.h) ----

bool IsShown() {
    EnsureSettingsLoaded();
    return IsReady() && s_bOpen && ui::GetUIFlag(UI_INVENTORY) && !HasLeftPanel();
}

bool IsButtonShown() {
    EnsureSettingsLoaded();
    return IsReady() && s_bButtonOption && ui::GetUIFlag(UI_INVENTORY) && !HasLeftPanel();
}

bool IsButtonOptionOn() {
    EnsureSettingsLoaded();
    return s_bButtonOption;
}

void SetButtonOption(bool bOn) {
    EnsureSettingsLoaded();
    if (s_bButtonOption == bOn) {
        return;
    }
    s_bButtonOption = bOn;
    SaveSettingBool("Button", s_bButtonOption);
}

void SetOpen(bool bOpen) {
    EnsureSettingsLoaded();
    if (s_bOpen == bOpen) {
        return;
    }
    s_bOpen = bOpen;
    SaveSettingBool("Open", s_bOpen);
    if (!s_bOpen) {
        s_bMove = false;
        s_bPressed = false;
        s_bDraggingScroll = false;
        s_bTouchDragging = false;
        UpdateExclusion(false, {});
    }
    UpdateBorderForInventory();
    Inv::ResetHoverAndContextState();
    ui::SendMouseMoveMessage();
}

bool IsOpen() {
    EnsureSettingsLoaded();
    return s_bOpen;
}

Page CurrentPage() {
    EnsureSettingsLoaded();
    return s_ePage;
}

void SetPage(Page ePage) {
    EnsureSettingsLoaded();
    if (s_ePage == ePage) {
        return;
    }
    s_ePage = ePage;
    s_bDraggingScroll = false;
    s_bTouchDragging = false;
    if (s_ePage != kPageGrid) {
        s_bMove = false;
    }
    SaveSettingBool("Page", s_ePage == kPageBonuses);
    Inv::ResetHoverAndContextState();
    ui::SendMouseMoveMessage();
}

bool IsByCharm() {
    EnsureSettingsLoaded();
    return s_bByCharm;
}

void SetByCharm(bool bByCharm) {
    EnsureSettingsLoaded();
    if (s_bByCharm == bByCharm) {
        return;
    }
    s_bByCharm = bByCharm;
    s_nBonusScroll = 0;
    SaveSettingBool("ByCharm", s_bByCharm);
}

bool CycleByKey() {
    EnsureSettingsLoaded();
    if (!IsReady() || !ui::GetUIFlag(UI_INVENTORY) || HasLeftPanel()) {
        return false;
    }
    if (!s_bOpen) {
        SetPage(kPageGrid);
        SetOpen(true);
    } else if (s_ePage == kPageGrid) {
        SetPage(kPageBonuses);
    } else {
        SetOpen(false);
    }
    Sound::SoundPlaySound(SOUND_CURSOR_BUTTON_CLICK, nullptr, 0, 0, 0);
    return true;
}

bool CanScrollBonuses(int nDeltaLines) {
    if (!IsShown() || s_ePage != kPageBonuses || nDeltaLines == 0) {
        return false;
    }
    RefreshWrappedBonuses();
    const int nNext = ClampBonusScroll(s_nBonusScroll + nDeltaLines, static_cast<int>(s_aWrapped.size()));
    return nNext != s_nBonusScroll;
}

bool ScrollBonuses(int nDeltaLines) {
    if (!IsShown() || s_ePage != kPageBonuses || nDeltaLines == 0) {
        return false;
    }
    RefreshWrappedBonuses();
    const int nNext = ClampBonusScroll(s_nBonusScroll + nDeltaLines, static_cast<int>(s_aWrapped.size()));
    if (nNext == s_nBonusScroll) {
        return false;
    }
    s_nBonusScroll = nNext;
    return true;
}

void Draw() {
    const ViewLayout tLayout = CurrentLayout();
    const bool bShown = IsShown();
    UpdateExclusion(bShown, tLayout.rcPanel);
    DrawInventoryButton(tLayout);
    if (!bShown) {
        if (s_bMove) {
            s_bMove = false;
        }
        s_bDraggingScroll = false;
        s_bTouchDragging = false;
        return;
    }
    if (!EnsureArt()) {
        return;
    }

    if (s_ePage == kPageBonuses) {
        DrawPanel4(s_tArt.pStats, kFullFrames, tLayout.nPanelX, tLayout.nPanelY);
    } else if (tLayout.bHasBorder) {
        DrawPanel4(s_tArt.pGridBorder, kFullFrames, tLayout.nPanelX, tLayout.nPanelY);
        Engine::Gfx::DrawSolidRectExBySize(tLayout.nPanelX, tLayout.nPanelY + kViewGridPanelHeight, kViewPanelWidth,
                                           kViewPanelHeight - kViewGridPanelHeight, 0, DRAW_TRANSPARENT);
    } else {
        DrawPanel4(s_tArt.pGridPlain, kGridPlainFrames, tLayout.nPanelX, tLayout.nPanelY);
    }

    DrawTextAt("Charms", tLayout.nTitleX, tLayout.nTitleBaseY, kGold, kFont16, kCentre);
    DrawFrameAt(s_tArt.pSmallBtns, s_ePage == kPageGrid ? 1 : 0, tLayout.rcPageGrid.nLeft, tLayout.rcPageGrid.nTop);
    DrawFrameAt(s_tArt.pSmallBtns, s_ePage == kPageBonuses ? 3 : 2, tLayout.rcPageStats.nLeft, tLayout.rcPageStats.nTop);
    if (s_ePage == kPageBonuses) {
        DrawFrameAt(s_tArt.pSmallBtns, s_bByCharm ? 4 : 5, tLayout.rcListMode.nLeft, tLayout.rcListMode.nTop);
    }
    if (DC6* pBtn = ui::GetBuySellBtnDC6()) {
        DrawFrameAt(pBtn, kButtonClose + (IsHeld(kTargetClose, 0) ? 1 : 0), tLayout.rcClose.nLeft, tLayout.rcClose.nTop);
    }

    const int nMouseX = Cursor::GetMouseX(), nMouseY = Cursor::GetMouseY();
    if (s_ePage == kPageGrid) {
        if (tLayout.rcGrid.Contains(nMouseX, nMouseY)) {
            Hover(nMouseX, nMouseY);
        }
        DrawItems(tLayout);
    } else {
        DrawBonuses(tLayout);
    }

    if (Pad::ActiveDevice() == Pad::kDevicePad) {
        for (const ViewRect& rc : {tLayout.rcPageGrid, tLayout.rcPageStats, tLayout.rcListMode, tLayout.rcClose}) {
            if (rc.Contains(nMouseX, nMouseY)) {
                DrawPadHighlight(rc);
                break;
            }
        }
        if (s_ePage == kPageBonuses && tLayout.rcBonusBox.Contains(nMouseX, nMouseY)) {
            DrawPadHighlight(tLayout.rcBonusBox);
        }
    }
}

void DrawTip() {
    if (!IsShown() && !IsButtonShown()) {
        return;
    }
    const int nX = Cursor::GetMouseX(), nY = Cursor::GetMouseY();
    Target t;
    if (!TargetAt(nX, nY, &t)) {
        return;
    }
    const char* szTip = nullptr;
    switch (t.eKind) {
        case kTargetPageGrid:
            szTip = "Charm grid";
            break;
        case kTargetPageStats:
            szTip = "Charm stats";
            break;
        case kTargetListMode:
            szTip = s_bByCharm ? "Show all summed bonuses" : "Show bonuses by item";
            break;
        case kTargetClose:
            szTip = "Close";
            break;
        case kTargetButton:
            szTip = "Inventory Tabs";
            break;
        case kTargetSquares:
        case kTargetBonusList:
            return;
    }
    if (!szTip) {
        return;
    }
    uint16_t wsz[128];
    Widen(szTip, wsz, 128);
    const int nOld = Font::SetAndReturnLastFont(kFont16);
    int nWidth = 0, nHeight = 0;
    Font::TextCalcTextDimensions(wsz, &nWidth, &nHeight);
    const int nMinCenter = nWidth / 2 + 4;
    const int nMaxCenter = std::max(nMinCenter, ui::ScreenSizeX - nWidth / 2 - 4);
    const int nCenterX = std::clamp((t.rc.nLeft + t.rc.nRight) / 2, nMinCenter, nMaxCenter);
    Font::TextTooltipSetAttributes(wsz, nCenterX, t.rc.nTop - 3, 0, 1);
    Font::SetAndReturnLastFont(nOld);
}

void DrawOnTop() {}

void Hover(int nX, int nY) {
    if (s_bDraggingScroll) {
        const ViewLayout tLayout = CurrentLayout();
        if (!IsShown() || s_ePage != kPageBonuses) {
            s_bDraggingScroll = false;
        } else {
            RefreshWrappedBonuses();
            s_nBonusScroll = ScrollFromThumbDrag(tLayout.rcScrollTrack, s_nDragThumbH, nY, s_nDragGrabY, static_cast<int>(s_aWrapped.size()));
        }
        Inv::ResetHoverAndContextState();
        return;
    }
    if (!IsShown() || s_ePage != kPageGrid || HandItem()) {
        Inv::ResetHoverAndContextState();
        return;
    }
    const ViewLayout tLayout = CurrentLayout();
    if (D2UnitStrc* pItem = ItemAt(nX, nY)) {
        int nW = 1, nH = 1;
        ItemSize(pItem, &nW, &nH);
        const ViewRect rc = SquareRect(tLayout, D2Common::Units::GetXPosFromDynamicPathUnit(pItem),
                                       D2Common::Units::GetYPosFromDynamicPathUnit(pItem), nW, nH);
        Inv::SetHoveredItem(pItem, (rc.nLeft + rc.nRight) / 2, rc.nTop, rc.nBottom);
    } else {
        Inv::ResetHoverAndContextState();
    }
}

bool IsDraggingScroll() { return s_bDraggingScroll; }

bool Wheel(int nX, int nY, int nDelta) {
    if (!IsShown() || s_ePage != kPageBonuses) {
        return false;
    }
    const ViewLayout tLayout = CurrentLayout();
    if (!tLayout.rcPanel.Contains(nX, nY)) {
        return false;
    }
    s_nWheelAccum += nDelta;
    const int nSteps = s_nWheelAccum / 120;
    if (nSteps != 0) {
        s_nWheelAccum %= 120;
        ScrollBonuses(-nSteps * 2);
    }
    return true;
}

bool HandleKeyDown(uint32_t nVirtualKey, bool bRepeat) {
    if (!IsReady() || !ui::GetUIFlag(UI_INVENTORY) || HasLeftPanel() || ui::GetUIFlag(UI_CHATBOX) || ui::GetUIFlag(UI_CONFIG) ||
        ui::GetUIFlag(UI_ESCMENU) || Dialog::GetDialogCounter() != 0) {
        return false;
    }
    if (nVirtualKey == kVkI && IsKeyDown(kKeyShift)) {
        if (!bRepeat) {
            CycleByKey();
        }
        return true;
    }
    if (IsShown() && s_ePage == kPageBonuses) {
        const int nPageStep = std::max(1, kViewBonusVisibleLines - 1);
        if (nVirtualKey == kVkPageUp) {
            ScrollBonuses(-nPageStep);
            return true;
        }
        if (nVirtualKey == kVkPageDown) {
            ScrollBonuses(nPageStep);
            return true;
        }
    }
    return false;
}

bool HandleTouchDrag(bool bFingerDown, int nX, int nY) {
    if (!IsShown() || s_ePage != kPageBonuses) {
        s_bTouchDragging = false;
        return false;
    }
    if (!bFingerDown) {
        const bool bWas = s_bTouchDragging;
        s_bTouchDragging = false;
        return bWas;
    }
    const ViewLayout tLayout = CurrentLayout();
    RefreshWrappedBonuses();
    const int nTotal = static_cast<int>(s_aWrapped.size());
    if (nTotal <= kViewBonusVisibleLines) {
        s_bTouchDragging = false;
        return false;
    }
    if (!s_bTouchDragging) {
        if (!tLayout.rcBonusBox.Contains(nX, nY) && !tLayout.rcScrollHit.Contains(nX, nY)) {
            return false;
        }
        s_bTouchDragging = true;
        s_bTouchDragOnTrack = tLayout.rcScrollHit.Contains(nX, nY);
        s_nTouchDragStartY = nY;
        s_nTouchDragStartScroll = s_nBonusScroll;
        const ViewRect rcThumb = ScrollThumbRect(tLayout.rcScrollTrack, s_nBonusScroll, nTotal);
        s_nDragThumbH = rcThumb.Height();
        s_nDragGrabY = rcThumb.Contains(tLayout.rcScrollTrack.nLeft, nY) ? (nY - rcThumb.nTop) : (s_nDragThumbH / 2);
        return true;
    }
    if (s_bTouchDragOnTrack) {
        s_nBonusScroll = ScrollFromThumbDrag(tLayout.rcScrollTrack, s_nDragThumbH, nY, s_nDragGrabY, nTotal);
    } else {
        const int nDeltaLines = (s_nTouchDragStartY - nY) / kViewBonusLineH;
        s_nBonusScroll = ClampBonusScroll(s_nTouchDragStartScroll + nDeltaLines, nTotal);
    }
    return true;
}

bool Contains(int nX, int nY) {
    const ViewLayout tLayout = CurrentLayout();
    if (IsShown() && tLayout.rcPanel.Contains(nX, nY)) {
        return true;
    }
    return IsButtonShown() && tLayout.rcInvButton.Contains(nX, nY);
}

D2UnitStrc* ItemAt(int nX, int nY) {
    if (!IsShown() || s_ePage != kPageGrid) {
        return nullptr;
    }
    const ViewLayout tLayout = CurrentLayout();
    int nCol = 0, nRow = 0;
    if (!PointToSquare(tLayout, nX, nY, &nCol, &nRow)) {
        return nullptr;
    }
    D2UnitStrc* pPlayer = Player();
    if (!pPlayer || !pPlayer->pInventory) {
        return nullptr;
    }
    for (D2UnitStrc* pNode = D2Common::INVENTORY::Inventory::GetFirstItem(pPlayer->pInventory); pNode;
         pNode = D2Common::INVENTORY::Inventory::GetNextItem(pNode)) {
        D2UnitStrc* pItem = D2Common::INVENTORY::Inventory::GetCarriedItem(pNode);
        if (!pItem || D2Common::INVENTORY::Inventory::ItemGetItemDataD2InventoryGridType(pNode) != kInGrid ||
            D2Common::ITEMS::Items::GetContainingInventoryPage(pItem) != kPage) {
            continue;
        }
        const int nItemCol = D2Common::Units::GetXPosFromDynamicPathUnit(pItem);
        const int nItemRow = D2Common::Units::GetYPosFromDynamicPathUnit(pItem);
        int nW = 1, nH = 1;
        ItemSize(pItem, &nW, &nH);
        if (!IsInsideCharmGrid(nItemCol, nItemRow, nW, nH)) {
            continue;  // items outside 10x6 are never hovered or picked
        }
        if (nCol >= nItemCol && nCol < nItemCol + nW && nRow >= nItemRow && nRow < nItemRow + nH) {
            return pItem;
        }
    }
    return nullptr;
}

bool IsMoveOn() { return IsShown() && s_ePage == kPageGrid && s_bMove; }

void SetMove(bool bOn) { s_bMove = bOn && IsShown() && s_ePage == kPageGrid; }

bool MoveAt(int nX, int nY) {
    if (!IsShown() || s_ePage != kPageGrid || HandItem() || IsUnderWay()) {
        return false;
    }
    D2UnitStrc* pItem = ItemAt(nX, nY);
    if (!pItem) {
        pItem = BagItemAt(nX, nY);
    }
    if (!pItem) {
        return false;
    }
    QuickMove(pItem);
    return true;
}

bool Click(int nX, int nY, Pad::PointerButton eButton, bool bDown) {
    const bool bShown = IsShown();
    const bool bBtnShown = IsButtonShown();
    if (!bShown && !bBtnShown) {
        s_bPressed = false;
        s_bDraggingScroll = false;
        return false;
    }
    const ViewLayout tLayout = CurrentLayout();
    const bool bInPanel = bShown && tLayout.rcPanel.Contains(nX, nY);
    const bool bInBtn = bBtnShown && tLayout.rcInvButton.Contains(nX, nY);

    if (eButton == Pad::kPointerRight) {
        return bInPanel || bInBtn;
    }
    if (eButton != Pad::kPointerLeft) {
        return false;
    }
    if (!bDown && s_bDraggingScroll) {
        s_bDraggingScroll = false;
        return true;
    }
    if (!bDown && s_bPressed) {
        const Target tWas = s_tPressed;
        s_bPressed = false;
        Target tNow;
        if (TargetAt(nX, nY, &tNow) && tNow.eKind == tWas.eKind && tNow.nCode == tWas.nCode) {
            Press(tNow);
        }
        return true;
    }
    if (!bDown) {
        return bInPanel || bInBtn;
    }

    // Ctrl+click or touch Move mode on grid or bag sends charm to the other side (grid page only).
    if (bShown && s_ePage == kPageGrid && (IsKeyDown(kKeyCtrl) || s_bMove) && !HandItem()) {
        if (IsUnderWay()) {
            return bInPanel || BagItemAt(nX, nY) != nullptr;
        }
        if (MoveAt(nX, nY)) {
            Inv::ResetHoverAndContextState();
            return true;
        }
    }

    if (bInBtn) {
        if (!HandItem()) {
            Target t;
            if (TargetAt(nX, nY, &t) && t.eKind == kTargetButton) {
                s_bPressed = true;
                s_tPressed = t;
                Sound::SoundPlaySound(SOUND_CURSOR_BUTTON_CLICK, nullptr, 0, 0, 0);
            }
        }
        return true;
    }

    if (!bInPanel) {
        return false;
    }

    Target t;
    if (TargetAt(nX, nY, &t) && t.eKind != kTargetSquares && t.eKind != kTargetBonusList) {
        s_bPressed = true;
        s_tPressed = t;
        Sound::SoundPlaySound(SOUND_CURSOR_BUTTON_CLICK, nullptr, 0, 0, 0);
        return true;
    }

    if (s_ePage == kPageBonuses) {
        if (tLayout.rcScrollHit.Contains(nX, nY)) {
            RefreshWrappedBonuses();
            const int nTotal = static_cast<int>(s_aWrapped.size());
            if (nTotal > kViewBonusVisibleLines) {
                const ViewRect rcThumb = ScrollThumbRect(tLayout.rcScrollTrack, s_nBonusScroll, nTotal);
                if (nY >= rcThumb.nTop && nY < rcThumb.nBottom) {
                    s_bDraggingScroll = true;
                    s_nDragThumbH = rcThumb.Height();
                    s_nDragGrabY = nY - rcThumb.nTop;
                } else {
                    s_nBonusScroll = ScrollTrackStep(rcThumb, nY, s_nBonusScroll, nTotal);
                }
            }
        }
        return true;
    }

    if (tLayout.rcGrid.Contains(nX, nY)) {
        if (IsUnderWay()) {
            return true;
        }
        int nCol = 0, nRow = 0;
        bool bOk = false;
        if (D2UnitStrc* pHand = HandItem()) {
            int nW = 1, nH = 1;
            ItemSize(pHand, &nW, &nH);
            bOk = PointToPlacement(tLayout, nX, nY, nW, nH, &nCol, &nRow);
        } else {
            bOk = PointToSquare(tLayout, nX, nY, &nCol, &nRow);
        }
        if (bOk) {
            ClickSquare(nCol, nRow);
            Inv::ResetHoverAndContextState();
        }
        return true;
    }

    // Click on the panel's stone or border: consume without dropping a held item or walking.
    return true;
}

uint64_t PanelKey() {
    EnsureSettingsLoaded();
    if (!IsShown()) {
        return IsButtonShown() ? 1ull : 0ull;
    }
    return 2ull | (static_cast<uint64_t>(s_ePage) << 2) | (static_cast<uint64_t>(s_bByCharm ? 1 : 0) << 4) |
           (static_cast<uint64_t>(IsButtonShown() ? 1 : 0) << 5);
}

void NoteHidden() {
    s_bMove = false;
    s_bPressed = false;
    s_bDraggingScroll = false;
    s_bTouchDragging = false;
    s_nWheelAccum = 0;
    UpdateExclusion(false, {});
}

void FreeResources() {
    NoteHidden();
    s_nBonusScroll = 0;
    const auto Free = [](DC6*& p) {
        if (p) {
            Core::Archive::DC6FreeAndDelete(p);
            p = nullptr;
        }
    };
    Free(s_tArt.pGridBorder);
    Free(s_tArt.pGridPlain);
    Free(s_tArt.pStats);
    Free(s_tArt.pSmallBtns);
    Free(s_tArt.pLargeInvBtn);
    s_tArt.bLoaded = false;
    s_tArt.bFailed = false;
}

int ListTargets(Target* pTargets, int nMax) {
    if (!pTargets || nMax <= 0) {
        return 0;
    }
    const ViewLayout tLayout = CurrentLayout();
    int n = 0;
    const auto Add = [&](const ViewRect& rc, TargetKind eKind, int nCode, int nCol = 0, int nRow = 0, int nCols = 0, int nRows = 0) {
        if (!rc.Empty() && n < nMax) {
            pTargets[n++] = {ToPadRect(rc), eKind, nCode, nCol, nRow, nCols, nRows};
        }
    };
    if (IsShown()) {
        Add(tLayout.rcPageGrid, kTargetPageGrid, 0);
        Add(tLayout.rcPageStats, kTargetPageStats, 0);
        if (s_ePage == kPageBonuses) {
            Add(tLayout.rcListMode, kTargetListMode, 0);
            Add(tLayout.rcBonusBox, kTargetBonusList, 0);
        } else {
            Add(tLayout.rcGrid, kTargetSquares, 0, 0, 0, kViewCols, kViewRows);
        }
        Add(tLayout.rcClose, kTargetClose, 0);
    }
    if (IsButtonShown()) {
        Add(tLayout.rcInvButton, kTargetButton, 0);
    }
    return n;
}

void Press(const Target& tTarget) {
    switch (tTarget.eKind) {
        case kTargetButton:
            if (IsButtonShown()) {
                SetOpen(!s_bOpen);
            }
            break;
        case kTargetClose:
            SetOpen(false);
            break;
        case kTargetPageGrid:
            SetPage(kPageGrid);
            break;
        case kTargetPageStats:
            SetPage(kPageBonuses);
            break;
        case kTargetListMode:
            SetByCharm(!s_bByCharm);
            break;
        case kTargetSquares:
        case kTargetBonusList:
            break;
    }
}

}  // namespace D2Client::UI::ExtraPages

#endif  // D2_BACKEND_POSIX
