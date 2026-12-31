// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Headers/d2_platform.h"
#undef rename
#undef remove

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "Source/D2Common/D2CharStatsTxt.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2Common.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/AnimTbls.h"
#include "Source/D2Common/DataTbls/Class7Art.h"
#include "Source/D2Common/DataTbls/DataTbls.h"
#include "Source/D2Common/DataTbls/WarlockTbls.h"
#include "Source/D2Common/Skills/Skills.h"
#include "Source/D2Common/Stats/StatsEx.h"
#include "Source/D2Hell/D2Hell.h"
#include "Source/D2Lang/StrTable/strtable.h"
#include "Source/D2Win/D2Win.globals.h"
#include "Source/D2Win/Src/D2WinArchive.h"
#include "Source/Fog/Fog.h"
#include "Source/Fog/Memory.h"
#include "Source/Fog/Source/SFile.h"
#include "Source/Fog/Src/ErrorManager.h"
#include "Source/Storm/Source/SFile.h"

namespace Archive = D2Win::Src::D2WinArchive;
namespace DataTbls = D2Common::DATATBLS::DataTbls;
namespace WarlockTbls = D2Common::DATATBLS::WarlockTbls;
namespace Skills = D2Common::Skills;
namespace StatsEx = D2Common::Stats::StatsEx;
using D2Common::DATATBLS::MonsterTbls::sgtDataTable;
namespace fs = std::filesystem;

namespace {

int s_nChecks = 0;
int s_nFailures = 0;

void Check(bool bOk, const std::string& sWhat) {
    s_nChecks++;
    if (!bOk) {
        s_nFailures++;
        fprintf(stderr, "FAIL: %s\n", sWhat.c_str());
    }
}

const char* const kProbe = "data\\d2warlockoverlayprobe.txt";
const std::string kDevVar = std::string("D2_DEV_") + "OVERLAY_MPQ";

void Put32(std::string* ps, size_t nAt, uint32_t n) {
    for (int i = 0; i < 4; i++) {
        (*ps)[nAt + static_cast<size_t>(i)] = static_cast<char>(n >> (8 * i));
    }
}

// Minimal valid MPQ v1 archive with one stored file for priority tests.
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
    Check(tFile.good(), "wrote " + sPath);
}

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

void TestOverlayPriority() {
    char szRoot[] = "/tmp/d2warlockprio.XXXXXX";
    if (!mkdtemp(szRoot)) {
        Check(false, "mkdtemp for priority test");
        return;
    }
    const std::string sRoot = szRoot;
    const std::string sPatch = sRoot + "/patch_d2.mpq";
    const std::string sDataOverlay = sRoot + "/warlock_overlay.mpq";
    const std::string sDevOverlay = sRoot + "/dev.mpq";
    WriteFile(sPatch, MakeArchive(kProbe, "patch5000"));
    WriteFile(sDataOverlay, MakeArchive(kProbe, "data5500"));
    WriteFile(sDevOverlay, MakeArchive(kProbe, "dev6000"));

    setenv("D2_MPQ_DIR", sRoot.c_str(), 1);
    Fog::Source::SFile::InitFileSystem(0, 0);

    setenv(kDevVar.c_str(), sDevOverlay.c_str(), 1);
    Archive::MPQLoadAllDataMpqFiles();
    Check(Probe() == "dev6000", "priority 6000 beats 5500 and 5000");
    Archive::MPQUnloadAllDataMpqFiles();
    Check(Probe().empty(), "unload closes all three archives");

    unsetenv(kDevVar.c_str());
    Archive::MPQLoadAllDataMpqFiles();
    Check(Probe() == "data5500", "priority 5500 beats patch_d2 5000");
    Archive::MPQUnloadAllDataMpqFiles();
    Check(Probe().empty(), "unload closes warlock_overlay and patch_d2");

    unlink(sDataOverlay.c_str());
    Archive::MPQLoadAllDataMpqFiles();
    Check(Probe() == "patch5000", "missing warlock_overlay falls back to patch_d2");
    Archive::MPQUnloadAllDataMpqFiles();

    std::error_code ec;
    fs::remove_all(sRoot, ec);
}

