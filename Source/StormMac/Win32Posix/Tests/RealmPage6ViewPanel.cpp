// Live charm panel tests (ExtraPages.Panel.cpp) in the made-up world of RealmPage6World.h: targets, clicks, keys, scroll, options, offline invisibility.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/StormMac/Win32Posix/Tests/RealmPage6World.h"

#include <stdlib.h>
#include <unistd.h>
#include <deque>

#include "Source/D2Client/UI/ExtraPages.h"
#include "Source/D2Client/UI/ExtraPages.View.h"
#include "Source/D2Client/UI/Inv.data.h"
#include "Source/D2Client/UI/ui.h"
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"

extern std::string g_sTempDir;

namespace {

namespace Pages = D2Client::UI::ExtraPages;
using Bytes = std::vector<uint8_t>;

int g_nTick = 1000;
int32_t g_nHasPages = 1;
std::vector<Bytes> g_aSent;
std::vector<Pages::BonusLine> g_aFakeBonuses;
bool g_bUseFakeBonuses = false;

Bytes Mod(Bytes a) {
    a.insert(a.begin(), {0xec, 6, 0, (uint8_t)a.size(), 0});
    return a;
}

void Accept() {
    Bytes a = {101, 0, 1, 0, 0, 1, '1', '.', '0', '.', '0'};
    a.resize(22);
    Give(Mod(a));
    Give(Mod({103, 0, 0, 1, 1, 6, 16, 16, 0, 1, 0, 0, 10, 6}));
}

auto& Flag(eD2UIvars e) { return (&D2Client::UI::Draw::GFX_bShowUIFlag.Game)[e]; }

void SetScreen(int nW, int nH) {
    D2Client::UI::ui::ScreenSizeX = nW;
    D2Client::UI::Inv::ScreenSizeY = nH;
    D2Client::UI::Inv::nScreenMode = nW > 800 ? 1 : 0;
    D2Client::UI::Inv::gnPanelOffsetX = nW >= 800 ? 80 + (nW - 800) / 2 : 0;
    D2Client::UI::Inv::gnPanelOffsetY = nH >= 600 ? -60 : 0;
}

bool HasTarget(const Pages::Target* a, int n, Pages::TargetKind eKind, Pages::Target* pOut = nullptr) {
    for (int i = 0; i < n; i++) {
        if (a[i].eKind == eKind) {
            if (pOut) {
                *pOut = a[i];
            }
            return true;
        }
    }
    return false;
}

// Each case runs in a process of its own and makes a folder of its own.
void RemoveSettings() {
    if (!g_sTempDir.empty() && g_sTempDir != "/tmp") {
        unlink((g_sTempDir + "/Win32Posix.ini").c_str());
        rmdir(g_sTempDir.c_str());
    }
}

void Setup(const char* szName, bool bRealm, const std::function<void()>& fn) {
    Case(szName, Role::None, [&] {
        g_aSent.clear();
        g_aFakeBonuses.clear();
        g_bUseFakeBonuses = false;
        g_nHasPages = bRealm ? 1 : 0;
        MakeWorld(bRealm);
        SetScreen(800, 600);
        D2Client::UI::Inv::g_nCurrentInventoryPage = 0;
        Flag(UI_INVENTORY) = 1;
        Pages::Reset();
        Pages::SetButtonOption(true);
        Pages::SetPage(Pages::kPageGrid);
        Pages::SetByCharm(false);
        Pages::SetOpen(true);
        fn();
        RemoveSettings();
    });
}

}  // namespace

std::string g_sTempDir;
std::string g_sTempIni;

extern "C" const char* __wrap__Z18POSIX_SettingsFilev() {
    if (g_sTempIni.empty()) {
        char szDir[] = "/tmp/d2_page6_view_panel_XXXXXX";
        const char* szTmp = mkdtemp(szDir);
        g_sTempDir = szTmp ? szTmp : "/tmp";
        g_sTempIni = "C:" + g_sTempDir + "/Win32Posix.ini";
        for (char& c : g_sTempIni) {
            if (c == '/') {
                c = '\\';
            }
        }
    }
    return g_sTempIni.c_str();
}

