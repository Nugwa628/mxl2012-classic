// Win32Posix shell calls and crash reporting path (Win32PosixShell.h).
#if D2_BACKEND_POSIX

#if defined(_WIN32)
#include "Source/StormMac/Win32Posix/WindowsFiles.h"
#if !D2_WIN32POSIX_HEADLESS
#include <SDL3/SDL_misc.h>
#endif
#include <fcntl.h>
#include <io.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"
#else
#if !D2_WIN32POSIX_HEADLESS
#include <SDL3/SDL_misc.h>
#endif
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#if !defined(__ANDROID__)
#include <execinfo.h>
#include <signal.h>
#include <spawn.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif
#include <sys/utsname.h>
#if !defined(__ANDROID__)
#include <sys/ucontext.h>
#include <sys/wait.h>
#endif
#include <time.h>
#include <unistd.h>
#if !defined(__ANDROID__)
#include <thread>
#endif
#if defined(__ANDROID__)
#define _Unwind_Reason_Code Win32Posix_Unwind_Reason_Code
#define _Unwind_Exception Win32Posix_Unwind_Exception
#endif
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"
#if defined(__ANDROID__)
#undef _Unwind_Reason_Code
#undef _Unwind_Exception
#include <unwind.h>
#endif
#if !defined(__ANDROID__)
extern char** environ;
#endif
#endif

#ifndef D2_APP_NAME
#define D2_APP_NAME "Diablo II"
#endif
#ifndef D2_APP_VERSION
#define D2_APP_VERSION "unknown"
#endif
#ifndef D2_SOURCE_COMMIT
#define D2_SOURCE_COMMIT "unknown"
#endif

using namespace Win32Posix;

namespace {

struct CrashMetadata {
    char szLogDir[1024];
    char szApp[64];
    char szVersion[64];
    char szCommit[64];
    char szBuildType[16];
    char szOs[32];
    char szArch[32];
    char szOsRelease[128];
    char szRenderer[32];
    char szFlags[96];
    char szResolution[32];
    char szScale[32];
    char szMpqs[256];
    char szModId[64];
    std::atomic<int> nInitialized{0};
    std::atomic<int> nHaltWritten{0};
};

CrashMetadata g_tCrash;

void CopySanitized(char* pDst, size_t nDstSize, const char* szSrc) {
    if (!pDst || nDstSize == 0) {
        return;
    }
    if (!szSrc) {
        pDst[0] = '\0';
        return;
    }
    size_t i = 0;
    for (; szSrc[i] && i + 1 < nDstSize; ++i) {
        char c = szSrc[i];
        pDst[i] = (c == '\r' || c == '\n') ? ' ' : c;
    }
    pDst[i] = '\0';
}

void AppendStr(char* pDst, size_t nDstSize, size_t& nPos, const char* szSrc) {
    if (!szSrc) {
        return;
    }
    while (*szSrc && nPos + 1 < nDstSize) {
        pDst[nPos++] = *szSrc++;
    }
    if (nDstSize > 0) {
        pDst[nPos] = '\0';
    }
}

void AppendUInt(char* pDst, size_t nDstSize, size_t& nPos, unsigned long long nVal, int nMinDigits) {
    char aTmp[32];
    int nLen = 0;
    do {
        aTmp[nLen++] = (char)('0' + (nVal % 10));
        nVal /= 10;
    } while (nVal > 0 && nLen < (int)sizeof(aTmp));
    while (nLen < nMinDigits && nLen < (int)sizeof(aTmp)) {
        aTmp[nLen++] = '0';
    }
    while (nLen > 0 && nPos + 1 < nDstSize) {
        pDst[nPos++] = aTmp[--nLen];
    }
    if (nDstSize > 0) {
        pDst[nPos] = '\0';
    }
}

void FormatUtcStampParts(int nYear, int nMonth, int nDay, int nHour, int nMin, int nSec, char szOut[20]) {
    size_t nPos = 0;
    AppendUInt(szOut, 20, nPos, (unsigned long long)(nYear > 0 ? nYear : 0), 4);
    AppendUInt(szOut, 20, nPos, (unsigned long long)(nMonth > 0 ? nMonth : 0), 2);
    AppendUInt(szOut, 20, nPos, (unsigned long long)(nDay > 0 ? nDay : 0), 2);
    AppendStr(szOut, 20, nPos, "-");
    AppendUInt(szOut, 20, nPos, (unsigned long long)(nHour > 0 ? nHour : 0), 2);
    AppendUInt(szOut, 20, nPos, (unsigned long long)(nMin > 0 ? nMin : 0), 2);
    AppendUInt(szOut, 20, nPos, (unsigned long long)(nSec > 0 ? nSec : 0), 2);
}

// Pure integer UTC civil date conversion (async-signal-safe).
void FormatUtcStampFromEpoch(int64_t nEpochSec, char szOut[20]) {
    if (nEpochSec < 0) {
        nEpochSec = 0;
    }
    int64_t nDays = nEpochSec / 86400;
    int64_t nRem = nEpochSec % 86400;
    int nHour = (int)(nRem / 3600);
    int nMin = (int)((nRem % 3600) / 60);
    int nSec = (int)(nRem % 60);
    int64_t z = nDays + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp < 10 ? mp + 3 : mp - 9;
    y += (m <= 2);
    FormatUtcStampParts((int)y, (int)m, (int)d, nHour, nMin, nSec, szOut);
}

void GetUtcStampSafe(char szOut[20]) {
#if defined(_WIN32)
    SYSTEMTIME st;
    GetSystemTime(&st);
    FormatUtcStampParts((int)st.wYear, (int)st.wMonth, (int)st.wDay, (int)st.wHour, (int)st.wMinute, (int)st.wSecond, szOut);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) == 0) {
        FormatUtcStampFromEpoch((int64_t)ts.tv_sec, szOut);
    } else {
        FormatUtcStampFromEpoch((int64_t)time(nullptr), szOut);
    }
#endif
}

struct CrashSink {
#if defined(_WIN32)
    HANDLE hFile = INVALID_HANDLE_VALUE;
#else
    int nFd = -1;
#endif
    char* pMem = nullptr;
    size_t nMemCap = 0;
    size_t nMemPos = 0;
    char aBuf[512];
    size_t nPos = 0;

