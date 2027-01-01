// SPDX-License-Identifier: AGPL-3.0-or-later

// Includes the unit under test to reach its file statics; the link leaves MainMenus.cpp.o out (cmake/wifi/class7-menus.cmake).
#include "Source/D2Launch/Src/MainMenus.cpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace MM = D2Launch::MainMenus;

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

// Stands in for a control: large enough for any of the menu's control types, never drawn.
struct FakeControl {
    FORMS_PredefinedFormStrc tForm;
    alignas(16) char aPad[4096];
};

std::vector<FakeControl*> s_aControls;
std::map<D2ControlStrc*, int> s_tActive;
std::vector<D2ControlStrc*> s_aAdvanced;
std::vector<std::string> s_aSounds;
std::vector<std::string> s_aBoxTexts;
std::vector<uint32_t> s_aSentStatus;
std::vector<uint32_t> s_aSentClass;
std::map<DC6*, int> s_tFrees;
std::map<std::string, DC6*> s_tLoads;
const char* s_szMissingArt = nullptr;
int32_t s_nJoinResult = 0;
int32_t s_nAnswer = 0;
int32_t s_nAnimState = 0;
uintptr_t s_nNextImage = 0x1000;
bool s_bClassicSpAvailable = false;

D2IniConfigStrc s_tIni;
D2BNetClientCallbacksStrc s_tCallbacks;

BOOL __stdcall SocketConnected() { return 1; }

void Reset(bool bRealm) {
    memset((void*)&s_tIni, 0, sizeof(s_tIni));
    MM::D2IniData_launcher = &s_tIni;
    memset((void*)&s_tCallbacks, 0, sizeof(s_tCallbacks));
    s_tCallbacks.pfnIsSocketConnected = SocketConnected;
    D2Launch::Launcher::gpBNetCallbacks = &s_tCallbacks;
    D2Net::SRC::RealmLink::SetActive(bRealm);
    MM::OogCurrentCharSelectionMode = CHAR_SELECTION_BNET;
    WarlockUnlocked() = false;
    s_tActive.clear();
    s_aAdvanced.clear();
    s_aSounds.clear();
    s_aBoxTexts.clear();
    s_aSentStatus.clear();
    s_aSentClass.clear();
    s_szMissingArt = nullptr;
    s_nJoinResult = 0;
    s_nAnswer = 0;
    s_nAnimState = 0;
    s_bClassicSpAvailable = false;
}

void Create(int nClass, uint32_t nStatus) {
    strcpy(s_tIni.szNAME, "Hero");
    strcpy(s_tIni.szCharacterRealm, "Realm");
    s_tIni.eCTEMP_eD2PlayerClassID = (decltype(s_tIni.eCTEMP_eD2PlayerClassID))nClass;
    s_tIni.eCTEMP_eD2PlayerStatus = (decltype(s_tIni.eCTEMP_eD2PlayerStatus))nStatus;
    s_nJoinResult = 0;
    MM::MCPHandleCharCreation();
}

int Click(int nSlot) {
    D2ControlMsg tMsg;
    memset((void*)&tMsg, 0, sizeof(tMsg));
    tMsg.pControl = gaAnimImgCharCreateByClass[nSlot];
    return MM::ClickOnClassCreate(&tMsg);
}

void create_sends_0x2020() {
    Reset(true);
    Create(CLASS_WARLOCK, 0);
    Check(s_aSentStatus == std::vector<uint32_t>{ 0x2020 } && s_aSentClass == std::vector<uint32_t>{ 7 }, "class 7 forces Expansion and RotW");
    Check(s_tIni.eCTEMP_eD2PlayerStatus == PLAYERSTATUS_Expansion && s_tIni.neD2PlayerStatus == PLAYERSTATUS_Expansion, "0x2000 is never stored");
    Reset(true);
    Create(CLASS_NECROMANCER, PLAYERSTATUS_Expansion | PLAYERSTATUS_Ladder);
    Check(s_aSentStatus == std::vector<uint32_t>{ 0x2060 }, "every realm Expansion hero is Edition 3");
}