int ClassicSkillId(int nNative) {
    if (nNative >= 373 && nNative <= 405) {
        return 1038 + (nNative - 373);
    }
    if (nNative >= 416 && nNative <= 422) {
        return 1071 + (nNative - 416);
    }
    return -1;
}

void CheckWarlockCounts(bool bExpectPlayerClass) {
    Check(WarlockTbls::Present(), "WarlockTbls::Present()");
    Check(sgtDataTable.nTxtStatesSize == 314, "states == 314");
    Check(sgtDataTable.nTxtItemStatCostSize == 511, "itemstatcost == 511");
    Check(sgtDataTable.nTxtSkillsCount == 1078, "skills == 1078");
    Check(sgtDataTable.nTxtMissilesSize >= 2704, "missiles >= 2704");
    Check(sgtDataTable.nTxtOverlaySize >= 566, "overlay >= 566");
    Check(sgtDataTable.nTxtMonStatsSize == 1825, "monstats == 1825");
    Check(sgtDataTable.nTxtMonStatsExSize == 1213, "monstats2 == 1213");
    Check(sgtDataTable.nTxtPetTypeSize == 68, "pettype == 68");
    Check(sgtDataTable.nTxtCharStatsSize == 8, "charstats == 8");
    if (bExpectPlayerClass) {
        Check(sgtDataTable.pTxtPlayerClassLink != nullptr
                  && Fog::Src::Excel::GetClassIdFromName(sgtDataTable.pTxtPlayerClassLink, 0x20726177u, 0) == 7,
              "playerclass[7] == war");
    }
}

