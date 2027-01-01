// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Headers/d2_platform.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "Source/D2Client/Core/Archive.h"
#include "Source/D2Client/Game/Game.data.h"
#include "Source/D2Client/UI/SpellSel.h"
#include "Source/D2Client/UI/npcmenu.h"
#include "Source/D2Client/UI/npcmenu.data.h"
#include "Source/D2Common/D2CharStatsTxt.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/Class7Synth.h"
#include "Source/D2Common/DataTbls/DataTbls.h"
#include "Source/D2Common/DataTbls/ItemTbls.h"
#include "Source/D2Common/DataTbls/MonsterTbls.h"

namespace SpellSel = D2Client::UI::SpellSel;
namespace npcmenu = D2Client::UI::npcmenu;
namespace MonsterTbls = D2Common::DATATBLS::MonsterTbls;

namespace D2Client::UI::Inv {
uint16_t* GetClassOnlyString(int32_t nClass);
}
namespace D2Client::UI::SpellSel {
int SkilltreeTabHighlightX(uint32_t nClassId, int nActiveTab);
}

namespace {

int s_nChecks = 0;
int s_nFailures = 0;
const char* s_szCase = "";

void Check(bool bOk, const char* szWhat) {
    s_nChecks++;
    if (!bOk) {
        s_nFailures++;
        fprintf(stderr, "FAIL: %s: %s\n", s_szCase, szWhat);
    }
}

// The archives: every file is there except the ones s_szAbsent names.
const char* s_szAbsent = nullptr;
std::vector<std::string> s_aLoads;
std::vector<DC6*> s_aLive;
std::vector<DC6*> s_aImages;
int s_nBadFrees = 0;
char s_aImagePool[64];
int s_nImages = 0;

void ResetArchive(const char* szAbsent) {
    s_szAbsent = szAbsent;
    s_aLoads.clear();
    s_aLive.clear();
    s_aImages.clear();
    s_nBadFrees = 0;
    s_nImages = 0;
}

bool Loaded(const char* szName) {
    for (const std::string& sPath : s_aLoads) {
        if (sPath.find(szName) != std::string::npos) return true;
    }
    return false;
}

D2UnitStrc s_tPlayer;
D2UnitStrc s_tNpc;
int s_nShownString = -1;
int s_nDrawCount = 0;
int s_nLastDrawX = 0;

uint16_t s_aStrings[0x10000][2];

void SetSkillClasses() {
    static D2SkillsTxt aSkills[3];
    memset(aSkills, 0, sizeof(aSkills));
    aSkills[0].charclass = -1;
    aSkills[1].charclass = CLASS_WARLOCK;
    aSkills[2].charclass = CLASS_SORCERESS;
    MonsterTbls::sgtDataTable.pTxtSkills = aSkills;
    MonsterTbls::sgtDataTable.nTxtSkillsCount = 3;
}

void skill_icons_class_7_fall_back() {
    SetSkillClasses();
    nD2PlayerClassID = CLASS_WARLOCK;

    ResetArchive("WaSkillicon");
    SpellSel::Init();
    Check(Loaded("WaSkillicon") && Loaded("NeSkillicon"), "the absent Warlock file falls back");
    DC6* pIcons = SpellSel::ArchiveLoadSpellsClassSkillicon(nullptr);
    Check(pIcons != nullptr, "class 7 has an icon sheet");
    short nSkill = 1;
    Check(SpellSel::ArchiveLoadSpellsClassSkillicon(&nSkill) == pIcons, "a class 7 skill uses it");
    nSkill = 0;
    DC6* pGeneric = SpellSel::ArchiveLoadSpellsClassSkillicon(&nSkill);
    Check(pGeneric && pGeneric != pIcons, "a skill with no class keeps the generic sheet");
    SpellSel::Shutdown();
    Check(s_aLive.empty() && !s_nBadFrees, "each image is freed once");

    ResetArchive(nullptr);
    SpellSel::Init();
    Check(Loaded("WaSkillicon") && !Loaded("NeSkillicon"), "the Warlock file wins");
    SpellSel::Shutdown();
    Check(s_aLive.empty() && !s_nBadFrees, "freed once with art");
}

void skill_tree_class_7_loads_and_frees() {
    nD2PlayerClassID = CLASS_WARLOCK;
    for (const char* szAbsent : { "skltree_w_back", "no file is absent" }) {
        ResetArchive(szAbsent);
        SpellSel::ArchiveLoadSpellsClassSkilltree();
        Check(Loaded("skltree_w_back"), "the Warlock tree is asked for");
        Check(Loaded("skltree_n_back") == !strcmp(szAbsent, "skltree_w_back"), "Necromancer only without it");
        Check(s_aLive.size() == 1, "one image");
        SpellSel::FreeSkilltreeGraphic();
        SpellSel::FreeSkilltreeGraphic();
        Check(s_aLive.empty() && !s_nBadFrees, "freed once");
    }
    nD2PlayerClassID = CLASS_AMAZON;
}

void class_only_text_for_7() {
    static D2CharStatsTxt aRows[PLAYER_CLASS_COUNT];
    memset(aRows, 0, sizeof(aRows));
    MonsterTbls::sgtDataTable.pTxtCharStats = aRows;
    MonsterTbls::sgtDataTable.nTxtCharStatsSize = PLAYER_CLASS_COUNT;
    const std::u16string sFallback = u"(Warlock Only)";
    auto fnIsFallback = [&sFallback]() {
        const uint16_t* p = D2Client::UI::Inv::GetClassOnlyString(CLASS_WARLOCK);
        return !memcmp(p, sFallback.c_str(), (sFallback.size() + 1) * sizeof(uint16_t));
    };

    aRows[CLASS_WARLOCK].StrClassOnly = 1000;
    Check(D2Client::UI::Inv::GetClassOnlyString(CLASS_WARLOCK) == s_aStrings[1000], "the row's string");
    aRows[CLASS_WARLOCK].StrClassOnly = Class7Synth::kNeutralStringId;
    Check(fnIsFallback(), "the neutral id gives the fallback");
    aRows[CLASS_WARLOCK].StrClassOnly = 0;
    Check(fnIsFallback(), "no id gives the fallback");
    MonsterTbls::sgtDataTable.nTxtCharStatsSize = PLAYER_CLASS_COUNT - 1;
    Check(fnIsFallback(), "no row gives the fallback");
    Check(D2Client::UI::Inv::GetClassOnlyString(CLASS_PALADIN) == s_aStrings[0x2aa8], "the other classes are unchanged");
}

int CainLine(int nClass, int nBankClass) {
    static D2SpeechBankStrc aBank[2];
    static D2NPCSpeechStrc tSpeech;
    memset(aBank, 0, sizeof(aBank));
    memset(&tSpeech, 0, sizeof(tSpeech));
    aBank[0].wStringId = 100;
    aBank[1].wStringId = 101;
    aBank[1].nPlayerClass = nBankClass;
    tSpeech.pBank = aBank;
    tSpeech.nCount = 2;

    memset((void*)&npcmenu::gNpcMenuState, 0, sizeof(npcmenu::gNpcMenuState));
    npcmenu::gNpcMenuState.bRandomDialogSeed = 1;
    npcmenu::gNpcMenuState.bInteractingWithNpc = 1;
    npcmenu::gNpcMenuState.pCurrentSpeech = &tSpeech;
    s_tPlayer.nClassId = nClass;
    s_nShownString = -1;
    npcmenu::CainIdentifyCallback();
    memset((void*)&npcmenu::gNpcMenuState, 0, sizeof(npcmenu::gNpcMenuState));
    return s_nShownString;
}

void cain_does_not_greet_7_as_a_class() {
    Check(CainLine(CLASS_WARLOCK, NPC_SPEECH_ANY_CLASS) == 100, "a Warlock does not match 'any class'");
    Check(CainLine(CLASS_DRUID, NPC_SPEECH_ANY_CLASS) == 100, "nor does another class");
    Check(CainLine(CLASS_PALADIN, CLASS_PALADIN) == 101, "a named class still gets its line");
}

void skill_tree_draw_background_class_7_tabs_1_to_3() {
    Check(SpellSel::SkilltreeTabHighlightX(CLASS_WARLOCK, 1) == -0x95, "Warlock tab 1 highlight X");
    Check(SpellSel::SkilltreeTabHighlightX(CLASS_WARLOCK, 2) == -0xdc, "Warlock tab 2 highlight X");
    Check(SpellSel::SkilltreeTabHighlightX(CLASS_WARLOCK, 3) == -0x131, "Warlock tab 3 highlight X");
    Check(SpellSel::SkilltreeTabHighlightX(CLASS_WARLOCK, 99) == -0x95, "out-of-range tab falls back safely");
    Check(SpellSel::SkilltreeTabHighlightX(99, 1) == -0x95, "out-of-range class falls back safely");
    nD2PlayerClassID = CLASS_WARLOCK;
    s_nDrawCount = 0;
    SpellSel::SkilltreeDrawBackground();
    Check(s_nDrawCount == 1, "SkilltreeDrawBackground draws highlight button cleanly for Warlock");
    nD2PlayerClassID = CLASS_AMAZON;
}

struct Case {
    const char* szName;
    void (*fnRun)();
};

#define CASE(name) { #name, name }
const Case kCases[] = {
    CASE(skill_icons_class_7_fall_back),
    CASE(skill_tree_class_7_loads_and_frees),
    CASE(class_only_text_for_7),
    CASE(cain_does_not_greet_7_as_a_class),
    CASE(skill_tree_draw_background_class_7_tabs_1_to_3),
};

} // namespace

