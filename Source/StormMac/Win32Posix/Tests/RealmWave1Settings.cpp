// SPDX-License-Identifier: AGPL-3.0-or-later
// Tests of the HUD, belt and key settings in PadSettings.cpp and of the Chat and Dev buttons in TouchLogic.cpp.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "Source/StormMac/Win32Posix/Win32PosixHost.h"
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"
#include "Source/StormMac/Win32Posix/Win32PosixPad.h"

using namespace Win32Posix::Pad;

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

struct TempIni {
    char szPath[MAX_PATH] = {};

    TempIni() {
        char szDir[MAX_PATH] = {};
        if (GetTempPathA(sizeof(szDir), szDir) > 0) {
            static int nFiles;
            snprintf(szPath, sizeof(szPath), "%sW1%u-%d.ini", szDir, (unsigned)GetCurrentProcessId(), nFiles++);
        }
    }

    ~TempIni() {
        DeleteFileA(szPath);
    }
};

void Write(const TempIni& tIni, const char* szSection, const char* szKey, const char* szValue) {
    CHECK(WritePrivateProfileStringA(szSection, szKey, szValue, tIni.szPath) != 0);
}

bool Has(const TempIni& tIni, const char* szSection, const char* szKey, const char* szWant) {
    char szValue[64] = {};
    GetPrivateProfileStringA(szSection, szKey, "?", szValue, sizeof(szValue), tIni.szPath);
    return strcmp(szValue, szWant) == 0;
}

void TestDefaultValues() {
    Settings t;
    DefaultSettings(&t);
    CHECK(t.bOrbNumbers && t.bAreaLevel && t.bItemLevel);
    CHECK(!t.bClock && !t.bShowFps && !t.bBeltRefill);
    CHECK(t.nDevMenuKey == 0x7B && t.nBeltRefillKey == 0 && t.nStatsKey == 0);
}

void TestRoundTrip() {
    TempIni tIni;
    Settings tOut;
    DefaultSettings(&tOut);
    tOut.bOrbNumbers = tOut.bAreaLevel = tOut.bItemLevel = false;
    tOut.bClock = tOut.bShowFps = tOut.bBeltRefill = true;
    tOut.nDevMenuKey = 'D';
    tOut.nBeltRefillKey = 0x70;  // F1
    tOut.nStatsKey = '7';
    CHECK(WriteSettingsFile(tIni.szPath, tOut));
    CHECK(Has(tIni, "Hud", "OrbNumbers", "0") && Has(tIni, "Hud", "Fps", "1") && Has(tIni, "Items", "BeltRefill", "1"));
    CHECK(Has(tIni, "Keys", "DevMenu", "D") && Has(tIni, "Keys", "BeltRefill", "F1") && Has(tIni, "Keys", "Stats", "7"));
    Settings tIn;
    CHECK(ReadSettingsFile(tIni.szPath, &tIn) == 0);
    CHECK(!tIn.bOrbNumbers && !tIn.bAreaLevel && !tIn.bItemLevel && tIn.bClock && tIn.bShowFps && tIn.bBeltRefill);
    CHECK(tIn.nDevMenuKey == 'D' && tIn.nBeltRefillKey == 0x70 && tIn.nStatsKey == '7');
}

void TestKeyNames() {
    for (int nKey = 0x70; nKey <= 0x7B; ++nKey) {
        TempIni tIni;
        Settings t;
        DefaultSettings(&t);
        t.nStatsKey = static_cast<uint8_t>(nKey);
        CHECK(WriteSettingsFile(tIni.szPath, t));
        Settings tIn;
        CHECK(ReadSettingsFile(tIni.szPath, &tIn) == 0 && tIn.nStatsKey == nKey);
    }
    const char* szAll = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    for (const char* p = szAll; *p; ++p) {
        TempIni tIni;
        const char szKey[2] = {*p, '\0'};
        Write(tIni, "Keys", "Stats", szKey);
        Settings t;
        CHECK(ReadSettingsFile(tIni.szPath, &t) == 0 && t.nStatsKey == static_cast<uint8_t>(*p));
    }
    {
        TempIni tIni;
        Write(tIni, "Keys", "DevMenu", "none");
        Write(tIni, "Keys", "BeltRefill", "f12");
        Write(tIni, "Keys", "Stats", "q");
        Settings t;
        CHECK(ReadSettingsFile(tIni.szPath, &t) == 0);
        CHECK(t.nDevMenuKey == 0 && t.nBeltRefillKey == 0x7B && t.nStatsKey == 'Q');
        CHECK(WriteSettingsFile(tIni.szPath, t));
        CHECK(Has(tIni, "Keys", "DevMenu", "None") && Has(tIni, "Keys", "BeltRefill", "F12") && Has(tIni, "Keys", "Stats", "Q"));
    }
    for (const char* szBad : {"F13", "F0", "Escape", "AB", "#", ""}) {
        TempIni tIni;
        Write(tIni, "Keys", "DevMenu", szBad);
        Settings t;
        CHECK(ReadSettingsFile(tIni.szPath, &t) == 1 && t.nDevMenuKey == 0x7B);
    }
}