void CheckCompiledValues() {
    const D2ItemStatCostTxt* pStats = sgtDataTable.pTxtItemStatCost;
    Check(pStats != nullptr, "pTxtItemStatCost non-null");
    if (pStats && sgtDataTable.nTxtItemStatCostSize == 511) {
        Check(pStats[508].sendBits == 8 && pStats[508].sendParamBits == 16 && pStats[508].saveBits[0] == 0,
              "stat 508 passive_mastery_item_req_percent layout");
        Check(pStats[509].sendBits == 32 && pStats[509].sendParamBits == 0 && pStats[509].saveBits[0] == 0,
              "stat 509 psychicward layout");
        Check(pStats[510].sendBits == 32 && pStats[510].sendParamBits == 0 && pStats[510].saveBits[0] == 0,
              "stat 510 psychicwardmax layout");
    }

    const D2CharStatsTxt* pChar = sgtDataTable.pTxtCharStats;
    Check(pChar != nullptr, "pTxtCharStats non-null");
    if (pChar && sgtDataTable.nTxtCharStatsSize == 8) {
        const D2CharStatsTxt& w = pChar[7];
        Check(w.str == 15 && w.dex == 20 && w._int == 20 && w.vit == 25, "charstats[7] base attributes");
        Check(static_cast<uint8_t>(w.stamina) == 86 && w.hpadd == 50, "charstats[7] stamina and hpadd");
        Check(w.LifePerLevel == 100 && w.StaminaPerLevel == 40 && w.ManaPerLevel == 60, "charstats[7] per-level");
        Check(w.LifePerVitality == 8 && w.ManaPerMagic == 18, "charstats[7] per-vit and per-magic");
        Check(w.ToHitFactor == 10 && w.BlockFactor == 3 && w.StatPerLevel == 5, "charstats[7] tohit/block/statperlvl");
        Check(w.StartSkill == ClassicSkillId(395), "charstats[7] StartSkill is Miasma Bolt");
        bool bEmptyItems = true;
        for (int i = 0; i < 10; i++) {
            if (w.sItem[i].nItemCount != 0) {
                bEmptyItems = false;
            }
        }
        Check(bEmptyItems, "charstats[7] start items empty");
    }

    const std::set<int> kHitShift4 = {380, 384, 394, 395, 398, 399, 401, 402};
    const std::set<int> kHitShift7 = {385, 386, 421, 422};
    const D2SkillsTxt* pSkills = sgtDataTable.pTxtSkills;
    Check(pSkills != nullptr, "pTxtSkills non-null");
    if (pSkills && sgtDataTable.nTxtSkillsCount == 1078) {
        for (int nNative = 373; nNative <= 422; nNative++) {
            const int nClassic = ClassicSkillId(nNative);
            if (nClassic < 0) continue;
            const int nGot = static_cast<int>(pSkills[nClassic].HitShift);
            if (kHitShift4.count(nNative)) {
                Check(nGot == 4, "HitShift==4 for native " + std::to_string(nNative));
            } else if (kHitShift7.count(nNative)) {
                Check(nGot == 7, "HitShift==7 for native " + std::to_string(nNative));
            } else if (nGot != 0) {
                Check(nGot == 8, "HitShift==8 for native " + std::to_string(nNative));
            }
        }

        // Verify compiled skpoints and energy synergy formulas via D2GetSkillCalc.
        D2UnitStrc tUnit = {};
        tUnit.eUnitType = UNIT_PLAYER;
        tUnit.nClassId = 7;
        tUnit.pStatsEx = StatsEx::AllocStatListEx(&tUnit, 0x40, nullptr, nullptr);
        Check(tUnit.pStatsEx != nullptr, "AllocStatListEx for formula checks");
        if (tUnit.pStatsEx) {
            constexpr eD2UnitStat kStatEnergy = static_cast<eD2UnitStat>(1);
            constexpr eD2UnitStat kStatNewSkills = static_cast<eD2UnitStat>(5);
            constexpr eD2UnitStat kStatLevel = static_cast<eD2UnitStat>(12);
            constexpr eD2UnitStat kStatSkillMore = static_cast<eD2UnitStat>(479);

            // skpoints formula: ((ulvl - reqlevel) < ((blvl - 1 - skill_more) * 6)) ? (newskills + 1) : 1.
            for (int nNative = 373; nNative <= 402; nNative++) {
                const int nClassic = ClassicSkillId(nNative);
                const D2SkillsTxt& sk = pSkills[nClassic];
                Check(sk.skpoints >= 0, "skpoints compiled for native " + std::to_string(nNative));
                const int nReq = sk.reqlevel > 0 ? sk.reqlevel : 1;
                StatsEx::SetStatValueSimple(tUnit.pStatsEx, kStatNewSkills, 10, 0);
                // With blvl=0 and skill_more=-1, threshold is (0 - 1 - (-1)) * 6 == 0, i.e. ulvl == reqlevel.
                StatsEx::SetStatValueSimple(tUnit.pStatsEx, kStatSkillMore, -1, 0);
                StatsEx::SetStatValueSimple(tUnit.pStatsEx, kStatLevel, nReq, 0);
                const int32_t nAtReq = Skills::D2GetSkillCalc(&tUnit, sk.skpoints, static_cast<eD2Skills>(nClassic), 1);
                Check(nAtReq == 1, "skpoints==1 at reqlevel for native " + std::to_string(nNative));
                if (nReq > 1) {
                    StatsEx::SetStatValueSimple(tUnit.pStatsEx, kStatLevel, nReq - 1, 0);
                    const int32_t nBelow = Skills::D2GetSkillCalc(&tUnit, sk.skpoints, static_cast<eD2Skills>(nClassic), 1);
                    Check(nBelow == 11, "skpoints==11 below reqlevel for native " + std::to_string(nNative));
                    StatsEx::SetStatValueSimple(tUnit.pStatsEx, kStatSkillMore, 0, 0);
                    const int32_t nWithMore = Skills::D2GetSkillCalc(&tUnit, sk.skpoints, static_cast<eD2Skills>(nClassic), 1);
                    Check(nWithMore == 1, "skpoints==1 with skill_more for native " + std::to_string(nNative));
                }
            }

            // Energy synergy check at energy 20, 250, 1000 and clvl 1, 30, 120.
            StatsEx::SetStatValueSimple(tUnit.pStatsEx, kStatSkillMore, 0, 0);
            for (int nNative : kHitShift4) {
                const int nClassic = ClassicSkillId(nNative);
                const D2SkillsTxt& sk = pSkills[nClassic];
                Check(sk.EDmgSymPerCalc >= 0, "EDmgSymPerCalc compiled for native " + std::to_string(nNative));
                int32_t aAtLvl1[3] = {};
                const int aEnergies[3] = {20, 250, 1000};
                for (int e = 0; e < 3; e++) {
                    StatsEx::SetStatValueSimple(tUnit.pStatsEx, kStatEnergy, aEnergies[e], 0);
                    StatsEx::SetStatValueSimple(tUnit.pStatsEx, kStatLevel, 0, 0);
                    const int32_t nBase = Skills::D2GetSkillCalc(&tUnit, sk.EDmgSymPerCalc, static_cast<eD2Skills>(nClassic), 1) + 100;
                    for (int nClvl : {1, 30, 120}) {
                        StatsEx::SetStatValueSimple(tUnit.pStatsEx, kStatLevel, nClvl, 0);
                        const int32_t nGot = Skills::D2GetSkillCalc(&tUnit, sk.EDmgSymPerCalc, static_cast<eD2Skills>(nClassic), 1);
                        const int32_t nWant = (100 + 20 * nClvl) * nBase / 100 - 100;
                        Check(nGot == nWant, "EDmgSymPerCalc matches Median for native " + std::to_string(nNative)
                                                 + " E=" + std::to_string(aEnergies[e]) + " L=" + std::to_string(nClvl));
                        if (nClvl == 1) aAtLvl1[e] = nGot;
                    }
                }
                Check(aAtLvl1[0] < aAtLvl1[1] && aAtLvl1[1] < aAtLvl1[2],
                      "EDmgSymPerCalc grows with energy for native " + std::to_string(nNative));
                if (nNative == 380) {
                    Check(sk.DmgSymPerCalc >= 0, "DmgSymPerCalc compiled for native 380");
                    StatsEx::SetStatValueSimple(tUnit.pStatsEx, kStatEnergy, 250, 0);
                    StatsEx::SetStatValueSimple(tUnit.pStatsEx, kStatLevel, 30, 0);
                    const int32_t nPhys = Skills::D2GetSkillCalc(&tUnit, sk.DmgSymPerCalc, static_cast<eD2Skills>(nClassic), 1);
                    const int32_t nElem = Skills::D2GetSkillCalc(&tUnit, sk.EDmgSymPerCalc, static_cast<eD2Skills>(nClassic), 1);
                    Check(nPhys == nElem, "native 380 DmgSymPerCalc == EDmgSymPerCalc");
                }
            }
            StatsEx::FreeStatListMemory(&tUnit);
        }
    }

    // Confirm patchstring.tbl contains newly appended Warlock strings and compiled skill tooltips are not fallback error IDs.
    uint16_t* pwszText = nullptr;
    uint8_t szKey[] = "SummonGoatmanName";
    const uint16_t wId = D2Lang::StrTable::strtable::FindString(szKey, &pwszText);
    Check(wId >= 10000 && wId <= 19999 && pwszText != nullptr, "patchstring.tbl resolves appended Warlock key");

    if (pSkills && sgtDataTable.pTxtSkillDesc && sgtDataTable.nTxtSkillsCount == 1078) {
        for (int nNative = 373; nNative <= 402; nNative++) {
            const int nClassic = ClassicSkillId(nNative);
            const D2SkillDescTxt* pDesc = Skills::GetSkillDescription(static_cast<eD2Skills>(nClassic));
            Check(pDesc != nullptr, "skilldesc present for native " + std::to_string(nNative));
            if (pDesc) {
                Check(pDesc->strName != 0x1507 && pDesc->strName != 5385,
                      "skilldesc strName valid for native " + std::to_string(nNative));
                Check(pDesc->strLong != 0x1507 && pDesc->strLong != 5385,
                      "skilldesc strLong valid for native " + std::to_string(nNative));
            }
        }
    }
}

