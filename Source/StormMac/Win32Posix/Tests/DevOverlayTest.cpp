// SPDX-License-Identifier: AGPL-3.0-or-later
// d2_dev_overlay_test <release half's library>: the development overlay, its absence from a release, and absent DC6 files.

#include "Source/D2Headers/d2_platform.h"
#undef rename
#undef remove

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "Source/D2Hell/D2Hell.h"
#include "Source/D2Win/D2Win.globals.h"
#include "Source/D2Win/Src/D2WinArchive.h"
#include "Source/D2Win/Src/DevOverlay.h"
#include "Source/Fog/Fog.h"
#include "Source/Fog/Memory.h"

const char* DevOverlayReleasePath();

namespace Archive = D2Win::Src::D2WinArchive;

namespace {

int s_nChecks = 0;
int s_nFailures = 0;
std::string s_sRoot;
std::string s_sOverlay;

void Check(bool bOk, const char* szWhat) {
    s_nChecks++;
    if (!bOk) {
        s_nFailures++;
        fprintf(stderr, "FAIL: %s\n", szWhat);
    }
}

const char* const kProbe = "data\\d2devoverlayprobe.txt";
// Split so that this program's own text does not decide what the release library holds.
const std::string kVariable = std::string("D2_DEV_") + "OVERLAY_MPQ";

void Put32(std::string* ps, size_t nAt, uint32_t n) {
    for (int i = 0; i < 4; i++) {
        (*ps)[nAt + static_cast<size_t>(i)] = static_cast<char>(n >> (8 * i));
    }
}

// An archive with one stored file: TestArchive.h's layout, with its hash and block table filled in.
std::string MakeArchive(const char* szName, const std::string& sBody) {
    uint32_t aCrypt[0x500], nState = 0x00100001;
    for (uint32_t i = 0; i < 0x500; i++) {
        nState = (nState * 125 + 3) % 0x2AAAAB;
        const uint32_t nHigh = (nState & 0xFFFF) << 16;
        nState = (nState * 125 + 3) % 0x2AAAAB;
        aCrypt[i % 5 * 0x100 + i / 5] = nHigh | (nState & 0xFFFF);
    }
    const auto Hash = [&aCrypt](uint32_t nType, const char* sz) {
        uint32_t nSeed1 = 0x7FED7FEDu, nSeed2 = 0xEEEEEEEEu;
        for (; *sz; sz++) {
            const uint32_t c = static_cast<uint32_t>(toupper(static_cast<unsigned char>(*sz)));
            nSeed1 = aCrypt[nType * 0x100 + c] ^ (nSeed1 + nSeed2);
            nSeed2 = c + nSeed1 + nSeed2 + (nSeed2 << 5) + 3;
        }
        return nSeed1;
    };
    const auto Encrypt = [&aCrypt](std::string* ps, size_t nAt, size_t nWords, const uint32_t* aPlain, uint32_t nKey) {
        uint32_t nMix = 0xEEEEEEEEu;
        for (size_t i = 0; i < nWords; i++) {
            nMix += aCrypt[0x400 + (nKey & 0xFF)];
            Put32(ps, nAt + i * 4, aPlain[i] ^ (nKey + nMix));
            nKey = ((~nKey << 21) + 0x11111111u) | (nKey >> 11);
            nMix = aPlain[i] + nMix + (nMix << 5) + 3;
        }
    };

    const uint32_t nHashAt = static_cast<uint32_t>(1024 + sBody.size());
    const uint32_t nBlockAt = nHashAt + 16 * 16;
    std::string s(nBlockAt + 16, '\0');
    memcpy(&s[0], "MPQ\x1a", 4);
    const uint32_t aHead[] = {32, nBlockAt + 16, 3u << 16, nHashAt, nBlockAt, 16, 1};
    for (size_t i = 0; i < 7; i++) {
        Put32(&s, 4 + i * 4, aHead[i]);
    }
    s.replace(32, sBody.size(), sBody);

    uint32_t aHash[64];
    for (uint32_t& n : aHash) {
        n = 0xFFFFFFFFu;
    }
    const size_t nSlot = (Hash(0, szName) & 15) * 4;
    aHash[nSlot] = Hash(1, szName);
    aHash[nSlot + 1] = Hash(2, szName);
    aHash[nSlot + 2] = 0;
    aHash[nSlot + 3] = 0;
    Encrypt(&s, nHashAt, 64, aHash, Hash(3, "(hash table)"));
    const uint32_t nSize = static_cast<uint32_t>(sBody.size());
    const uint32_t aBlock[] = {32, nSize, nSize, 0x80000000u};
    Encrypt(&s, nBlockAt, 4, aBlock, Hash(3, "(block table)"));
    return s;
}

void WriteFile(const std::string& sPath, const std::string& sBytes) {
    std::ofstream tFile(sPath, std::ios::binary);
    tFile.write(sBytes.data(), static_cast<std::streamsize>(sBytes.size()));
    Check(tFile.good(), ("wrote " + sPath).c_str());
}

std::string ReadWhole(const char* szPath) {
    std::ifstream tFile(szPath, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(tFile), std::istreambuf_iterator<char>());
}

// What the archives give for kProbe, or "" when none has it.
std::string Probe() {
    std::string sName = kProbe;
    uint32_t nSize = 0;
    void* p = D2Hell::D2FileAllocAndLoadD2File(nullptr, &sName[0], &nSize, const_cast<char*>(__FILE__), __LINE__);
    if (!p) {
        return std::string();
    }
    std::string s(static_cast<const char*>(p), nSize);
    Fog::Memory::FreeClientMemory(p, const_cast<char*>(__FILE__), __LINE__, 0);
    return s;
}

void variable_is_read_only_by_development() {
    setenv(kVariable.c_str(), s_sOverlay.c_str(), 1);
    const char* szDev = DevOverlayPath();
    Check(szDev && s_sOverlay == szDev, "development returns the path");
    Check(DevOverlayReleasePath() == nullptr, "release returns null");
    for (const char* sz : {"", "overlay/dev.mpq", "./dev.mpq"}) {
        setenv(kVariable.c_str(), sz, 1);
        Check(DevOverlayPath() == nullptr, "an empty or relative path is no overlay");
        Check(DevOverlayReleasePath() == nullptr, "release returns null");
    }
    unsetenv(kVariable.c_str());
    Check(DevOverlayPath() == nullptr, "unset is no overlay");
}

void release_half_does_not_name_the_variable(const char* szLibrary) {
    const std::string s = ReadWhole(szLibrary);
    Check(s.find("DevOverlayReleasePath") != std::string::npos, "the release half's library was read");
    Check(s.find(kVariable) == std::string::npos, "the release half names the variable");
}

__attribute__((noinline)) void DirtyStack() {
    volatile unsigned char a[8192];
    for (size_t i = 0; i < sizeof(a); i++) {
        a[i] = 0xA5;
    }
}

void missing_dc6_is_null() {
    char szName[] = "data\\global\\ui\\FrontEnd\\d2nosuchcel";
    DirtyStack();
    Check(Archive::ImageLoadDC6(szName, 0) == nullptr, "ImageLoadDC6 of an absent file");
    DirtyStack();
    uint32_t nSize = 0;
    Check(Archive::LoadImageFromArchive(szName, &nSize, 0) == nullptr, "LoadImageFromArchive of an absent file");
}

void overlay_beats_patch() {
    setenv(kVariable.c_str(), s_sOverlay.c_str(), 1);
    Archive::MPQLoadAllDataMpqFiles();
    Check(Probe() == "overlay", "priority 6000 beats patch_d2's 5000");
    Archive::MPQUnloadAllDataMpqFiles();
    Check(Probe().empty(), "unloading closes the overlay and the patch");
    unsetenv(kVariable.c_str());
    Archive::MPQLoadAllDataMpqFiles();
    Check(Probe() == "patch", "without the variable the patch is read");
    Archive::MPQUnloadAllDataMpqFiles();
}

void bad_overlay_path_continues() {
    const std::string sMissing = s_sRoot + "/none/dev.mpq";
    const std::string sLong = s_sRoot + "/" + std::string(200, 'a') + ".mpq";
    for (const std::string& sPath : {sMissing, sLong}) {
        setenv(kVariable.c_str(), sPath.c_str(), 1);
        Archive::MPQLoadAllDataMpqFiles();
        Check(Probe() == "patch", "the patch is read past a bad overlay path");
        Archive::MPQUnloadAllDataMpqFiles();
    }
    unsetenv(kVariable.c_str());
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s RELEASE_HALF_LIBRARY\n", argv[0]);
        return 2;
    }
    char szRoot[] = "/tmp/d2devoverlay.XXXXXX";
    if (!mkdtemp(szRoot)) {
        fprintf(stderr, "FAIL: no temporary folder\n");
        return 1;
    }
    s_sRoot = szRoot;
    s_sOverlay = s_sRoot + "/overlay/dev.mpq";
    const std::string sPatch = s_sRoot + "/patch_d2.mpq";
    mkdir((s_sRoot + "/overlay").c_str(), 0755);
    setenv("D2_MPQ_DIR", szRoot, 1);
    unsetenv(kVariable.c_str());
    WriteFile(sPatch, MakeArchive(kProbe, "patch"));
    WriteFile(s_sOverlay, MakeArchive(kProbe, "overlay"));
    Fog::Memory::InitMemoryManagers(nullptr);
    Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);

    variable_is_read_only_by_development();
    release_half_does_not_name_the_variable(argv[1]);
    overlay_beats_patch();
    bad_overlay_path_continues();
    missing_dc6_is_null();

    unlink(s_sOverlay.c_str());
    unlink(sPatch.c_str());
    rmdir((s_sRoot + "/overlay").c_str());
    rmdir(szRoot);
    if (s_nFailures) {
        fprintf(stderr, "FAILED: %d of %d checks\n", s_nFailures, s_nChecks);
        return 1;
    }
    printf("PASS: %d checks\n", s_nChecks);
    return 0;
}
