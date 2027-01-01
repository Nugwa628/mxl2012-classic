// SPDX-License-Identifier: AGPL-3.0-or-later
#if D2_BACKEND_POSIX

#include <fcntl.h>
#include <limits.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "Source/StormMac/Win32Posix/ModLibrary.h"
#include "Source/StormMac/Win32Posix/PhoneSetupInternal.h"
#include "Source/StormMac/Win32Posix/Tests/TestArchive.h"
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"
#include "Source/StormMac/Win32Posix/Win32PosixShell.h"

namespace {

int g_nChecks = 0;
int g_nFailures = 0;

void Check(bool bOk, const char* szWhat, int nLine) {
    ++g_nChecks;
    if (!bOk) {
        ++g_nFailures;
        fprintf(stderr, "FAIL line %d: %s\n", nLine, szWhat);
    }
}
#define CHECK(x) Check((x), #x, __LINE__)

std::string g_sSelf;
std::string g_sRoot;
std::string g_sOut;
std::string g_sErr;

void WriteFileData(const std::string& sPath, const std::string& sData) {
    FILE* pFile = fopen(sPath.c_str(), "wb");
    if (pFile) {
        fwrite(sData.data(), 1, sData.size(), pFile);
        fclose(pFile);
    }
}

std::string ReadAll(const std::string& sPath) {
    std::string s;
    FILE* pFile = fopen(sPath.c_str(), "rb");
    if (pFile) {
        char aBuf[4096];
        size_t n;
        while ((n = fread(aBuf, 1, sizeof(aBuf), pFile)) > 0) {
            s.append(aBuf, n);
        }
        fclose(pFile);
    }
    return s;
}

std::string FieldOf(const std::string& sText, const std::string& sKey) {
    const std::string sPrefix = sKey + "=";
    size_t nAt = 0;
    while (nAt < sText.size()) {
        size_t nEnd = sText.find('\n', nAt);
        if (nEnd == std::string::npos) {
            nEnd = sText.size();
        }
        const std::string sLine = sText.substr(nAt, nEnd - nAt);
        if (sLine.compare(0, sPrefix.size(), sPrefix) == 0) {
            return sLine.substr(sPrefix.size());
        }
        nAt = nEnd + 1;
    }
    return "";
}

int SpawnChild(const char* szMode, std::vector<std::string> aEnv, std::string* psStderr = nullptr) {
    unlink(g_sOut.c_str());
    unlink(g_sErr.c_str());
    aEnv.push_back("D2_DESKTOP_TEST_OUT=" + g_sOut);
    aEnv.push_back("SDL_VIDEODRIVER=dummy");
    aEnv.push_back("SDL_VIDEO_DRIVER=dummy");
    aEnv.push_back("SDL_AUDIODRIVER=dummy");
    std::vector<char*> aEnvp;
    for (std::string& s : aEnv) {
        aEnvp.push_back(&s[0]);
    }
    aEnvp.push_back(nullptr);
    std::string sMode = szMode;
    char* aArgv[] = {&g_sSelf[0], &sMode[0], nullptr};
    posix_spawn_file_actions_t tAct;
    posix_spawn_file_actions_init(&tAct);
    posix_spawn_file_actions_addopen(&tAct, STDERR_FILENO, g_sErr.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    pid_t nPid = 0;
    int nStatus = 0;
    int nRc = posix_spawn(&nPid, g_sSelf.c_str(), &tAct, nullptr, aArgv, aEnvp.data());
    posix_spawn_file_actions_destroy(&tAct);
    if (nRc != 0 || waitpid(nPid, &nStatus, 0) != nPid || !WIFEXITED(nStatus)) {
        return -1;
    }
    if (psStderr) {
        *psStderr = ReadAll(g_sErr);
    }
    return WEXITSTATUS(nStatus);
}

// As Storm's SMemInitialize: before main, which has yet to name the folders.
// Mach-O ignores __attribute__((constructor(priority))) ordering, so only ELF guarantees
// constructor(200) runs ahead of KernelRegistry's default-priority Start().
#if !defined(__APPLE__)
LSTATUS g_nEarly = -1;
__attribute__((constructor(200))) void AskEarly() {
    HKEY hKey = nullptr;
    g_nEarly = RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Blizzard Entertainment\\Internal", 0, 0x20019, &hKey);
}

int EarlyChild() {
    setenv("D2_INSTALL_DIR", getenv("TEST_LATE_DIR"), 1);
    HKEY hKey = nullptr;
    const bool bMade = RegCreateKeyExA(HKEY_CURRENT_USER, "Software\\Late", 0, nullptr, 0, 0x20019, nullptr, &hKey, nullptr) == 0;
    return g_nEarly == 2 && bMade && Win32Posix::SharedDir() == getenv("TEST_LATE_DIR") ? 10 : 20;
}

void TestNothingBeforeMain() {
    const std::string sHome = g_sRoot + "/home_early", sXdg = g_sRoot + "/xdg_early", sLate = g_sRoot + "/late";
    for (const std::string& d : {sHome, sXdg, sLate}) {
        mkdir(d.c_str(), 0755);
    }
    CHECK(SpawnChild("early", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg, "TEST_LATE_DIR=" + sLate}) == 10);
    CHECK(access((sLate + "/Registry.ini").c_str(), F_OK) == 0);
    CHECK(rmdir(sXdg.c_str()) == 0 && rmdir(sHome.c_str()) == 0);  // nothing was put there
}
#endif

int DumpPathsChild(bool bLocate) {
    using namespace Win32Posix;
    int nLocated = 1;
    if (bLocate) {
        nLocated = POSIX_LocateGameData();
    } else {
        InstallPath_Record();
    }
    std::string s = "located=" + std::to_string(nLocated) + "\n";
    s += "shared=" + SharedDir() + "\n";
    s += "install=" + InstallDir() + "\n";
    s += "mpq=" + MpqDir() + "\n";
    s += "modmpq=" + ModMpqDir() + "\n";
    s += "modid=" + ModId() + "\n";
    s += "settings=" + Path_ToPosix(POSIX_SettingsFile()) + "\n";
    const std::string sInstallWin = Path_ToWindows(InstallDir()) + "\\";
    s += "read_data=" + Path_ToPosixForRead((sInstallWin + "d2data.mpq").c_str()) + "\n";
    s += "read_patch=" + Path_ToPosixForRead((sInstallWin + "Patch_D2.mpq").c_str()) + "\n";
    WriteFileData(getenv("D2_DESKTOP_TEST_OUT"), s);
    return nLocated ? 10 : 20;
}

int StoreChild() {
    using namespace Win32Posix;
    const char* szModDir = getenv("D2_TEST_STORE_MODDIR");
    const char* szModId = getenv("D2_TEST_STORE_MODID");
    if (szModDir && !ModDir_Store(szModDir)) {
        return 1;
    }
    if (szModId && !ModId_Store(szModId)) {
        return 2;
    }
    if (ModId_Store("../bad")) {
        return 3;
    }
    return DumpPathsChild(false);
}

std::string AppSupportBase(const std::string& sHome, const std::string& sXdg) {
#if defined(__APPLE__)
    (void)sXdg;
    return sHome + "/Library/Application Support";
#else
    return sXdg.empty() ? sHome + "/.local/share" : sXdg;
#endif
}

std::string ExpectedSharedDir(const std::string& sHome, const std::string& sXdg) {
    return AppSupportBase(sHome, sXdg) + "/" + std::string(D2_APP_NAME);
}

void TestSharedDirIdentity() {
    const std::string sHome = g_sRoot + "/home1";
    const std::string sXdg = g_sRoot + "/xdg1";
    const std::string sExplicit = g_sRoot + "/explicit1";
    mkdir(sHome.c_str(), 0755);
    mkdir(sXdg.c_str(), 0755);
    mkdir(sExplicit.c_str(), 0755);

    const std::string sShared1 = ExpectedSharedDir(sHome, sXdg);
    CHECK(SpawnChild("paths", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg}) == 10);
    const std::string sOut1 = ReadAll(g_sOut);
    CHECK(FieldOf(sOut1, "shared") == sShared1);
    CHECK(access((sShared1 + "/Registry.ini").c_str(), F_OK) == 0);
    CHECK(access((AppSupportBase(sHome, sXdg) + "/Diablo II").c_str(), F_OK) != 0);