DC6* WrapImageLoad(char* szPath, int32_t) __asm__("__wrap__ZN8D2Client4Core7Archive14ImageLoadDC6ExEPci");
DC6* WrapImageLoad(char* szPath, int32_t) {
    s_aLoads.push_back(szPath);
    if (s_szAbsent && strstr(szPath, s_szAbsent)) return nullptr;
    DC6* pImage = (DC6*)&s_aImagePool[s_nImages++];
    s_aLive.push_back(pImage);
    return pImage;
}

void WrapImageFree(DC6* pImage) __asm__("__wrap__ZN8D2Client4Core7Archive16DC6FreeAndDeleteEP3DC6");
void WrapImageFree(DC6* pImage) {
    for (size_t i = 0; i < s_aLive.size(); i++) {
        if (s_aLive[i] == pImage) {
            s_aLive.erase(s_aLive.begin() + i);
            return;
        }
    }
    s_nBadFrees++;
}

D2UnitStrc* WrapPlayer() __asm__("__wrap__ZN8D2Client4UNIT6Player15GetPlayerUnitUIEv");
D2UnitStrc* WrapPlayer() { return &s_tPlayer; }

D2UnitStrc* WrapUnitFromId(int32_t, eD2UnitType) __asm__("__wrap__ZN8D2Client4UNIT5CUnit13UnitGetFromIdEij");
D2UnitStrc* WrapUnitFromId(int32_t, eD2UnitType) { return &s_tNpc; }

