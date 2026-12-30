// The dev menu's catalog parser, search, filters and layout (DevCatalog.h, DevMenu.Rules.h).
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Client/UI/DevMenu.Rules.h"
#include "Source/StormMac/Win32Posix/Tests/PadTest.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <string>
#include <vector>

namespace Catalog = D2Client::UI::DevCatalog;
namespace Menu = D2Client::UI::DevMenu;

int g_nPadChecks;
int g_nPadFailures;

namespace {

const std::string kHeader = "#devmenu\t4\t88e531b8d1f1e9cb\t133\n";
const std::string kBody =
    "I\tU\tvip\t7\t0\t0\tAmulet of the Viper\r\n"
    "I\tS\tlrg\t5\t0\t4\tSet Shield\n"
    "I\tC\ta56\t7\t180\t0\tSample Charm\tretired row\n"
    "I\tQ\tbox\t0\t-1\t0\tHoradric Cube\n"
    "I\tB\tswd\t0\t-1\t2\tShort Sword\n"
    "I\tZ\tswd\t0\t-1\t2\tUnknown category\n"
    "I\tU\ttoolong\t7\t0\t0\tLong code\n"
    "I\tU\tvip\t7\t0\t0\n"
    "K\tcrs\t2\tr01,r02\tSample Word\n"
    "\n"
    "X\t0\t1\t2\n"
    "L\t0\t0\t0\t0\tNowhere\n"
    "L\t1\t0\t0\t0\tRogue Encampment\n"
    "L\t55\t1\t0\t255\tTomb Level 1\n"
    "L\t111\t4\t0\t31\tFrigid Highlands\n"
    "U\t59\t55\t0\tHidden Grove\n"
    "U\t0\t55\t0\tBroken\n"
    "U\t125\t111\t1\tSunless Isle\n";

void TestParse() {
    const Catalog::Catalog t = Catalog::Parse(kHeader + kBody);
    PAD_CHECK(t.eStatus == Catalog::Status::Loaded);
    PAD_CHECK(t.aItems.size() == 5 && t.aKits.size() == 1 && t.aLevels.size() == 3 && t.aUbers.size() == 2);
    // The wire's indices count accepted rows only, whatever lies between them.
    PAD_CHECK(t.aItems[0].sName == "Amulet of the Viper" && t.aItems[4].sName == "Short Sword");
    PAD_CHECK(t.aItems[2].sTag == "retired row" && t.aKits[0].nRunes == 2 && t.aKits[0].sBase == "crs");
    PAD_CHECK(t.aUbers[1].nHow == 1 && t.aUbers[1].nEntry == 111 && t.aLevels[2].nId == 111);

    for (const char* szHeader : {"#devmenu\t3\t88e531b8d1f1e9cb\t133\n", "#devmenu\t4\t0000000000000000\t133\n",
                                 "#devmenu\t4\t88e531b8d1f1e9cb\t132\n", "#devmenu\t4\t88e531b8d1f1e9cb\n",
                                 "#devmenu\t4294967300\t88e531b8d1f1e9cb\t133\n",
                                 "#devmenu\t4\t88e531b8d1f1e9cb\t4294967429\n",
                                 "#devmenu\t4\t88e531b8d1f1e9cb\t133\textra\n"}) {
        PAD_CHECK(Catalog::Parse(szHeader + kBody).eStatus == Catalog::Status::VersionMismatch);
    }
    const std::string sHuge(2000, 'X');
    const Catalog::Catalog tBounded = Catalog::Parse(kHeader + "I\tU\tvip\t7\t0\t0\t" + sHuge + "\t" + sHuge + "\nL\t1\t0\t0\t0\t" + sHuge + "\n");
    PAD_CHECK(tBounded.eStatus == Catalog::Status::Loaded);
    PAD_CHECK(tBounded.aItems[0].sName.size() == Catalog::kMaxLabelBytes && tBounded.aItems[0].sTag.size() == Catalog::kMaxLabelBytes);
    PAD_CHECK(tBounded.aLevels[0].sName.size() == Catalog::kMaxLabelBytes);
    PAD_CHECK(Catalog::Parse(kBody).eStatus == Catalog::Status::Malformed);
    PAD_CHECK(Catalog::Parse("").eStatus == Catalog::Status::Malformed);
    PAD_CHECK(Catalog::Parse(kHeader).eStatus == Catalog::Status::Malformed);
    PAD_CHECK(Catalog::Parse(kHeader + "K\tcrs\t2\t\tNo runes\n" + kBody).eStatus == Catalog::Status::Malformed);
    PAD_CHECK(Catalog::Parse(kHeader + "K\tcrs\t2\ta,b,c,d,e,f,g\tSeven\n" + kBody).eStatus == Catalog::Status::Malformed);
}

void TestSearchAndFilters() {
    const Catalog::Catalog t = Catalog::Parse(kHeader + kBody);
    PAD_CHECK(Menu::Matches("Amulet of the Viper", "") && Menu::Matches("Amulet of the Viper", "  VIPER amu "));
    PAD_CHECK(!Menu::Matches("Amulet of the Viper", "viper ring"));
    PAD_CHECK(Menu::ItemRows(t, Menu::kAll, "").size() == 6);
    const int anWant[Menu::kCategoryCount] = {6, 1, 1, 1, 1, 1, 1};
    for (int i = 0; i < Menu::kCategoryCount; i++) {
        PAD_CHECK(static_cast<int>(Menu::ItemRows(t, i, "").size()) == anWant[i]);
    }
    const std::vector<Menu::Row> aWord = Menu::ItemRows(t, Menu::kRunewords, "word sample");
    PAD_CHECK(aWord.size() == 1 && aWord[0].eKind == Menu::Row::kKit && aWord[0].nIndex == 0);
    PAD_CHECK(aWord[0].sText == "[Kit] Sample Word: crs + 2 runes");
    PAD_CHECK(Menu::ItemRows(t, Menu::kBases, "sword")[0].nIndex == 4);

    const std::vector<Menu::Row> aTravel = Menu::TravelRows(t, "");
    PAD_CHECK(aTravel.size() == 7 && aTravel[0].eKind == Menu::Row::kHeader && aTravel[3].eKind == Menu::Row::kHeader);
    PAD_CHECK(aTravel[1].sText == "Hidden Grove (Tomb Level 1)" && aTravel[1].nIndex == 0);
    PAD_CHECK(aTravel[2].sText == "Sunless Isle (Frigid Highlands) [portal]" && aTravel[2].nIndex == 1);
    PAD_CHECK(aTravel[4].eKind == Menu::Row::kArea && aTravel[4].nIndex == 1);
    PAD_CHECK(Menu::TravelRows(t, "zzz").empty());
}

void TestPathsAndLoad() {
    const std::vector<std::string> a = Catalog::SearchPaths({"/a/", "", "/b", "/a", "/b/"});
    PAD_CHECK((a == std::vector<std::string>{"/a/devmenu/catalog.tsv", "/a/data/devmenu/catalog.tsv", "/b/devmenu/catalog.tsv",
                                             "/b/data/devmenu/catalog.tsv"}));
    char szDir[] = "/tmp/d2_devmenu_rules_XXXXXX";
    PAD_CHECK(mkdtemp(szDir) != nullptr);
    const std::string sDir = szDir, sFile = sDir + "/devmenu/catalog.tsv";
    PAD_CHECK(Catalog::Load(Catalog::SearchPaths({sDir})).eStatus == Catalog::Status::NotFound);
    mkdir((sDir + "/devmenu").c_str(), 0700);
    std::ofstream(sFile) << kHeader << kBody;
    PAD_CHECK(Catalog::Load(Catalog::SearchPaths({sDir})).eStatus == Catalog::Status::Loaded);
    std::ofstream(sFile) << kHeader << kBody << std::string(Catalog::kMaxBytes, '\n');
    PAD_CHECK(Catalog::Load(Catalog::SearchPaths({sDir})).eStatus == Catalog::Status::Malformed);
    unlink(sFile.c_str());
    rmdir((sDir + "/devmenu").c_str());
    rmdir(sDir.c_str());
}

void TestLayout() {
    for (const auto [nW, nH] : std::vector<std::pair<int, int>>{{640, 480}, {800, 600}, {1068, 600}}) {
        for (int n = 0; n < Menu::kTabCount; n++) {
            const Menu::Layout t = Menu::ComputeLayout(nW, nH, static_cast<Menu::Tab>(n));
            PAD_CHECK(t.box.nLeft >= 0 && t.box.nTop >= 0 && t.box.nRight <= nW && t.box.nBottom <= nH);
            std::vector<Menu::Rect> a = {t.status, t.primary, t.close, t.search, t.list, t.track, t.minus, t.level, t.plus, t.confirm, t.cancel};
            a.insert(a.end(), t.aTabs, t.aTabs + Menu::kTabCount);
            a.insert(a.end(), t.aCategories, t.aCategories + Menu::kCategoryCount);
            for (const Menu::Rect& rc : a) {
                PAD_CHECK(rc.Empty() || (rc.nLeft >= t.box.nLeft && rc.nTop >= t.box.nTop && rc.nRight <= t.box.nRight &&
                                         rc.nBottom <= t.box.nBottom));
            }
            PAD_CHECK(t.aTabs[0].Height() >= 28 && t.primary.Height() >= 28 && t.close.Height() >= 28);
            PAD_CHECK(t.list.Empty() || (t.list.nBottom <= t.primary.nTop && t.nVisibleRows >= 8 && t.list.Height() == t.nVisibleRows * 20));
        }
    }
}

// The model alone: gates, clamps and drags.
void TestModel() {
    const Catalog::Catalog tCatalog = Catalog::Parse(kHeader + kBody);
    Menu::Model m;
    m.Open(&tCatalog, 120, false, 12);
    PAD_CHECK(m.eFocus == Menu::Focus::Search && m.nSelected == 0);
    for (char c : std::string("sword")) {
        m.Type(static_cast<uint32_t>(c), 12);
    }
    PAD_CHECK(m.aRows.size() == 1);
    const auto tSpawn = m.Activate();
    PAD_CHECK(tSpawn && tSpawn->aData[0] == 1 && tSpawn->aData[1] == 0 && tSpawn->aData[2] == 4);
    m.SetTab(Menu::Tab::Travel, 12);
    PAD_CHECK(m.nSelected == 0 || m.aRows.empty());
    m.sSearch.clear();
    m.Refilter(12);
    PAD_CHECK(m.nSelected == 1);  // never a header
    m.SetTab(Menu::Tab::Character, 12);
    PAD_CHECK(!m.PrimaryEnabled() && !m.Activate());
    for (char c : std::string("999")) {
        m.Type(static_cast<uint32_t>(c), 12);
    }
    PAD_CHECK(m.sLevel == "120");
    m.sLevel = "0";
    PAD_CHECK(m.Activate()->aData[1] == 1);
    m.SetTab(Menu::Tab::Quests, 12);
    PAD_CHECK(!m.Activate() && m.bAsking && !m.Activate());
    // Held-Enter autorepeat must never confirm; Enter on Cancel must disarm without sending.
    PAD_CHECK(!m.OnEnter(true) && m.bAsking);
    m.bOnCancel = true;
    PAD_CHECK(!m.OnEnter(false) && !m.bAsking && m.bOpen);
    // Fresh Enter opens modal; non-repeat Enter on Confirm sends 0x06.
    PAD_CHECK(!m.OnEnter(false) && m.bAsking && !m.bOnCancel);
    const auto tQuests = m.OnEnter(false);
    PAD_CHECK(tQuests && tQuests->nLen == 1 && tQuests->aData[0] == 6 && !m.bAsking);
    m.Back();
    PAD_CHECK(!m.bOpen);

    Menu::Model tTouch;
    tTouch.Open(&tCatalog, 120, true, 12);
    PAD_CHECK(tTouch.eFocus == Menu::Focus::None);
    const Menu::Layout t = tTouch.Lay(800, 600);
    tTouch.Click(t.search.nLeft + 2, t.search.nTop + 2, 800, 600);
    PAD_CHECK(tTouch.eFocus == Menu::Focus::Search);
    tTouch.Click(t.list.nLeft + 2, t.list.nTop + 2, 800, 600);
    PAD_CHECK(tTouch.eFocus == Menu::Focus::None);
    tTouch.nCategory = Menu::kAll;
    for (int i = 0; i < 4; i++) {
        tTouch.aRows.insert(tTouch.aRows.end(), tTouch.aRows.begin(), tTouch.aRows.end());
    }
    // A drag scrolls, and the click it ends in chooses nothing.
    const int nWas = tTouch.nSelected;
    PAD_CHECK(tTouch.Drag(true, t.list.nLeft + 5, t.list.nBottom - 5, 800, 600));
    PAD_CHECK(tTouch.Drag(true, t.list.nLeft + 5, t.list.nBottom - 105, 800, 600) && tTouch.nScroll == 5);
    PAD_CHECK(tTouch.Drag(false, 0, 0, 800, 600) && !tTouch.Drag(false, 0, 0, 800, 600));
    PAD_CHECK(!tTouch.Click(t.list.nLeft + 5, t.list.nTop + 25, 800, 600) && tTouch.nSelected == nWas);
    tTouch.Click(t.list.nLeft + 5, t.list.nTop + 25, 800, 600);
    PAD_CHECK(tTouch.nSelected == 6);
}

}  // namespace

int main() {
    TestParse();
    TestSearchAndFilters();
    TestPathsAndLoad();
    TestLayout();
    TestModel();
    printf("%d checks, %d failed\n", g_nPadChecks, g_nPadFailures);
    return g_nPadFailures ? 1 : 0;
}