    const std::string sHome2 = g_sRoot + "/home1_noxdg";
    mkdir(sHome2.c_str(), 0755);
    const std::string sShared2 = ExpectedSharedDir(sHome2, "");
    CHECK(SpawnChild("paths", {"HOME=" + sHome2}) == 10);
    const std::string sOut2 = ReadAll(g_sOut);
    CHECK(FieldOf(sOut2, "shared") == sShared2);
    CHECK(access((sShared2 + "/Registry.ini").c_str(), F_OK) == 0);
    CHECK(access((AppSupportBase(sHome2, "") + "/Diablo II").c_str(), F_OK) != 0);

    const std::string sXdgExp = g_sRoot + "/xdg_explicit1";
    mkdir(sXdgExp.c_str(), 0755);
    CHECK(SpawnChild("paths", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdgExp, "D2_INSTALL_DIR=" + sExplicit}) == 10);
    const std::string sOut3 = ReadAll(g_sOut);
    CHECK(FieldOf(sOut3, "shared") == sExplicit);
    CHECK(access((sExplicit + "/Registry.ini").c_str(), F_OK) == 0);
    CHECK(access((AppSupportBase(sHome, sXdgExp) + "/Diablo II").c_str(), F_OK) != 0);
}

void TestModDirPrecedenceAndReadOnly() {
    const std::string sHome = g_sRoot + "/home2";
    const std::string sInst = g_sRoot + "/inst2";
    const std::string sGame = g_sRoot + "/game2";
    const std::string sModIni = g_sRoot + "/mod_ini";
    const std::string sModEnv = g_sRoot + "/mod_env";
    for (const std::string& d : {sHome, sInst, sGame, sModIni, sModEnv}) {
        mkdir(d.c_str(), 0755);
    }
    WriteFileData(sGame + "/d2data.mpq", TestArchive::Make(2000, 1));
    WriteFileData(sGame + "/Patch_D2.mpq", TestArchive::Make(2000, 2));
    WriteFileData(sModIni + "/Patch_D2.mpq", TestArchive::Make(3000, 3));
    WriteFileData(sModEnv + "/PATCH_D2.MPQ", TestArchive::Make(3500, 4));

    WriteFileData(sInst + "/Win32Posix.ini", "[Paths]\nMpqDir=" + sGame + "\nModDir=" + sModIni + "\nModId=my-mod\n");
    CHECK(SpawnChild("paths", {"HOME=" + sHome, "D2_INSTALL_DIR=" + sInst}) == 10);
    const std::string sOutIni = ReadAll(g_sOut);
    CHECK(FieldOf(sOutIni, "modid") == "my-mod");
    CHECK(FieldOf(sOutIni, "modmpq") == sModIni);
    CHECK(FieldOf(sOutIni, "install") == sInst + "/Mods/my-mod");
    CHECK(FieldOf(sOutIni, "read_data") == sGame + "/d2data.mpq");
    CHECK(FieldOf(sOutIni, "read_patch") == sModIni + "/Patch_D2.mpq");

    CHECK(SpawnChild("paths", {"HOME=" + sHome, "D2_INSTALL_DIR=" + sInst, "D2_MOD_DIR=" + sModEnv}) == 10);
    const std::string sOutEnv = ReadAll(g_sOut);
    CHECK(FieldOf(sOutEnv, "modmpq") == sModEnv);
#if defined(__APPLE__)
    CHECK(strcasecmp(FieldOf(sOutEnv, "read_patch").c_str(), (sModEnv + "/PATCH_D2.MPQ").c_str()) == 0);
#else
    CHECK(FieldOf(sOutEnv, "read_patch") == sModEnv + "/PATCH_D2.MPQ");
#endif

    CHECK(SpawnChild("paths", {"HOME=" + sHome, "D2_INSTALL_DIR=" + sInst, "D2_MOD=override-id"}) == 10);
    const std::string sOutMod = ReadAll(g_sOut);
    CHECK(FieldOf(sOutMod, "modid") == "override-id");
    CHECK(FieldOf(sOutMod, "install") == sInst + "/Mods/override-id");

    // Without ModDir or D2_MOD_DIR, MpqDir()/Mods/<id> stays valid.
    const std::string sInstLegacy = g_sRoot + "/inst2_legacy";
    mkdir(sInstLegacy.c_str(), 0755);
    CHECK(SpawnChild("paths", {"HOME=" + sHome, "D2_INSTALL_DIR=" + sInstLegacy, "D2_MPQ_DIR=" + sGame, "D2_MOD=legacy"}) == 10);
    const std::string sOutLegacy = ReadAll(g_sOut);
    CHECK(FieldOf(sOutLegacy, "modmpq") == sGame + "/Mods/legacy");

    // ModDir_Store and ModId_Store persist into Win32Posix.ini and apply immediately.
    const std::string sInstStore = g_sRoot + "/inst2_store";
    mkdir(sInstStore.c_str(), 0755);
    CHECK(SpawnChild("store", {"HOME=" + sHome, "D2_INSTALL_DIR=" + sInstStore, "D2_MPQ_DIR=" + sGame,
                               "D2_TEST_STORE_MODDIR=" + sModEnv, "D2_TEST_STORE_MODID=stored-mod"}) == 10);
    const std::string sOutStore = ReadAll(g_sOut);
    CHECK(FieldOf(sOutStore, "modmpq") == sModEnv);
    CHECK(FieldOf(sOutStore, "modid") == "stored-mod");
    CHECK(FieldOf(sOutStore, "install") == sInstStore + "/Mods/stored-mod");
    CHECK(SpawnChild("paths", {"HOME=" + sHome, "D2_INSTALL_DIR=" + sInstStore, "D2_MPQ_DIR=" + sGame}) == 10);
    const std::string sOutStore2 = ReadAll(g_sOut);
    CHECK(FieldOf(sOutStore2, "modmpq") == sModEnv);
    CHECK(FieldOf(sOutStore2, "modid") == "stored-mod");
}