    void Flush() {
        if (nPos == 0) {
            return;
        }
        if (pMem) {
            size_t nAvail = nMemCap > nMemPos + 1 ? nMemCap - nMemPos - 1 : 0;
            size_t nCopy = nPos < nAvail ? nPos : nAvail;
            if (nCopy > 0) {
                memcpy(pMem + nMemPos, aBuf, nCopy);
                nMemPos += nCopy;
            }
            if (nMemCap > 0) {
                pMem[nMemPos] = '\0';
            }
            nPos = 0;
            return;
        }
#if defined(_WIN32)
        if (hFile != INVALID_HANDLE_VALUE && hFile != nullptr) {
            DWORD nWritten = 0;
            WriteFile(hFile, aBuf, (DWORD)nPos, &nWritten, nullptr);
        }
#else
        if (nFd >= 0) {
            size_t nSent = 0;
            while (nSent < nPos) {
                ssize_t nW = write(nFd, aBuf + nSent, nPos - nSent);
                if (nW <= 0) {
                    if (nW < 0 && errno == EINTR) {
                        continue;
                    }
                    break;
                }
                nSent += (size_t)nW;
            }
        }
#endif
        nPos = 0;
    }

    void WriteChar(char c) {
        if (c == '\0') {
            return;
        }
        if (nPos == sizeof(aBuf)) {
            Flush();
        }
        aBuf[nPos++] = c;
    }

    void WriteStr(const char* s) {
        if (!s) {
            return;
        }
        while (*s) {
            WriteChar(*s++);
        }
    }

    void WriteU64Dec(uint64_t nVal) {
        char aTmp[32];
        int nLen = 0;
        do {
            aTmp[nLen++] = (char)('0' + (nVal % 10));
            nVal /= 10;
        } while (nVal > 0);
        while (nLen > 0) {
            WriteChar(aTmp[--nLen]);
        }
    }

    void WriteI64Dec(int64_t nVal) {
        if (nVal < 0) {
            WriteChar('-');
            WriteU64Dec((uint64_t)(-(nVal + 1)) + 1u);
        } else {
            WriteU64Dec((uint64_t)nVal);
        }
    }

    void WriteHexU64(uint64_t nVal) {
        static const char kHex[] = "0123456789abcdef";
        WriteStr("0x");
        char aTmp[16];
        int nLen = 0;
        do {
            aTmp[nLen++] = kHex[nVal & 0xf];
            nVal >>= 4;
        } while (nVal > 0);
        while (nLen > 0) {
            WriteChar(aTmp[--nLen]);
        }
    }

    void WritePtr(const void* p) {
        WriteHexU64((uint64_t)(uintptr_t)p);
    }
};

void WriteMetadataToSink(CrashSink& tSink) {
    tSink.WriteStr("[BUILD]\n");
    tSink.WriteStr("app=");
    tSink.WriteStr(g_tCrash.szApp[0] ? g_tCrash.szApp : D2_APP_NAME);
    tSink.WriteStr("\nversion=");
    tSink.WriteStr(g_tCrash.szVersion[0] ? g_tCrash.szVersion : D2_APP_VERSION);
    tSink.WriteStr("\ncommit=");
    tSink.WriteStr(g_tCrash.szCommit[0] ? g_tCrash.szCommit : D2_SOURCE_COMMIT);
    tSink.WriteStr("\nbuild_type=");
    tSink.WriteStr(g_tCrash.szBuildType[0] ? g_tCrash.szBuildType : "unknown");
    tSink.WriteStr("\nos=");
    tSink.WriteStr(g_tCrash.szOs[0] ? g_tCrash.szOs : POSIX_CrashPlatformName());
    tSink.WriteStr("\narch=");
    tSink.WriteStr(g_tCrash.szArch[0] ? g_tCrash.szArch : "unknown");
    tSink.WriteStr("\nos_release=");
    tSink.WriteStr(g_tCrash.szOsRelease[0] ? g_tCrash.szOsRelease : "unknown");
    tSink.WriteStr("\n[RUNTIME]\n");
    tSink.WriteStr("renderer=");
    tSink.WriteStr(g_tCrash.szRenderer[0] ? g_tCrash.szRenderer : "uninitialized");
    tSink.WriteStr("\nflags=");
    tSink.WriteStr(g_tCrash.szFlags[0] ? g_tCrash.szFlags : "none");
    tSink.WriteStr("\nresolution=");
    tSink.WriteStr(g_tCrash.szResolution[0] ? g_tCrash.szResolution : "0x0");
    tSink.WriteStr("\nscale=");
    tSink.WriteStr(g_tCrash.szScale[0] ? g_tCrash.szScale : "unknown");
    tSink.WriteStr("\n[MPQS]\n");
    tSink.WriteStr("archives=");
    tSink.WriteStr(g_tCrash.szMpqs[0] ? g_tCrash.szMpqs : "none");
    tSink.WriteStr("\nmod_id=");
    tSink.WriteStr(g_tCrash.szModId[0] ? g_tCrash.szModId : "none");
    tSink.WriteChar('\n');
}

bool BuildCrashPath(const char* szDir, const char* szStamp, int nAttempt,
                    char* szFullPath, size_t nFullSize, char* szLeafOut, size_t nLeafSize) {
    if (!szDir || !szDir[0] || !szStamp || !szStamp[0] || !szFullPath || nFullSize < 32) {
        return false;
    }
    char szLeaf[64];
    size_t nLeafPos = 0;
    AppendStr(szLeaf, sizeof(szLeaf), nLeafPos, "crash-");
    AppendStr(szLeaf, sizeof(szLeaf), nLeafPos, szStamp);
    if (nAttempt > 0) {
        AppendStr(szLeaf, sizeof(szLeaf), nLeafPos, "-");
        AppendUInt(szLeaf, sizeof(szLeaf), nLeafPos, (unsigned long long)nAttempt, 1);
    }
    AppendStr(szLeaf, sizeof(szLeaf), nLeafPos, ".log");

    size_t nDirLen = strlen(szDir);
    if (nDirLen + 1 + nLeafPos + 1 > nFullSize) {
        return false;
    }
    size_t nPos = 0;
    AppendStr(szFullPath, nFullSize, nPos, szDir);
    if (nPos > 0 && szFullPath[nPos - 1] != '/' && szFullPath[nPos - 1] != '\\') {
        AppendStr(szFullPath, nFullSize, nPos, "/");
    }
    AppendStr(szFullPath, nFullSize, nPos, szLeaf);
    if (szLeafOut && nLeafSize > 0) {
        CopySanitized(szLeafOut, nLeafSize, szLeaf);
    }
    return true;
}

