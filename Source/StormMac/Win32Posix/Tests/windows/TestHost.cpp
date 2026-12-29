// SPDX-License-Identifier: AGPL-3.0-or-later
// See TestHost.h. Compiled without it: the calls here are the shim's own.
#include "Source/StormMac/Win32Posix/WindowsFiles.h"

#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>

#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#define WIN32POSIX_NO_KERNEL_REDIRECT 1
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"

struct rlimit {
    unsigned long rlim_cur, rlim_max;
};
struct posix_spawn_file_actions_t {
    std::string sErrors;
};

// ---- a heap that can be put back ----

extern const bool TestHost_bDrives;

namespace {

constexpr size_t kHeap = size_t(2) << 30;
constexpr int kFirstFd = 3, kFds = 512;

struct Range {
    char* p;
    size_t n;
};

// Outside of what is put back.
struct Kept {
    CONTEXT tContext;
    bool bChild, bBack;
    int nStatus;
    bool abOpen[kFds];
    char* pStack;
    size_t nStack;
    int nRanges;
    Range aRanges[16];
    char* apCopies[16];
    char *pStackCopy, *pHeapCopy;
    size_t nHeapCopy, nHeapRoom;
};

struct Heap {
    SRWLOCK tLock;
    size_t nUsed, nReady;
    void* apFree[64];
};
char* g_pHeap;
Kept* g_pKept;

Heap& TheHeap() { return *reinterpret_cast<Heap*>(g_pHeap); }

void Start() {
    if (!g_pHeap) {  // first called by the C library's start, before there is a second thread
        g_pKept = static_cast<Kept*>(VirtualAlloc(nullptr, sizeof(Kept), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        char* p = static_cast<char*>(VirtualAlloc(nullptr, kHeap, MEM_RESERVE, PAGE_READWRITE));
        VirtualAlloc(p, 1 << 20, MEM_COMMIT, PAGE_READWRITE);
        g_pHeap = p;
        TheHeap().nUsed = 4096;
        TheHeap().nReady = 1 << 20;
    }
}

// Two sizes to each power of two; the class lies before the block.
size_t ClassOf(size_t n, size_t* pnSize) {
    size_t nClass = 0, nSize = 32;
    while (nSize < n) {
        nClass++;
        nSize = nClass % 2 ? nSize + nSize / 2 : nSize / 3 * 4;
    }
    *pnSize = nSize;
    return nClass;
}

void* Take(size_t n) {
    Start();
    Heap& t = TheHeap();
    size_t nSize;
    const size_t nClass = ClassOf(n + 16, &nSize);
    AcquireSRWLockExclusive(&t.tLock);
    char* p = static_cast<char*>(t.apFree[nClass]);
    if (p) {
        t.apFree[nClass] = *reinterpret_cast<void**>(p);
    } else if (t.nUsed + nSize <= kHeap) {
        p = g_pHeap + t.nUsed + 16;
        t.nUsed += nSize;
        if (t.nUsed > t.nReady) {
            const size_t nMore = std::min(kHeap, std::max(t.nUsed, t.nReady * 2));
            VirtualAlloc(g_pHeap + t.nReady, nMore - t.nReady, MEM_COMMIT, PAGE_READWRITE);
            t.nReady = nMore;
        }
        *reinterpret_cast<size_t*>(p - 16) = nClass;
    }
    ReleaseSRWLockExclusive(&t.tLock);
    return p;
}

bool IsMine(void* p) { return g_pHeap && static_cast<char*>(p) > g_pHeap && static_cast<char*>(p) < g_pHeap + kHeap; }

size_t RoomOf(void* p) {
    size_t nSize = 32;
    for (size_t i = 1; i <= *reinterpret_cast<size_t*>(static_cast<char*>(p) - 16); i++) {
        nSize = i % 2 ? nSize + nSize / 2 : nSize / 3 * 4;
    }
    return nSize - 16;
}

}  // namespace

extern "C" void* malloc(size_t n) { return Take(n); }
extern "C" void* calloc(size_t n, size_t nEach) {
    void* p = Take(n * nEach);
    return p ? memset(p, 0, n * nEach) : p;
}
extern "C" void free(void* p) {
    if (IsMine(p)) {
        Heap& t = TheHeap();
        const size_t nClass = *reinterpret_cast<size_t*>(static_cast<char*>(p) - 16);
        AcquireSRWLockExclusive(&t.tLock);
        *static_cast<void**>(p) = t.apFree[nClass];
        t.apFree[nClass] = p;
        ReleaseSRWLockExclusive(&t.tLock);
    } else if (p) {  // the C library's, from a _strdup
        using Free = void (*)(void*);
        static const Free s_pfn = reinterpret_cast<Free>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ucrtbase.dll"), "free")));
        s_pfn(p);
    }
}
extern "C" void* realloc(void* p, size_t n) {
    if (!p) {
        return Take(n);
    }
    const size_t nRoom = RoomOf(p);
    if (n <= nRoom) {
        return p;
    }
    void* pNew = Take(n);
    if (pNew) {
        memcpy(pNew, p, nRoom);
        free(p);
    }
    return pNew;
}

// ---- fork ----

namespace {

[[noreturn]] void Fatal(const char* sz) {
    fprintf(stderr, "TestHost: %s\n", sz);
    fflush(nullptr);
    ExitProcess(99);
}

void Ignore(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {}

bool IsOpen(int nFd) {
    const auto pfn = _set_invalid_parameter_handler(Ignore);
    const bool bOpen = _get_osfhandle(nFd) != -1;
    _set_invalid_parameter_handler(pfn);
    return bOpen;
}

char* Room(char* pOld, size_t nOld, size_t nNew) {
    if (nNew <= nOld) {
        return pOld;
    }
    if (pOld) {
        VirtualFree(pOld, 0, MEM_RELEASE);
    }
    char* p = static_cast<char*>(VirtualAlloc(nullptr, nNew, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    return p ? p : (Fatal("no memory to keep a fork"), nullptr);
}

void FindRanges(Kept& t) {
    char* const pModule = reinterpret_cast<char*>(GetModuleHandleW(nullptr));
    const auto* pHead = reinterpret_cast<IMAGE_NT_HEADERS*>(pModule + reinterpret_cast<IMAGE_DOS_HEADER*>(pModule)->e_lfanew);
    const IMAGE_SECTION_HEADER* p = IMAGE_FIRST_SECTION(pHead);
    for (int i = 0; i < pHead->FileHeader.NumberOfSections; i++) {
        if (p[i].Characteristics & IMAGE_SCN_MEM_WRITE) {
            const size_t n = p[i].Misc.VirtualSize;
            MEMORY_BASIC_INFORMATION tInfo;
            VirtualQuery(pModule + p[i].VirtualAddress, &tInfo, sizeof(tInfo));
            if (!(tInfo.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE))) {
                continue;  // the import table, closed again by the loader
            }
            if (t.nRanges == 16) {
                Fatal("too many sections");
            }
            t.aRanges[t.nRanges] = {pModule + p[i].VirtualAddress, n};
            t.apCopies[t.nRanges++] = Room(nullptr, 0, n);
        }
    }
}

// Below everything it writes over (the alloca in Exit).
[[noreturn]] __attribute__((noinline)) void PutBack(Kept& t) {
    memcpy(g_pHeap, t.pHeapCopy, t.nHeapCopy);
    for (int i = 0; i < t.nRanges; i++) {
        memcpy(t.aRanges[i].p, t.apCopies[i], t.aRanges[i].n);
    }
    memcpy(t.pStack, t.pStackCopy, t.nStack);
    RtlRestoreContext(&t.tContext, nullptr);
    __builtin_unreachable();
}

std::map<pid_t, HANDLE>& Processes() {
    static std::map<pid_t, HANDLE> s_t;
    return s_t;
}
constexpr pid_t kForked = 1 << 30;
unsigned long g_nFileLimit = ~0ul, g_nOpenLimit = ~0ul;

// As a disk that is full there.
ssize_t WriteTo(int nFd, const void* p, size_t n) {
    const off_t nAt = g_nFileLimit == ~0ul ? 0 : lseek(nFd, 0, SEEK_CUR);
    if (g_nFileLimit != ~0ul && n && nAt >= static_cast<off_t>(g_nFileLimit)) {
        errno = EFBIG;
        return -1;
    }
    return write(nFd, p, std::min<size_t>(n, g_nFileLimit == ~0ul ? n : g_nFileLimit - static_cast<size_t>(nAt)));
}
bool NoneOpen() {
    errno = g_nOpenLimit ? errno : EMFILE;
    return !g_nOpenLimit;
}
DIR* OpenFolder(const char* sz) { return NoneOpen() ? nullptr : opendir(sz); }
bool g_bNoDrive = false;

std::string WithoutDrive(std::string s) { return g_bNoDrive && s.compare(0, 2, "C:") == 0 ? s.substr(2) : s; }

char* Give(const std::string& s, char* szTo, size_t nSize) {
    if (s.empty() || s.size() >= nSize) {
        errno = s.empty() ? ENOENT : ERANGE;
        return nullptr;
    }
    return static_cast<char*>(memcpy(szTo, s.c_str(), s.size() + 1));
}

}  // namespace

char** TestHost_environ = nullptr;

namespace TestHost {



[[noreturn]] void Exit(int nCode);

__attribute__((noinline)) pid_t Fork() {
    Start();
    Kept& t = *g_pKept;
    if (t.bChild) {
        Fatal("a fork in a fork");
    }
    if (!t.nRanges) {
        FindRanges(t);
    }
    fflush(nullptr);
    for (int i = kFirstFd; i < kFds; i++) {
        t.abOpen[i] = IsOpen(i);
    }
    RtlCaptureContext(&t.tContext);
    if (g_pKept->bBack) {
        g_pKept->bBack = false;
        return kForked;
    }
    ULONG_PTR nLow, nHigh;
    GetCurrentThreadStackLimits(&nLow, &nHigh);
    const size_t nStack = nHigh - t.tContext.Rsp;
    t.pStackCopy = Room(t.pStackCopy, t.pStackCopy ? size_t(1) << 20 : 0, size_t(1) << 20);
    if (nStack > size_t(1) << 20) {
        Fatal("the stack is too deep");
    }
    t.pStack = reinterpret_cast<char*>(t.tContext.Rsp);
    t.nStack = nStack;
    if (TheHeap().nUsed > t.nHeapRoom) {
        t.pHeapCopy = Room(t.pHeapCopy, t.nHeapRoom, TheHeap().nUsed * 2);
        t.nHeapRoom = TheHeap().nUsed * 2;
    }
    t.nHeapCopy = TheHeap().nUsed;
    const size_t nReady = TheHeap().nReady;
    (void)nReady;
    memcpy(t.pHeapCopy, g_pHeap, t.nHeapCopy);
    for (int i = 0; i < t.nRanges; i++) {
        memcpy(t.apCopies[i], t.aRanges[i].p, t.aRanges[i].n);
    }
    memcpy(t.pStackCopy, t.pStack, nStack);
    t.bChild = true;
    return 0;
}

__attribute__((noinline)) void EndChild(int nStatus) {
    Kept& t = *g_pKept;
    fflush(nullptr);
    for (int i = kFirstFd; i < kFds; i++) {
        const bool bOpen = IsOpen(i);
        if (bOpen && !t.abOpen[i]) {
            _close(i);
        } else if (!bOpen && t.abOpen[i]) {
            Fatal("the child closed a file of its parent");
        }
    }
    t.nStatus = nStatus;
    t.bChild = false;
    t.bBack = true;
    // Committed since, and still there: the heap that is put back has to know it.
    const size_t nReady = TheHeap().nReady;
    reinterpret_cast<Heap*>(t.pHeapCopy)->nReady = nReady;
    volatile char* p = static_cast<volatile char*>(_alloca(65536 + 1024));
    p[0] = 0;
    PutBack(t);
}

void Exit(int nCode) {
    if (g_pKept && g_pKept->bChild) {
        EndChild((nCode & 0xFF) << 8);
    }
    fflush(nullptr);
    ExitProcess(static_cast<UINT>(nCode));
}

pid_t WaitPid(pid_t nPid, int* pnStatus, int) {
    int nStatus = g_pKept->nStatus;
    if (nPid != kForked) {
        const auto it = Processes().find(nPid);
        if (it == Processes().end()) {
            errno = ECHILD;
            return -1;
        }
        DWORD nCode = 0;
        WaitForSingleObject(it->second, INFINITE);
        GetExitCodeProcess(it->second, &nCode);
        CloseHandle(it->second);
        Processes().erase(it);
        nStatus = nCode & 0xC0000000 ? SIGSEGV : static_cast<int>(nCode & 0xFF) << 8;
    }
    if (pnStatus) {
        *pnStatus = nStatus;
    }
    return nPid;
}

// The files that nobody may read or write, with their mode: an access list would be the way of Windows, but Wine then refuses all of
// the file, its attributes and its name too.
std::map<std::pair<dev_t, ino_t>, int> g_aClosed;

int OpenAt(int nDir, const char* szPath, int nFlags, int nMode) {
    struct stat t;
    const bool bThere = fstatat(nDir, szPath, &t, 0) == 0;
    const auto it = bThere ? g_aClosed.find({t.st_dev, t.st_ino}) : g_aClosed.end();
    const int nNeeds = (nFlags & 3) == O_RDONLY ? 0400 : (nFlags & 3) == O_WRONLY ? 0200 : 0600;
    if (it != g_aClosed.end() && (it->second & nNeeds) != nNeeds) {
        errno = EACCES;
        return -1;
    }
    const int nFd = openat(nDir, szPath, nFlags, nMode);
    if (!bThere && nFd >= 0 && fstat(nFd, &t) == 0) {  // a new file can have the number of one that is gone
        g_aClosed.erase({t.st_dev, t.st_ino});
    }
    return nFd;
}

enum { SYS_write, SYS_read, SYS_openat, SYS_fstat, SYS_newfstatat, SYS_flock, SYS_clock_gettime, SYS_fsync, SYS_fdatasync, SYS_renameat2,
       SYS_unlinkat, SYS_mkdirat, SYS_kill, SYS_getpid };

long long Syscall(int n, const intptr_t* pn) {
    const auto Text = [&](int i) { return reinterpret_cast<const char*>(pn[i]); };
    const auto Int = [&](int i) { return static_cast<int>(pn[i]); };
    switch (n) {
        case SYS_write: return WriteTo(Int(0), Text(1), static_cast<size_t>(pn[2]));
        case SYS_read: return read(Int(0), reinterpret_cast<void*>(pn[1]), static_cast<size_t>(pn[2]));
        case SYS_openat: return NoneOpen() ? -1 : OpenAt(Int(0), Text(1), Int(2), Int(3));
        case SYS_fstat: return fstat(Int(0), reinterpret_cast<struct stat*>(pn[1]));
        case SYS_newfstatat: return fstatat(Int(0), Text(1), reinterpret_cast<struct stat*>(pn[2]), Int(3));
        case SYS_flock: return flock(Int(0), Int(1));
        case SYS_clock_gettime: return clock_gettime(static_cast<clockid_t>(pn[0]), reinterpret_cast<struct timespec*>(pn[1]));
        case SYS_fsync: return fsync(Int(0));
        case SYS_fdatasync: return fdatasync(Int(0));
        case SYS_renameat2: return renameat(Int(0), Text(1), Int(2), Text(3));
        case SYS_unlinkat: return unlinkat(Int(0), Text(1), Int(2));
        case SYS_mkdirat: return mkdirat(Int(0), Text(1), Int(2));
        case SYS_getpid: return static_cast<long long>(GetCurrentProcessId());
        case SYS_kill:
            if (!g_pKept || !g_pKept->bChild) {
                Fatal("killed outside of a fork");
            }
            EndChild(Int(1));
    }
    Fatal("a system call that is not here");
}

void* Symbol(void*, const char* szName) {
    if (strcmp(szName, "opendir") == 0) {
        return reinterpret_cast<void*>(OpenFolder);
    }
    if (strcmp(szName, "fdopendir") == 0) {
        return reinterpret_cast<void*>(static_cast<DIR* (*)(int)>(fdopendir));
    }
    if (strcmp(szName, "readdir") == 0) {
        return reinterpret_cast<void*>(static_cast<struct dirent* (*)(DIR*)>(readdir));
    }
    Fatal("a symbol that is not here");
}

ssize_t ReadLink(const char* szPath, char* szTo, size_t nSize) {
    std::wstring s(PATH_MAX, L'\0');
    if (strcmp(szPath, "/proc/self/exe") == 0) {
        s.resize(GetModuleFileNameW(nullptr, &s[0], PATH_MAX));
    } else {
        constexpr char kFd[] = "/proc/self/fd/";
        if (strncmp(szPath, kFd, sizeof(kFd) - 1) != 0) {
            Fatal("a link that is not here");
        }
        const HANDLE h = reinterpret_cast<HANDLE>(_get_osfhandle(atoi(szPath + sizeof(kFd) - 1)));
        s.resize(GetFinalPathNameByHandleW(h, &s[0], PATH_MAX, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS));
    }
    const std::string sOut = WithoutDrive(WindowsFiles::FromWide(s));
    if (sOut.empty()) {
        errno = ENOENT;
        return -1;
    }
    const size_t n = std::min(sOut.size(), nSize);
    memcpy(szTo, sOut.data(), n);
    return static_cast<ssize_t>(n);
}

char* MakeTemp(char* szTemplate) {
    g_bNoDrive = szTemplate[0] == '/' && !TestHost_bDrives;
    if (szTemplate[0] == '/') {
        SetCurrentDirectoryW(L"C:\\");
        mkdir("/tmp", 0755);
    }
    char* const pEnd = szTemplate + strlen(szTemplate) - 6;
    for (unsigned n = GetCurrentProcessId() * 1000 + GetTickCount() % 1000;; n++) {
        for (unsigned i = 0, nLeft = n; i < 6; i++, nLeft /= 26) {
            pEnd[i] = static_cast<char>('a' + nLeft % 26);
        }
        if (mkdir(szTemplate, 0755) == 0) {
            return szTemplate;
        }
        if (errno != EEXIST) {
            return nullptr;
        }
    }
}

char* RealPath(const char* szPath, char* szReal) {
    char sz[PATH_MAX];
    if (!realpath(szPath, sz)) {
        return nullptr;
    }
    return szReal ? Give(WithoutDrive(sz), szReal, PATH_MAX) : strdup(WithoutDrive(sz).c_str());
}

char* WorkFolder(char* szTo, size_t nSize) {
    wchar_t sz[MAX_PATH];
    return GetCurrentDirectoryW(MAX_PATH, sz) ? Give(WithoutDrive(WindowsFiles::FromWide(sz)), szTo, nSize) : nullptr;
}

int SetEnv(const char* szName, const char* szValue, int) { return _putenv_s(szName, szValue); }

int SymLink(const char* szTo, const char* szPath) {
    std::wstring sPath;
    if (!WindowsFiles::ToWide(szPath, &sPath)) {
        return -1;
    }
    std::wstring sTo = std::filesystem::path(szTo).wstring();
    std::replace(sTo.begin(), sTo.end(), L'/', L'\\');
    if (!CreateSymbolicLinkW(sPath.c_str(), sTo.c_str(), 2 /* without administrator, in developer mode */)) {
        errno = WindowsFiles::ErrnoOf(GetLastError());
        return -1;
    }
    return 0;
}

int SetMode(const char* szPath, int nMode) {
    struct stat t;
    if (stat(szPath, &t) != 0) {
        return -1;
    }
    if ((nMode & 0600) == 0600) {
        g_aClosed.erase({t.st_dev, t.st_ino});
        return chmod(szPath, nMode);
    }
    g_aClosed[{t.st_dev, t.st_ino}] = nMode;
    return 0;
}

bool FolderAway(const std::string& sFrom, const std::string& sTo) {
    std::wstring s, sNew;
    return WindowsFiles::ToWide(sFrom.c_str(), &s) && WindowsFiles::ToWide(sTo.c_str(), &sNew) && MoveFileW(s.c_str(), sNew.c_str());
}

bool IsWine() { return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr; }

bool IsClosed(const std::string& sPath) {
    struct stat t;
    return stat(sPath.c_str(), &t) == 0 && g_aClosed.count({t.st_dev, t.st_ino});
}

bool HasLinks() {
    static const bool s_b = [] {
        wchar_t sz[MAX_PATH + 2];
        GetTempPathW(MAX_PATH + 2, sz);
        const std::wstring s = std::wstring(sz) + L"d2-test-link-" + std::to_wstring(GetCurrentProcessId());
        CreateSymbolicLinkW(s.c_str(), L"nowhere", 2);
        const DWORD n = GetFileAttributesW(s.c_str());
        DeleteFileW(s.c_str());
        const bool b = n != INVALID_FILE_ATTRIBUTES && (n & FILE_ATTRIBUTE_REPARSE_POINT);
        if (!b) {
            printf("not checked: symbolic links, none can be made here\n");
        }
        return b;
    }();
    return s_b;
}

// By the shim: a file that is still open goes at once, as on Linux.
void RemoveAll(const std::string& sPath) {
    struct stat t;
    if (lstat(sPath.c_str(), &t) != 0) {
        return;
    }
    if (!S_ISDIR(t.st_mode)) {
        unlink(sPath.c_str());
        return;
    }
    std::vector<std::string> as;
    if (DIR* p = opendir(sPath.c_str())) {
        while (const struct dirent* pt = readdir(p)) {
            as.push_back(pt->d_name);
        }
        closedir(p);
    }
    for (const std::string& s : as) {
        if (s != "." && s != "..") {
            RemoveAll(sPath + "/" + s);
        }
    }
    rmdir(sPath.c_str());
}

// "rm -rf 'x'" and "cp 'a' 'b'".
int Shell(const char* szCommand) {
    const std::string s = szCommand;
    std::vector<std::string> as;
    for (size_t n = 0; (n = s.find('\'', n)) != std::string::npos;) {
        const size_t nEnd = s.find('\'', n + 1);
        as.push_back(s.substr(n + 1, nEnd - n - 1));
        n = nEnd + 1;
    }
    std::error_code tError;
    if (s.compare(0, 6, "rm -rf") == 0 && as.size() == 1) {
        RemoveAll(as[0]);
        return access(as[0].c_str(), F_OK) == 0;
    } else if (s.compare(0, 3, "cp ") == 0 && as.size() == 2) {
        std::filesystem::copy_file(as[0], as[1], tError);
    } else {
        Fatal("a command that is not here");
    }
    return tError ? 1 : 0;
}

int Limit(int nWhat, struct rlimit* pt) {
    pt->rlim_cur = nWhat == 1 ? g_nFileLimit : g_nOpenLimit;
    pt->rlim_max = ~0ul;
    return 0;
}
int SetLimit(int nWhat, const struct rlimit* pt) {
    (nWhat == 1 ? g_nFileLimit : g_nOpenLimit) = pt->rlim_cur;
    return 0;
}

int HardLink(const char* szFrom, const char* szTo) {
    std::wstring sFrom, sTo;
    if (WindowsFiles::ToWide(szFrom, &sFrom) && WindowsFiles::ToWide(szTo, &sTo) && CreateHardLinkW(sTo.c_str(), sFrom.c_str(), nullptr)) {
        return 0;
    }
    errno = WindowsFiles::ErrnoOf(GetLastError());
    return -1;
}

int SetTimes(int, const char* szPath, const struct timespec* atTimes, int) {
    std::wstring s;
    FILETIME at[2];
    for (int i = 0; i < 2; i++) {
        const uint64_t n = 116444736000000000ull + static_cast<uint64_t>(atTimes[i].tv_sec) * 10000000;
        at[i] = {static_cast<DWORD>(n), static_cast<DWORD>(n >> 32)};
    }
    WindowsFiles::ToWide(szPath, &s);
    const HANDLE h = CreateFileW(s.c_str(), FILE_WRITE_ATTRIBUTES, 7, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    const bool bOk = h != INVALID_HANDLE_VALUE && SetFileTime(h, nullptr, &at[0], &at[1]);
    CloseHandle(h);
    return bOk ? 0 : -1;
}

int Spawn(pid_t* pnPid, const char* szPath, const posix_spawn_file_actions_t* ptActions, char* const* aszArgs, char* const* aszEnv) {
    const auto Wide = [](const std::string& s) {
        std::wstring sOut(s.size(), L'\0');
        sOut.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &sOut[0], static_cast<int>(s.size()))));
        return sOut;
    };
    std::map<std::string, std::string> tEnv;
    const auto Put = [&](const std::string& s) {
        const size_t n = s.find('=', 1);
        std::string sName = s.substr(0, n);
        std::transform(sName.begin(), sName.end(), sName.begin(), [](char c) { return static_cast<char>(toupper(c)); });
        tEnv[sName] = s;
    };
    LPWCH pOld = GetEnvironmentStringsW();  // Windows can't start a program without some of its own
    for (LPWCH p = pOld; *p; p += wcslen(p) + 1) {
        Put(WindowsFiles::Utf8(p));
    }
    FreeEnvironmentStringsW(pOld);
    for (int i = 0; aszEnv && aszEnv[i]; i++) {
        Put(aszEnv[i]);
    }
    std::wstring sEnv, sLine;
    for (const auto& t : tEnv) {
        sEnv += Wide(t.second) + L'\0';
    }
    for (int i = 0; aszArgs[i]; i++) {
        sLine += (i ? L" \"" : L"\"") + Wide(aszArgs[i]) + L"\"";
    }
    std::wstring sPath;
    WindowsFiles::ToWide(szPath, &sPath);
    STARTUPINFOW tStart = {};
    tStart.cb = sizeof(tStart);
    HANDLE hErrors = INVALID_HANDLE_VALUE;
    if (ptActions && !ptActions->sErrors.empty()) {
        std::wstring sErrors;
        SECURITY_ATTRIBUTES tInherit = {sizeof(tInherit), nullptr, TRUE};
        WindowsFiles::ToWide(ptActions->sErrors.c_str(), &sErrors);
        hErrors = CreateFileW(sErrors.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &tInherit, CREATE_ALWAYS, 0, nullptr);
        tStart.dwFlags = STARTF_USESTDHANDLES;
        tStart.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        tStart.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        tStart.hStdError = hErrors;
    }
    PROCESS_INFORMATION tProcess;
    const BOOL bOk = CreateProcessW(sPath.c_str() + 4, &sLine[0], nullptr, nullptr, hErrors != INVALID_HANDLE_VALUE, CREATE_UNICODE_ENVIRONMENT,
                                    &sEnv[0], nullptr, &tStart, &tProcess);
    const DWORD nError = GetLastError();
    if (hErrors != INVALID_HANDLE_VALUE) {
        CloseHandle(hErrors);
    }
    if (!bOk) {
        return WindowsFiles::ErrnoOf(nError);
    }
    CloseHandle(tProcess.hThread);
    Processes()[tProcess.dwProcessId] = tProcess.hProcess;
    *pnPid = tProcess.dwProcessId;
    return 0;
}

}  // namespace TestHost