void TestFirstStartPickAndRemember() {
    const std::string sHome = g_sRoot + "/home3";
    const std::string sXdg = g_sRoot + "/xdg3";
    const std::string sBadGame = g_sRoot + "/bad_game";
    const std::string sGame = g_sRoot + "/game3";
    const std::string sBadEmpty = g_sRoot + "/bad_mod_empty";
    const std::string sBadZip = g_sRoot + "/bad_mod_zip";
    const std::string sBadWin = g_sRoot + "/bad_mod_win";
    const std::string sBadDamaged = g_sRoot + "/bad_mod_damaged";
    const std::string sMod = g_sRoot + "/MedianXL";
    const std::string sMod2 = g_sRoot + "/MedianXL2";
    for (const std::string& d : {sHome, sXdg, sBadGame, sGame, sBadEmpty, sBadZip, sBadWin, sBadDamaged, sMod, sMod2}) {
        mkdir(d.c_str(), 0755);
    }
    WriteFileData(sGame + "/d2data.mpq", TestArchive::Make(2000, 1));
    WriteFileData(sGame + "/d2exp.mpq", TestArchive::Make(2000, 2));
    WriteFileData(sGame + "/Patch_D2.mpq", TestArchive::Make(2000, 3));
    WriteFileData(sBadZip + "/mod.zip", "PK\x03\x04");
    WriteFileData(sBadWin + "/D2Sigma.dll", "MZ");
    WriteFileData(sBadWin + "/Patch_D2.mpq", TestArchive::Make(3000, 4));
    WriteFileData(sBadDamaged + "/Patch_D2.mpq", "not an mpq");
    WriteFileData(sMod + "/Patch_D2.mpq", TestArchive::Make(3200, 5));
    WriteFileData(sMod2 + "/Patch_D2.mpq", TestArchive::Make(3400, 6));
    chmod(sMod.c_str(), 0555);

    std::string sErr;
    const std::string sPickChain = sBadGame + "|" + sGame + "|" + sBadEmpty + "|" + sBadZip + "|" + sBadWin + "|" +
                                   sBadDamaged + "|" + sMod;
    CHECK(SpawnChild("locate", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg, "D2_PICK_FOLDERS=" + sPickChain}, &sErr) == 10);
    const std::string sOut1 = ReadAll(g_sOut);
    CHECK(FieldOf(sOut1, "mpq") == sGame);
    CHECK(FieldOf(sOut1, "modmpq") == sMod);
    CHECK(FieldOf(sOut1, "modid") == "medianxl");
    CHECK(FieldOf(sOut1, "install") == ExpectedSharedDir(sHome, sXdg) + "/Mods/medianxl");
    CHECK(FieldOf(sOut1, "read_patch") == sMod + "/Patch_D2.mpq");
    CHECK(sErr.find("d2data.mpq") != std::string::npos);
    CHECK(sErr.find(".zip") != std::string::npos);
    CHECK(sErr.find("D2Sigma.dll") != std::string::npos);
    CHECK(sErr.find("damaged") != std::string::npos || sErr.find("incomplete") != std::string::npos);

    // Second start with no D2_PICK_FOLDERS and no D2_MOD asks nothing.
    CHECK(SpawnChild("locate", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg}, &sErr) == 10);
    const std::string sOut2 = ReadAll(g_sOut);
    CHECK(FieldOf(sOut2, "mpq") == sGame);
    CHECK(FieldOf(sOut2, "modmpq") == sMod);
    CHECK(FieldOf(sOut2, "modid") == "medianxl");

    // Cancel on mod picker after remembered mod folder is removed ends cleanly.
    chmod(sMod.c_str(), 0755);
    unlink((sMod + "/Patch_D2.mpq").c_str());
    rmdir(sMod.c_str());
    CHECK(SpawnChild("locate", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg, "D2_PICK_FOLDERS="}, &sErr) == 20);
    CHECK(!sErr.empty());

    // Picking a replacement mod folder recovers when remembered mod folder is gone.
    CHECK(SpawnChild("locate", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg, "D2_PICK_FOLDERS=" + sMod2}, &sErr) == 10);
    const std::string sOut3 = ReadAll(g_sOut);
    CHECK(FieldOf(sOut3, "modmpq") == sMod2);
    CHECK(FieldOf(sOut3, "read_patch") == sMod2 + "/Patch_D2.mpq");

    // Remembered game folder gone: asks for game folder again and keeps the remembered mod folder.
    const std::string sGame2 = g_sRoot + "/game3_alt";
    mkdir(sGame2.c_str(), 0755);
    WriteFileData(sGame2 + "/d2data.mpq", TestArchive::Make(2000, 1));
    unlink((sGame + "/d2data.mpq").c_str());
    CHECK(SpawnChild("locate", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg, "D2_PICK_FOLDERS=" + sGame2}, &sErr) == 10);
    const std::string sOut4 = ReadAll(g_sOut);
    CHECK(FieldOf(sOut4, "mpq") == sGame2);
    CHECK(FieldOf(sOut4, "modmpq") == sMod2);

    // D2SE subfolder layout: picking parent folder stores the archive subfolder.
    const std::string sD2seParent = g_sRoot + "/d2se_root";
    const std::string sD2seMods = sD2seParent + "/MODS";
    const std::string sD2seLeaf = sD2seMods + "/MedianSub";
    mkdir(sD2seParent.c_str(), 0755);
    mkdir(sD2seMods.c_str(), 0755);
    mkdir(sD2seLeaf.c_str(), 0755);
    WriteFileData(sD2seLeaf + "/Patch_D2.mpq", TestArchive::Make(3600, 7));
    WriteFileData(sD2seLeaf + "/D2SE_SETUP.ini", "ModName=Median Sub\nD2Core=1.13c\n");
    const std::string sHomeD2se = g_sRoot + "/home_d2se";
    const std::string sXdgD2se = g_sRoot + "/xdg_d2se";
    mkdir(sHomeD2se.c_str(), 0755);
    mkdir(sXdgD2se.c_str(), 0755);
    CHECK(SpawnChild("locate", {"HOME=" + sHomeD2se, "XDG_DATA_HOME=" + sXdgD2se,
                                "D2_PICK_FOLDERS=" + sGame2 + "|" + sD2seParent}, &sErr) == 10);
    const std::string sOutD2se = ReadAll(g_sOut);
    CHECK(FieldOf(sOutD2se, "modmpq") == sD2seLeaf);
    CHECK(FieldOf(sOutD2se, "modid") == "median-sub");

    // Cancel on game folder picker on a fresh HOME ends cleanly.
    const std::string sHomeFresh = g_sRoot + "/home_cancel";
    const std::string sXdgFresh = g_sRoot + "/xdg_cancel";
    mkdir(sHomeFresh.c_str(), 0755);
    mkdir(sXdgFresh.c_str(), 0755);
    CHECK(SpawnChild("locate", {"HOME=" + sHomeFresh, "XDG_DATA_HOME=" + sXdgFresh, "D2_PICK_FOLDERS="}, &sErr) == 20);
    CHECK(sErr.find("d2data.mpq") != std::string::npos);
}