bool MakeCrashDirs(const std::string& sPath) {
    if (sPath.empty()) {
        return false;
    }
#if defined(_WIN32)
    std::string s = sPath;
    for (char& c : s) {
        if (c == '\\') {
            c = '/';
        }
    }
    for (size_t i = 1; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == '/') {
            if (i == 2 && s[1] == ':') {
                continue;
            }
            std::string sSub = s.substr(0, i);
            if (!CreateDirectoryA(sSub.c_str(), nullptr)) {
                DWORD dwErr = GetLastError();
                if (dwErr != ERROR_ALREADY_EXISTS) {
                    return false;
                }
            }
        }
    }
    DWORD dwAttr = GetFileAttributesA(s.c_str());
    return dwAttr != INVALID_FILE_ATTRIBUTES && (dwAttr & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
           (dwAttr & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
#else
    for (size_t i = 1; i <= sPath.size(); ++i) {
        if (i == sPath.size() || sPath[i] == '/') {
            std::string sSub = sPath.substr(0, i);
            if (mkdir(sSub.c_str(), 0755) != 0 && errno != EEXIST) {
#ifdef __ANDROID__
                if (i == sPath.size()) {
                    return false;
                }
#else
                return false;
#endif
            }
        }
    }
    struct stat tSt;
    return lstat(sPath.c_str(), &tSt) == 0 && S_ISDIR(tSt.st_mode) && !S_ISLNK(tSt.st_mode);
#endif
}

std::string FallbackTempCrashDir() {
#if defined(__ANDROID__) || defined(_WIN32)
    char szWinTmp[MAX_PATH] = "";
    DWORD nLen = ::GetTempPathA((DWORD)sizeof(szWinTmp), szWinTmp);
    std::string s;
    if (nLen > 0 && nLen < sizeof(szWinTmp)) {
        s = Win32Posix::Path_ToPosix(szWinTmp);
    }
    if (s.empty()) {
        s = Win32Posix::SharedDir() + "/tmp";
    }
#else
    const char* szTmp = getenv("TMPDIR");
    std::string s = szTmp && *szTmp ? szTmp : "/tmp";
#endif
    while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) {
        s.pop_back();
    }
    return s + "/Blizzard Error";
}

#if defined(_WIN32)
HANDLE OpenCrashHandleSafe(const char* szDir, const char* szStamp,
                           char* szFullPath, size_t nFullSize, char* szLeafOut, size_t nLeafSize) {
    for (int nAttempt = 0; nAttempt < 100; ++nAttempt) {
        if (!BuildCrashPath(szDir, szStamp, nAttempt, szFullPath, nFullSize, szLeafOut, nLeafSize)) {
            return INVALID_HANDLE_VALUE;
        }
        HANDLE h = CreateFileA(szFullPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                               CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            return h;
        }
        DWORD dwErr = GetLastError();
        if (dwErr != ERROR_FILE_EXISTS && dwErr != ERROR_ALREADY_EXISTS) {
            return INVALID_HANDLE_VALUE;
        }
    }
    return INVALID_HANDLE_VALUE;
}
#else
int OpenCrashFdSafe(const char* szDir, const char* szStamp,
                    char* szFullPath, size_t nFullSize, char* szLeafOut, size_t nLeafSize) {
    int nFlags = O_WRONLY | O_CREAT | O_EXCL;
#ifdef O_NOFOLLOW
    nFlags |= O_NOFOLLOW;
#endif
    for (int nAttempt = 0; nAttempt < 100; ++nAttempt) {
        if (!BuildCrashPath(szDir, szStamp, nAttempt, szFullPath, nFullSize, szLeafOut, nLeafSize)) {
            return -1;
        }
        int nFd = open(szFullPath, nFlags, 0644);
        if (nFd >= 0) {
            return nFd;
        }
        if (errno != EEXIST && errno != ELOOP) {
            return -1;
        }
    }
    return -1;
}
#endif

}  // namespace

const char* POSIX_CrashPlatformName(void) {
#if defined(_WIN32)
    return "Windows";
#elif defined(__APPLE__)
    return "macOS";
#elif defined(__ANDROID__)
    return "Android";
#elif defined(__linux__)
    return "Linux";
#else
    return "POSIX";
#endif
}

void POSIX_CrashInit(void) {
    const char* szEnv = getenv("D2_INSTALL_DIR");
    std::string sBase;
    if (szEnv && *szEnv) {
        sBase = szEnv;
        while (sBase.size() > 1 && (sBase.back() == '/' || sBase.back() == '\\')) {
            sBase.pop_back();
        }
    } else {
        sBase = Win32Posix::SharedDir();
    }
    std::string sDir = sBase + "/logs";
    if (!MakeCrashDirs(sDir)) {
        sDir = FallbackTempCrashDir();
        MakeCrashDirs(sDir);
    }
    CopySanitized(g_tCrash.szLogDir, sizeof(g_tCrash.szLogDir), sDir.c_str());
    CopySanitized(g_tCrash.szApp, sizeof(g_tCrash.szApp), D2_APP_NAME);
    CopySanitized(g_tCrash.szVersion, sizeof(g_tCrash.szVersion), D2_APP_VERSION);
    CopySanitized(g_tCrash.szCommit, sizeof(g_tCrash.szCommit), D2_SOURCE_COMMIT);
#if (defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD) || defined(NDEBUG)
    CopySanitized(g_tCrash.szBuildType, sizeof(g_tCrash.szBuildType), "release");
#else
    CopySanitized(g_tCrash.szBuildType, sizeof(g_tCrash.szBuildType), "debug");
#endif
    CopySanitized(g_tCrash.szOs, sizeof(g_tCrash.szOs), POSIX_CrashPlatformName());
#if defined(__x86_64__) || defined(_M_X64)
    CopySanitized(g_tCrash.szArch, sizeof(g_tCrash.szArch), "x86_64");
#elif defined(__aarch64__) || defined(_M_ARM64)
    CopySanitized(g_tCrash.szArch, sizeof(g_tCrash.szArch), "arm64");
#elif defined(__i386__) || defined(_M_IX86)
    CopySanitized(g_tCrash.szArch, sizeof(g_tCrash.szArch), "x86");
#else
    CopySanitized(g_tCrash.szArch, sizeof(g_tCrash.szArch), "unknown");
#endif
    CopySanitized(g_tCrash.szOsRelease, sizeof(g_tCrash.szOsRelease), POSIX_GetSystemRelease());
    if (!g_tCrash.szModId[0]) {
        const std::string& sMod = Win32Posix::ModId();
        if (!sMod.empty()) {
            CopySanitized(g_tCrash.szModId, sizeof(g_tCrash.szModId), sMod.c_str());
        }
    }
    g_tCrash.nInitialized.store(1, std::memory_order_release);
}