void create_classic_sends_no_rotw() {
    Reset(true);
    Create(CLASS_NECROMANCER, 0);
    Check(s_aSentStatus == std::vector<uint32_t>{ 0 }, "a classic hero has no RotW bit");
    Reset(false);
    Create(CLASS_NECROMANCER, PLAYERSTATUS_Expansion);
    Check(s_aSentStatus == std::vector<uint32_t>{ 0x20 }, "no RotW bit off the realm");
}

void locked_slot_click_does_not_crash() {
    Reset(true);
    MM::UIMenuCreateHeroSinglePlayer();
    Check(!gaAnimImgCharCreateByClass[7], "no Warlock control while locked");
    Check(Click(1) == 1, "the click is handled");
    bool bNull = false;
    for (D2ControlStrc* pControl : s_aAdvanced) bNull = bNull || !pControl;
    Check(!bNull && s_aAdvanced.size() == 7, "the empty slot is skipped");

    Reset(true);
    WarlockUnlocked() = true;
    MM::OogCurrentCharSelectionMode = (decltype(MM::OogCurrentCharSelectionMode))0;
    MM::UIMenuCreateHeroSinglePlayer();
    Check(!gaAnimImgCharCreateByClass[7], "no Warlock control offline");
    MM::ImageFreePredefinedImages();
}

void missing_wk_images_use_ne_and_free_once() {
    for (const char* szMissing : { "warlock\\wkfw", (const char*)nullptr }) {
        Reset(true);
        MM::ImageFreePredefinedImages();
        s_tLoads.clear();
        s_tFrees.clear();
        s_szMissingArt = szMissing;
        MM::ImageLoadPredefinedImagesEx();
        bool bBorrowed = true;
        bool bOwn = true;
        DC6* aWarlock[8];
        DC6* aNecro[8];
        for (int i = 0; i < 8; i++) {
            aWarlock[i] = i < 5 ? gaDC6CharCreateWarlock[i] : gaDC6CharCreateWarlockSel[i - 5];
            aNecro[i] = i < 5 ? gaDC6CharCreateNecromancer[i] : gaDC6CharCreateNecromancerSel[i - 5];
            bBorrowed = bBorrowed && aWarlock[i] == aNecro[i] && aNecro[i];
            bOwn = bOwn && aWarlock[i] && aWarlock[i] != aNecro[i];
        }
        Check(szMissing ? bBorrowed : bOwn, szMissing ? "one missing file borrows all eight" : "a full set is used");

        MM::ImageFreePredefinedImages();
        bool bOnce = true;
        for (const auto& [szPath, pImage] : s_tLoads) {
            if (szPath.find("\\warlock\\") != std::string::npos || szPath.find("\\necromancer\\") != std::string::npos) {
                bOnce = bOnce && s_tFrees[pImage] == 1;
            }
        }
        Check(bOnce, "each image is freed exactly once");
        bool bNull = true;
        for (int i = 0; i < 5; i++) bNull = bNull && !gaDC6CharCreateWarlock[i];
        for (int i = 0; i < 3; i++) bNull = bNull && !gaDC6CharCreateWarlockSel[i];
        Check(bNull, "Warlock pointers are cleared");
    }
}