void TestLongPathAndSymlinks() {
    const std::string sHome = g_sRoot + "/home_ls";
    const std::string sGame = g_sRoot + "/game_ls";
    mkdir(sHome.c_str(), 0755);
    mkdir(sGame.c_str(), 0755);
    WriteFileData(sGame + "/d2data.mpq", TestArchive::Make(2000, 1));
    WriteFileData(sGame + "/Patch_D2.mpq", TestArchive::Make(2000, 2));

    // Point 6: mod path over 259 characters is stored whole and read back without asking again.
    std::string sLongMod = g_sRoot + "/lp";
    mkdir(sLongMod.c_str(), 0755);
    for (int i = 0; i < 6; ++i) {
        sLongMod += "/segment_0123456789_abcdefghij_klmnopqrstuvwxyz_" + std::to_string(i);
        mkdir(sLongMod.c_str(), 0755);
    }
    CHECK(sLongMod.size() > 270);
    WriteFileData(sLongMod + "/Patch_D2.mpq", TestArchive::Make(3300, 8));
    const std::string sHomeLong = g_sRoot + "/home_long";
    const std::string sXdgLong = g_sRoot + "/xdg_long";
    mkdir(sHomeLong.c_str(), 0755);
    mkdir(sXdgLong.c_str(), 0755);
    std::string sErr;
    CHECK(SpawnChild("locate", {"HOME=" + sHomeLong, "XDG_DATA_HOME=" + sXdgLong,
                                "D2_PICK_FOLDERS=" + sGame + "|" + sLongMod}, &sErr) == 10);
    // Second run with empty D2_PICK_FOLDERS fails if ModDir was truncated and re-prompts.
    CHECK(SpawnChild("locate", {"HOME=" + sHomeLong, "XDG_DATA_HOME=" + sXdgLong, "D2_PICK_FOLDERS="}, &sErr) == 10);
    CHECK(FieldOf(ReadAll(g_sOut), "modmpq") == sLongMod);

    // Point 7: symlinked Patch_D2.mpq is accepted; symlinked dirs, dangling links and loops are ignored.
    const std::string sSymTarget = g_sRoot + "/sym_target";
    const std::string sSymMod = g_sRoot + "/sym_mod";
    const std::string sSymDirOnly = g_sRoot + "/sym_dir_only";
    for (const std::string& d : {sSymTarget, sSymMod, sSymDirOnly}) {
        mkdir(d.c_str(), 0755);
    }
    WriteFileData(sSymTarget + "/Patch_D2.mpq", TestArchive::Make(3400, 9));
    CHECK(symlink((sSymTarget + "/Patch_D2.mpq").c_str(), (sSymMod + "/Patch_D2.mpq").c_str()) == 0);
    CHECK(symlink(sSymMod.c_str(), (sSymMod + "/loop_dir").c_str()) == 0);
    CHECK(symlink("/nonexistent/missing.mpq", (sSymMod + "/broken.mpq").c_str()) == 0);
    CHECK(symlink("self.mpq", (sSymMod + "/self.mpq").c_str()) == 0);
    CHECK(symlink(sSymTarget.c_str(), (sSymDirOnly + "/linked_sub").c_str()) == 0);

    const std::string sHomeSym = g_sRoot + "/home_sym";
    const std::string sXdgSym = g_sRoot + "/xdg_sym";
    mkdir(sHomeSym.c_str(), 0755);
    mkdir(sXdgSym.c_str(), 0755);
    CHECK(SpawnChild("locate", {"HOME=" + sHomeSym, "XDG_DATA_HOME=" + sXdgSym,
                                "D2_PICK_FOLDERS=" + sGame + "|" + sSymMod}, &sErr) == 10);
    CHECK(FieldOf(ReadAll(g_sOut), "modmpq") == sSymMod);

    const std::string sHomeSymDir = g_sRoot + "/home_sym_dir";
    const std::string sXdgSymDir = g_sRoot + "/xdg_sym_dir";
    mkdir(sHomeSymDir.c_str(), 0755);
    mkdir(sXdgSymDir.c_str(), 0755);
    CHECK(SpawnChild("locate", {"HOME=" + sHomeSymDir, "XDG_DATA_HOME=" + sXdgSymDir,
                                "D2_PICK_FOLDERS=" + sGame + "|" + sSymDirOnly + "|"}, &sErr) == 20);
}