void POSIX_CrashSetRenderer(const char* szRenderer, const char* szFlags, int nWidth, int nHeight, const char* szScale) {
    if (!g_tCrash.nInitialized.load(std::memory_order_acquire)) {
        POSIX_CrashInit();
    }
    CopySanitized(g_tCrash.szRenderer, sizeof(g_tCrash.szRenderer), szRenderer ? szRenderer : "unknown");
    CopySanitized(g_tCrash.szFlags, sizeof(g_tCrash.szFlags), szFlags ? szFlags : "none");
    char szRes[32];
    size_t nPos = 0;
    AppendUInt(szRes, sizeof(szRes), nPos, (unsigned long long)(nWidth > 0 ? nWidth : 0), 1);
    AppendStr(szRes, sizeof(szRes), nPos, "x");
    AppendUInt(szRes, sizeof(szRes), nPos, (unsigned long long)(nHeight > 0 ? nHeight : 0), 1);
    CopySanitized(g_tCrash.szResolution, sizeof(g_tCrash.szResolution), szRes);
    CopySanitized(g_tCrash.szScale, sizeof(g_tCrash.szScale), szScale ? szScale : "unknown");
}

void POSIX_CrashSetMpqs(const char* szSummary, const char* szModId) {
    if (!g_tCrash.nInitialized.load(std::memory_order_acquire)) {
        POSIX_CrashInit();
    }
    CopySanitized(g_tCrash.szMpqs, sizeof(g_tCrash.szMpqs), szSummary ? szSummary : "none");
    if (szModId) {
        CopySanitized(g_tCrash.szModId, sizeof(g_tCrash.szModId), szModId);
    } else if (!g_tCrash.szModId[0]) {
        const std::string& sMod = Win32Posix::ModId();
        if (!sMod.empty()) {
            CopySanitized(g_tCrash.szModId, sizeof(g_tCrash.szModId), sMod.c_str());
        }
    }
}

int POSIX_CrashOpenReportFile(char* szPathOut, size_t nPathOutSize, char* szDirOut, size_t nDirOutSize) {
    if (!g_tCrash.nInitialized.load(std::memory_order_acquire)) {
        POSIX_CrashInit();
    }
    if (szDirOut && nDirOutSize > 0) {
        CopySanitized(szDirOut, nDirOutSize, g_tCrash.szLogDir);
    }
    char szStamp[20];
    GetUtcStampSafe(szStamp);
    char szPath[1024];
    char szLeaf[64];
#if defined(_WIN32)
    HANDLE h = OpenCrashHandleSafe(g_tCrash.szLogDir, szStamp, szPath, sizeof(szPath), szLeaf, sizeof(szLeaf));
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    int nFd = _open_osfhandle((intptr_t)h, _O_WRONLY);
    if (nFd < 0) {
        CloseHandle(h);
        return -1;
    }
#else
    int nFd = OpenCrashFdSafe(g_tCrash.szLogDir, szStamp, szPath, sizeof(szPath), szLeaf, sizeof(szLeaf));
    if (nFd < 0) {
        return -1;
    }
#endif
    if (szPathOut && nPathOutSize > 0) {
        CopySanitized(szPathOut, nPathOutSize, szPath);
    }
    return nFd;
}

size_t POSIX_CrashFormatMetadata(char* szBuf, size_t nBufSize) {
    if (!szBuf || nBufSize == 0) {
        return 0;
    }
    if (!g_tCrash.nInitialized.load(std::memory_order_acquire)) {
        POSIX_CrashInit();
    }
    CrashSink tSink;
    tSink.pMem = szBuf;
    tSink.nMemCap = nBufSize;
    WriteMetadataToSink(tSink);
    tSink.Flush();
    return tSink.nMemPos;
}

int POSIX_CrashConsumeHaltWritten(void) {
    return g_tCrash.nHaltWritten.exchange(0, std::memory_order_acq_rel);
}

#if defined(_WIN32)

// ---- the shell ----

namespace {

bool OpenPage(const char* sz) {
#if D2_WIN32POSIX_HEADLESS
    (void)sz;
    return false;
#else
    return sz && (_strnicmp(sz, "https://", 8) == 0 || _strnicmp(sz, "http://", 7) == 0) && SDL_OpenURL(sz);
#endif
}

}  // namespace

HINSTANCE ShellExecuteA(HWND, LPCSTR lpOperation, LPCSTR lpFile, LPCSTR, LPCSTR, INT) {
    const bool bOpen = !lpOperation || !*lpOperation || _stricmp(lpOperation, "open") == 0;
    const intptr_t nResult = !lpFile || !*lpFile ? SE_ERR_FNF : bOpen && OpenPage(lpFile) ? 33 : SE_ERR_NOASSOC;
    return (HINSTANCE)nResult;
}

int STORM_LaunchURL(char* szURL) {
    return OpenPage(szURL);
}

HRESULT SHGetFolderPathA(HWND, int nFolder, HANDLE, DWORD, LPSTR pszPath) {
    if (!pszPath) {
        return E_FAIL;
    }
    *pszPath = '\0';
    const int n = nFolder & 0xff;
    const std::string s = Path_ToWindows(SharedDir());
    if ((n != CSIDL_APPDATA && n != CSIDL_LOCAL_APPDATA && n != CSIDL_COMMON_APPDATA && n != CSIDL_PERSONAL) || s.size() >= MAX_PATH) {
        return E_FAIL;
    }
    memcpy(pszPath, s.c_str(), s.size() + 1);
    return S_OK;
}

// ---- the crash path ----

namespace {

POSIX_CRASHPROC g_pfnCrash = nullptr;
std::atomic<int> g_nCrashing{0};

void WriteFrame(POSIX_LINEPROC pfnLine, void* pContext, DWORD64 nAddress) {
    char szLine[MAX_PATH * 3 + 64];
    wchar_t aPath[MAX_PATH] = L"";
    HMODULE hModule = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(nAddress), &hModule)) {
        GetModuleFileNameW(hModule, aPath, MAX_PATH - 1);
        const wchar_t* pLeaf = wcsrchr(aPath, L'\\');
        snprintf(szLine, sizeof(szLine), "%s+0x%llx [%p]", WindowsFiles::Utf8(pLeaf ? pLeaf + 1 : aPath).c_str(),
                 static_cast<unsigned long long>(nAddress - reinterpret_cast<uintptr_t>(hModule)), reinterpret_cast<void*>(nAddress));
    } else {
        snprintf(szLine, sizeof(szLine), "%p", reinterpret_cast<void*>(nAddress));
    }
    pfnLine(pContext, szLine);
}