void class_7_locks_expansion() {
    Reset(true);
    WarlockUnlocked() = true;
    MM::UIMenuCreateHeroSinglePlayer();
    D2ControlStrc* pSlot = gaAnimImgCharCreateByClass[7];
    Check(pSlot != nullptr, "the unlocked realm screen has the slot");
    if (!pSlot) return;
    const FORMS_PredefinedFormStrc& tForm = ((FakeControl*)pSlot)->tForm;
    Check(tForm.aParams[0] == 0x28f && (void*)tForm.pTypeArg1 == (void*)gaCharSelectAnimFramesWarlock, "it is the Warlock form");

    s_tIni.bAMAZON = s_tIni.bNECROMANCER = s_tIni.bASSASSIN = true;
    s_nAnimState = 1;
    Click(7);
    D2ControlStrc* pCheckbox = &gpCtlCreateCharExpansionCheckbox->sControl;
    Check(gnClassDescriptionTooltipState == CLASS_WARLOCK && s_tIni.eCTEMP_eD2PlayerClassID == CLASS_WARLOCK, "class 7 chosen");
    Check(!s_tIni.bAMAZON && !s_tIni.bBARBARIAN && !s_tIni.bNECROMANCER && !s_tIni.bPALADIN && !s_tIni.bSORCERESS
        && !s_tIni.bDRUID && !s_tIni.bASSASSIN, "no class bool set");
    Check(s_tActive.count(pCheckbox) && s_tActive[pCheckbox] == 0, "the Expansion checkbox is locked");
    Check((s_tIni.eCTEMP_eD2PlayerStatus & PLAYERSTATUS_Expansion) != 0, "Expansion is on");
    Check(!s_aSounds.empty() && s_aSounds.back() == "data\\global\\sfx\\cursor\\intro\\necromancer select.wav", "Necromancer's sound");

    s_nAnimState = 1;
    Click(1);
    Check(s_tActive[pCheckbox] == 1, "another class unlocks it");
    MM::ImageFreePredefinedImages();
}

void campfire_spacing_preserves_7hero_and_respaces_8hero() {
    auto SlotXY = [](int nSlot, int32_t& nX, int32_t& nY) {
        const FORMS_PredefinedFormStrc& tForm = ((FakeControl*)gaAnimImgCharCreateByClass[nSlot])->tForm;
        nX = tForm.aParams[0];
        nY = tForm.aParams[1];
    };
    auto CheckVanilla7 = [&]() {
        const int32_t aExpected[7][3] = {
            { 2, 100, 337 }, { 6, 232, 364 }, { 1, 301, 333 }, { 0, 400, 330 },
            { 4, 521, 339 }, { 3, 626, 353 }, { 5, 720, 370 },
        };
        for (const auto& r : aExpected) {
            int32_t nX = -1, nY = -1;
            SlotXY(r[0], nX, nY);
            Check(nX == r[1] && nY == r[2], "vanilla 7-hero coordinate preserved");
        }
        Check(!gaAnimImgCharCreateByClass[7], "no Warlock slot in 7-hero mode");
    };

    const struct { int nSlot; int32_t nX; int32_t nY; int32_t nOx; int32_t nW; } aEight[8] = {
        { 2,  78, 338, -75, 118 },
        { 6, 201, 354, -56,  51 },
        { 1, 259, 331, -31,  58 },
        { 0, 352, 332, -39,  86 },
        { 4, 458, 335, -35,  82 },
        { 3, 574, 345, -61,  89 },
        { 7, 655, 317, -48,  82 },
        { 5, 746, 370, -40,  87 },
    };
    auto CheckEight = [&]() {
        int32_t nPrevRight = 0;
        for (const auto& h : aEight) {
            int32_t nX = -1, nY = -1;
            SlotXY(h.nSlot, nX, nY);
            Check(nX == h.nX && nY == h.nY, "8-hero coordinate matches arc");
            const int32_t nLeft = nX + h.nOx;
            const int32_t nRight = nLeft + h.nW;
            Check(nLeft >= 0 && nRight <= 800, "idle hitbox inside 800px screen");
            Check(nLeft > nPrevRight, "idle hitboxes strictly disjoint");
            nPrevRight = nRight;
        }
        Check(gaPredefinedForms[0xbc].aParams[0] == 100 && gaPredefinedForms[0xb6].aParams[0] == 400, "predefined table stays immutable");
    };

    Reset(true);
    s_bClassicSpAvailable = true;
    MM::UIMenuCreateHeroSinglePlayer();
    CheckVanilla7();

    Reset(true);
    WarlockUnlocked() = true;
    MM::OogCurrentCharSelectionMode = CHAR_SELECTION_SP;
    MM::UIMenuCreateHeroSinglePlayer();
    CheckVanilla7();

    Reset(true);
    MM::ImageFreePredefinedImages();
    s_szMissingArt = nullptr;
    MM::ImageLoadPredefinedImagesEx();
    WarlockUnlocked() = true;
    MM::UIMenuCreateHeroSinglePlayer();
    CheckEight();

    Reset(false);
    MM::ImageFreePredefinedImages();
    s_szMissingArt = nullptr;
    MM::ImageLoadPredefinedImagesEx();
    MM::OogCurrentCharSelectionMode = CHAR_SELECTION_SP;
    s_bClassicSpAvailable = true;
    MM::UIMenuCreateHeroSinglePlayer();
    CheckEight();

    Reset(true);
    MM::ImageFreePredefinedImages();
    s_szMissingArt = "warlock\\wkfw";
    MM::ImageLoadPredefinedImagesEx();
    WarlockUnlocked() = true;
    MM::UIMenuCreateHeroSinglePlayer();
    int32_t nWlkX = -1, nWlkY = -1;
    SlotXY(7, nWlkX, nWlkY);
    Check(nWlkX == 655 && nWlkY == 347, "fallback Warlock aligns feet with Necromancer oy");

    Reset(false);
    MM::ImageFreePredefinedImages();
    s_szMissingArt = "warlock\\wkfw";
    MM::ImageLoadPredefinedImagesEx();
    MM::OogCurrentCharSelectionMode = CHAR_SELECTION_SP;
    s_bClassicSpAvailable = true;
    MM::UIMenuCreateHeroSinglePlayer();
    nWlkX = -1;
    nWlkY = -1;
    SlotXY(7, nWlkX, nWlkY);
    Check(nWlkX == 655 && nWlkY == 347, "SP fallback Warlock aligns feet with Necromancer oy");
    MM::ImageFreePredefinedImages();
}

