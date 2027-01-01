#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"
#include "Source/StormMac/Win32Posix/Win32PosixShell.h"
#include "3rdparty/crashy/include/crashy/crashy.h"

extern "C" void D2CRASH_ReportHalt(int nLine, void* nAddress);

namespace {

int g_nFailures = 0;

void Check(bool bCond, const char* szExpr, int nLine) {
    if (!bCond) {
        fprintf(stderr, "FAIL line %d: %s\n", nLine, szExpr);
        ++g_nFailures;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

std::string MakeTempDir() {
    char szTmpl[] = "/tmp/d2_crash_test_XXXXXX";
    char* pDir = mkdtemp(szTmpl);
    if (!pDir) {
        perror("mkdtemp");
        exit(1);
    }
    return std::string(pDir);
}

void RemoveTree(const std::string& sPath) {
    struct stat tSt;
    if (lstat(sPath.c_str(), &tSt) != 0) {
        return;
    }
    if (S_ISDIR(tSt.st_mode)) {
        DIR* pDir = opendir(sPath.c_str());
        if (pDir) {
            while (struct dirent* pEnt = readdir(pDir)) {
                if (strcmp(pEnt->d_name, ".") == 0 || strcmp(pEnt->d_name, "..") == 0) {
                    continue;
                }
                RemoveTree(sPath + "/" + pEnt->d_name);
            }
            closedir(pDir);
        }
        rmdir(sPath.c_str());
    } else {
        unlink(sPath.c_str());
    }
}

std::vector<std::string> ListCrashLogs(const std::string& sDir) {
    std::vector<std::string> aOut;
    DIR* pDir = opendir(sDir.c_str());
    if (!pDir) {
        return aOut;
    }
    while (struct dirent* pEnt = readdir(pDir)) {
        std::string sName = pEnt->d_name;
        if (sName.size() > 10 && sName.compare(0, 6, "crash-") == 0 &&
            sName.compare(sName.size() - 4, 4, ".log") == 0) {
            aOut.push_back(sName);
        }
    }
    closedir(pDir);
    return aOut;
}

std::string ReadFileRaw(const std::string& sPath) {
    int nFd = open(sPath.c_str(), O_RDONLY);
    if (nFd < 0) {
        return std::string();
    }
    std::string sData;
    char aBuf[4096];
    ssize_t nRead;
    while ((nRead = read(nFd, aBuf, sizeof(aBuf))) > 0) {
        sData.append(aBuf, (size_t)nRead);
    }
    close(nFd);
    return sData;
}

std::string StackSection(const std::string& sBody) {
    size_t nPos = sBody.find("[STACK]\n");
    if (nPos == std::string::npos) {
        return std::string();
    }
    return sBody.substr(nPos + 8);
}

void FormatUtcForEpoch(time_t tSec, char szOut[20]) {
    struct tm tUtc;
    gmtime_r(&tSec, &tUtc);
    snprintf(szOut, 20, "%04d%02d%02d-%02d%02d%02d",
             tUtc.tm_year + 1900, tUtc.tm_mon + 1, tUtc.tm_mday,
             tUtc.tm_hour, tUtc.tm_min, tUtc.tm_sec);
}

void TestHaltReport() {
    std::string sTmp = MakeTempDir();
    std::string sHome = sTmp + "/fakehome_secret_path";
    mkdir(sHome.c_str(), 0755);
    std::string sInstall = sTmp + "/install";
    mkdir(sInstall.c_str(), 0755);

    pid_t nPid = fork();
    if (nPid == 0) {
        setenv("HOME", sHome.c_str(), 1);
        setenv("D2_INSTALL_DIR", sInstall.c_str(), 1);
        POSIX_CrashInit();
        POSIX_CrashSetRenderer("D2OpenGL", "-opengl -wide -w", 1068, 600, "sharp");
        POSIX_CrashSetMpqs("d2data=1 d2exp=1 d2sfx=1 d2speech=1 d2delta=0 d2kfixup=0 patch_d2=1 warlock_overlay=1 dev_overlay=0", "testmod");
        D2CRASH_ReportHalt(1234, (void*)0x12345678);
        _exit(0);
    }
    int nStatus = 0;
    CHECK(waitpid(nPid, &nStatus, 0) == nPid);
    CHECK(WIFEXITED(nStatus) && WEXITSTATUS(nStatus) == 0);

    std::string sLogsDir = sInstall + "/logs";
    std::vector<std::string> aLogs = ListCrashLogs(sLogsDir);
    CHECK(aLogs.size() == 1);
    if (!aLogs.empty()) {
        std::string sPath = sLogsDir + "/" + aLogs[0];
        struct stat tSt;
        CHECK(lstat(sPath.c_str(), &tSt) == 0);
        CHECK((tSt.st_mode & 0777) == 0600);
        std::string sBody = ReadFileRaw(sPath);
        CHECK(!sBody.empty());
        CHECK(sBody.find('\0') == std::string::npos);
        CHECK(sBody.find(sHome) == std::string::npos);
        CHECK(sBody.find("[HALT]") != std::string::npos);
        CHECK(sBody.find("line=1234") != std::string::npos);
        CHECK(sBody.find("call_site=0x12345678") != std::string::npos);
        CHECK(sBody.find("[BUILD]") != std::string::npos);
        CHECK(sBody.find("commit=") != std::string::npos);
        CHECK(sBody.find("renderer=D2OpenGL") != std::string::npos);
        CHECK(sBody.find("flags=-opengl -wide -w") != std::string::npos);
        CHECK(sBody.find("resolution=1068x600") != std::string::npos);
        CHECK(sBody.find("scale=sharp") != std::string::npos);
        CHECK(sBody.find("warlock_overlay=1") != std::string::npos);
        CHECK(sBody.find("mod_id=testmod") != std::string::npos);
        std::string sStack = StackSection(sBody);
        CHECK(!sStack.empty());
        CHECK(sStack.find('/') == std::string::npos);
    }
    RemoveTree(sTmp);
}

void TestFatalSignal() {
    std::string sTmp = MakeTempDir();
    std::string sInstall = sTmp + "/install";
    mkdir(sInstall.c_str(), 0755);

    int aPipe[2];
    CHECK(pipe(aPipe) == 0);

    pid_t nPid = fork();
    if (nPid == 0) {
        close(aPipe[0]);
        dup2(aPipe[1], STDERR_FILENO);
        close(aPipe[1]);
        setenv("D2_INSTALL_DIR", sInstall.c_str(), 1);
        POSIX_CrashInit();
        POSIX_CrashSetRenderer("D2Uni", "-nogl 4:3 fullscreen", 800, 600, "integer");
        POSIX_CrashSetMpqs("d2data=1 d2exp=1", "");
        POSIX_SetCrashHandler(nullptr);
        raise(SIGABRT);
        _exit(0);
    }
    close(aPipe[1]);
    std::string sStderr;
    char aBuf[512];
    ssize_t nRead;
    while ((nRead = read(aPipe[0], aBuf, sizeof(aBuf))) > 0) {
        sStderr.append(aBuf, (size_t)nRead);
    }
    close(aPipe[0]);

    int nStatus = 0;
    CHECK(waitpid(nPid, &nStatus, 0) == nPid);
    CHECK(WIFSIGNALED(nStatus) && WTERMSIG(nStatus) == SIGABRT);
    CHECK(sStderr.find("[CRASH] signal ") != std::string::npos);
    CHECK(sStderr.find("-> logs/crash-") != std::string::npos);
    CHECK(sStderr.find(sInstall) == std::string::npos);

    std::string sLogsDir = sInstall + "/logs";
    std::vector<std::string> aLogs = ListCrashLogs(sLogsDir);
    CHECK(aLogs.size() == 1);
    if (!aLogs.empty()) {
        std::string sPath = sLogsDir + "/" + aLogs[0];
        struct stat tSt;
        CHECK(lstat(sPath.c_str(), &tSt) == 0);
        CHECK((tSt.st_mode & 0777) == 0600);
        std::string sBody = ReadFileRaw(sPath);
        CHECK(!sBody.empty());
        CHECK(sBody.find('\0') == std::string::npos);
        CHECK(sBody.find("[CRASH] kind=SIGNAL") != std::string::npos);
        CHECK(sBody.find("pc=0x") != std::string::npos);
        CHECK(sBody.find("renderer=D2Uni") != std::string::npos);
        CHECK(sBody.find("resolution=800x600") != std::string::npos);
        std::string sStack = StackSection(sBody);
        CHECK(sStack.find("pc=0x") != std::string::npos);
        CHECK(sStack.find("sp=0x") != std::string::npos);
        CHECK(sStack.find('/') == std::string::npos);
    }
    RemoveTree(sTmp);
}

void TestCrashyReportAndSymlink() {
    std::string sTmp = MakeTempDir();
    std::string sInstall = sTmp + "/install";
    std::string sLogsDir = sInstall + "/logs";
    std::string sFakeTmp = sTmp + "/tmpdir";
    mkdir(sInstall.c_str(), 0755);
    mkdir(sLogsDir.c_str(), 0755);
    mkdir(sFakeTmp.c_str(), 0755);

    std::string sDecoy = sTmp + "/decoy.txt";
    int nDecoyFd = open(sDecoy.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(nDecoyFd >= 0);
    if (nDecoyFd >= 0) {
        const char* szOrig = "UNTOUCHED\n";
        CHECK(write(nDecoyFd, szOrig, strlen(szOrig)) == (ssize_t)strlen(szOrig));
        close(nDecoyFd);
    }

    time_t tNow = time(nullptr);
    for (int nDelta = -1; nDelta <= 2; ++nDelta) {
        char szStamp[20];
        FormatUtcForEpoch(tNow + nDelta, szStamp);
        std::string sLink = sLogsDir + "/crash-" + szStamp + ".log";
        symlink(sDecoy.c_str(), sLink.c_str());
    }

    pid_t nPid = fork();
    if (nPid == 0) {
        setenv("D2_INSTALL_DIR", sInstall.c_str(), 1);
        setenv("TMPDIR", sFakeTmp.c_str(), 1);
        POSIX_CrashInit();
        Fog::_3rdparty::crashy::Report tReport;
        if (!tReport.open((char*)"Crash.txt")) {
            _exit(2);
        }
        tReport.printf((char*)"crashy_report_ok\n");
        tReport.close();
        if (strncmp(tReport.szFilePath, sLogsDir.c_str(), sLogsDir.size()) != 0) {
            _exit(3);
        }
        _exit(0);
    }
    int nStatus = 0;
    CHECK(waitpid(nPid, &nStatus, 0) == nPid);
    CHECK(WIFEXITED(nStatus) && WEXITSTATUS(nStatus) == 0);

    CHECK(ReadFileRaw(sDecoy) == "UNTOUCHED\n");
    struct stat tTmpBlizz;
    CHECK(stat((sFakeTmp + "/Blizzard Error").c_str(), &tTmpBlizz) != 0);

    bool bFoundReal = false;
    for (const std::string& sName : ListCrashLogs(sLogsDir)) {
        std::string sFull = sLogsDir + "/" + sName;
        struct stat tSt;
        if (lstat(sFull.c_str(), &tSt) == 0 && S_ISREG(tSt.st_mode)) {
            CHECK((tSt.st_mode & 0777) == 0600);
            std::string sBody = ReadFileRaw(sFull);
            if (sBody.find("crashy_report_ok") != std::string::npos) {
                bFoundReal = true;
            }
        }
    }
    CHECK(bFoundReal);
    RemoveTree(sTmp);
}

void TestPinnedDirAndSymlinkLogsFailClosed() {
    std::string sTmp = MakeTempDir();
    std::string sInstall = sTmp + "/install";
    std::string sLogs = sInstall + "/logs";
    std::string sMoved = sInstall + "/logs_moved";
    std::string sEvilTarget = sTmp + "/evil_target";
    mkdir(sInstall.c_str(), 0755);
    mkdir(sEvilTarget.c_str(), 0755);

    pid_t nPid1 = fork();
    if (nPid1 == 0) {
        setenv("D2_INSTALL_DIR", sInstall.c_str(), 1);
        POSIX_CrashInit();
        if (rename(sLogs.c_str(), sMoved.c_str()) != 0) {
            _exit(2);
        }
        if (symlink(sEvilTarget.c_str(), sLogs.c_str()) != 0) {
            _exit(3);
        }
        D2CRASH_ReportHalt(555, (void*)0x555);
        _exit(0);
    }
    int nStatus1 = 0;
    CHECK(waitpid(nPid1, &nStatus1, 0) == nPid1);
    CHECK(WIFEXITED(nStatus1) && WEXITSTATUS(nStatus1) == 0);
    CHECK(ListCrashLogs(sEvilTarget).empty());
    CHECK(ListCrashLogs(sMoved).size() == 1);

    std::string sInstall2 = sTmp + "/install2";
    std::string sLogs2 = sInstall2 + "/logs";
    std::string sEvilTarget2 = sTmp + "/evil_target2";
    mkdir(sInstall2.c_str(), 0755);
    mkdir(sEvilTarget2.c_str(), 0755);
    CHECK(symlink(sEvilTarget2.c_str(), sLogs2.c_str()) == 0);

    pid_t nPid2 = fork();
    if (nPid2 == 0) {
        setenv("D2_INSTALL_DIR", sInstall2.c_str(), 1);
        POSIX_CrashInit();
        Fog::_3rdparty::crashy::Report tReport;
        if (tReport.open((char*)"Crash.txt")) {
            _exit(4);
        }
        D2CRASH_ReportHalt(666, (void*)0x666);
        _exit(0);
    }
    int nStatus2 = 0;
    CHECK(waitpid(nPid2, &nStatus2, 0) == nPid2);
    CHECK(WIFEXITED(nStatus2) && WEXITSTATUS(nStatus2) == 0);
    CHECK(ListCrashLogs(sEvilTarget2).empty());

    RemoveTree(sTmp);
}

void TestUnsetInstallDirFallback() {
    std::string sTmp = MakeTempDir();
    std::string sXdg = sTmp + "/xdg_data";
    mkdir(sXdg.c_str(), 0755);

    pid_t nPid = fork();
    if (nPid == 0) {
        unsetenv("D2_INSTALL_DIR");
        setenv("HOME", sTmp.c_str(), 1);
        setenv("XDG_DATA_HOME", sXdg.c_str(), 1);
        POSIX_CrashInit();
        D2CRASH_ReportHalt(77, (void*)0x42);
        _exit(0);
    }
    int nStatus = 0;
    CHECK(waitpid(nPid, &nStatus, 0) == nPid);
    CHECK(WIFEXITED(nStatus) && WEXITSTATUS(nStatus) == 0);

    std::string sFallbackLogs = sXdg + "/" D2_APP_NAME "/logs";
    std::vector<std::string> aLogs = ListCrashLogs(sFallbackLogs);
    CHECK(aLogs.size() == 1);
    if (!aLogs.empty()) {
        struct stat tSt;
        CHECK(lstat((sFallbackLogs + "/" + aLogs[0]).c_str(), &tSt) == 0);
        CHECK((tSt.st_mode & 0777) == 0600);
    }
    RemoveTree(sTmp);
}

void TestAncestorSymlinkAndRepeatedMetadataUpdates() {
    std::string sTmp = MakeTempDir();

    // 1. Ancestor symlink in D2_INSTALL_DIR must fail closed (never write through symlink).
    std::string sRealTarget = sTmp + "/real_target";
    std::string sSymParent = sTmp + "/sym_parent";
    mkdir(sRealTarget.c_str(), 0755);
    CHECK(symlink(sRealTarget.c_str(), sSymParent.c_str()) == 0);
    std::string sNested = sSymParent + "/sub";

    pid_t nPid1 = fork();
    if (nPid1 == 0) {
        setenv("D2_INSTALL_DIR", sNested.c_str(), 1);
        POSIX_CrashInit();
        Fog::_3rdparty::crashy::Report tReport;
        if (tReport.open((char*)"Crash.txt")) {
            _exit(2);
        }
        D2CRASH_ReportHalt(777, (void*)0x777);
        _exit(0);
    }
    int nStatus1 = 0;
    CHECK(waitpid(nPid1, &nStatus1, 0) == nPid1);
    CHECK(WIFEXITED(nStatus1) && WEXITSTATUS(nStatus1) == 0);
    CHECK(ListCrashLogs(sRealTarget + "/sub/logs").empty());

    // 2. Over 80 metadata updates must continue publishing fresh values (no 32-slot stall).
    std::string sInstall = sTmp + "/install_fresh";
    mkdir(sInstall.c_str(), 0755);
    pid_t nPid2 = fork();
    if (nPid2 == 0) {
        setenv("D2_INSTALL_DIR", sInstall.c_str(), 1);
        POSIX_CrashInit();
        for (int i = 0; i < 80; ++i) {
            char szFlags[64];
            snprintf(szFlags, sizeof(szFlags), "-opengl -iter=%d", i);
            POSIX_CrashSetRenderer("D2OpenGL", szFlags, 800 + i, 600, "sharp");
            POSIX_CrashSetRenderer("D2OpenGL", szFlags, 800 + i, 600, "sharp");  // unchanged
        }
        D2CRASH_ReportHalt(888, (void*)0x888);
        _exit(0);
    }
    int nStatus2 = 0;
    CHECK(waitpid(nPid2, &nStatus2, 0) == nPid2);
    CHECK(WIFEXITED(nStatus2) && WEXITSTATUS(nStatus2) == 0);

    std::vector<std::string> aLogs = ListCrashLogs(sInstall + "/logs");
    CHECK(aLogs.size() == 1);
    if (!aLogs.empty()) {
        std::string sBody = ReadFileRaw(sInstall + "/logs/" + aLogs[0]);
        CHECK(sBody.find("flags=-opengl -iter=79") != std::string::npos);
        CHECK(sBody.find("resolution=879x600") != std::string::npos);
    }

    RemoveTree(sTmp);
}

}  // namespace

int main() {
    TestHaltReport();
    TestFatalSignal();
    TestCrashyReportAndSymlink();
    TestPinnedDirAndSymlinkLogsFailClosed();
    TestUnsetInstallDirFallback();
    TestAncestorSymlinkAndRepeatedMetadataUpdates();
    if (g_nFailures != 0) {
        fprintf(stderr, "CrashReportTest: %d failure(s)\n", g_nFailures);
        return 1;
    }
    printf("CrashReportTest: all 6 tests passed\n");
    return 0;
}