void WrapNpcDialog(D2UnitStrc*, uint16_t wString, uint32_t) __asm__("__wrap__ZN8D2Client2UI4Text13ShowNpcDialogEP10D2UnitStrctj");
void WrapNpcDialog(D2UnitStrc*, uint16_t wString, uint32_t) { s_nShownString = wString; }

void WrapDrawImage(struct D2GfxDataStrc*, int32_t nX, int32_t, int32_t, uint32_t, struct D2GamePalShiftGreenBloodStrc*)
    __asm__("__wrap__ZN5D2gfx5D2GFX9DrawImageEP13D2GfxDataStrciiijP28D2GamePalShiftGreenBloodStrc");
void WrapDrawImage(struct D2GfxDataStrc*, int32_t nX, int32_t, int32_t, uint32_t, struct D2GamePalShiftGreenBloodStrc*) {
    s_nDrawCount++;
    s_nLastDrawX = nX;
}

uint16_t* WrapString(uint16_t nId) __asm__("__wrap__ZN6D2Lang8StrTable8strtable15GetLocaleStringEt");
uint16_t* WrapString(uint16_t nId) { return s_aStrings[nId]; }

int main() {
    for (const Case& tCase : kCases) {
        s_szCase = tCase.szName;
        const int nBefore = s_nFailures;
        tCase.fnRun();
        printf("%s %s\n", s_nFailures == nBefore ? "ok  " : "FAIL", tCase.szName);
    }
    if (s_nFailures) {
        fprintf(stderr, "FAILED: %d of %d checks\n", s_nFailures, s_nChecks);
        return 1;
    }
    printf("PASS: %d checks\n", s_nChecks);
    return 0;
}