void SymlinkGameMpqs(const fs::path& tGameDir, const fs::path& tDestDir) {
    const char* const kMpqs[] = {"d2data.mpq", "d2exp.mpq", "d2char.mpq", "d2sfx.mpq", "d2speech.mpq", "patch_d2.mpq"};
    for (const fs::directory_entry& tEntry : fs::directory_iterator(tGameDir)) {
        if (!tEntry.is_regular_file() && !tEntry.is_symlink()) continue;
        std::string sLow = tEntry.path().filename().string();
        for (char& c : sLow) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        for (const char* szWant : kMpqs) {
            if (sLow == szWant) {
                std::error_code ec;
                fs::create_symlink(tEntry.path(), tDestDir / szWant, ec);
            }
        }
    }
}

int RunCompile(const char* szWorkDir) {
    if (chdir(szWorkDir) != 0) {
        fprintf(stderr, "FAIL: chdir(%s) failed\n", szWorkDir);
        return 1;
    }
    setenv("D2_MPQ_DIR", szWorkDir, 1);
    unsetenv(kDevVar.c_str());
    Fog::Source::SFile::InitFileSystem(3, 0);
    std::string sBase = std::string(szWorkDir) + "\\";
    Storm::Source::SFile::SFileSetBasePath(const_cast<char*>(sBase.c_str()));
    // Match D2WinArchive.cpp priorities so patch_d2 overrides d2exp/d2data while InitFileSystem(3, 0) checks local disk first.
    D2FogArchiveStrc* pPatch = D2Hell::ArchiveLoadMPQ(const_cast<char*>("patch_d2.mpq"), 0, nullptr, 5000);
    D2FogArchiveStrc* pExp = D2Hell::ArchiveLoadMPQ(const_cast<char*>("d2exp.mpq"), 0, nullptr, 3000);
    D2FogArchiveStrc* pData = D2Hell::ArchiveLoadMPQ(const_cast<char*>("d2data.mpq"), 0, nullptr, 1000);
    Check(pPatch && pExp && pData, "open base MPQs with D2WinArchive priorities in compile mode");
    Check(D2Lang::StrTable::strtable::TablesLoadStrings(nullptr, nullptr, 1) != 0, "TablesLoadStrings in compile mode");
    DataTbls::SgtDataTableSetupIfUseTxt(0);
    DataTbls::InitTxtFiles(nullptr, 0, 1);
    CheckWarlockCounts(true);
    DataTbls::FreeTables();
    D2Lang::StrTable::strtable::StringTableFreeStringTables();
    if (pPatch) D2Hell::ArchiveFreeMpqFile(pPatch);
    if (pExp) D2Hell::ArchiveFreeMpqFile(pExp);
    if (pData) D2Hell::ArchiveFreeMpqFile(pData);
    return s_nFailures ? 1 : 0;
}