void refused_0x7a_shows_edition_text() {
    Reset(true);
    s_nAnswer = 0x7a;
    Create(CLASS_WARLOCK, PLAYERSTATUS_Expansion);
    Check(s_aBoxTexts == std::vector<std::string>{ "This realm does not allow new Reign of the Warlock characters right now." }, "0x7a text");
    Check(gpCurrentUIMenuInstance == MM::UIMenuCreateHeroSinglePlayer, "OK returns to the create screen");

    Reset(true);
    s_nAnswer = 0x15;
    Create(CLASS_NECROMANCER, PLAYERSTATUS_Expansion);
    Check(s_aBoxTexts.size() == 1 && s_aBoxTexts[0].find("The realm refused this character.") == 0, "an old gateway's 0x15");
    Check(!MM::sRotwRefusalText(0x15, PLAYERSTATUS_Expansion) && !MM::sRotwRefusalText(0x14, 0x2020), "other answers keep their text");
}

struct Case {
    const char* szName;
    void (*fnRun)();
};

#define CASE(name) { #name, name }
const Case kCases[] = {
    CASE(create_sends_0x2020),
    CASE(create_classic_sends_no_rotw),
    CASE(locked_slot_click_does_not_crash),
    CASE(missing_wk_images_use_ne_and_free_once),
    CASE(class_7_locks_expansion),
    CASE(campfire_spacing_preserves_7hero_and_respaces_8hero),
    CASE(refused_0x7a_shows_edition_text),
};

} // namespace

// The linker's --wrap list in cmake/wifi/class7-menus.cmake names each of these.
#define WRAP(ret, name, symbol, params) \
    ret __wrap_##name params __asm__("__wrap_" symbol); \
    ret __wrap_##name params

