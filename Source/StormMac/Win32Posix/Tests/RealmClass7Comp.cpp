// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Headers/d2_platform.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <strings.h>
#include <vector>

#include "Source/D2Common/DataTbls/Class7Art.h"
#include "Source/D2Launch/Src/CharSel.h"
#include "Source/D2Win/Src/D2Comp.h"
#include "Source/Fog/Memory.h"

namespace D2Comp = D2Win::Src::D2Comp;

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

std::vector<std::string> s_aOpened;
const char* s_szMissing = nullptr;
char s_tFakeFile;

bool AllArt(const char*) { return true; }
bool NoArt(const char*) { return false; }

struct Composite {
    D2CharSelCompStrc tUnit;
    uint8_t aEquip[16];
    char aTransforms[64];

    // CreateCompositeUnit opens the COF without loading any item table.
    Composite(uint32_t nClass, Class7ArtProbeFn fnProbe) {
        memset((void*)&tUnit, 0, sizeof(tUnit));
        memset(aEquip, 0xff, sizeof(aEquip));
        memset(aTransforms, 0xff, sizeof(aTransforms));
        s_aOpened.clear();
        Class7ArtReset();
        Class7ArtProbe() = fnProbe;
        D2Comp::CreateCompositeUnit(&tUnit, nClass, 1, aEquip, aTransforms);
    }
    ~Composite() { D2Comp::DestroyCompositeUnit(&tUnit, 0); }
};

bool Opened(size_t i, const char* szPath) {
    return i < s_aOpened.size() && strcasecmp(s_aOpened[i].c_str(), szPath) == 0;
}

void class_7_without_art_opens_chars_ne() {
    Composite t(7, NoArt);
    Check(s_aOpened.size() == 1 && Opened(0, "DATA\\GLOBAL\\CHARS\\NE\\COF\\NENUHTH.COF"), "CHARS\\NE");
    Check(t.tUnit.nPlayerClassId == 7, "class stays 7");
}

void class_7_with_art_opens_chars_wk() {
    Composite t(7, AllArt);
    Check(s_aOpened.size() == 1 && Opened(0, "DATA\\GLOBAL\\CHARS\\WK\\COF\\WKNUHTH.COF"), "CHARS\\WK");
    Check(t.tUnit.nPlayerClassId == 7, "class stays 7");
}

void class_24_opens_monsters_ro() {
    Composite t(24, NoArt);
    Check(s_aOpened.size() == 1 && Opened(0, "DATA\\GLOBAL\\MONSTERS\\RO\\COF\\RONUHTH.COF"), "MONSTERS\\RO");
}

void classes_8_and_9_open_monsters_rh() {
    for (uint32_t nClass : { 8u, 9u }) {
        Composite t(nClass, AllArt);
        Check(s_aOpened.size() == 1 && Opened(0, "DATA\\GLOBAL\\MONSTERS\\RH\\COF\\RHNUHTH.COF"), "MONSTERS\\RH");
    }
}

void missing_cof_falls_back_to_24() {
    s_szMissing = "\\CHARS\\";
    {
        Composite t(7, NoArt);
        Check(s_aOpened.size() == 2 && Opened(1, "DATA\\GLOBAL\\MONSTERS\\RO\\COF\\ROTNHTH.COF"), "MONSTERS\\RO");
        Check(t.tUnit.nPlayerClassId == 24 && t.tUnit.nAnimMode == 5 && t.tUnit.nWeaponClass == 1, "figure 24, mode 5, weapon class 1");
    }
    s_szMissing = nullptr;
}

struct Case {
    const char* szName;
    void (*fnRun)();
};

#define CASE(name) { #name, name }
const Case kCases[] = {
    CASE(class_7_without_art_opens_chars_ne),
    CASE(class_7_with_art_opens_chars_wk),
    CASE(class_24_opens_monsters_ro),
    CASE(classes_8_and_9_open_monsters_rh),
    CASE(missing_cof_falls_back_to_24),
};

} // namespace

// Stand in for the archives: every COF exists unless its path contains s_szMissing.
extern "C" {

int32_t __wrap__ZN3Fog6Source5SFile18SFileOpenFileThunkEPcPP13D2MPQFileStrc(char* szFilename, D2MPQFileStrc** ppFile) {
    s_aOpened.push_back(szFilename);
    if (s_szMissing && strstr(szFilename, s_szMissing)) {
        return 0;
    }
    *ppFile = (D2MPQFileStrc*)&s_tFakeFile;
    return 1;
}

void __wrap__ZN3Fog6Source5SFile22ErrorManagerFCloseFileEP13D2MPQFileStrc(D2MPQFileStrc*) {}

// A one-frame, one-direction COF without layers.
void* __wrap__ZN6D2Hell24D2FileAllocAndLoadD2FileEP17D2PoolManagerStrcPcPjS2_i(
    D2PoolManagerStrc*, char*, uint32_t* pnSize, char* szFile, int32_t nLine) {
    const uint32_t nSize = 0x40;
    uint8_t* pCof = (uint8_t*)Fog::Memory::AllocClientMemory(nSize, szFile, nLine, 0);
    memset(pCof, 0, nSize);
    pCof[1] = 1;
    pCof[2] = 1;
    pCof[3] = 0x14;
    if (pnSize) *pnSize = nSize;
    return pCof;
}

}  // extern "C"

int main() {
    for (const Case& tCase : kCases) {
        s_szCase = tCase.szName;
        const int nBefore = s_nFailures;
        tCase.fnRun();
        printf("%s %s\n", s_nFailures == nBefore ? "ok  " : "FAIL", tCase.szName);
    }
    Class7ArtProbe() = nullptr;
    Class7ArtReset();
    if (s_nFailures) {
        fprintf(stderr, "FAILED: %d of %d checks\n", s_nFailures, s_nChecks);
        return 1;
    }
    printf("PASS: %d checks\n", s_nChecks);
    return 0;
}