void WalkStack(CONTEXT t, POSIX_LINEPROC pfnLine, void* pContext, int nSkip) {
    ULONG_PTR nLow, nHigh;
    GetCurrentThreadStackLimits(&nLow, &nHigh);
    for (int i = 0; i < 64 && t.Rip; i++) {
        if (i >= nSkip) {
            WriteFrame(pfnLine, pContext, t.Rip);
        }
        if (t.Rsp < nLow || t.Rsp + 8 > nHigh) {
            return;
        }
        DWORD64 nBase, nFrame;
        void* pHandler;
        if (PRUNTIME_FUNCTION p = RtlLookupFunctionEntry(t.Rip, &nBase, nullptr)) {
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, nBase, t.Rip, p, &t, &pHandler, &nFrame, nullptr);
        } else {
            t.Rip = *reinterpret_cast<DWORD64*>(t.Rsp);
            t.Rsp += 8;
        }
    }
}

void WriteFrameSafe(CrashSink& tSink, DWORD64 nAddress) {
    wchar_t aPath[MAX_PATH] = L"";
    HMODULE hModule = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(nAddress), &hModule)) {
        GetModuleFileNameW(hModule, aPath, MAX_PATH - 1);
        const wchar_t* pLeaf = wcsrchr(aPath, L'\\');
        const wchar_t* pSrc = pLeaf ? pLeaf + 1 : aPath;
        char szMod[MAX_PATH];
        size_t i = 0;
        for (; pSrc[i] && i + 1 < sizeof(szMod); ++i) {
            szMod[i] = (pSrc[i] >= 0x20 && pSrc[i] < 0x7f) ? (char)pSrc[i] : '?';
        }
        szMod[i] = '\0';
        tSink.WriteStr("  ");
        tSink.WriteStr(szMod);
        tSink.WriteChar('+');
        tSink.WriteHexU64((uint64_t)(nAddress - reinterpret_cast<uintptr_t>(hModule)));
        tSink.WriteStr(" [");
        tSink.WriteHexU64((uint64_t)nAddress);
        tSink.WriteStr("]\n");
    } else {
        tSink.WriteStr("  ");
        tSink.WriteHexU64((uint64_t)nAddress);
        tSink.WriteChar('\n');
    }
}

void WalkStackSafe(CONTEXT t, CrashSink& tSink, int nSkip) {
    ULONG_PTR nLow, nHigh;
    GetCurrentThreadStackLimits(&nLow, &nHigh);
    for (int i = 0; i < 64 && t.Rip; i++) {
        if (i >= nSkip) {
            WriteFrameSafe(tSink, t.Rip);
        }
        if (t.Rsp < nLow || t.Rsp + 8 > nHigh) {
            return;
        }
        DWORD64 nBase, nFrame;
        void* pHandler;
        if (PRUNTIME_FUNCTION p = RtlLookupFunctionEntry(t.Rip, &nBase, nullptr)) {
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, nBase, t.Rip, p, &t, &pHandler, &nFrame, nullptr);
        } else {
            t.Rip = *reinterpret_cast<DWORD64*>(t.Rsp);
            t.Rsp += 8;
        }
    }
}

void Report(int nSignal, void* pAddress, const CONTEXT& t) {
    if (g_nCrashing.exchange(1) != 0) {
        return;
    }
    char szStamp[20];
    GetUtcStampSafe(szStamp);
    char szPath[1024];
    char szLeaf[64];
    szLeaf[0] = '\0';
    HANDLE hFile = OpenCrashHandleSafe(g_tCrash.szLogDir, szStamp, szPath, sizeof(szPath), szLeaf, sizeof(szLeaf));
    if (hFile != INVALID_HANDLE_VALUE) {
        CrashSink tSink;
        tSink.hFile = hFile;
        tSink.WriteStr("[CRASH] kind=SEH signal=");
        tSink.WriteI64Dec(nSignal);
        tSink.WriteStr(" address=");
        tSink.WritePtr(pAddress);
        tSink.WriteStr(" pc=");
        tSink.WriteHexU64((uint64_t)t.Rip);
        tSink.WriteStr(" utc=");
        tSink.WriteStr(szStamp);
        tSink.WriteChar('\n');
        WriteMetadataToSink(tSink);
        tSink.WriteStr("[STACK]\n");
        WalkStackSafe(t, tSink, 0);
        tSink.Flush();
        CloseHandle(hFile);
    }
    CrashSink tErr;
    tErr.hFile = GetStdHandle(STD_ERROR_HANDLE);
    tErr.WriteStr("[CRASH] signal ");
    tErr.WriteI64Dec(nSignal);
    tErr.WriteStr(" at ");
    tErr.WritePtr(pAddress);
    tErr.WriteStr(" pc ");
    tErr.WriteHexU64((uint64_t)t.Rip);
    if (szLeaf[0]) {
        tErr.WriteStr(" -> logs/");
        tErr.WriteStr(szLeaf);
    }
    tErr.WriteChar('\n');
    tErr.Flush();
    if (g_pfnCrash) {
        g_pfnCrash(nSignal, pAddress);
    }
}

LONG WINAPI OnException(EXCEPTION_POINTERS* p) {
    const EXCEPTION_RECORD& t = *p->ExceptionRecord;
    int nSignal = SIGSEGV;
    switch (t.ExceptionCode) {
        case EXCEPTION_ILLEGAL_INSTRUCTION:
        case EXCEPTION_PRIV_INSTRUCTION: nSignal = SIGILL; break;
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
        case EXCEPTION_INT_OVERFLOW:
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:
        case EXCEPTION_FLT_INVALID_OPERATION:
        case EXCEPTION_FLT_OVERFLOW: nSignal = SIGFPE; break;
        default: break;
    }
    const bool bData = t.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && t.NumberParameters >= 2;
    Report(nSignal, bData ? reinterpret_cast<void*>(t.ExceptionInformation[1]) : t.ExceptionAddress, *p->ContextRecord);
    return EXCEPTION_CONTINUE_SEARCH;
}

void OnAbort(int) {
    CONTEXT t;
    RtlCaptureContext(&t);
    Report(SIGABRT, nullptr, t);
}

void OnInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
    abort();
}

struct Version {
    DWORD nMajor = 0, nMinor = 0, nBuild = 0;
};

