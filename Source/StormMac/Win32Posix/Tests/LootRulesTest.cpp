// The loot filter's rules (D2Client/Input/LootRules.h): every kind under both presets, and what is never hidden.
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <initializer_list>
#include <string>

#include "Source/D2Client/Input/AdvancedLootFilter.h"
#include "Source/D2Client/Input/LootRules.h"
#include "Source/StormMac/Win32Posix/Tests/PadTest.h"

using namespace D2Client::Input;

namespace {

// Hides all a list can hide.
LootList HideAll() {
    LootList tList = {};
    for (int i = 0; i < kLootKindCount; ++i) {
        tList.anLeast[i] = static_cast<uint8_t>(kLootKinds[i].nValues - 1);
    }
    return tList;
}

LootItem Small(const char* szCode, int nQuality = kQualityNormal) {
    LootItem tItem;
    tItem.nCode = LootCode(szCode);
    tItem.nQuality = nQuality;
    return tItem;
}

LootItem Gear(int nQuality, bool bWeapon = true) {
    LootItem tItem = Small("xyz", nQuality);
    tItem.bWeapon = bWeapon;
    tItem.bArmor = !bWeapon;
    return tItem;
}

LootItem Gold(uint32_t nGold) {
    LootItem tItem = Small("gld");
    tItem.nGold = nGold;
    return tItem;
}

LootItem Quest(LootItem tItem) {
    tItem.bQuest = true;
    return tItem;
}

bool IsShown(const LootItem& tItem, LootFilter eFilter) {
    return IsLootShown(tItem, eFilter, HideAll());
}

// Its kind, and what Hide junk and Good stuff do with it; Off shows it, and the hardest list of the player's own hides it.
void CheckKind(const LootItem& tItem, LootKind eKind, bool bJunk, bool bGood) {
    PAD_CHECK(GradeLoot(tItem).eKind == eKind);
    PAD_CHECK(IsShown(tItem, kFilterOff));
    PAD_CHECK(IsShown(tItem, kFilterHideJunk) == bJunk);
    PAD_CHECK(IsShown(tItem, kFilterGoodStuff) == bGood);
    PAD_CHECK(!IsShown(tItem, kFilterMyOwn));
    PAD_CHECK(IsLootShown(tItem, kFilterMyOwn, LootList{}));
}

void CheckAlwaysShown(const LootItem& tItem) {
    for (const LootFilter eFilter : {kFilterOff, kFilterHideJunk, kFilterGoodStuff, kFilterMyOwn}) {
        PAD_CHECK(IsShown(tItem, eFilter));
    }
}

void TestKinds() {
    for (const bool bWeapon : {true, false}) {
        CheckKind(Gear(kQualityLow, bWeapon), kLootLowQuality, false, false);
        CheckKind(Gear(kQualityNormal, bWeapon), kLootNormal, false, false);
        CheckKind(Gear(kQualitySuperior, bWeapon), kLootSuperior, true, false);
        CheckKind(Gear(kQualityMagic, bWeapon), kLootMagic, true, false);
        CheckKind(Gear(kQualityRare, bWeapon), kLootRare, true, true);
    }
    for (const char* szCode : {"rin", "amu"}) {
        CheckKind(Small(szCode, kQualityMagic), kLootMagicJewelry, true, true);
    }
    const char* aszHealing[] = {"hp1", "hp2", "hp3", "hp4", "hp5"};
    const char* aszMana[] = {"mp1", "mp2", "mp3", "mp4", "mp5"};
    for (int i = 0; i < 5; ++i) {
        CheckKind(Small(aszHealing[i]), kLootHealing, true, i == 4);
        CheckKind(Small(aszMana[i]), kLootMana, true, i == 4);
    }
    for (const char* szCode : {"opl", "opm", "ops", "gpl", "gpm", "gps"}) {
        LootItem tPotion = Small(szCode);
        tPotion.bWeapon = true;  // as the game's item types have it
        CheckKind(tPotion, kLootThrowingPotions, false, false);
    }
    for (const char* szCode : {"vps", "yps", "wms"}) {
        CheckKind(Small(szCode), kLootOtherPotions, false, false);
    }
    for (const char* szCode : {"tsc", "isc"}) {
        CheckKind(Small(szCode), kLootScrolls, true, false);
    }
    CheckKind(Small("key"), kLootKeys, true, false);
    for (const char* szCode : {"aqv", "cqv"}) {
        CheckKind(Small(szCode), kLootAmmo, false, false);
    }
    const char* aaszGems[5][7] = {
        {"gcv", "gcy", "gcb", "gcg", "gcr", "gcw", "skc"},
        {"gfv", "gfy", "gfb", "gfg", "gfr", "gfw", "skf"},
        {"gsv", "gsy", "gsb", "gsg", "gsr", "gsw", "sku"},
        {"gzv", "gly", "glb", "glg", "glr", "glw", "skl"},
        {"gpv", "gpy", "gpb", "gpg", "gpr", "gpw", "skz"},
    };
    for (int nGrade = 0; nGrade < 5; ++nGrade) {
        for (const char* szCode : aaszGems[nGrade]) {
            CheckKind(Small(szCode), kLootGems, nGrade >= 2, nGrade >= 3);
        }
    }
    for (const uint32_t nGold : {1u, 99u, 100u, 999u, 1000u, 4999u, 5000u, 200000u}) {
        CheckKind(Gold(nGold), kLootGold, nGold >= 100, nGold >= 1000);
    }
    CheckKind(Small("hp1", 0), kLootHealing, true, false);  // small things may come without a quality
}

// Each value of the rows with grades shows its own grade and the ones above.
void TestGrades() {
    const char* aszHealing[] = {"hp1", "hp2", "hp3", "hp4", "hp5"};
    const uint32_t anGold[] = {99, 100, 500, 1000, 5000};
    for (int nValue = 0; nValue < kMaxLootValues; ++nValue) {
        LootList tList = {};
        tList.anLeast[kLootHealing] = static_cast<uint8_t>(nValue);
        tList.anLeast[kLootGold] = static_cast<uint8_t>(nValue);
        for (int nGrade = 0; nGrade < 5; ++nGrade) {
            PAD_CHECK(IsLootShown(Small(aszHealing[nGrade]), kFilterMyOwn, tList) == (nGrade >= nValue));
            PAD_CHECK(IsLootShown(Gold(anGold[nGrade]), kFilterMyOwn, tList) == (nGrade >= nValue));
        }
    }
}

void TestSocketsFirst() {
    LootList tOwn = HideAll();
    tOwn.anLeast[kLootSockets] = 0;
    for (const int nQuality : {kQualityLow, kQualityNormal, kQualitySuperior}) {
        for (const bool bEthereal : {false, true}) {
            LootItem tItem = Gear(nQuality);
            tItem.bSockets = !bEthereal;
            tItem.bEthereal = bEthereal;
            CheckKind(tItem, kLootSockets, true, true);
            PAD_CHECK(IsLootShown(tItem, kFilterMyOwn, tOwn));
        }
        PAD_CHECK(!IsLootShown(Gear(nQuality), kFilterMyOwn, tOwn));
    }
    LootItem tMagic = Gear(kQualityMagic);
    tMagic.bSockets = true;
    PAD_CHECK(GradeLoot(tMagic).eKind == kLootMagic);
}

void TestAlwaysShown() {
    for (const int nQuality : {static_cast<int>(kQualitySet), static_cast<int>(kQualityUnique), static_cast<int>(kQualityCrafted),
                               static_cast<int>(kQualityTempered), 0, 10, -1}) {
        CheckAlwaysShown(Gear(nQuality));
        CheckAlwaysShown(Gear(nQuality, false));
    }
    for (const int nQuality : {kQualitySet, kQualityUnique, kQualityCrafted, kQualityRare}) {
        CheckAlwaysShown(Small("rin", nQuality));
        CheckAlwaysShown(Small("amu", nQuality));
    }
    // Runes, charms, jewels, rejuvenation, books, boss keys, essences, a code nobody knows and none.
    for (const char* szCode : {"r01", "r33", "cm1", "cm3", "jew", "rvs", "rvl", "tbk", "ibk", "pk1", "tes", "toa", "zzz", ""}) {
        for (int nQuality = 0; nQuality <= kQualityTempered; ++nQuality) {
            CheckAlwaysShown(Small(szCode, nQuality));
        }
    }
    // Quest weapons are plain ones but for the quest mark; Wirt's Leg drops in normal quality.
    for (const char* szCode : {"leg", "d33", "g33", "hdm", "hfh", "hst", "msf", "qf1", "qf2"}) {
        LootItem tWeapon = Small(szCode);
        tWeapon.bWeapon = true;
        CheckKind(tWeapon, kLootNormal, false, false);
        CheckAlwaysShown(Quest(tWeapon));
    }
    for (const int nQuality : {kQualityLow, kQualityNormal, kQualitySuperior}) {
        for (const bool bWeapon : {true, false}) {
            LootItem tRuneword = Gear(nQuality, bWeapon);
            tRuneword.bSockets = true;
            CheckKind(tRuneword, kLootSockets, true, true);
            tRuneword.bRuneword = true;
            CheckAlwaysShown(tRuneword);
        }
    }
    for (const LootItem& tItem : {Gear(kQualityLow), Gear(kQualityNormal, false), Small("hp1"), Small("key"), Gold(1)}) {
        CheckAlwaysShown(Quest(tItem));
        LootItem tDropped = tItem;
        tDropped.bDropped = true;
        CheckAlwaysShown(tDropped);
    }
}

void TestMedian() {
    PAD_CHECK(IsSacredName(reinterpret_cast<const uint16_t*>(u"Balrog Blade (Sacred)")));
    PAD_CHECK(IsSacredName(reinterpret_cast<const uint16_t*>(u"((Sacred) Cap")));
    PAD_CHECK(!IsSacredName(reinterpret_cast<const uint16_t*>(u"Sacred Armor")));
    PAD_CHECK(!IsSacredName(reinterpret_cast<const uint16_t*>(u"Sacred Globe")));
    PAD_CHECK(!IsSacredName(reinterpret_cast<const uint16_t*>(u"Cap (Sacre")));
    PAD_CHECK(!IsSacredName(reinterpret_cast<const uint16_t*>(u"")));
    PAD_CHECK(!IsSacredName(nullptr));
    for (int nQuality = 0; nQuality <= kQualityTempered; ++nQuality) {
        LootItem tSacred = Gear(nQuality);
        tSacred.bSacred = true;
        CheckAlwaysShown(tSacred);
    }
    for (const char* szCode : {"aqv", "cqv"}) {
        CheckAlwaysShown(Small(szCode, kQualityMagic));
        CheckAlwaysShown(Small(szCode, kQualityRare));
    }
    for (const char* szCode : {"aqv", "cqv"}) {
        for (const int nQuality : {0, static_cast<int>(kQualitySet), static_cast<int>(kQualityUnique), static_cast<int>(kQualityCrafted), static_cast<int>(kQualityTempered)}) {
            CheckAlwaysShown(Small(szCode, nQuality));
        }
        CheckKind(Small(szCode, kQualityLow), kLootAmmo, false, false);
        CheckKind(Small(szCode, kQualitySuperior), kLootAmmo, false, false);
    }
    CheckAlwaysShown(Small("qqv"));                 // sacred arrows
    CheckAlwaysShown(Small("dr1", kQualityMagic));  // a reward of the type amulet
    CheckAlwaysShown(Small("elx"));                 // an elixir of the type healing potion
}

void TestTexts() {
    for (int i = 0; i < kLootKindCount; ++i) {
        const LootKindInfo& tKind = kLootKinds[i];
        PAD_CHECK(tKind.szKey[0] && tKind.szTitle[0] && tKind.nValues >= 2 && tKind.nValues <= kMaxLootValues);
        PAD_CHECK(kHideJunkList.anLeast[i] < tKind.nValues && kGoodStuffList.anLeast[i] < tKind.nValues);
        for (int j = 0; j < i; ++j) {
            PAD_CHECK(strcmp(tKind.szKey, kLootKinds[j].szKey) != 0);
        }
    }
    const auto Title = [](const LootList& tList, LootKind eKind) { return kLootKinds[eKind].pValues[tList.anLeast[eKind]].szTitle; };
    PAD_CHECK(strcmp(Title(kHideJunkList, kLootHealing), "All") == 0 && strcmp(Title(kGoodStuffList, kLootMana), "Super only") == 0);
    PAD_CHECK(strcmp(Title(kHideJunkList, kLootGems), "Normal and up") == 0 && strcmp(Title(kGoodStuffList, kLootGems), "Flawless and up") == 0);
    PAD_CHECK(strcmp(Title(kHideJunkList, kLootGold), "100 and up") == 0 && strcmp(Title(kGoodStuffList, kLootGold), "1000 and up") == 0);
    const LootList tOwn = HideAll();
    PAD_CHECK(&LootListOf(kFilterMyOwn, tOwn) == &tOwn && &LootListOf(kFilterHideJunk, tOwn) == &kHideJunkList &&
              &LootListOf(kFilterGoodStuff, tOwn) == &kGoodStuffList);
    for (int i = 0; i < kLootKindCount; ++i) {
        PAD_CHECK(LootListOf(kFilterOff, tOwn).anLeast[i] == 0);  // Off reads as shown, whatever My own says
        PAD_CHECK(LootListOf(kFilterMedianAdvanced, tOwn).anLeast[i] == 0);
    }
    PAD_CHECK(strcmp(kLootFilters[kFilterMedianAdvanced].szKey, "Median") == 0);
}

void TestAdvancedEmbeddedMedian234() {
    AdvancedLootScript tScript;
    std::string sErr;
    PAD_CHECK(AdvancedLootScript::ParseEmbeddedMedian(&tScript, &sErr));
    PAD_CHECK(sErr.empty());
    PAD_CHECK(tScript.RuleCount() == 234);

    AdvancedLootFacts tSmallGold;
    tSmallGold.sCode = "gld";
    tSmallGold.sName = "Gold";
    tSmallGold.nGold = 499;
    AdvancedLootOutcome tOut = tScript.Evaluate(tSmallGold);
    PAD_CHECK(tOut.bMatched && tOut.bShow.has_value() && !*tOut.bShow);

    tSmallGold.nGold = 500;
    tOut = tScript.Evaluate(tSmallGold);
    PAD_CHECK(!tOut.bMatched);

    tSmallGold.nGold = 25000;
    tOut = tScript.Evaluate(tSmallGold);
    PAD_CHECK(tOut.bMatched && tOut.bShow == true && tOut.bGlow && tOut.sColor == "gold" && tOut.sName == "25000 gold");

    AdvancedLootFacts tBase;
    tBase.sCode = "41@";
    tBase.sName = "Sacred Armor";
    tBase.sQuality = "normal";
    tBase.nSockets = 4;
    tOut = tScript.Evaluate(tBase);
    PAD_CHECK(tOut.bMatched && !tOut.bShow.has_value() && tOut.sColor == "tan" && tOut.sName == "Sacred Armor [4]");

    AdvancedLootFacts tUnique;
    tUnique.sCode = "uap";
    tUnique.sName = "Harlequin Crest";
    tUnique.sQuality = "unique";
    tOut = tScript.Evaluate(tUnique);
    PAD_CHECK(tOut.bMatched && tOut.bShow == true && tOut.bGlow && tOut.sColor == "gold" &&
              tOut.sAlert == "Unique: Harlequin Crest" && tOut.sSound == "cursor_questdone");

    AdvancedLootFacts tSet;
    tSet.sCode = "uth";
    tSet.sName = "Tal Rasha's";
    tSet.sQuality = "set";
    tOut = tScript.Evaluate(tSet);
    PAD_CHECK(tOut.bMatched && tOut.bShow == true && tOut.bGlow && tOut.sColor == "green" && tOut.sAlert == "Set: Tal Rasha's");

    AdvancedLootFacts tRune;
    tRune.sCode = "r56";
    tRune.sName = "Taha Rune";
    tOut = tScript.Evaluate(tRune);
    PAD_CHECK(tOut.bMatched && tOut.bGlow && tOut.sColor == "purple" && tOut.sAlert == "Great rune: Taha Rune");

    AdvancedLootFacts tRare;
    tRare.sCode = "rin";
    tRare.sName = "Wraith Band";
    tRare.sQuality = "rare";
    tOut = tScript.Evaluate(tRare);
    PAD_CHECK(tOut.bMatched && tOut.sColor == "yellow");

    for (const char* szPot : {"hp1", "hp2", "mp1", "mp2"}) {
        AdvancedLootFacts tPot;
        tPot.sCode = szPot;
        tOut = tScript.Evaluate(tPot);
        PAD_CHECK(tOut.bMatched && tOut.bShow == false);
    }
}

void TestAdvancedPredicatesAndTemplates() {
    AdvancedLootScript tScript;
    std::string sErr;
    const char* szJson = R"({"rules":[
        {"when":{"category":"armo","equipment":true,"identified":true,"ethereal":true,"tier":"elite",
                 "level":{"gt":19,"lte":40},"stats":{"39":{"gte":20},"7":{"ne":5}}},
         "color":"dark_green","name":"%red%name %dark_green[%stat:39]%%","alert":"%tier %level %ethereal %stat:39"},
        {"when":{"ethereal":false},"show":false},
        {"when":{"sockets":0},"show":false},
        {"when":{"stats":{"39":{"ne":20}}},"show":false}
    ]})";
    PAD_CHECK(AdvancedLootScript::Parse(szJson, &tScript, &sErr));

    // Missing facts must fail false, 0, and ne.
    AdvancedLootFacts tEmpty;
    PAD_CHECK(!tScript.Evaluate(tEmpty).bMatched);

    AdvancedLootFacts tFull;
    tFull.sName = "Archon Plate";
    tFull.sCode = "utp";
    tFull.aCategories = {"tors", "ARMO"};
    tFull.bEquipment = true;
    tFull.bIdentified = true;
    tFull.bEthereal = true;
    tFull.sTier = "elite";
    tFull.nLevel = 40;
    tFull.aStats[39] = 25;
    tFull.fnLookupStat = [](uint16_t nId) -> std::optional<int64_t> { return nId == 7 ? std::optional<int64_t>(10) : std::nullopt; };
    AdvancedLootOutcome tOut = tScript.Evaluate(tFull);
    PAD_CHECK(tOut.bMatched && tOut.sColor == "dark_green");
    PAD_CHECK(tOut.sName == "\xC3\xBF" "c1Archon Plate \xC3\xBF" "c:[25]%");
    PAD_CHECK(tOut.sAlert == "elite 40 true 25");

    uint16_t wszWide[64] = {};
    Utf8ToD2Wide(*tOut.sName, wszWide, 64);
    PAD_CHECK(wszWide[0] == 0x00FFu && wszWide[1] == 'c' && wszWide[2] == '1' && wszWide[3] == 'A');
    PAD_CHECK(AdvancedColorIndex("white") == 0 && AdvancedColorIndex("gold") == 4 && AdvancedColorIndex("grey") == 5 &&
              AdvancedColorIndex("orange") == 8 && AdvancedColorIndex("yellow") == 9 &&
              AdvancedColorIndex("dark_green") == 10 && AdvancedColorIndex("purple") == 11 &&
              AdvancedColorIndex("unknown") == -1);

    // %name-only template preserves original label and applies tint color.
    AdvancedLootScript tOrig;
    PAD_CHECK(AdvancedLootScript::Parse(R"({"rules":[{"when":{},"color":"green","name":"%red%name"}]})", &tOrig, &sErr));
    AdvancedLootFacts tNamed;
    tNamed.sName = "Gold";
    AdvancedLootOutcome tOrigOut = tOrig.Evaluate(tNamed);
    PAD_CHECK(tOrigOut.bMatched && !tOrigOut.sName.has_value() && tOrigOut.sColor == "red");
}

