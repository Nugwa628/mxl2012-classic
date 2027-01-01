// The dev menu (DevMenu.cpp) in the made-up world of RealmPage6World.h: tabs, catalog states, the quests' gate, what it sends.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/StormMac/Win32Posix/Tests/RealmPage6World.h"
#undef rename
#undef remove

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>

#include "Source/D2Client/UI/DevMenu.h"
#include "Source/D2Client/UI/DevMenu.Rules.h"
#include "Source/D2Client/UI/Inv.data.h"
#include "Source/D2Client/UI/ui.h"

namespace {

namespace Menu = D2Client::UI::DevMenu;
namespace Pad = Win32Posix::Pad;
using Bytes = std::vector<uint8_t>;

int32_t g_nHasMenu = 1;
bool g_bEnded = false;
std::vector<Bytes> g_aSent;  // the payloads on the dev menu's channel
std::string g_sDir;

}  // namespace

extern "C" int32_t __wrap_xp_has_dev_menu() { return g_nHasMenu; }
extern "C" void __wrap__ZN8D2Client4GAME3Msg27NET_D2GS_CLIENT_Send_ExternEPhi(uint8_t* p, int32_t n) {
    if (n > 5 && p[0] == 0xec && p[1] == 8) {
        g_aSent.emplace_back(p + 5, p + n);
    }
}
extern "C" int32_t __wrap__ZN8D2Common8DATATBLS8DataTbls21ExperienceGetMaxLevelEi(int32_t) { return 99; }
extern "C" void __wrap__ZN8D2Client8_Message25RegisterEventHandlerBatchEPvP16D2UIFlagInitStrci(void*, D2UIFlagInitStrc*, int32_t) {}
extern "C" void __wrap__ZN8D2Client8_Message27UnregisterEventHandlerBatchEPvP16D2UIFlagInitStrci(void*, D2UIFlagInitStrc*, int32_t) {}
extern "C" bool __wrap__ZN8D2Client2UI10RealmBoxes12HasUnreadEndEv() { return g_bEnded; }