extern "C" int32_t __wrap__ZN8D2Client4GAME4Game13GetEntryIndexEv() { return g_nTick; }
extern "C" void __wrap__ZN8D2Client4GAME3Msg27NET_D2GS_CLIENT_Send_ExternEPhi(uint8_t* p, int32_t n) {
    g_aSent.emplace_back(p, p + n);
}
extern "C" void __wrap__ZN8D2Client4GAME3Msg11D2GSSendIntEhi(uint8_t nId, int32_t n) {
    uint8_t a[5] = {nId};
    memcpy(a + 1, &n, 4);
    g_aSent.emplace_back(a, a + 5);
}
extern "C" void __wrap__ZN8D2Client4GAME3Msg20D2GSSendIntIntIntIntEhiiii(uint8_t nId, int32_t n1, int32_t n2, int32_t n3, int32_t n4) {
    uint8_t a[17] = {nId};
    const int32_t an[] = {n1, n2, n3, n4};
    memcpy(a + 1, an, 16);
    g_aSent.emplace_back(a, a + 17);
}
// The row of small buttons as it lies at 640x480 beside the inventory.
bool g_bButtonRow = false;
extern "C" int __wrap__ZN8D2Client2UI9MiniPanel16PadListMiniPanelEPN10Win32Posix3Pad8SnapItemEi(Win32Posix::Pad::SnapItem* p, int nMax) {
    int n = 0;
    for (; g_bButtonRow && n < 7 && n < nMax; n++) {
        p[n] = {{119 + 20 * n, 412, 138 + 20 * n, 433}, Win32Posix::Pad::kSnapButton, n};
    }
    return n;
}
int g_nForgotten = 0;
extern "C" void __wrap__ZN8D2Client4GAME4Game17ClearQueuedClicksEv() { g_nForgotten++; }
extern "C" int32_t __wrap_xp_has_player_pages() { return g_nHasPages; }
extern "C" void __wrap__ZN8D2Client4UNIT7UnitSnd15PlayPlayerSoundEP10D2UnitStrct(D2UnitStrc*, uint16_t) {}
extern "C" int32_t __wrap__ZN8D2Client4UNIT18SoundGetIdFromUnitEP10D2UnitStrc(D2UnitStrc*) { return 0; }
extern "C" void __wrap__ZN8D2Client5Sound14SoundPlaySoundEjP10D2UnitStrciii(uint32_t, D2UnitStrc*, int, int, int) {}
extern "C" int32_t __wrap__ZN5D2Win3Src9D2WinFont19SetAndReturnLastFontEi(int32_t) { return 0; }
extern "C" int32_t __wrap__ZN5D2Win3Src9D2WinFont9DrawText0EPt(uint16_t* wsz) {
    int n = 0;
    while (wsz && wsz[n]) {
        n++;
    }
    return n * 8;
}
extern "C" int __real__ZN8D2Client2UI10ExtraPages11ListBonusesEbPPKNS1_9BonusLineE(bool, const Pages::BonusLine**);
extern "C" int __wrap__ZN8D2Client2UI10ExtraPages11ListBonusesEbPPKNS1_9BonusLineE(bool bByCharm, const Pages::BonusLine** ppLines) {
    if (g_bUseFakeBonuses) {
        *ppLines = g_aFakeBonuses.data();
        return static_cast<int>(g_aFakeBonuses.size());
    }
    return __real__ZN8D2Client2UI10ExtraPages11ListBonusesEbPPKNS1_9BonusLineE(bByCharm, ppLines);
}