void TestRenamedModFolder() {
    const std::string sHome = g_sRoot + "/home_ren";
    const std::string sXdg = g_sRoot + "/xdg_ren";
    const std::string sGame = g_sRoot + "/game_ren";
    const std::string sV1 = g_sRoot + "/Median 1.0";
    const std::string sV2 = g_sRoot + "/Median 1.1";
    const std::string sOther = g_sRoot + "/Other Mod";
    for (const std::string& d : {sHome, sXdg, sGame, sV1, sOther}) {
        mkdir(d.c_str(), 0755);
    }
    WriteFileData(sGame + "/d2data.mpq", TestArchive::Make(2000, 1));
    WriteFileData(sGame + "/Patch_D2.mpq", TestArchive::Make(2000, 2));
    WriteFileData(sV1 + "/Patch_D2.mpq", TestArchive::Make(3500, 10));
    WriteFileData(sOther + "/Patch_D2.mpq", TestArchive::Make(3600, 11));

    std::string sErr;
    CHECK(SpawnChild("locate", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg,
                                "D2_PICK_FOLDERS=" + sGame + "|" + sV1}, &sErr) == 10);
    CHECK(FieldOf(ReadAll(g_sOut), "modid") == "median-1-0");
    // Put a character file inside Mods/median-1-0/Save so we confirm it stays untouched and is never moved.
    const std::string sSharedRen = ExpectedSharedDir(sHome, sXdg);
    const std::string sOldSaveDir = sSharedRen + "/Mods/median-1-0/Save";
    mkdir((sSharedRen + "/Mods/median-1-0").c_str(), 0755);
    mkdir(sOldSaveDir.c_str(), 0755);
    WriteFileData(sOldSaveDir + "/Hero.d2s", "save-data-1");

    // Rename "Median 1.0" -> "Median 1.1" and answer "same" -> stored id and character folder stay.
    CHECK(rename(sV1.c_str(), sV2.c_str()) == 0);
    CHECK(SpawnChild("locate", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg,
                                "D2_PICK_FOLDERS=" + sV2, "D2_PICK_SAME_MOD=same"}, &sErr) == 10);
    const std::string sSame = ReadAll(g_sOut);
    CHECK(FieldOf(sSame, "modid") == "median-1-0");
    CHECK(FieldOf(sSame, "modmpq") == sV2);
    CHECK(FieldOf(sSame, "install") == sSharedRen + "/Mods/median-1-0");
    CHECK(ReadAll(sOldSaveDir + "/Hero.d2s") == "save-data-1");
    CHECK(access((sSharedRen + "/Mods/median-1-1").c_str(), F_OK) != 0);

    // Remove Median 1.1, pick "Other Mod" and answer "new" -> new id, old character folder untouched (never moved/renamed).
    unlink((sV2 + "/Patch_D2.mpq").c_str());
    rmdir(sV2.c_str());
    CHECK(SpawnChild("locate", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg,
                                "D2_PICK_FOLDERS=" + sOther, "D2_PICK_SAME_MOD=new"}, &sErr) == 10);
    const std::string sNew = ReadAll(g_sOut);
    CHECK(FieldOf(sNew, "modid") == "other-mod");
    CHECK(FieldOf(sNew, "modmpq") == sOther);
    CHECK(ReadAll(sOldSaveDir + "/Hero.d2s") == "save-data-1");

    // Other Mod is gone and the question about the next one is closed: nothing is stored, and the next start asks again.
    const std::string sThird = g_sRoot + "/Third Mod", sIni = sSharedRen + "/Win32Posix.ini";
    mkdir(sThird.c_str(), 0755);
    WriteFileData(sThird + "/Patch_D2.mpq", TestArchive::Make(3700, 12));
    unlink((sOther + "/Patch_D2.mpq").c_str());
    rmdir(sOther.c_str());
    const std::string sBefore = ReadAll(sIni);
    CHECK(SpawnChild("locate", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg,
                                "D2_PICK_FOLDERS=" + sThird + "|", "D2_PICK_SAME_MOD="}, &sErr) == 20);
    CHECK(ReadAll(sIni) == sBefore);

    // Back to the folder that was played with the characters of Median 1.0: they are there again, without a question.
    mkdir(sV2.c_str(), 0755);
    WriteFileData(sV2 + "/Patch_D2.mpq", TestArchive::Make(3500, 10));
    CHECK(SpawnChild("locate", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg,
                                "D2_PICK_FOLDERS=" + sV2, "D2_PICK_SAME_MOD="}, &sErr) == 10);
    CHECK(FieldOf(ReadAll(g_sOut), "modid") == "median-1-0");
}