Version SystemVersion() {
    using GetVersion = LONG(NTAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW t = {};
    t.dwOSVersionInfoSize = sizeof(t);
    const auto pfn = reinterpret_cast<GetVersion>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
    Version tVersion;
    if (pfn && pfn(&t) == 0) {
        tVersion.nMajor = t.dwMajorVersion;
        tVersion.nMinor = t.dwMinorVersion;
        tVersion.nBuild = t.dwBuildNumber;
    }
    return tVersion;
}

}  // namespace

float POSIX_GetSystemVersion(void) {
    const Version t = SystemVersion();
    return (float)t.nMajor + (float)t.nMinor / 10.0f;
}

const char* POSIX_GetSystemRelease(void) {
    static const std::string s_s = [] {
        const Version t = SystemVersion();
        return t.nMajor ? std::to_string(t.nMajor) + "." + std::to_string(t.nMinor) + "." + std::to_string(t.nBuild) : std::string("unknown");
    }();
    return s_s.c_str();
}

void POSIX_SetCrashHandler(POSIX_CRASHPROC pfnCrash) {
    POSIX_CrashInit();
    g_pfnCrash = pfnCrash;
    ULONG nRoom = 256 * 1024;
    SetThreadStackGuarantee(&nRoom);
    SetUnhandledExceptionFilter(OnException);
    signal(SIGABRT, OnAbort);
    _set_invalid_parameter_handler(OnInvalidParameter);
}

__attribute__((noinline)) void POSIX_WriteBacktrace(POSIX_LINEPROC pfnLine, void* pContext, int nSkipFrames) {
    CONTEXT t;
    RtlCaptureContext(&t);
    WalkStack(t, pfnLine, pContext, 1 + (nSkipFrames > 0 ? nSkipFrames : 0));
}

extern "C" void D2CRASH_ReportHalt(int nLine, void* nAddress) {
    if (!g_tCrash.nInitialized.load(std::memory_order_acquire)) {
        POSIX_CrashInit();
    }
    char szStamp[20];
    GetUtcStampSafe(szStamp);
    char szPath[1024];
    char szLeaf[64];
    szLeaf[0] = '\0';
    CONTEXT t;
    RtlCaptureContext(&t);
    HANDLE hFile = OpenCrashHandleSafe(g_tCrash.szLogDir, szStamp, szPath, sizeof(szPath), szLeaf, sizeof(szLeaf));
    if (hFile != INVALID_HANDLE_VALUE) {
        CrashSink tSink;
        tSink.hFile = hFile;
        tSink.WriteStr("[HALT] kind=HALT line=");
        tSink.WriteI64Dec(nLine);
        tSink.WriteStr(" call_site=");
        tSink.WritePtr(nAddress);
        tSink.WriteStr(" utc=");
        tSink.WriteStr(szStamp);
        tSink.WriteChar('\n');
        WriteMetadataToSink(tSink);
        tSink.WriteStr("[STACK]\n");
        WalkStackSafe(t, tSink, 1);
        tSink.Flush();
        CloseHandle(hFile);
        g_tCrash.nHaltWritten.store(1, std::memory_order_release);
    }
    CrashSink tErr;
    tErr.hFile = GetStdHandle(STD_ERROR_HANDLE);
    tErr.WriteStr("[HALT] line ");
    tErr.WriteI64Dec(nLine);
    tErr.WriteStr(", call site ");
    tErr.WritePtr(nAddress);
    if (szLeaf[0]) {
        tErr.WriteStr(" -> logs/");
        tErr.WriteStr(szLeaf);
    }
    tErr.WriteChar('\n');
    tErr.Flush();
}

#else

namespace {

constexpr intptr_t SE_ERR_FNF_VALUE = 2;
constexpr intptr_t SE_ERR_NOASSOC_VALUE = 31;
constexpr intptr_t SHELL_SUCCESS_VALUE = 33;

bool IsUrl(const char* sz) {
    const char* szColon = strchr(sz, ':');
    if (!szColon || szColon == sz) {
        return false;
    }
    for (const char* p = sz; p < szColon; ++p) {
        if (!(isalnum((unsigned char)*p) || *p == '+' || *p == '-' || *p == '.')) {
            return false;
        }
    }
    return szColon - sz > 1;
}

bool Spawn(const std::vector<std::string>& aArgs, const std::string& sDir) {
#if defined(__ANDROID__)
    (void)aArgs;
    (void)sDir;
    return false;
#else
    std::vector<char*> aArgv;
    for (const std::string& s : aArgs) {
        aArgv.push_back(const_cast<char*>(s.c_str()));
    }
    aArgv.push_back(nullptr);
    posix_spawn_file_actions_t tActions;
    posix_spawn_file_actions_init(&tActions);
    if (!sDir.empty()) {
        posix_spawn_file_actions_addchdir_np(&tActions, sDir.c_str());
    }
    pid_t nPid = 0;
    int nError = posix_spawnp(&nPid, aArgv[0], &tActions, nullptr, aArgv.data(), environ);
    posix_spawn_file_actions_destroy(&tActions);
    if (nError != 0) {
        return false;
    }
    std::thread([nPid] {
        int nStatus = 0;
        while (waitpid(nPid, &nStatus, 0) < 0 && errno == EINTR) {
        }
    }).detach();
    return true;
#endif
}

}  // namespace

// ---- the shell ----

HINSTANCE ShellExecuteA(HWND hwnd, LPCSTR lpOperation, LPCSTR lpFile, LPCSTR lpParameters, LPCSTR lpDirectory,
                        INT nShowCmd) {
    (void)hwnd;
    (void)nShowCmd;
    if (lpOperation && *lpOperation && strcasecmp(lpOperation, "open") != 0) {
        return (HINSTANCE)SE_ERR_NOASSOC_VALUE;
    }
    if (!lpFile || !*lpFile) {
        return (HINSTANCE)SE_ERR_FNF_VALUE;
    }
    if (IsUrl(lpFile)) {
#if D2_WIN32POSIX_HEADLESS
        return (HINSTANCE)SE_ERR_NOASSOC_VALUE;
#else
        return (HINSTANCE)(SDL_OpenURL(lpFile) ? SHELL_SUCCESS_VALUE : SE_ERR_NOASSOC_VALUE);
#endif
    }
    std::string sDir = lpDirectory && *lpDirectory ? Path_ToPosix(lpDirectory) : std::string();
    std::string sPath = Path_ToPosix(lpFile);
    struct stat tStat;
    if (stat(sPath.c_str(), &tStat) != 0) {
        return (HINSTANCE)SE_ERR_FNF_VALUE;
    }
    std::vector<std::string> aArgs;
    if (S_ISREG(tStat.st_mode) && access(sPath.c_str(), X_OK) == 0) {
        aArgs.push_back(sPath);
        for (const char* p = lpParameters ? lpParameters : ""; *p;) {
            while (*p == ' ') {
                ++p;
            }
            const char* pEnd = p;
            while (*pEnd && *pEnd != ' ') {
                ++pEnd;
            }
            if (pEnd != p) {
                aArgs.emplace_back(p, pEnd);
            }
            p = pEnd;
        }
    } else {
#if defined(__APPLE__)
        aArgs = {"/usr/bin/open", sPath};
#else
        aArgs = {"xdg-open", sPath};
#endif
    }
    return (HINSTANCE)(Spawn(aArgs, sDir) ? SHELL_SUCCESS_VALUE : SE_ERR_NOASSOC_VALUE);
}