namespace {

void Press(uint64_t nCommands) {
    Pad::Intent t = {};
    t.nPressed = nCommands;
    Menu::StepPad(t, 0);
}
void Press(Pad::Command e) { Press(Pad::CommandBit(e)); }

void WriteCatalog(const char* szHash) {
    mkdir((g_sDir + "/devmenu").c_str(), 0700);
    std::ofstream(g_sDir + "/devmenu/catalog.tsv") << "#devmenu\t4\t" << szHash << "\t133\nI\tU\tvip\t7\t0\t0\tAmulet\n"
                                                  << "L\t1\t0\t0\t0\tRogue Encampment\nU\t59\t1\t0\tHidden Grove\n";
}

void Screen(int nW, int nH) {
    D2Client::UI::ui::ScreenSizeX = nW;
    D2Client::UI::Inv::ScreenSizeY = nH;
}

void Run(const char* szName, const std::function<void()>& fn) {
    Case(szName, Role::None, [&] {
        MakeWorld(true);
        Screen(800, 600);
        g_aSent.clear();
        fn();
        for (const Bytes& a : g_aSent) {
            Check(!a.empty() && a[0] != 0x04, "a set-stat request went out");
        }
        unlink((g_sDir + "/devmenu/catalog.tsv").c_str());
        rmdir((g_sDir + "/devmenu").c_str());
    });
}

void NextTab() { Press(Pad::kCmdMenuNextTab); }

int RunCases() {
    Run("without the mod the menu does not open", [] {
        g_nHasMenu = 0;
        Menu::Open();
        Menu::Toggle();
        Check(!Menu::IsAvailable() && !Menu::IsOpen() && Menu::ScreenNumber() == 0, "opened without the mod");
    });

    Run("character, unlocks and quests work without a catalog; items and travel send nothing", [] {
        Menu::Open();
        Check(Menu::IsOpen() && Menu::IsEditing(), "not open on the search box");
        Press(Pad::kCmdMenuSelect);
        NextTab();
        Press(Pad::kCmdMenuSelect);
        Check(g_aSent.empty(), "spawn or travel without a catalog");
        NextTab();  // character
        Press(Pad::kCmdMenuSelect);
        Check(g_aSent.empty(), "raised to no level");
        Press(Pad::kCmdMenuRight);
        Press(Pad::kCmdMenuRight);
        Press(Pad::kCmdMenuSelect);
        Check(g_aSent.size() == 1 && g_aSent[0] == Bytes({3, 2}), "level 2 not sent");
        NextTab();  // unlocks
        Press(Pad::kCmdMenuSelect);
        Check(g_aSent.size() == 2 && g_aSent[1] == Bytes({5}), "waypoints not sent");
        NextTab();  // quests
        Press(Pad::kCmdMenuSelect);
        Check(g_aSent.size() == 2, "quests sent before the confirmation");
        NextTab();
        Press(Pad::kCmdMenuPrevTab);
        Press(Pad::kCmdMenuSelect);
        Check(g_aSent.size() == 2, "a tab change did not disarm");
        Press(Pad::kCmdMenuRight);  // cancel
        Press(Pad::kCmdMenuSelect);
        Check(g_aSent.size() == 2 && Menu::IsOpen(), "cancel sent");
        Press(Pad::kCmdMenuSelect);
        Menu::Close();
        Menu::Open();
        Press(Pad::kCmdMenuSelect);
        Check(g_aSent.size() == 2, "closing did not disarm");
        Press(Pad::kCmdMenuSelect);
        Check(g_aSent.size() == 3 && g_aSent[2] == Bytes({6}), "confirmed quests not sent");
        Press(Pad::kCmdMenuBack);
        Check(!Menu::IsOpen(), "back did not close");
    });

    Run("a catalog for another version blocks spawn and travel", [] {
        WriteCatalog("0000000000000000");
        Menu::Open();
        Press(Pad::kCmdMenuSelect);
        NextTab();
        Press(Pad::kCmdMenuSelect);
        Check(g_aSent.empty(), "sent from a mismatched catalog");
    });

    Run("the catalog is read again on the next opening until it loads", [] {
        Menu::Open();
        Press(Pad::kCmdMenuSelect);
        Menu::Close();
        WriteCatalog("88e531b8d1f1e9cb");
        Menu::Open();
        Press(Pad::kCmdMenuSelect);
        Check(g_aSent.size() == 1 && g_aSent[0] == Bytes({1, 0, 0, 0}), "item spawn not sent");
        NextTab();
        Press(Pad::kCmdMenuSelect);
        Press(Pad::kCmdMenuDown);
        Press(Pad::kCmdMenuSelect);
        Check(g_aSent.size() == 3 && g_aSent[1] == Bytes({7, 0, 0}) && g_aSent[2] == Bytes({2, 1, 0}), "travel not sent");
        Pad::PadRect rc = {};
        Check(!Menu::TextBox(&rc), "a box after a tab change by pad");
    });

    Run("the realm's end, the mod's end and a reset close it", [] {
        Menu::Open();
        g_bEnded = true;
        Menu::Frame();
        Check(!Menu::IsOpen(), "open after the realm ended");
        g_bEnded = false;
        Menu::Open();
        g_nHasMenu = 0;
        Menu::Frame();
        Check(!Menu::IsOpen(), "open without the mod");
        g_nHasMenu = 1;
        Menu::Open();
        Menu::Reset();
        Check(!Menu::IsOpen() && !Menu::IsEditing(), "open after a reset");
    });

    Run("the text box lies inside the screen at each size", [] {
        for (const auto [nW, nH] : std::vector<std::pair<int, int>>{{640, 480}, {800, 600}, {1068, 600}}) {
            Screen(nW, nH);
            Menu::Open();
            Pad::PadRect rc = {};
            Check(Menu::TextBox(&rc) && rc.nLeft >= 0 && rc.nTop >= 0 && rc.nRight <= nW && rc.nBottom <= nH, "no box on screen");
            Menu::Close();
        }
    });

    return g_nFailures;
}

}  // namespace

int main() {
    char szDir[] = "/tmp/d2_devmenu_panel_XXXXXX";
    const char* szMade = mkdtemp(szDir);
    if (!szMade) {
        return 1;
    }
    g_sDir = szMade;
    setenv("D2_INSTALL_DIR", szMade, 1);
    setenv("D2_MPQ_DIR", szMade, 1);
    unsetenv("D2_MOD");
    MakeStart();
    const int nFailures = RunCases();
    unlink((g_sDir + "/Win32Posix.ini").c_str());
    rmdir(g_sDir.c_str());
    printf("%d failed\n", nFailures);
    fflush(nullptr);
    _exit(nFailures ? 1 : 0);
}
