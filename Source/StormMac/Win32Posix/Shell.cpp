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

struct CrashMetaSnapshot {
    char szLogDir[1024];
#if defined(_WIN32)
    wchar_t szLogDirW[1024];
    uintptr_t nMainModBase;
    size_t nMainModSize;
    char szMainModName[260];
#endif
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
};

constexpr uint32_t kCrashMetaPoolSize = 64;
CrashMetaSnapshot g_aMetaPool[kCrashMetaPoolSize];
std::atomic<uint32_t> g_nMetaPoolNext{0};
std::atomic<const CrashMetaSnapshot*> g_pMetaSnapshot{nullptr};
std::atomic<int> g_nHaltWritten{0};
std::mutex g_tMetaWriteLock;
#if defined(_WIN32)
struct NtUnicodeString {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
};
struct NtObjectAttributes {
    ULONG Length;
    HANDLE RootDirectory;
    NtUnicodeString* ObjectName;
    ULONG Attributes;
    PVOID SecurityDescriptor;
    PVOID SecurityQualityOfService;
};
struct NtIoStatusBlock {
    union {
        LONG Status;
        PVOID Pointer;
    };
    ULONG_PTR Information;
};
using PfnNtCreateFile = LONG(NTAPI*)(PHANDLE, ACCESS_MASK, NtObjectAttributes*, NtIoStatusBlock*, PLARGE_INTEGER,
                                     ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
std::atomic<HANDLE> g_hCrashDir{INVALID_HANDLE_VALUE};
std::atomic<PfnNtCreateFile> g_pfnNtCreateFile{nullptr};
#else
std::atomic<int> g_nCrashDirFd{-1};
#endif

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

const char* BasenameOfPath(const char* szPath) {
    if (!szPath) {
        return "?";
    }
    const char* pLast = nullptr;
    for (const char* p = szPath; *p; ++p) {
        if (*p == '/' || *p == '\\') {
            pLast = p;
        }
    }
    return (pLast && pLast[1]) ? (pLast + 1) : szPath;
}

// Strips directory prefixes from the module path before '(' or '[' (so paths with spaces never leak fragments).
void SanitizeFrameLine(const char* szIn, char* szOut, size_t nOutSize) {
    if (!szOut || nOutSize == 0) {
        return;
    }
    if (!szIn) {
        szOut[0] = '\0';
        return;
    }
    const char* pDelim = szIn;
    while (*pDelim && *pDelim != '(' && *pDelim != '[') {
        ++pDelim;
    }
    const char* pLastSlash = nullptr;
    for (const char* p = szIn; p < pDelim; ++p) {
        if (*p == '/' || *p == '\\') {
            pLastSlash = p;
        }
    }
    const char* pStart = pLastSlash ? (pLastSlash + 1) : szIn;
    size_t nOut = 0;
    for (const char* p = pStart; p < pDelim && nOut + 1 < nOutSize; ++p) {
        char c = *p;
        if (c != '\r' && c != '\n' && c != '/' && c != '\\') {
            szOut[nOut++] = c;
        }
    }
    for (const char* p = pDelim; *p && nOut + 1 < nOutSize; ++p) {
        char c = *p;
        if (c == '\r' || c == '\n') {
            continue;
        }
        if (c == '/' || c == '\\') {
            szOut[nOut++] = '_';
        } else {
            szOut[nOut++] = c;
        }
    }
    szOut[nOut] = '\0';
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

void WriteMetadataToSink(CrashSink& tSink, const CrashMetaSnapshot* pMeta) {
    tSink.WriteStr("[BUILD]\n");
    tSink.WriteStr("app=");
    tSink.WriteStr((pMeta && pMeta->szApp[0]) ? pMeta->szApp : D2_APP_NAME);
    tSink.WriteStr("\nversion=");
    tSink.WriteStr((pMeta && pMeta->szVersion[0]) ? pMeta->szVersion : D2_APP_VERSION);
    tSink.WriteStr("\ncommit=");
    tSink.WriteStr((pMeta && pMeta->szCommit[0]) ? pMeta->szCommit : D2_SOURCE_COMMIT);
    tSink.WriteStr("\nbuild_type=");
    tSink.WriteStr((pMeta && pMeta->szBuildType[0]) ? pMeta->szBuildType : "unknown");
    tSink.WriteStr("\nos=");
    tSink.WriteStr((pMeta && pMeta->szOs[0]) ? pMeta->szOs : POSIX_CrashPlatformName());
    tSink.WriteStr("\narch=");
    tSink.WriteStr((pMeta && pMeta->szArch[0]) ? pMeta->szArch : "unknown");
    tSink.WriteStr("\nos_release=");
    tSink.WriteStr((pMeta && pMeta->szOsRelease[0]) ? pMeta->szOsRelease : "unknown");
    tSink.WriteStr("\n[RUNTIME]\n");
    tSink.WriteStr("renderer=");
    tSink.WriteStr((pMeta && pMeta->szRenderer[0]) ? pMeta->szRenderer : "uninitialized");
    tSink.WriteStr("\nflags=");
    tSink.WriteStr((pMeta && pMeta->szFlags[0]) ? pMeta->szFlags : "none");
    tSink.WriteStr("\nresolution=");
    tSink.WriteStr((pMeta && pMeta->szResolution[0]) ? pMeta->szResolution : "0x0");
    tSink.WriteStr("\nscale=");
    tSink.WriteStr((pMeta && pMeta->szScale[0]) ? pMeta->szScale : "unknown");
    tSink.WriteStr("\n[MPQS]\n");
    tSink.WriteStr("archives=");
    tSink.WriteStr((pMeta && pMeta->szMpqs[0]) ? pMeta->szMpqs : "none");
    tSink.WriteStr("\nmod_id=");
    tSink.WriteStr((pMeta && pMeta->szModId[0]) ? pMeta->szModId : "none");
    tSink.WriteChar('\n');
}

void BuildCrashLeaf(const char* szStamp, int nAttempt, char* szLeafOut, size_t nLeafSize) {
    size_t nPos = 0;
    AppendStr(szLeafOut, nLeafSize, nPos, "crash-");
    AppendStr(szLeafOut, nLeafSize, nPos, szStamp);
    if (nAttempt > 0) {
        AppendStr(szLeafOut, nLeafSize, nPos, "-");
        AppendUInt(szLeafOut, nLeafSize, nPos, (unsigned long long)nAttempt, 1);
    }
    AppendStr(szLeafOut, nLeafSize, nPos, ".log");
}

void JoinDirAndLeaf(const char* szDir, const char* szLeaf, char* szFullPath, size_t nFullSize) {
    if (!szFullPath || nFullSize == 0) {
        return;
    }
    szFullPath[0] = '\0';
    if (!szDir || !szDir[0] || !szLeaf || !szLeaf[0]) {
        return;
    }
    size_t nPos = 0;
    AppendStr(szFullPath, nFullSize, nPos, szDir);
    if (nPos > 0 && szFullPath[nPos - 1] != '/' && szFullPath[nPos - 1] != '\\') {
        AppendStr(szFullPath, nFullSize, nPos, "/");
    }
    AppendStr(szFullPath, nFullSize, nPos, szLeaf);
}

#if defined(_WIN32)
PfnNtCreateFile ResolveNtCreateFile() {
    PfnNtCreateFile pfn = g_pfnNtCreateFile.load(std::memory_order_acquire);
    if (pfn) {
        return pfn;
    }
    HMODULE hNt = GetModuleHandleW(L"ntdll.dll");
    if (!hNt) {
        return nullptr;
    }
    pfn = reinterpret_cast<PfnNtCreateFile>(GetProcAddress(hNt, "NtCreateFile"));
    if (pfn) {
        g_pfnNtCreateFile.store(pfn, std::memory_order_release);
    }
    return pfn;
}

std::string WideToUtf8String(const std::wstring& sWide) {
    if (sWide.empty()) {
        return std::string();
    }
    int nBytes = WideCharToMultiByte(CP_UTF8, 0, sWide.c_str(), (int)sWide.size(), nullptr, 0, nullptr, nullptr);
    if (nBytes <= 0) {
        return std::string();
    }
    std::string sOut((size_t)nBytes, '\0');
    WideCharToMultiByte(CP_UTF8, 0, sWide.c_str(), (int)sWide.size(), &sOut[0], nBytes, nullptr, nullptr);
    return sOut;
}

std::wstring Utf8ToWideString(const std::string& sUtf8) {
    if (sUtf8.empty()) {
        return std::wstring();
    }
    int nChars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, sUtf8.c_str(), (int)sUtf8.size(), nullptr, 0);
    if (nChars <= 0) {
        return std::wstring();
    }
    std::wstring sOut((size_t)nChars, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, sUtf8.c_str(), (int)sUtf8.size(), &sOut[0], nChars);
    return sOut;
}

std::wstring FallbackTempCrashDirW() {
    wchar_t aWinTmp[1024] = L"";
    DWORD nLen = ::GetTempPathW((DWORD)(sizeof(aWinTmp) / sizeof(aWinTmp[0])), aWinTmp);
    std::wstring s;
    if (nLen > 0 && nLen < (sizeof(aWinTmp) / sizeof(aWinTmp[0]))) {
        s.assign(aWinTmp, nLen);
    } else {
        s = Utf8ToWideString(Win32Posix::SharedDir());
        if (!s.empty()) {
            s += L"\\tmp";
        }
    }
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) {
        s.pop_back();
    }
    if (s.empty()) {
        return std::wstring();
    }
    if (s.back() != L'\\' && s.back() != L'/') {
        s += L'\\';
    }
    return s + L"Blizzard Error";
}