int STORM_LaunchURL(char* szURL) {
#if D2_WIN32POSIX_HEADLESS
    (void)szURL;
    return 0;
#else
    return szURL && *szURL && SDL_OpenURL(szURL);
#endif
}

HRESULT SHGetFolderPathA(HWND hwnd, int nFolder, HANDLE hToken, DWORD dwFlags, LPSTR pszPath) {
    (void)hwnd;
    (void)hToken;
    (void)dwFlags;
    constexpr HRESULT E_FAIL_VALUE = (HRESULT)0x80004005u;
    std::string sDir;
    switch (nFolder & 0xff) {
        case 0x1a:
        case 0x1c:
        case 0x23:
            sDir = AppSupportDir();
            break;
        case 0x05:
            sDir = HomeDir() + "/Documents";
            break;
        default:
            if (pszPath) {
                *pszPath = '\0';
            }
            return E_FAIL_VALUE;
    }
    mkdir(sDir.c_str(), 0755);
    std::string sWin = Path_ToWindows(sDir);
    if (!pszPath || sWin.size() >= MAX_PATH) {
        return E_FAIL_VALUE;
    }
    memcpy(pszPath, sWin.c_str(), sWin.size() + 1);
    return 0;
}

// ---- the crash path ----

namespace {

#if !defined(__ANDROID__)
POSIX_CRASHPROC g_pfnCrash = nullptr;
std::atomic<int> g_nCrashing{0};
alignas(16) char g_aAltStack[256 * 1024];

void* FaultPc(void* pContext) {
#if defined(__APPLE__) && defined(__aarch64__)
    return pContext ? (void*)((ucontext_t*)pContext)->uc_mcontext->__ss.__pc : nullptr;
#elif defined(__APPLE__) && defined(__x86_64__)
    return pContext ? (void*)((ucontext_t*)pContext)->uc_mcontext->__ss.__rip : nullptr;
#elif defined(__linux__) && defined(__aarch64__)
    return pContext ? (void*)((ucontext_t*)pContext)->uc_mcontext.pc : nullptr;
#elif defined(__linux__) && defined(__x86_64__)
    return pContext ? (void*)((ucontext_t*)pContext)->uc_mcontext.gregs[REG_RIP] : nullptr;
#else
    (void)pContext;
    return nullptr;
#endif
}

void WriteBacktraceToFdSafe(int nFd, void* pFaultPc) {
    CrashSink tSink;
    tSink.nFd = nFd;
    if (pFaultPc) {
        tSink.WriteStr("fault_pc ");
        tSink.WritePtr(pFaultPc);
        tSink.WriteChar('\n');
        tSink.Flush();
    }
    void* aFrames[64];
    int nFrames = backtrace(aFrames, (int)(sizeof(aFrames) / sizeof(aFrames[0])));
    if (nFrames > 0) {
        backtrace_symbols_fd(aFrames, nFrames, nFd);
    } else {
        tSink.WriteStr("(no frames)\n");
        tSink.Flush();
    }
}

void OnFatalSignal(int nSignal, siginfo_t* pInfo, void* pContext) {
    if (g_nCrashing.exchange(1) == 0) {
        void* pAddr = pInfo ? pInfo->si_addr : nullptr;
        void* pPc = FaultPc(pContext);
        char szStamp[20];
        GetUtcStampSafe(szStamp);
        char szPath[1024];
        char szLeaf[64];
        szLeaf[0] = '\0';
        int nFd = OpenCrashFdSafe(g_tCrash.szLogDir, szStamp, szPath, sizeof(szPath), szLeaf, sizeof(szLeaf));
        if (nFd >= 0) {
            CrashSink tSink;
            tSink.nFd = nFd;
            tSink.WriteStr("[CRASH] kind=SIGNAL signal=");
            tSink.WriteI64Dec(nSignal);
            tSink.WriteStr(" address=");
            tSink.WritePtr(pAddr);
            tSink.WriteStr(" pc=");
            tSink.WritePtr(pPc);
            tSink.WriteStr(" utc=");
            tSink.WriteStr(szStamp);
            tSink.WriteChar('\n');
            WriteMetadataToSink(tSink);
            tSink.WriteStr("[STACK]\n");
            tSink.Flush();
            WriteBacktraceToFdSafe(nFd, pPc);
            close(nFd);
        }
        CrashSink tErr;
        tErr.nFd = STDERR_FILENO;
        tErr.WriteStr("[CRASH] signal ");
        tErr.WriteI64Dec(nSignal);
        tErr.WriteStr(" at ");
        tErr.WritePtr(pAddr);
        tErr.WriteStr(" pc ");
        tErr.WritePtr(pPc);
        if (szLeaf[0]) {
            tErr.WriteStr(" -> logs/");
            tErr.WriteStr(szLeaf);
        }
        tErr.WriteChar('\n');
        tErr.Flush();
        if (g_pfnCrash) {
            g_pfnCrash(nSignal, pAddr);
        }
    }
    signal(nSignal, SIG_DFL);
    sigset_t tUnblock;
    sigemptyset(&tUnblock);
    sigaddset(&tUnblock, nSignal);
    sigprocmask(SIG_UNBLOCK, &tUnblock, nullptr);
    raise(nSignal);
    _exit(128 + nSignal);
}
#else
struct UnwindState {
    void** pCurrent;
    void** pEnd;
};

_Unwind_Reason_Code UnwindFrame(struct _Unwind_Context* pCtx, void* pArg) {
    auto* pState = (UnwindState*)pArg;
    uintptr_t nPc = _Unwind_GetIP(pCtx);
    if (nPc) {
        if (pState->pCurrent == pState->pEnd) {
            return _URC_END_OF_STACK;
        }
        *pState->pCurrent++ = (void*)nPc;
    }
    return _URC_NO_REASON;
}
#endif

}  // namespace