void TestAdvancedValidationAndOverride() {
    const char* aszBad[] = {
        R"({"rules":[{"when":{"code":null},"show":false}]})",
        R"({"rules":[{"when":{},"show":null}]})",
        R"({"rules":[{"when":{"unknown":1},"show":false}]})",
        R"({"rules":[{"when":{},"show":false,"extra":1}]})",
        R"({"rules":[{"when":{"sockets":{}},"show":false}]})",
        R"({"rules":[{"when":{},"color":"magenta"}]})",
        R"({"rules":[{"when":{},"sound":"../evil.wav"}]})",
        R"({"rules":[{"when":{},"name":"%nosuchtoken"}]})",
        R"({"rules":[{"when":{}}]})",
    };
    for (const char* szBad : aszBad) {
        AdvancedLootScript tBad;
        std::string sErr;
        PAD_CHECK(!AdvancedLootScript::Parse(szBad, &tBad, &sErr));
        PAD_CHECK(!sErr.empty());
    }

    char szDir[128];
    snprintf(szDir, sizeof(szDir), "/tmp/d2_adv_loot_test_%u", static_cast<unsigned>(getpid()));
    const std::string sSub = std::string(szDir) + "/loot-filters";
    const std::string sFile = sSub + "/advanced.json";
    mkdir(szDir, 0700);
    mkdir(sSub.c_str(), 0700);
    if (FILE* pFile = fopen(sFile.c_str(), "wb")) {
        const char* szCustom = R"({"rules":[{"when":{"code":"tsc"},"show":false}]})";
        fwrite(szCustom, 1, strlen(szCustom), pFile);
        fclose(pFile);
    }
    AdvancedLootScript tLoaded;
    std::string sSource, sErr;
    PAD_CHECK(AdvancedLootScript::LoadFromDataDir(szDir, &tLoaded, &sSource, &sErr));
    PAD_CHECK(sErr.empty() && sSource == sFile && tLoaded.RuleCount() == 1);
    AdvancedLootFacts tScroll;
    tScroll.sCode = "tsc";
    PAD_CHECK(tLoaded.Evaluate(tScroll).bShow == false);

    // Invalid user override falls back cleanly to embedded 234 rules.
    if (FILE* pFile = fopen(sFile.c_str(), "wb")) {
        const char* szBroken = R"({"rules":[{"when":{"code":null},"show":false}]})";
        fwrite(szBroken, 1, strlen(szBroken), pFile);
        fclose(pFile);
    }
    PAD_CHECK(AdvancedLootScript::LoadFromDataDir(szDir, &tLoaded, &sSource, &sErr));
    PAD_CHECK(!sErr.empty() && sSource == "embedded:median_advanced.json" && tLoaded.RuleCount() == 234);

    unlink(sFile.c_str());
    rmdir(sSub.c_str());
    rmdir(szDir);
}

}  // namespace

void TestLootRules() {
    TestKinds();
    TestGrades();
    TestSocketsFirst();
    TestAlwaysShown();
    TestMedian();
    TestTexts();
    TestAdvancedEmbeddedMedian234();
    TestAdvancedPredicatesAndTemplates();
    TestAdvancedValidationAndOverride();
}