int RunInChild(const char* szLabel, void (*pfn)(const char*, const char*), const char* szA, const char* szB) {
    fflush(nullptr);
    const pid_t nPid = fork();
    if (nPid == 0) {
        pfn(szA, szB);
        _exit(s_nFailures ? 1 : 0);
    }
    int nStatus = 0;
    waitpid(nPid, &nStatus, 0);
    const bool bOk = WIFEXITED(nStatus) && WEXITSTATUS(nStatus) == 0;
    Check(bOk, std::string(szLabel) + " child passed");
    return bOk ? 0 : 1;
}

void VerifyV005Child(const char* szTmp, const char*) {
    setenv("D2_MPQ_DIR", szTmp, 1);
    unsetenv(kDevVar.c_str());
    Fog::Source::SFile::InitFileSystem(0, 0);
    Check(Archive::MPQLoadAllDataMpqFiles() != 0, "load base + patch_d2 without overlay");
    Check(D2Lang::StrTable::strtable::TablesLoadStrings(nullptr, nullptr, 1) != 0, "TablesLoadStrings v005");
    DataTbls::SgtDataTableSetupIfUseTxt(1);
    DataTbls::InitTxtFiles(nullptr, 0, 1);
    Check(!WarlockTbls::Present(), "v005: WarlockTbls::Present() is false");
    Check(sgtDataTable.nTxtStatesSize == 255, "v005: states == 255");
    Check(sgtDataTable.nTxtItemStatCostSize == 508, "v005: itemstatcost == 508");
    Check(sgtDataTable.nTxtSkillsCount == 1038, "v005: skills == 1038");
    DataTbls::FreeTables();
    D2Lang::StrTable::strtable::StringTableFreeStringTables();
    Archive::MPQUnloadAllDataMpqFiles();
    printf("PASS: v005 without overlay (%d checks)\n", s_nChecks);
}

