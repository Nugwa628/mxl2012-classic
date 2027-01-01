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
        std::string sBody = ReadFileRaw(sLogsDir + "/" + aLogs[0]);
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
        CHECK(sBody.find("[STACK]") != std::string::npos);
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
        std::string sBody = ReadFileRaw(sLogsDir + "/" + aLogs[0]);
        CHECK(!sBody.empty());
        CHECK(sBody.find('\0') == std::string::npos);
        CHECK(sBody.find("[CRASH] kind=SIGNAL") != std::string::npos);
        CHECK(sBody.find("renderer=D2Uni") != std::string::npos);
        CHECK(sBody.find("resolution=800x600") != std::string::npos);
        CHECK(sBody.find("[STACK]") != std::string::npos);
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
            std::string sBody = ReadFileRaw(sFull);
            if (sBody.find("crashy_report_ok") != std::string::npos) {
                bFoundReal = true;
            }
        }
    }
    CHECK(bFoundReal);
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
    RemoveTree(sTmp);
}

}  // namespace

int main() {
    TestHaltReport();
    TestFatalSignal();
    TestCrashyReportAndSymlink();
    TestUnsetInstallDirFallback();
    if (g_nFailures != 0) {
        fprintf(stderr, "CrashReportTest: %d failure(s)\n", g_nFailures);
        return 1;
    }
    printf("CrashReportTest: all 4 tests passed\n");
    return 0;
}