namespace {

int RunCases() {
    Setup("offline game shows nothing and consumes nothing", false, [] {
        Pages::Target a[Pages::kMaxTargets];
        Check(!Pages::IsReady() && !Pages::IsShown() && !Pages::IsButtonShown(), "shown offline");
        Check(Pages::ListTargets(a, Pages::kMaxTargets) == 0, "targets offline");
        Check(!Pages::Contains(200, 200) && !Pages::Contains(680, 455), "contains offline");
        Check(!Pages::Click(200, 200, Win32Posix::Pad::kPointerLeft, true), "click consumed offline");
        Check(!Pages::Wheel(200, 200, -120), "wheel consumed offline");
        Check(!Pages::HandleKeyDown(0x22, false), "key consumed offline");
    });

    Setup("targets and button presses across both pages and resolutions", true, [] {
        Accept();
        for (const auto [nW, nH] : std::vector<std::pair<int, int>>{{640, 480}, {800, 600}, {1068, 600}}) {
            SetScreen(nW, nH);
            Pages::SetOpen(true);
            Pages::SetPage(Pages::kPageGrid);
            Pages::Target a[Pages::kMaxTargets];
            const int nG = Pages::ListTargets(a, Pages::kMaxTargets);
            Pages::Target tGrid, tStats, tClose, tBtn, tMode, tList;
            Check(HasTarget(a, nG, Pages::kTargetSquares, &tGrid) && tGrid.nColumns == 10 && tGrid.nRows == 6, "no 10x6 grid target");
            Check(HasTarget(a, nG, Pages::kTargetPageGrid) && HasTarget(a, nG, Pages::kTargetPageStats, &tStats), "no page buttons");
            Check(HasTarget(a, nG, Pages::kTargetClose, &tClose) && HasTarget(a, nG, Pages::kTargetButton, &tBtn), "no close/inv button");
            Check(!HasTarget(a, nG, Pages::kTargetListMode) && !HasTarget(a, nG, Pages::kTargetBonusList), "bonus targets on grid page");

            // Switch to bonus page via Press.
            Pages::Press(tStats);
            Check(Pages::CurrentPage() == Pages::kPageBonuses, "did not switch to bonuses");
            const int nS = Pages::ListTargets(a, Pages::kMaxTargets);
            Check(!HasTarget(a, nS, Pages::kTargetSquares), "grid target on bonus page");
            Check(HasTarget(a, nS, Pages::kTargetListMode, &tMode) && HasTarget(a, nS, Pages::kTargetBonusList, &tList), "missing bonus targets");

            // Toggle list mode via Press.
            Check(!Pages::IsByCharm(), "by charm initially on");
            Pages::Press(tMode);
            Check(Pages::IsByCharm(), "by charm did not toggle on");
            Pages::Press(tMode);
            Check(!Pages::IsByCharm(), "by charm did not toggle off");

            // Close and reopen via Close and Inv button.
            Pages::Press(tClose);
            Check(!Pages::IsShown() && Pages::IsButtonShown(), "close did not shut panel");
            const int nC = Pages::ListTargets(a, Pages::kMaxTargets);
            Check(nC == 1 && a[0].eKind == Pages::kTargetButton, "unexpected targets when shut");
            Pages::Press(tBtn);
            Check(Pages::IsShown(), "inv button did not reopen");
        }
    });

    Setup("left panels hide charm panel and it returns when they close", true, [] {
        Accept();
        Check(Pages::IsShown() && Pages::IsButtonShown(), "not shown");
        for (const eD2UIvars eFlag : {UI_STASH, UI_CUBE, UI_NPCSHOP, UI_MPTRADE, UI_STATSCREEN, UI_QUESTSCREEN, UI_MERCINV}) {
            Flag(eFlag) = 1;
            Check(!Pages::IsShown() && !Pages::IsButtonShown(), "shown alongside another left panel");
            Flag(eFlag) = 0;
            Check(Pages::IsShown() && Pages::IsButtonShown(), "did not return after left panel closed");
        }
    });

    Setup("Options switch hides inv button while Shift+I / CycleByKey still cycles", true, [] {
        Accept();
        Pages::SetOpen(false);
        Pages::SetButtonOption(false);
        Pages::Target a[Pages::kMaxTargets];
        Check(!Pages::IsButtonShown() && Pages::ListTargets(a, Pages::kMaxTargets) == 0, "button shown with option off");
        // Cycle: shut -> grid -> bonuses -> shut.
        Check(Pages::CycleByKey() && Pages::IsShown() && Pages::CurrentPage() == Pages::kPageGrid, "cycle 1 failed");
        Check(Pages::CycleByKey() && Pages::IsShown() && Pages::CurrentPage() == Pages::kPageBonuses, "cycle 2 failed");
        Check(Pages::CycleByKey() && !Pages::IsShown(), "cycle 3 failed");
        Pages::SetButtonOption(true);
        Check(Pages::IsButtonShown(), "button did not return with option on");
    });

    Setup("edge pixels pick only visible charms at both game widths", true, [] {
        Accept();
        g_aThings[100] = {kSmall};
        g_aThings[101] = {kTall};
        Put(100, 6, 0, 0);
        Put(101, 6, 9, 4);
        for (int width : {800, 1068}) {
            SetScreen(width, 600);
            const auto t = Pages::LayoutFor(width, 600, false);
            const auto& g = t.rcGrid;
            Check(Pages::ItemAt(g.nLeft, g.nTop) == CUnit::UnitGetFromId(100, UNIT_ITEM), "missed first pixel");
            Check(Pages::ItemAt(g.nRight - 1, g.nBottom - 1) == CUnit::UnitGetFromId(101, UNIT_ITEM), "missed last pixel");
            Check(!Pages::ItemAt(g.nLeft - 1, g.nTop) && !Pages::ItemAt(g.nRight, g.nBottom - 1), "hover crossed frame");
            Check(Pages::Click(g.nRight - 1, g.nBottom, Win32Posix::Pad::kPointerLeft, true) && g_aSent.empty(), "frame sent a move");
            const auto& tab = t.rcPageStats;
            for (bool down : {true, false}) {
                Check(Pages::Click(tab.nLeft, tab.nTop, Win32Posix::Pad::kPointerLeft, down), "tab edge missed");
            }
            Check(Pages::CurrentPage() == Pages::kPageBonuses && !Pages::ItemAt(g.nLeft, g.nTop), "grid active behind bonuses");
            Pages::SetPage(Pages::kPageGrid);
        }
        const auto g = Pages::LayoutFor(1068, 600, false).rcGrid;
        Check(Pages::Click(g.nRight - 1, g.nBottom - 1, Win32Posix::Pad::kPointerLeft, true) && g_aSent.size() == 1, "edge pickup failed");
    });

    Setup("items outside 10x6 are invisible to ItemAt and clicks", true, [] {
        Accept();
        g_aThings[100] = {kSmall};
        Put(100, 6, 0, 0);
        g_aThings[101] = {kSmall};
        Put(101, 6, 12, 2);  // outside 10x6
        g_aThings[102] = {kSmall};
        Put(102, 6, 0, 7);   // outside 10x6
        g_aThings[103] = {kTall};
        Put(103, 6, 0, 5);   // straddles row 5..6 (outside 10x6)
        g_aThings[104] = {kWide};
        Put(104, 6, 9, 0);   // straddles col 9..10 (outside 10x6)
        const Pages::ViewLayout t = Pages::LayoutFor(800, 600, false);
        Check(Pages::ItemAt(t.rcGrid.nLeft + 10, t.rcGrid.nTop + 10) == CUnit::UnitGetFromId(100, UNIT_ITEM), "charm inside 10x6 not found");
        Check(Pages::ItemAt(t.rcGrid.nLeft + 12 * 29 + 10, t.rcGrid.nTop + 2 * 29 + 10) == nullptr, "item outside 10x6 returned by ItemAt");
        Check(Pages::ItemAt(t.rcGrid.nLeft + 10, t.rcGrid.nTop + 7 * 29 + 10) == nullptr, "item below 10x6 returned by ItemAt");
        Check(Pages::ItemAt(t.rcGrid.nLeft + 10, t.rcGrid.nTop + 5 * 29 + 10) == nullptr, "tall item straddling 10x6 returned by ItemAt");
        Check(Pages::ItemAt(t.rcGrid.nLeft + 9 * 29 + 10, t.rcGrid.nTop + 10) == nullptr, "wide item straddling 10x6 returned by ItemAt");
        // Right click on panel is consumed without sending anything.
        Check(Pages::Click(t.rcPanel.nLeft + 20, t.rcPanel.nTop + 20, Win32Posix::Pad::kPointerRight, true) && g_aSent.empty(),
              "right click not consumed cleanly");
    });

    Setup("at 640x480 the row of small buttons over the panel's lower end stays the game's", true, [] {
        Accept();
        SetScreen(640, 480);
        Pages::SetOpen(true);
        for (const Pages::Page ePage : {Pages::kPageGrid, Pages::kPageBonuses}) {
            Pages::SetPage(ePage);
            g_bButtonRow = true;
            Check(!Pages::Contains(128, 421), "the panel has the button's place");
            Check(!Pages::Click(128, 421, Win32Posix::Pad::kPointerLeft, true), "the button's click is gone");
            Check(Pages::Contains(128, 400) && Pages::Contains(60, 421), "beside the row the panel ends");
            Check(Pages::Click(128, 421, Win32Posix::Pad::kPointerRight, true), "a right click on a button goes on to the world");
            Check(Pages::Click(138, 421, Win32Posix::Pad::kPointerLeft, true), "a click between two buttons goes on to the world");
            g_bButtonRow = false;
            Check(Pages::Contains(128, 421), "a hidden row takes the panel's place");
        }
        g_bButtonRow = true;
        g_aThings[100] = {kSmall};
        Put(100, 0, 0, 0);
        Lift(100);
        Check(Pages::Click(128, 421, Win32Posix::Pad::kPointerLeft, true) && g_aSent.empty(), "a held charm's click on the row goes on to the world");
        g_bButtonRow = false;
    });

    Setup("the whole left side down to the control bar is ours while the panel shows, and nothing of it when it is shut", true, [] {
        Accept();
        g_aThings[100] = {kSmall};
        Put(100, 0, 0, 0);
        for (const bool bHand : {false, true}) {
            if (bHand) {
                Lift(100);
            }
            for (const auto [nW, nH] : std::vector<std::pair<int, int>>{{800, 600}, {1068, 600}}) {
                SetScreen(nW, nH);
                Pages::SetOpen(true);
                for (const auto [nX, nY] : std::vector<std::pair<int, int>>{{0, 0}, {40, 300}, {nW / 2 - 1, 20}, {200, nH - 48}}) {
                    for (const auto eButton : {Win32Posix::Pad::kPointerLeft, Win32Posix::Pad::kPointerRight}) {
                        Check(Pages::Click(nX, nY, eButton, true), "a click on the frame goes on to the world");
                    }
                    g_nForgotten = 0;
                    Check(Pages::Click(nX, nY, Win32Posix::Pad::kPointerLeft, false) && g_nForgotten == 1,
                          "a release on the frame goes on, or the walk does");
                }
                Check(!Pages::Click(200, nH - 47, Win32Posix::Pad::kPointerLeft, true) && !Pages::Click(nW / 2, 20, Win32Posix::Pad::kPointerLeft, true),
                      "the control bar's or the inventory's click is gone");
                Pages::SetOpen(false);
                Check(!Pages::Click(40, 300, Win32Posix::Pad::kPointerLeft, true) && !Pages::Click(200, 300, Win32Posix::Pad::kPointerLeft, true),
                      "a shut panel takes a click");
            }
        }
        Check(g_aSent.empty(), "a click beside the squares sent something");
    });

    Setup("a press of ours holds the mouse until its release", true, [] {
        Accept();
        const Pages::ViewLayout t = Pages::LayoutFor(800, 600, false);
        Check(!Pages::HoldsMouse(), "held from the start");
        Check(Pages::Click(t.rcPageStats.nLeft + 3, t.rcPageStats.nTop + 3, Win32Posix::Pad::kPointerLeft, true) && Pages::HoldsMouse(), "a press doesn't hold");
        Check(Pages::Click(440, 580, Win32Posix::Pad::kPointerLeft, false) && !Pages::HoldsMouse(), "a release over the belt doesn't end it");
        Check(Pages::CurrentPage() == Pages::kPageGrid, "a release elsewhere pressed the button");
    });

    Setup("the controller's ring asks whether the panel could show: not beside another left panel, nor off the realm", true, [] {
        Check(!Pages::CanOpen(), "before the server's welcome");
        Accept();
        Pages::SetOpen(false);
        Check(Pages::CanOpen(), "shut, but it could open");
        for (const eD2UIvars eFlag : {UI_STATSCREEN, UI_QUESTSCREEN, UI_PARTYSCREEN}) {
            Flag(eFlag) = 1;
            Check(!Pages::CanOpen(), "beside another left panel");
            Flag(eFlag) = 0;
        }
        Flag(UI_INVENTORY) = 0;
        Check(!Pages::CanOpen(), "without the inventory");
        Flag(UI_INVENTORY) = 1;
    });

    Setup("without its pictures the panel is not there: this world has none", true, [] {
        Accept();
        Check(Pages::IsShown() && Pages::IsButtonShown(), "not shown before the first picture");
        Pages::Draw();
        Check(!Pages::IsShown() && !Pages::IsButtonShown() && !Pages::CanOpen(), "still shown");
        Check(!Pages::Click(200, 200, Win32Posix::Pad::kPointerLeft, true) && !Pages::HandleKeyDown(0x49, false), "an unseen panel takes a click");
        Pages::FreeResources();
        Check(Pages::IsShown(), "a new game doesn't try again");
    });

    Setup("bonus list scroll limits with wheel, PgUp/PgDn, ScrollBonuses and touch drag", true, [] {
        Accept();
        g_bUseFakeBonuses = true;
        for (int i = 0; i < 30; i++) {
            Pages::BonusLine tLine = {};
            tLine.eKind = Pages::BonusLine::kBonus;
            const std::string s = "+10 to Life line " + std::to_string(i);
            for (size_t k = 0; k < s.size(); k++) {
                tLine.wsz[k] = static_cast<uint8_t>(s[k]);
            }
            g_aFakeBonuses.push_back(tLine);
        }
        Pages::SetPage(Pages::kPageBonuses);
        const Pages::ViewLayout t = Pages::LayoutFor(800, 600, true);
        Check(!Pages::CanScrollBonuses(-1) && Pages::CanScrollBonuses(1), "initial scroll bounds wrong");
        // Wheel down scrolls, wheel up scrolls back.
        Check(Pages::Wheel(t.rcBonusBox.nLeft + 10, t.rcBonusBox.nTop + 10, -120), "wheel down not handled");
        Check(Pages::CanScrollBonuses(-1), "did not scroll down on wheel");
        Check(Pages::Wheel(t.rcBonusBox.nLeft + 10, t.rcBonusBox.nTop + 10, 120), "wheel up not handled");
        Check(!Pages::CanScrollBonuses(-1), "did not return to top");
        // PgDn jumps to end, PgUp returns to top.
        Check(Pages::HandleKeyDown(0x22, false) && !Pages::CanScrollBonuses(1), "PgDn did not reach bottom");
        Check(Pages::HandleKeyDown(0x21, false) && !Pages::CanScrollBonuses(-1), "PgUp did not reach top");
        // Touch drag upward scrolls down.
        const int nX = t.rcBonusBox.nLeft + 40, nY0 = t.rcBonusBox.nTop + 150;
        Check(Pages::HandleTouchDrag(true, nX, nY0), "touch drag start failed");
        Check(Pages::HandleTouchDrag(true, nX, nY0 - 60), "touch drag move failed");
        Check(Pages::CanScrollBonuses(-1), "touch drag did not scroll");
        Check(Pages::HandleTouchDrag(false, nX, nY0 - 60), "touch drag end failed");
        // Scrollbar track click below thumb jumps down.
        Check(Pages::HandleKeyDown(0x21, false) && !Pages::CanScrollBonuses(-1), "reset to top failed");
        Check(Pages::Click(t.rcScrollTrack.nLeft + 2, t.rcScrollTrack.nBottom - 2, Win32Posix::Pad::kPointerLeft, true), "track click failed");
        Check(!Pages::CanScrollBonuses(1), "track click did not jump to bottom");
    });

    Setup("panel shut mid-move aborts second step cleanly and IsUnderWay blocks grid clicks", true, [] {
        Accept();
        g_aThings[100] = {kSmall};
        Put(100, 6, 0, 0);
        const Pages::ViewLayout t = Pages::LayoutFor(800, 600, false);
        // Click square (0,0) to start lifting charm 100.
        Check(Pages::Click(t.rcGrid.nLeft + 10, t.rcGrid.nTop + 10, Win32Posix::Pad::kPointerLeft, true), "grid click failed");
        Check(Pages::IsUnderWay() && g_aSent.size() == 1, "lift did not start");
        // While IsUnderWay, another grid click is consumed without sending anything.
        Check(Pages::Click(t.rcGrid.nLeft + 10, t.rcGrid.nTop + 10, Win32Posix::Pad::kPointerLeft, true) && g_aSent.size() == 1,
              "grid click sent while IsUnderWay");
        // Shut the charm panel before the server moves it to the bag -> StepHop stops without sending 0x19!
        Pages::SetOpen(false);
        Put(100, 0, 0, 0);
        g_nTick++;
        Pages::Step(true);
        Check(!Pages::IsUnderWay() && g_aSent.size() == 1, "0x19 went out after charm panel shut");
    });

    return g_nFailures;
}

}  // namespace

int main() {
    MakeStart();
    const int nFailures = RunCases();
    RemoveSettings();
    printf("%d failed\n", nFailures);
    fflush(nullptr);
    _exit(nFailures ? 1 : 0);
}