void VerifyWarlockChild(const char* szTmp, const char*) {
    setenv("D2_MPQ_DIR", szTmp, 1);
    unsetenv(kDevVar.c_str());
    Fog::Source::SFile::InitFileSystem(0, 0);
    Check(Archive::MPQLoadAllDataMpqFiles() != 0, "load base + patch_d2 + warlock_overlay");
    Check(D2Lang::StrTable::strtable::TablesLoadStrings(nullptr, nullptr, 1) != 0, "TablesLoadStrings warlock");
    DataTbls::SgtDataTableSetupIfUseTxt(1);
    DataTbls::InitTxtFiles(nullptr, 0, 1);
    CheckWarlockCounts(false);
    CheckCompiledValues();
    if (Class7ArtPresent()) {
        uint32_t nFrames = 0, nTrigger = 0;
        int32_t nSpeed = 0;
        char szProbe[8] = "WKA1HTH";
        D2Common::DATATBLS::AnimTbls::AnimDataGetFramesSpeedAndTrigger(szProbe, &nFrames, &nSpeed, &nTrigger);
        Check(nFrames > 0 && nFrames != 0x800, "single-MPQ WK animdata merged from wk.txt (WKA1HTH frames valid)");
        Check(nSpeed > 0, "single-MPQ WK animdata speed > 0");
    }
    DataTbls::FreeTables();
    D2Lang::StrTable::strtable::StringTableFreeStringTables();
    Archive::MPQUnloadAllDataMpqFiles();
    printf("PASS: warlock .bin verification (%d checks)\n", s_nChecks);
}

void PriorityChild(const char*, const char*) {
    TestOverlayPriority();
    printf("PASS: overlay priority 5000 < 5500 < 6000 (%d checks)\n", s_nChecks);
}

int RunVerify(const char* szGameDir, const char* szOverlayMpq) {
    char szTmp[] = "/tmp/d2warlockverify.XXXXXX";
    if (!mkdtemp(szTmp)) {
        Check(false, "mkdtemp for verify");
        return 1;
    }
    const fs::path tTmp = szTmp;
    SymlinkGameMpqs(szGameDir, tTmp);

    // Pass A: without warlock_overlay.mpq, old v005 tables load unchanged.
    RunInChild("v005-without-overlay", VerifyV005Child, szTmp, nullptr);

    // Pass B: with warlock_overlay.mpq beside patch_d2.mpq, real .bin files load without -txt.
    std::error_code ec;
    fs::create_symlink(fs::absolute(szOverlayMpq), tTmp / "warlock_overlay.mpq", ec);
    Check(!ec, "symlink warlock_overlay.mpq");
    RunInChild("warlock-with-overlay", VerifyWarlockChild, szTmp, nullptr);

    fs::remove_all(tTmp, ec);
    return s_nFailures ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    Fog::Src::ErrorManager::gpfnHostHalt = [](int32_t nLine) {
        fprintf(stderr, "FAIL: unexpected halt at line %d\n", nLine);
        fflush(nullptr);
        _exit(2);
    };
    Fog::Memory::InitMemoryManagers(nullptr);
    Fog::Memory::SetPoolIdForMemoryManager(nullptr, 1);

    if (argc == 3 && strcmp(argv[1], "--compile") == 0) {
        const int rc = RunCompile(argv[2]);
        if (rc == 0) printf("PASS: compiled tables (%d checks)\n", s_nChecks);
        return rc;
    }
    if (argc == 4 && strcmp(argv[1], "--verify") == 0) {
        RunInChild("overlay-priority", PriorityChild, nullptr, nullptr);
        const int rc = RunVerify(argv[2], argv[3]);
        if (rc == 0) printf("PASS: %d parent checks\n", s_nChecks);
        else fprintf(stderr, "FAILED: %d of %d parent checks\n", s_nFailures, s_nChecks);
        return rc;
    }

    RunInChild("overlay-priority", PriorityChild, nullptr, nullptr);
    const char* szGame = getenv("WARLOCK_GAME_DIR");
    const char* szOverlay = getenv("WARLOCK_OVERLAY_MPQ");
    if (szGame && *szGame && szOverlay && *szOverlay && fs::exists(szGame) && fs::exists(szOverlay)) {
        RunVerify(szGame, szOverlay);
    } else {
        printf("SKIP: real .bin verification not run (set WARLOCK_GAME_DIR and WARLOCK_OVERLAY_MPQ)\n");
    }

    if (s_nFailures) {
        fprintf(stderr, "FAILED: %d of %d checks\n", s_nFailures, s_nChecks);
        return 1;
    }
    printf("PASS: %d checks\n", s_nChecks);
    return 0;
}