// Walks each path component relative to a pinned parent handle using NtCreateFile + FILE_OPEN_REPARSE_POINT.
HANDLE OpenPinnedWinDirW(const std::wstring& sDirRaw, bool* pbWasReparse) {
    if (pbWasReparse) {
        *pbWasReparse = false;
    }
    PfnNtCreateFile pfnNtCreate = ResolveNtCreateFile();
    if (!pfnNtCreate || sDirRaw.empty()) {
        return INVALID_HANDLE_VALUE;
    }
    std::wstring s = sDirRaw;
    for (wchar_t& c : s) {
        if (c == L'/') {
            c = L'\\';
        }
    }
    while (s.size() > 3 && s.back() == L'\\') {
        s.pop_back();
    }
    std::wstring sRoot;
    size_t nPos = 0;
    if (s.size() >= 2 && s[1] == L':') {
        sRoot = s.substr(0, 2) + L"\\";
        nPos = (s.size() >= 3 && s[2] == L'\\') ? 3 : 2;
    } else {
        return INVALID_HANDLE_VALUE;
    }
    HANDLE hCur = CreateFileW(sRoot.c_str(), FILE_TRAVERSE | FILE_LIST_DIRECTORY | FILE_ADD_SUBDIRECTORY | FILE_ADD_FILE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (hCur == INVALID_HANDLE_VALUE) {
        return INVALID_HANDLE_VALUE;
    }
    constexpr ULONG kObjCaseInsensitive = 0x00000040UL;
    constexpr ULONG kFileOpen = 0x00000001UL;
    constexpr ULONG kFileCreate = 0x00000002UL;
    constexpr ULONG kFileDirectory = 0x00000001UL;
    constexpr ULONG kFileSyncNonAlert = 0x00000020UL;
    constexpr ULONG kFileOpenReparse = 0x00200000UL;
    constexpr LONG kStatusObjectNameNotFound = (LONG)0xC0000034L;
    constexpr LONG kStatusObjectNameCollision = (LONG)0xC0000035L;
    while (nPos < s.size()) {
        while (nPos < s.size() && s[nPos] == L'\\') {
            ++nPos;
        }
        if (nPos >= s.size()) {
            break;
        }
        size_t nEnd = s.find(L'\\', nPos);
        if (nEnd == std::wstring::npos) {
            nEnd = s.size();
        }
        std::wstring sComp = s.substr(nPos, nEnd - nPos);
        nPos = nEnd;
        if (sComp.empty() || sComp == L"." || sComp == L".." || sComp.size() > 255) {
            CloseHandle(hCur);
            return INVALID_HANDLE_VALUE;
        }
        NtUnicodeString tName;
        tName.Length = (USHORT)(sComp.size() * sizeof(wchar_t));
        tName.MaximumLength = tName.Length;
        tName.Buffer = const_cast<wchar_t*>(sComp.c_str());
        NtObjectAttributes tOa;
        memset(&tOa, 0, sizeof(tOa));
        tOa.Length = sizeof(tOa);
        tOa.RootDirectory = hCur;
        tOa.ObjectName = &tName;
        tOa.Attributes = kObjCaseInsensitive;
        NtIoStatusBlock tIosb{};
        HANDLE hNext = INVALID_HANDLE_VALUE;
        ACCESS_MASK nAccess = FILE_TRAVERSE | FILE_LIST_DIRECTORY | FILE_ADD_SUBDIRECTORY | FILE_ADD_FILE | SYNCHRONIZE;
        ULONG nShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        ULONG nOpts = kFileDirectory | kFileOpenReparse | kFileSyncNonAlert;
        LONG nStatus = pfnNtCreate(&hNext, nAccess, &tOa, &tIosb, nullptr, FILE_ATTRIBUTE_DIRECTORY, nShare,
                                   kFileOpen, nOpts, nullptr, 0);
        if (nStatus == kStatusObjectNameNotFound) {
            nStatus = pfnNtCreate(&hNext, nAccess, &tOa, &tIosb, nullptr, FILE_ATTRIBUTE_DIRECTORY, nShare,
                                  kFileCreate, nOpts, nullptr, 0);
            if (nStatus == kStatusObjectNameCollision) {
                nStatus = pfnNtCreate(&hNext, nAccess, &tOa, &tIosb, nullptr, FILE_ATTRIBUTE_DIRECTORY, nShare,
                                      kFileOpen, nOpts, nullptr, 0);
            }
        }
        if (nStatus < 0 || hNext == INVALID_HANDLE_VALUE || hNext == nullptr) {
            CloseHandle(hCur);
            return INVALID_HANDLE_VALUE;
        }
        BY_HANDLE_FILE_INFORMATION tInfo{};
        if (!GetFileInformationByHandle(hNext, &tInfo) || (tInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
            (tInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            if (pbWasReparse && (tInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                *pbWasReparse = true;
            }
            CloseHandle(hNext);
            CloseHandle(hCur);
            return INVALID_HANDLE_VALUE;
        }
        CloseHandle(hCur);
        hCur = hNext;
    }
    return hCur;
}

HANDLE OpenCrashHandleSafe(const CrashMetaSnapshot* pMeta, const char* szStamp,
                           char* szFullPath, size_t nFullSize, char* szLeafOut, size_t nLeafSize) {
    HANDLE hDir = g_hCrashDir.load(std::memory_order_acquire);
    PfnNtCreateFile pfnNtCreate = g_pfnNtCreateFile.load(std::memory_order_acquire);
    if (hDir == INVALID_HANDLE_VALUE || !pfnNtCreate) {
        return INVALID_HANDLE_VALUE;
    }
    constexpr ULONG kObjCaseInsensitive = 0x00000040UL;
    constexpr ULONG kFileCreate = 0x00000002UL;
    constexpr ULONG kFileSyncNonAlert = 0x00000020UL;
    constexpr ULONG kFileNonDirectory = 0x00000040UL;
    constexpr ULONG kFileOpenReparse = 0x00200000UL;
    constexpr LONG kStatusObjectNameCollision = (LONG)0xC0000035L;
    for (int nAttempt = 0; nAttempt < 100; ++nAttempt) {
        char szLeaf[64];
        BuildCrashLeaf(szStamp, nAttempt, szLeaf, sizeof(szLeaf));
        wchar_t szLeafW[64];
        size_t nLeafLen = strlen(szLeaf);
        if (nLeafLen == 0 || nLeafLen >= sizeof(szLeafW) / sizeof(szLeafW[0])) {
            return INVALID_HANDLE_VALUE;
        }
        for (size_t i = 0; i < nLeafLen; ++i) {
            szLeafW[i] = (wchar_t)(unsigned char)szLeaf[i];
        }
        szLeafW[nLeafLen] = L'\0';
        NtUnicodeString tName;
        tName.Length = (USHORT)(nLeafLen * sizeof(wchar_t));
        tName.MaximumLength = tName.Length;
        tName.Buffer = szLeafW;
        NtObjectAttributes tOa;
        memset(&tOa, 0, sizeof(tOa));
        tOa.Length = sizeof(tOa);
        tOa.RootDirectory = hDir;
        tOa.ObjectName = &tName;
        tOa.Attributes = kObjCaseInsensitive;
        NtIoStatusBlock tIosb{};
        HANDLE h = INVALID_HANDLE_VALUE;
        LONG nStatus = pfnNtCreate(&h, FILE_GENERIC_WRITE | SYNCHRONIZE, &tOa, &tIosb, nullptr, FILE_ATTRIBUTE_NORMAL,
                                   FILE_SHARE_READ, kFileCreate,
                                   kFileNonDirectory | kFileOpenReparse | kFileSyncNonAlert, nullptr, 0);
        if (nStatus >= 0 && h != INVALID_HANDLE_VALUE && h != nullptr) {
            if (szLeafOut && nLeafSize > 0) {
                CopySanitized(szLeafOut, nLeafSize, szLeaf);
            }
            if (szFullPath && nFullSize > 0) {
                JoinDirAndLeaf(pMeta ? pMeta->szLogDir : "", szLeaf, szFullPath, nFullSize);
            }
            return h;
        }
        if (nStatus != kStatusObjectNameCollision) {
            return INVALID_HANDLE_VALUE;
        }
    }
    return INVALID_HANDLE_VALUE;
}
#else
std::string FallbackTempCrashDir() {
#if defined(__ANDROID__)
    std::string s = Win32Posix::SharedDir() + "/tmp";
#else
    const char* szTmp = getenv("TMPDIR");
    std::string s = szTmp && *szTmp ? szTmp : "/tmp";
#if defined(__APPLE__)
    if (s == "/tmp" || s.compare(0, 5, "/tmp/") == 0 || s == "/var" || s.compare(0, 5, "/var/") == 0) {
        s = "/private" + s;
    }
#endif
#endif
    while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) {
        s.pop_back();
    }
    return s + "/Blizzard Error";
}

// Walks every component with openat/mkdirat + O_NOFOLLOW so ancestor symlinks can never redirect writes.
int OpenPinnedCrashDir(const std::string& sDir, bool bRequireOwnedByEuid, bool* pbWasSymlink) {
    if (pbWasSymlink) {
        *pbWasSymlink = false;
    }
    if (sDir.empty()) {
        return -1;
    }
    int nOpenFlags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
#ifdef O_NOFOLLOW
    nOpenFlags |= O_NOFOLLOW;
#endif
    int nCurFd = -1;
    size_t nPos = 0;
    if (sDir[0] == '/') {
        nCurFd = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        nPos = 1;
    } else {
        nCurFd = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        nPos = 0;
    }
    if (nCurFd < 0) {
        return -1;
    }
    while (nPos < sDir.size()) {
        while (nPos < sDir.size() && sDir[nPos] == '/') {
            ++nPos;
        }
        if (nPos >= sDir.size()) {
            break;
        }
        size_t nEnd = sDir.find('/', nPos);
        if (nEnd == std::string::npos) {
            nEnd = sDir.size();
        }
        std::string sComp = sDir.substr(nPos, nEnd - nPos);
        nPos = nEnd;
        if (sComp.empty() || sComp == "." || sComp == "..") {
            close(nCurFd);
            return -1;
        }
        int nNextFd = openat(nCurFd, sComp.c_str(), nOpenFlags);
        if (nNextFd < 0 && errno == ENOENT) {
            if (mkdirat(nCurFd, sComp.c_str(), 0755) != 0 && errno != EEXIST) {
                close(nCurFd);
                return -1;
            }
            nNextFd = openat(nCurFd, sComp.c_str(), nOpenFlags);
        }
        if (nNextFd < 0) {
            if (pbWasSymlink && (errno == ELOOP || errno == ENOTDIR)) {
                *pbWasSymlink = true;
            }
            close(nCurFd);
            return -1;
        }
        close(nCurFd);
        nCurFd = nNextFd;
    }
    struct stat tSt;
    if (fstat(nCurFd, &tSt) != 0 || !S_ISDIR(tSt.st_mode)) {
        close(nCurFd);
        return -1;
    }
    if (bRequireOwnedByEuid && tSt.st_uid != geteuid()) {
        close(nCurFd);
        return -1;
    }
    return nCurFd;
}

int OpenCrashFdSafe(const CrashMetaSnapshot* pMeta, const char* szStamp,
                    char* szFullPath, size_t nFullSize, char* szLeafOut, size_t nLeafSize) {
    int nDirFd = g_nCrashDirFd.load(std::memory_order_acquire);
    if (nDirFd < 0) {
        return -1;
    }
    int nFlags = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC;
#ifdef O_NOFOLLOW
    nFlags |= O_NOFOLLOW;
#endif
    for (int nAttempt = 0; nAttempt < 100; ++nAttempt) {
        char szLeaf[64];
        BuildCrashLeaf(szStamp, nAttempt, szLeaf, sizeof(szLeaf));
        int nFd = openat(nDirFd, szLeaf, nFlags, 0600);
        if (nFd >= 0) {
            if (szLeafOut && nLeafSize > 0) {
                CopySanitized(szLeafOut, nLeafSize, szLeaf);
            }
            if (szFullPath && nFullSize > 0) {
                JoinDirAndLeaf(pMeta ? pMeta->szLogDir : "", szLeaf, szFullPath, nFullSize);
            }
            return nFd;
        }
        if (errno != EEXIST && errno != ELOOP) {
            return -1;
        }
    }
    return -1;
}
#endif

// Publishes an immutable snapshot if changed; wraps cleanly across the 64-slot ring so updates never stall.
void PublishSnapshotIfChangedLocked(const CrashMetaSnapshot& tCandidate) {
    const CrashMetaSnapshot* pPrev = g_pMetaSnapshot.load(std::memory_order_acquire);
    if (pPrev && memcmp(pPrev, &tCandidate, sizeof(tCandidate)) == 0) {
        return;
    }
    uint32_t nIdx = g_nMetaPoolNext.fetch_add(1, std::memory_order_relaxed) % kCrashMetaPoolSize;
    CrashMetaSnapshot* pSlot = &g_aMetaPool[nIdx];
    *pSlot = tCandidate;
    g_pMetaSnapshot.store(pSlot, std::memory_order_release);
}

CrashMetaSnapshot CopyCurrentSnapshotLocked() {
    CrashMetaSnapshot tOut;
    const CrashMetaSnapshot* pPrev = g_pMetaSnapshot.load(std::memory_order_acquire);
    if (pPrev) {
        tOut = *pPrev;
    } else {
        memset(&tOut, 0, sizeof(tOut));
    }
    return tOut;
}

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
    std::lock_guard<std::mutex> tLock(g_tMetaWriteLock);
    CrashMetaSnapshot tCandidate = CopyCurrentSnapshotLocked();
    CrashMetaSnapshot* pNext = &tCandidate;

#if defined(_WIN32)
    wchar_t aEnvW[1024] = L"";
    DWORD nEnvLen = GetEnvironmentVariableW(L"D2_INSTALL_DIR", aEnvW, (DWORD)(sizeof(aEnvW) / sizeof(aEnvW[0])));
    const bool bHasEnv = (nEnvLen > 0 && nEnvLen < (sizeof(aEnvW) / sizeof(aEnvW[0])));
    std::wstring sBaseW;
    if (bHasEnv) {
        sBaseW.assign(aEnvW, nEnvLen);
    } else {
        sBaseW = Utf8ToWideString(Win32Posix::SharedDir());
    }
    while (sBaseW.size() > 3 && (sBaseW.back() == L'\\' || sBaseW.back() == L'/')) {
        sBaseW.pop_back();
    }
    std::wstring sDirW = sBaseW.empty() ? std::wstring() : (sBaseW + L"\\logs");
    bool bWasReparse = false;
    HANDLE hPinned = OpenPinnedWinDirW(sDirW, &bWasReparse);
    if (hPinned == INVALID_HANDLE_VALUE && !bHasEnv && !bWasReparse) {
        sDirW = FallbackTempCrashDirW();
        hPinned = OpenPinnedWinDirW(sDirW, &bWasReparse);
    }
    HANDLE hOld = g_hCrashDir.exchange(hPinned, std::memory_order_acq_rel);
    if (hOld != INVALID_HANDLE_VALUE && hOld != nullptr) {
        CloseHandle(hOld);
    }
    if (hPinned != INVALID_HANDLE_VALUE) {
        std::string sDirUtf8 = WideToUtf8String(sDirW);
        CopySanitized(pNext->szLogDir, sizeof(pNext->szLogDir), sDirUtf8.c_str());
        wcsncpy(pNext->szLogDirW, sDirW.c_str(), sizeof(pNext->szLogDirW) / sizeof(pNext->szLogDirW[0]) - 1);
        pNext->szLogDirW[sizeof(pNext->szLogDirW) / sizeof(pNext->szLogDirW[0]) - 1] = L'\0';
    } else {
        pNext->szLogDir[0] = '\0';
        pNext->szLogDirW[0] = L'\0';
    }
    HMODULE hMain = GetModuleHandleW(nullptr);
    if (hMain) {
        pNext->nMainModBase = reinterpret_cast<uintptr_t>(hMain);
        const auto* pDos = reinterpret_cast<const IMAGE_DOS_HEADER*>(hMain);
        if (pDos->e_magic == IMAGE_DOS_SIGNATURE) {
            const auto* pNt = reinterpret_cast<const IMAGE_NT_HEADERS*>(
                reinterpret_cast<const BYTE*>(hMain) + pDos->e_lfanew);
            if (pNt->Signature == IMAGE_NT_SIGNATURE) {
                pNext->nMainModSize = pNt->OptionalHeader.SizeOfImage;
            }
        }
        wchar_t aModPath[MAX_PATH] = L"";
        DWORD nModLen = GetModuleFileNameW(hMain, aModPath, MAX_PATH - 1);
        if (nModLen > 0 && nModLen < MAX_PATH) {
            aModPath[nModLen] = L'\0';
            const wchar_t* pLeaf = wcsrchr(aModPath, L'\\');
            const wchar_t* pSlash = wcsrchr(aModPath, L'/');
            if (pSlash && (!pLeaf || pSlash > pLeaf)) {
                pLeaf = pSlash;
            }
            const wchar_t* pSrc = pLeaf ? pLeaf + 1 : aModPath;
            size_t i = 0;
            for (; pSrc[i] && i + 1 < sizeof(pNext->szMainModName); ++i) {
                pNext->szMainModName[i] = (pSrc[i] >= 0x20 && pSrc[i] < 0x7f) ? (char)pSrc[i] : '?';
            }
            pNext->szMainModName[i] = '\0';
        }
    }
#else
    const char* szEnv = getenv("D2_INSTALL_DIR");
    const bool bHasEnv = szEnv && *szEnv;
    std::string sBase;
    if (bHasEnv) {
        sBase = szEnv;
        while (sBase.size() > 1 && (sBase.back() == '/' || sBase.back() == '\\')) {
            sBase.pop_back();
        }
    } else {
        sBase = Win32Posix::SharedDir();
    }
    std::string sDir = sBase + "/logs";
    bool bWasSymlink = false;
    int nPinnedFd = OpenPinnedCrashDir(sDir, false, &bWasSymlink);
    if (nPinnedFd < 0 && !bHasEnv && !bWasSymlink) {
        sDir = FallbackTempCrashDir();
        nPinnedFd = OpenPinnedCrashDir(sDir, true, &bWasSymlink);
    }
    int nOldFd = g_nCrashDirFd.exchange(nPinnedFd, std::memory_order_acq_rel);
    if (nOldFd >= 0) {
        close(nOldFd);
    }
    if (nPinnedFd >= 0) {
        CopySanitized(pNext->szLogDir, sizeof(pNext->szLogDir), sDir.c_str());
    } else {
        pNext->szLogDir[0] = '\0';
    }
#endif

    CopySanitized(pNext->szApp, sizeof(pNext->szApp), D2_APP_NAME);
    CopySanitized(pNext->szVersion, sizeof(pNext->szVersion), D2_APP_VERSION);
    CopySanitized(pNext->szCommit, sizeof(pNext->szCommit), D2_SOURCE_COMMIT);
#if (defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD) || defined(NDEBUG)
    CopySanitized(pNext->szBuildType, sizeof(pNext->szBuildType), "release");
#else
    CopySanitized(pNext->szBuildType, sizeof(pNext->szBuildType), "debug");
#endif
    CopySanitized(pNext->szOs, sizeof(pNext->szOs), POSIX_CrashPlatformName());
#if defined(__x86_64__) || defined(_M_X64)
    CopySanitized(pNext->szArch, sizeof(pNext->szArch), "x86_64");
#elif defined(__aarch64__) || defined(_M_ARM64)
    CopySanitized(pNext->szArch, sizeof(pNext->szArch), "arm64");
#elif defined(__i386__) || defined(_M_IX86)
    CopySanitized(pNext->szArch, sizeof(pNext->szArch), "x86");
#else
    CopySanitized(pNext->szArch, sizeof(pNext->szArch), "unknown");
#endif
    CopySanitized(pNext->szOsRelease, sizeof(pNext->szOsRelease), POSIX_GetSystemRelease());
    if (!pNext->szModId[0]) {
        const std::string& sMod = Win32Posix::ModId();
        if (!sMod.empty()) {
            CopySanitized(pNext->szModId, sizeof(pNext->szModId), sMod.c_str());
        }
    }
    PublishSnapshotIfChangedLocked(tCandidate);
}

void POSIX_CrashSetRenderer(const char* szRenderer, const char* szFlags, int nWidth, int nHeight, const char* szScale) {
    if (!g_pMetaSnapshot.load(std::memory_order_acquire)) {
        POSIX_CrashInit();
    }
    std::lock_guard<std::mutex> tLock(g_tMetaWriteLock);
    CrashMetaSnapshot tCandidate = CopyCurrentSnapshotLocked();
    CopySanitized(tCandidate.szRenderer, sizeof(tCandidate.szRenderer), szRenderer ? szRenderer : "unknown");
    CopySanitized(tCandidate.szFlags, sizeof(tCandidate.szFlags), szFlags ? szFlags : "none");
    char szRes[32];
    size_t nPos = 0;
    AppendUInt(szRes, sizeof(szRes), nPos, (unsigned long long)(nWidth > 0 ? nWidth : 0), 1);
    AppendStr(szRes, sizeof(szRes), nPos, "x");
    AppendUInt(szRes, sizeof(szRes), nPos, (unsigned long long)(nHeight > 0 ? nHeight : 0), 1);
    CopySanitized(tCandidate.szResolution, sizeof(tCandidate.szResolution), szRes);
    CopySanitized(tCandidate.szScale, sizeof(tCandidate.szScale), szScale ? szScale : "unknown");
    PublishSnapshotIfChangedLocked(tCandidate);
}

void POSIX_CrashSetMpqs(const char* szSummary, const char* szModId) {
    if (!g_pMetaSnapshot.load(std::memory_order_acquire)) {
        POSIX_CrashInit();
    }
    std::lock_guard<std::mutex> tLock(g_tMetaWriteLock);
    CrashMetaSnapshot tCandidate = CopyCurrentSnapshotLocked();
    CopySanitized(tCandidate.szMpqs, sizeof(tCandidate.szMpqs), szSummary ? szSummary : "none");
    if (szModId) {
        CopySanitized(tCandidate.szModId, sizeof(tCandidate.szModId), szModId);
    } else if (!tCandidate.szModId[0]) {
        const std::string& sMod = Win32Posix::ModId();
        if (!sMod.empty()) {
            CopySanitized(tCandidate.szModId, sizeof(tCandidate.szModId), sMod.c_str());
        }
    }
    PublishSnapshotIfChangedLocked(tCandidate);
}

int POSIX_CrashOpenReportFile(char* szPathOut, size_t nPathOutSize, char* szDirOut, size_t nDirOutSize) {
    const CrashMetaSnapshot* pMeta = g_pMetaSnapshot.load(std::memory_order_acquire);
    if (!pMeta) {
        POSIX_CrashInit();
        pMeta = g_pMetaSnapshot.load(std::memory_order_acquire);
    }
    if (!pMeta || !pMeta->szLogDir[0]) {
        return -1;
    }
    if (szDirOut && nDirOutSize > 0) {
        CopySanitized(szDirOut, nDirOutSize, pMeta->szLogDir);
    }
    char szStamp[20];
    GetUtcStampSafe(szStamp);
    char szPath[1024];
    char szLeaf[64];
#if defined(_WIN32)
    HANDLE h = OpenCrashHandleSafe(pMeta, szStamp, szPath, sizeof(szPath), szLeaf, sizeof(szLeaf));
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    int nFd = _open_osfhandle((intptr_t)h, _O_WRONLY);
    if (nFd < 0) {
        CloseHandle(h);
        return -1;
    }
#else
    int nFd = OpenCrashFdSafe(pMeta, szStamp, szPath, sizeof(szPath), szLeaf, sizeof(szLeaf));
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
    const CrashMetaSnapshot* pMeta = g_pMetaSnapshot.load(std::memory_order_acquire);
    if (!pMeta) {
        POSIX_CrashInit();
        pMeta = g_pMetaSnapshot.load(std::memory_order_acquire);
    }
    CrashSink tSink;
    tSink.pMem = szBuf;
    tSink.nMemCap = nBufSize;
    WriteMetadataToSink(tSink, pMeta);
    tSink.Flush();
    return tSink.nMemPos;
}

int POSIX_CrashConsumeHaltWritten(void) {
    return g_nHaltWritten.exchange(0, std::memory_order_acq_rel);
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
    char szClean[MAX_PATH * 3 + 64];
    SanitizeFrameLine(szLine, szClean, sizeof(szClean));
    pfnLine(pContext, szClean);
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

// Uses pre-cached main module bounds only; never acquires the Windows loader lock in SEH.
void WriteFrameSafe(CrashSink& tSink, const CrashMetaSnapshot* pMeta, DWORD64 nAddress) {
    if (pMeta && pMeta->nMainModBase && pMeta->nMainModSize &&
        nAddress >= pMeta->nMainModBase && nAddress < pMeta->nMainModBase + pMeta->nMainModSize) {
        tSink.WriteStr("  ");
        tSink.WriteStr(pMeta->szMainModName[0] ? pMeta->szMainModName : "module");
        tSink.WriteChar('+');
        tSink.WriteHexU64((uint64_t)(nAddress - pMeta->nMainModBase));
        tSink.WriteStr(" [");
        tSink.WriteHexU64((uint64_t)nAddress);
        tSink.WriteStr("]\n");
    } else {
        tSink.WriteStr("  ");
        tSink.WriteHexU64((uint64_t)nAddress);
        tSink.WriteChar('\n');
    }
}

void WalkStackSafe(CONTEXT t, CrashSink& tSink, const CrashMetaSnapshot* pMeta, int nSkip) {
    ULONG_PTR nLow, nHigh;
    GetCurrentThreadStackLimits(&nLow, &nHigh);
    for (int i = 0; i < 64 && t.Rip; i++) {
        if (i >= nSkip) {
            WriteFrameSafe(tSink, pMeta, t.Rip);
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
    const CrashMetaSnapshot* pMeta = g_pMetaSnapshot.load(std::memory_order_acquire);
    char szStamp[20];
    GetUtcStampSafe(szStamp);
    char szPath[1024];
    char szLeaf[64];
    szLeaf[0] = '\0';
    HANDLE hFile = OpenCrashHandleSafe(pMeta, szStamp, szPath, sizeof(szPath), szLeaf, sizeof(szLeaf));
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
        WriteMetadataToSink(tSink, pMeta);
        tSink.WriteStr("[STACK]\n");
        tSink.WriteStr("pc=");
        tSink.WriteHexU64((uint64_t)t.Rip);
        tSink.WriteStr(" sp=");
        tSink.WriteHexU64((uint64_t)t.Rsp);
        tSink.WriteStr(" fp=");
        tSink.WriteHexU64((uint64_t)t.Rbp);
        tSink.WriteChar('\n');
        WalkStackSafe(t, tSink, pMeta, 0);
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
    const CrashMetaSnapshot* pMeta = g_pMetaSnapshot.load(std::memory_order_acquire);
    if (!pMeta) {
        POSIX_CrashInit();
        pMeta = g_pMetaSnapshot.load(std::memory_order_acquire);
    }
    char szStamp[20];
    GetUtcStampSafe(szStamp);
    char szPath[1024];
    char szLeaf[64];
    szLeaf[0] = '\0';
    CONTEXT t;
    RtlCaptureContext(&t);
    HANDLE hFile = OpenCrashHandleSafe(pMeta, szStamp, szPath, sizeof(szPath), szLeaf, sizeof(szLeaf));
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
        WriteMetadataToSink(tSink, pMeta);
        tSink.WriteStr("[STACK]\n");
        WalkStackSafe(t, tSink, pMeta, 1);
        tSink.Flush();
        CloseHandle(hFile);
        g_nHaltWritten.store(1, std::memory_order_release);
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

void WriteSanitizedLineToSink(void* pContext, const char* szLine) {
    auto* pSink = static_cast<CrashSink*>(pContext);
    if (!pSink || !szLine) {
        return;
    }
    pSink->WriteStr(szLine);
    pSink->WriteChar('\n');
}

#if !defined(__ANDROID__)
POSIX_CRASHPROC g_pfnCrash = nullptr;
std::atomic<int> g_nCrashing{0};
alignas(16) char g_aAltStack[256 * 1024];

struct FaultRegs {
    uintptr_t nPc = 0;
    uintptr_t nSp = 0;
    uintptr_t nFp = 0;
    uintptr_t nLr = 0;
    bool bHasLr = false;
};

FaultRegs ExtractFaultRegs(void* pContext) {
    FaultRegs tRegs;
    if (!pContext) {
        return tRegs;
    }
#if defined(__APPLE__) && defined(__aarch64__)
    const auto& ss = ((ucontext_t*)pContext)->uc_mcontext->__ss;
    tRegs.nPc = (uintptr_t)ss.__pc;
    tRegs.nSp = (uintptr_t)ss.__sp;
    tRegs.nFp = (uintptr_t)ss.__fp;
    tRegs.nLr = (uintptr_t)ss.__lr;
    tRegs.bHasLr = true;
#elif defined(__APPLE__) && defined(__x86_64__)
    const auto& ss = ((ucontext_t*)pContext)->uc_mcontext->__ss;
    tRegs.nPc = (uintptr_t)ss.__rip;
    tRegs.nSp = (uintptr_t)ss.__rsp;
    tRegs.nFp = (uintptr_t)ss.__rbp;
#elif defined(__linux__) && defined(__aarch64__)
    const auto& mc = ((ucontext_t*)pContext)->uc_mcontext;
    tRegs.nPc = (uintptr_t)mc.pc;
    tRegs.nSp = (uintptr_t)mc.sp;
    tRegs.nFp = (uintptr_t)mc.regs[29];
    tRegs.nLr = (uintptr_t)mc.regs[30];
    tRegs.bHasLr = true;
#elif defined(__linux__) && defined(__x86_64__)
    const auto& mc = ((ucontext_t*)pContext)->uc_mcontext;
    tRegs.nPc = (uintptr_t)mc.gregs[REG_RIP];
    tRegs.nSp = (uintptr_t)mc.gregs[REG_RSP];
    tRegs.nFp = (uintptr_t)mc.gregs[REG_RBP];
#endif
    return tRegs;
}

void OnFatalSignal(int nSignal, siginfo_t* pInfo, void* pContext) {
    if (g_nCrashing.exchange(1) == 0) {
        const CrashMetaSnapshot* pMeta = g_pMetaSnapshot.load(std::memory_order_acquire);
        void* pAddr = pInfo ? pInfo->si_addr : nullptr;
        FaultRegs tRegs = ExtractFaultRegs(pContext);
        char szStamp[20];
        GetUtcStampSafe(szStamp);
        char szPath[1024];
        char szLeaf[64];
        szLeaf[0] = '\0';
        int nFd = OpenCrashFdSafe(pMeta, szStamp, szPath, sizeof(szPath), szLeaf, sizeof(szLeaf));
        if (nFd >= 0) {
            CrashSink tSink;
            tSink.nFd = nFd;
            tSink.WriteStr("[CRASH] kind=SIGNAL signal=");
            tSink.WriteI64Dec(nSignal);
            tSink.WriteStr(" address=");
            tSink.WritePtr(pAddr);
            tSink.WriteStr(" pc=");
            tSink.WriteHexU64((uint64_t)tRegs.nPc);
            tSink.WriteStr(" utc=");
            tSink.WriteStr(szStamp);
            tSink.WriteChar('\n');
            WriteMetadataToSink(tSink, pMeta);
            tSink.WriteStr("[STACK]\n");
            tSink.WriteStr("pc=");
            tSink.WriteHexU64((uint64_t)tRegs.nPc);
            tSink.WriteStr(" sp=");
            tSink.WriteHexU64((uint64_t)tRegs.nSp);
            tSink.WriteStr(" fp=");
            tSink.WriteHexU64((uint64_t)tRegs.nFp);
            if (tRegs.bHasLr) {
                tSink.WriteStr(" lr=");
                tSink.WriteHexU64((uint64_t)tRegs.nLr);
            }
            tSink.WriteChar('\n');
            tSink.Flush();
            close(nFd);
        }
        CrashSink tErr;
        tErr.nFd = STDERR_FILENO;
        tErr.WriteStr("[CRASH] signal ");
        tErr.WriteI64Dec(nSignal);
        tErr.WriteStr(" at ");
        tErr.WritePtr(pAddr);
        tErr.WriteStr(" pc ");
        tErr.WriteHexU64((uint64_t)tRegs.nPc);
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
    void* aFrames[64];
#if defined(__ANDROID__)
    UnwindState tState = {aFrames, aFrames + (sizeof(aFrames) / sizeof(aFrames[0]))};
    _Unwind_Backtrace(UnwindFrame, &tState);
    int nFrames = (int)(tState.pCurrent - aFrames);
#else
    int nFrames = backtrace(aFrames, (int)(sizeof(aFrames) / sizeof(aFrames[0])));
#endif
    for (int i = 1 + (nSkipFrames > 0 ? nSkipFrames : 0); i < nFrames; ++i) {
        char szLine[512];
        Dl_info tInfo{};
        uintptr_t nAddr = (uintptr_t)aFrames[i];
        if (dladdr(aFrames[i], &tInfo)) {
            const char* szMod = BasenameOfPath(tInfo.dli_fname);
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
        char szClean[512];
        SanitizeFrameLine(szLine, szClean, sizeof(szClean));
        pfnLine(pContext, szClean);
    }
}

extern "C" void D2CRASH_ReportHalt(int nLine, void* nAddress) {
    const CrashMetaSnapshot* pMeta = g_pMetaSnapshot.load(std::memory_order_acquire);
    if (!pMeta) {
        POSIX_CrashInit();
        pMeta = g_pMetaSnapshot.load(std::memory_order_acquire);
    }
    char szStamp[20];
    GetUtcStampSafe(szStamp);
    char szPath[1024];
    char szLeaf[64];
    szLeaf[0] = '\0';
    int nFd = OpenCrashFdSafe(pMeta, szStamp, szPath, sizeof(szPath), szLeaf, sizeof(szLeaf));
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
        WriteMetadataToSink(tSink, pMeta);
        tSink.WriteStr("[STACK]\n");
        POSIX_WriteBacktrace(WriteSanitizedLineToSink, &tSink, 1);
        tSink.Flush();
        close(nFd);
        g_nHaltWritten.store(1, std::memory_order_release);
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