void TestModRequiredAndInstallPath() {
    const std::string sHome = g_sRoot + "/home_p1";
    const std::string sXdg = g_sRoot + "/xdg_p1";
    const std::string sGame = g_sRoot + "/game_p1";
    const std::string sData = g_sRoot + "/data_p1";
    for (const std::string& d : {sHome, sXdg, sGame, sData}) {
        mkdir(d.c_str(), 0755);
    }
    WriteFileData(sGame + "/d2data.mpq", TestArchive::Make(2000, 1));
    WriteFileData(sGame + "/Patch_D2.mpq", TestArchive::Make(2000, 2));
    WriteFileData(sData + "/d2data.mpq", TestArchive::Make(2000, 1));
    WriteFileData(sData + "/Patch_D2.mpq", TestArchive::Make(2000, 2));

    // Point 1: originals in D2_MPQ_DIR or in data folder without D2_MOD="" still ask for a mod (never silently start plain D2).
    std::string sErr;
    CHECK(SpawnChild("locate", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg, "D2_MPQ_DIR=" + sGame}, &sErr) == 20);
    CHECK(sErr.find("asking for the mod folder") != std::string::npos);
    CHECK(SpawnChild("locate", {"HOME=" + sHome, "D2_INSTALL_DIR=" + sData}, &sErr) == 20);
    CHECK(sErr.find("asking for the mod folder") != std::string::npos);

    // Only D2_MOD="" starts plain D2, and InstallPath in Registry.ini is InstallDir() (data folder), not MpqDir().
    CHECK(SpawnChild("locate", {"HOME=" + sHome, "XDG_DATA_HOME=" + sXdg, "D2_MPQ_DIR=" + sGame, "D2_MOD="}, &sErr) == 10);
    const std::string sOut = ReadAll(g_sOut);
    const std::string sSharedP1 = ExpectedSharedDir(sHome, sXdg);
    CHECK(FieldOf(sOut, "mpq") == sGame);
    CHECK(FieldOf(sOut, "install") == sSharedP1);
    CHECK(FieldOf(sOut, "read_data") == sGame + "/d2data.mpq");
    const std::string sReg = ReadAll(sSharedP1 + "/Registry.ini");
    CHECK(sReg.find("InstallPath=sz:C:" + Win32Posix::Path_ToWindows(sSharedP1).substr(2) + "\\") !=
          std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "paths") == 0) {
        return DumpPathsChild(false);
    }
    if (argc > 1 && strcmp(argv[1], "locate") == 0) {
        return DumpPathsChild(true);
    }