void TestOldIni() {
    TempIni tIni;
    Write(tIni, "Pad", "Version", "1");
    Write(tIni, "PadGame", "Interact", "Paddle1");
    Write(tIni, "PadGame", "SwapWeapons", "Labels+View");
    Settings t;
    CHECK(ReadSettingsFile(tIni.szPath, &t) == 0);
    CHECK(SameBinding(t.aaBindings[kCmdInteract][0], {kPadPaddle1, kLayerBase}));
    CHECK(SameBinding(t.aaBindings[kCmdSwapWeapons][0], {kPadView, kLayerLabels}));
    CHECK(t.aaBindings[kCmdChat][0].eButton == kPadNone);  // its default is taken by the file
    CHECK(SameBinding(t.aaBindings[kCmdDevMenu][0], {kPadMenu, kLayerLabels}));
    CHECK(t.aaBindings[kCmdBeltRefill][0].eButton == kPadNone && t.aaBindings[kCmdToggleStats][0].eButton == kPadNone);
    CHECK(t.bOrbNumbers && t.bAreaLevel && t.bItemLevel && !t.bClock && !t.bShowFps && !t.bBeltRefill);
    CHECK(t.nDevMenuKey == 0x7B);
}

int List(const TouchLayout& tLayout, TouchControl* pControls) {
    TouchLogic* pLogic = CreateTouchLogic();
    SetTouchLayout(pLogic, tLayout);
    Intent tIntent = {};
    TouchPointer tPointer = {};
    StepTouchLogic(pLogic, kContextGame, 1000, &tIntent, &tPointer);
    const int n = ListTouchControls(pLogic, pControls, kMaxTouchControls);
    DestroyTouchLogic(pLogic);
    return n;
}

bool Overlap(const TouchControl& a, const TouchControl& b) {
    return fabsf(a.fX - b.fX) < a.fHalfWidth + b.fHalfWidth && fabsf(a.fY - b.fY) < a.fHalfHeight + b.fHalfHeight;
}

bool IsExtra(const TouchControl& t) {
    return t.eCommand == kCmdChat || t.eCommand == kCmdDevMenu;
}

// The controls without the two, and with them: the others stay where they were.
void CheckExtras(TouchLayout tLayout, bool bBoth) {
    TouchControl aBase[kMaxTouchControls], aWith[kMaxTouchControls];
    tLayout.bChat = tLayout.bDevMenu = false;
    const int nBase = List(tLayout, aBase);
    tLayout.bChat = tLayout.bDevMenu = true;
    const int nWith = List(tLayout, aWith);
    int nSame = 0, nExtras = 0;
    for (int i = 0; i < nWith; ++i) {
        if (!IsExtra(aWith[i])) {
            const TouchControl& a = aBase[nSame];
            const TouchControl& b = aWith[i];
            CHECK(nSame < nBase && a.nId == b.nId && a.fX == b.fX && a.fY == b.fY && a.fHalfWidth == b.fHalfWidth &&
                  a.fHalfHeight == b.fHalfHeight);
            ++nSame;
            continue;
        }
        ++nExtras;
        const TouchControl& t = aWith[i];
        CHECK(t.fX - t.fHalfWidth >= (float)tLayout.rcSafe.nLeft && t.fX + t.fHalfWidth <= (float)tLayout.rcSafe.nRight);
        CHECK(t.fY - t.fHalfHeight >= (float)tLayout.rcSafe.nTop && t.fY + t.fHalfHeight <= (float)tLayout.rcSafe.nBottom);
        for (int j = 0; j < nWith; ++j) {
            CHECK(j == i || !Overlap(t, aWith[j]));
        }
    }
    CHECK(nSame == nBase);
    CHECK(!bBoth || nExtras == 2);
    for (int i = 0; i < nBase; ++i) {
        CHECK(!IsExtra(aBase[i]));
    }
}

TouchLayout Layout(int nWidth, int nHeight, int nPicture, float fPixelsPerMm) {
    TouchLayout t = {};
    t.nWindowWidth = nWidth;
    t.nWindowHeight = nHeight;
    t.rcSafe = {0, 0, nWidth, nHeight};
    t.rcPicture = {(nWidth - nPicture) / 2, 0, (nWidth + nPicture) / 2, nHeight};
    t.fPixelsPerMm = fPixelsPerMm;
    t.fScale = 1.0f;
    t.bControls = true;
    t.bNewStats = t.bNewSkills = true;
    return t;
}

void TestTouchButtons() {
    CheckExtras(Layout(3120, 1440, 2563, 20.2f), true);
    CheckExtras(Layout(2400, 1080, 1920, 16.0f), true);
    CheckExtras(Layout(1280, 800, 1066, 8.0f), true);
    TouchLayout tLarge = Layout(2400, 1080, 1920, 16.0f);
    tLarge.fScale = 1.5f;
    CheckExtras(tLarge, false);
    for (int nHeight = 160; nHeight <= 640; nHeight += 40) {
        const TouchLayout t = Layout(nHeight * 16 / 9, nHeight, nHeight * 4 / 3, (float)nHeight / 40.0f);
        CheckExtras(t, false);
    }
}

}  // namespace

int main() {
    TestDefaultValues();
    TestRoundTrip();
    TestKeyNames();
    TestOldIni();
    TestTouchButtons();
    printf("%d checks, %d failures\n", s_nChecks, s_nFailures);
    return s_nFailures ? 1 : 0;
}