float POSIX_GetSystemVersion(void) {
#if defined(__APPLE__)
    char szVersion[32] = "";
    size_t nSize = sizeof(szVersion);
    if (sysctlbyname("kern.osproductversion", szVersion, &nSize, nullptr, 0) != 0) {
        return 0.0f;
    }
#else
    struct utsname tName;
    if (uname(&tName) != 0) {
        return 0.0f;
    }
    const char* szVersion = tName.release;
#endif
    int nMajor = 0, nMinor = 0;
    sscanf(szVersion, "%d.%d", &nMajor, &nMinor);
    return (float)nMajor + (float)nMinor / (nMinor >= 10 ? 100.0f : 10.0f);
}

const char* POSIX_GetSystemRelease(void) {
    static char s_szRelease[sizeof(((struct utsname*)nullptr)->release)] = "";
    if (!s_szRelease[0]) {
        struct utsname tName;
        snprintf(s_szRelease, sizeof(s_szRelease), "%s", uname(&tName) == 0 ? tName.release : "unknown");
    }
    return s_szRelease;
}

void POSIX_SetCrashHandler(POSIX_CRASHPROC pfnCrash) {
    POSIX_CrashInit();
#if defined(__ANDROID__)
    (void)pfnCrash;
#else
    g_pfnCrash = pfnCrash;
    stack_t tStack;
    memset(&tStack, 0, sizeof(tStack));
    tStack.ss_sp = g_aAltStack;
    tStack.ss_size = sizeof(g_aAltStack);
    sigaltstack(&tStack, nullptr);
    struct sigaction tAction;
    memset(&tAction, 0, sizeof(tAction));
    tAction.sa_sigaction = OnFatalSignal;
    tAction.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
    sigemptyset(&tAction.sa_mask);
    for (int nSignal : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) {
        sigaction(nSignal, &tAction, nullptr);
    }
#endif
}

void POSIX_WriteBacktrace(POSIX_LINEPROC pfnLine, void* pContext, int nSkipFrames) {
#if defined(__ANDROID__)
    void* aFrames[64];
    UnwindState tState = {aFrames, aFrames + (sizeof(aFrames) / sizeof(aFrames[0]))};
    _Unwind_Backtrace(UnwindFrame, &tState);
    int nFrames = (int)(tState.pCurrent - aFrames);
    for (int i = 1 + (nSkipFrames > 0 ? nSkipFrames : 0); i < nFrames; ++i) {
        char szLine[512];
        Dl_info tInfo{};
        uintptr_t nAddr = (uintptr_t)aFrames[i];
        if (dladdr(aFrames[i], &tInfo)) {
            const char* szMod = tInfo.dli_fname ? tInfo.dli_fname : "?";
            if (tInfo.dli_sname) {
                snprintf(szLine, sizeof(szLine), "%s(%s+0x%lx) [%p]", szMod, tInfo.dli_sname,
                         (unsigned long)(nAddr - (uintptr_t)tInfo.dli_saddr), aFrames[i]);
            } else if (tInfo.dli_fbase) {
                snprintf(szLine, sizeof(szLine), "%s(+0x%lx) [%p]", szMod,
                         (unsigned long)(nAddr - (uintptr_t)tInfo.dli_fbase), aFrames[i]);
            } else {
                snprintf(szLine, sizeof(szLine), "%s [%p]", szMod, aFrames[i]);
            }
        } else {
            snprintf(szLine, sizeof(szLine), "%p", aFrames[i]);
        }
        pfnLine(pContext, szLine);
    }
#else
    void* aFrames[64];
    int nFrames = backtrace(aFrames, (int)(sizeof(aFrames) / sizeof(aFrames[0])));
    char** pszSymbols = backtrace_symbols(aFrames, nFrames);
    for (int i = 1 + (nSkipFrames > 0 ? nSkipFrames : 0); i < nFrames; ++i) {
        char szFallback[32];
        if (!pszSymbols) {
            snprintf(szFallback, sizeof(szFallback), "%p", aFrames[i]);
        }
        pfnLine(pContext, pszSymbols ? pszSymbols[i] : szFallback);
    }
    free(pszSymbols);
#endif
}

extern "C" void D2CRASH_ReportHalt(int nLine, void* nAddress) {
    if (!g_tCrash.nInitialized.load(std::memory_order_acquire)) {
        POSIX_CrashInit();
    }
    char szStamp[20];
    GetUtcStampSafe(szStamp);
    char szPath[1024];
    char szLeaf[64];
    szLeaf[0] = '\0';
    int nFd = OpenCrashFdSafe(g_tCrash.szLogDir, szStamp, szPath, sizeof(szPath), szLeaf, sizeof(szLeaf));
    if (nFd >= 0) {
        CrashSink tSink;
        tSink.nFd = nFd;
        tSink.WriteStr("[HALT] kind=HALT line=");
        tSink.WriteI64Dec(nLine);
        tSink.WriteStr(" call_site=");
        tSink.WritePtr(nAddress);
        tSink.WriteStr(" utc=");
        tSink.WriteStr(szStamp);
        tSink.WriteChar('\n');
        WriteMetadataToSink(tSink);
        tSink.WriteStr("[STACK]\n");
        tSink.Flush();
#if defined(__ANDROID__)
        void* aFrames[64];
        UnwindState tState = {aFrames, aFrames + (sizeof(aFrames) / sizeof(aFrames[0]))};
        _Unwind_Backtrace(UnwindFrame, &tState);
        int nFrames = (int)(tState.pCurrent - aFrames);
        for (int i = 1; i < nFrames; ++i) {
            tSink.WritePtr(aFrames[i]);
            tSink.WriteChar('\n');
        }
        tSink.Flush();
#else
        WriteBacktraceToFdSafe(nFd, nullptr);
#endif
        close(nFd);
        g_tCrash.nHaltWritten.store(1, std::memory_order_release);
    }
    CrashSink tErr;
    tErr.nFd = STDERR_FILENO;
    tErr.WriteStr("[HALT] line ");
    tErr.WriteI64Dec(nLine);
    tErr.WriteStr(", call site ");
    tErr.WritePtr(nAddress);
    if (szLeaf[0]) {
        tErr.WriteStr(" -> logs/");
        tErr.WriteStr(szLeaf);
    }
    tErr.WriteChar('\n');
    tErr.Flush();
}

#endif  // _WIN32

#endif  // D2_BACKEND_POSIX