#if !defined(__APPLE__)
    if (argc > 1 && strcmp(argv[1], "early") == 0) {
        return EarlyChild();
    }
#endif
    if (argc > 1 && strcmp(argv[1], "store") == 0) {
        return StoreChild();
    }
    char szSelf[PATH_MAX];
#if defined(__APPLE__)
    uint32_t nSelfSize = sizeof(szSelf);
    if (_NSGetExecutablePath(szSelf, &nSelfSize) != 0) {
        return 2;
    }
    char szSelfReal[PATH_MAX];
    g_sSelf = realpath(szSelf, szSelfReal) ? szSelfReal : szSelf;
#else
    ssize_t nSelf = readlink("/proc/self/exe", szSelf, sizeof(szSelf) - 1);
    if (nSelf <= 0) {
        return 2;
    }
    szSelf[nSelf] = '\0';
    g_sSelf = szSelf;
#endif

    char szTpl[] = "/tmp/d2-realm-desktop-paths-XXXXXX";
    char* szDir = mkdtemp(szTpl);
    char szReal[PATH_MAX];
    if (!szDir || !realpath(szDir, szReal)) {
        return 2;
    }
    g_sRoot = szReal;
    g_sOut = g_sRoot + "/out.txt";
    g_sErr = g_sRoot + "/err.txt";

    TestSharedDirIdentity();
#if !defined(__APPLE__)
    TestNothingBeforeMain();
#endif
    TestModDirPrecedenceAndReadOnly();
    TestFirstStartPickAndRemember();
    TestLongPathAndSymlinks();
    TestRenamedModFolder();
    TestModRequiredAndInstallPath();

    printf("realm-desktop-paths: %d checks, %d failed\n", g_nChecks, g_nFailures);
    if (g_nFailures == 0) {
        std::string sCmd = "rm -rf '" + g_sRoot + "'";
        (void)system(sCmd.c_str());
    }
    return g_nFailures ? 1 : 0;
}

#endif