WRAP(BOOL, Expansion, "_ZN3Fog20D2CheckExpansionGameEv", ()) { return 1; }
WRAP(const char*, Realm, "_ZN8D2Launch7CharSel16GetPreferedRealmEv", ()) { return "Realm"; }
WRAP(void, FreeChars, "_ZN8D2Launch7CharSel18FreeAllCharEntriesEv", ()) {}
WRAP(void, FreeRealmData, "_ZN8D2Launch7CharSel19FreeCachedRealmDataEv", ()) {}
WRAP(int32_t, HasPeerName, "_ZN11D2MCPClient10McpConnect11HasPeerNameEv", ()) { return 1; }
WRAP(int32_t, JoinResult, "_ZN11D2MCPClient10McpConnect17GetD2GSJoinResultEv", ()) { return s_nJoinResult; }
WRAP(void, FreeMcp, "_ZN11D2MCPClient10McpConnect7FreeMCPEv", ()) {}
WRAP(void, SendCreate, "_ZN11D2MCPClient10McpConnect14SendCharCreateEPcjj", (char*, uint32_t nClass, uint32_t nStatus)) {
    s_aSentClass.push_back(nClass);
    s_aSentStatus.push_back(nStatus);
}
// The wait for the realm's answer: without one, the player's Cancel ends it.
WRAP(BOOL, Pump, "_ZN5D2Win3Src9D2WinMain11MessagePumpEPFiiE", (void*)) {
    s_nJoinResult = s_nAnswer;
    if (!s_nAnswer) gnMainMenuConnectFlag = 1;
    return 1;
}
WRAP(uint16_t*, ToUnicode, "_ZN6D2Lang9toUnicodeEPtPci", (uint16_t* pwsz, char* sz, int32_t nMax)) {
    s_aBoxTexts.push_back(sz);
    int i = 0;
    for (; i + 1 < nMax && sz[i]; i++) pwsz[i] = (uint8_t)sz[i];
    pwsz[i] = 0;
    return pwsz;
}
WRAP(uint16_t*, LocaleString, "_ZN6D2Lang8StrTable8strtable15GetLocaleStringEt", (uint16_t)) {
    static uint16_t s_wszEmpty[2] = {};
    return s_wszEmpty;
}
WRAP(D2ControlStrc*, CreateForm, "_ZN5D2Win3Src9D2WinMain18FormsCreateAnyFormEP24FORMS_PredefinedFormStrc", (FORMS_PredefinedFormStrc* pForm)) {
    FakeControl* pControl = new FakeControl();
    pControl->tForm = *pForm;
    s_aControls.push_back(pControl);
    return (D2ControlStrc*)pControl;
}
WRAP(void, FreeForm, "_ZN5D2Win3Src9D2WinMain16FormsFreeAnyFormEPP13D2ControlStrc", (D2ControlStrc**)) {}
WRAP(void, SetActive, "_ZN5D2Win3Src9D2WinMain16SetControlActiveEP13D2ControlStrci", (D2ControlStrc* pControl, int nActive)) {
    s_tActive[pControl] = nActive;
}
WRAP(void, SetVisible, "_ZN5D2Win3Src9D2WinMain17SetControlVisibleEP13D2ControlStrci", (D2ControlStrc*, int)) {}
WRAP(void, SetFocus, "_ZN5D2Win3Src9D2WinMain17SetFocusedControlEP13D2ControlStrc", (D2ControlStrc*)) {}
WRAP(void, SetFlag, "_ZN5D2Win3Src9D2WinMain16SetUnsetFlag0x08EP13D2ControlStrci", (D2ControlStrc*, int)) {}
WRAP(void, SetEscape, "_ZN5D2Win3Src9D2WinMain22ControlSetEscapeButtonEP13D2ControlStrc", (D2ControlStrc*)) {}
WRAP(void, SetFormImage, "_ZN5D2Win3Src9D2WinMain23FormsSetGlobalFormImageEP13D2ControlStrci", (D2ControlStrc*, int)) {}
WRAP(void, SetBackground, "_ZN5D2Win3Src9D2WinMain16SetBackgroundDC6EP3DC6", (DC6*)) {}
WRAP(void, SetCursor, "_ZN5D2Win3Src9D2WinMain16SetCursorVisibleEi", (int)) {}
WRAP(void, Palette, "_ZN5D2Win3Src12D2WinPalette11LoadPaletteEPcS2_", (char*, char*)) {}
WRAP(DC6*, LoadImage, "_ZN5D2Win3Src12D2WinArchive12ImageLoadDC6EPci", (char* szPath, int)) {
    if (s_szMissingArt && strstr(szPath, s_szMissingArt)) return nullptr;
    DC6* pImage = (DC6*)(s_nNextImage += 16);
    s_tLoads[szPath] = pImage;
    return pImage;
}
WRAP(void, FreeImage, "_ZN5D2Win3Src12D2WinArchive14ImageFreeImageEP3DC6", (DC6* pImage)) {
    if (pImage) s_tFrees[pImage]++;
}
WRAP(void, EditMax, "_ZN5D2Win3Src12D2WinEditBox12SetMaxLengthEP12D2WinEditBoxi", (void*, int)) {}
WRAP(void, EditFilter, "_ZN5D2Win3Src12D2WinEditBox17SetFilterCallbackEP12D2WinEditBoxPFiS3_iPcE", (void*, void*)) {}
WRAP(void, EditChange, "_ZN5D2Win3Src12D2WinEditBox17SetChangeCallbackEP12D2WinEditBoxPFiPvE", (void*, void*)) {}
WRAP(uint16_t*, EditValue, "_ZN5D2Win3Src12D2WinEditBox22FormsTextInputGetValueEP13D2ControlStrc", (D2ControlStrc*)) { return nullptr; }
WRAP(void, SetText, "_ZN5D2Win3Src12D2WinTextBox7SetTextEP12D2WinTextBoxPtibi", (void*, uint16_t*, int, bool, int)) {}
WRAP(void, SetAnsi, "_ZN5D2Win3Src12D2WinTextBox15SetTextFromAnsiEP12D2WinTextBoxPci", (void*, char*, int)) {}
WRAP(void, ClearLines, "_ZN5D2Win3Src12D2WinTextBox13ClearAllLinesEP12D2WinTextBox", (void*)) {}
WRAP(void, LinePadding, "_ZN5D2Win3Src12D2WinTextBox14SetLinePaddingEP12D2WinTextBoxii", (void*, int, int)) {}
WRAP(int, ScrollPosition, "_ZN5D2Win3Src12D2WinTextBox17GetScrollPositionEP12D2WinTextBox", (void*)) { return 0; }
WRAP(int, VisibleLines, "_ZN5D2Win3Src12D2WinTextBox19GetVisibleLineCountEP12D2WinTextBox", (void*)) { return 8; }
WRAP(void, ScrollTo, "_ZN5D2Win3Src12D2WinTextBox12ScrollToLineEP12D2WinTextBoxi", (void*, int)) {}
WRAP(void, ImageText, "_ZN5D2Win3Src10D2WinImage8SetTextWEP12D2WinTextBoxPt", (void*, uint16_t*)) {}
WRAP(void, ButtonPressed, "_ZN5D2Win3Src11D2WinButton10SetPressedEP11D2WinButtoni", (void*, int)) {}
WRAP(void, ButtonText, "_ZN5D2Win3Src11D2WinButton15SetTextWithFontEP11D2WinButtoniPti", (void*, int, uint16_t*, int)) {}
WRAP(int32_t, AnimState, "_ZN5D2Win15GetCurrentStateEP14D2WinAnimImage", (void*)) { return s_nAnimState; }
WRAP(BOOL, Advance, "_ZN5D2Win19TryAdvanceToPlayingEP14D2WinAnimImage", (D2ControlStrc* pControl)) {
    s_aAdvanced.push_back(pControl);
    return 1;
}
WRAP(void, FadeSounds, "_ZN7D2Sound3Src11D2SoundFast22FadeOutAllSoundEffectsEv", ()) {}
WRAP(void, PlaySound, "_ZN7D2Sound3Src11D2SoundFast15PlaySoundEffectEPh", (uint8_t* szFile)) {
    s_aSounds.push_back((const char*)szFile);
}
extern "C" bool __wrap_xp_sp_server_available() { return s_bClassicSpAvailable; }

int main() {
    for (const Case& tCase : kCases) {
        s_szCase = tCase.szName;
        const int nBefore = s_nFailures;
        tCase.fnRun();
        printf("%s %s\n", s_nFailures == nBefore ? "ok  " : "FAIL", tCase.szName);
        fflush(stdout);
    }
    if (s_nFailures) {
        fprintf(stderr, "FAILED: %d of %d checks\n", s_nFailures, s_nChecks);
        return 1;
    }
    printf("PASS: %d checks\n", s_nChecks);
    return 0;
}
