// SPDX-License-Identifier: AGPL-3.0-or-later
// The kernel calls of KernelWindows.h over the real ones, with the results and errors KernelFiles.cpp, KernelProcess.cpp and
// KernelThreads.cpp give on Linux, and the handle table for what is no handle of Windows: the registry's keys and the finds.
//
// A file handle is a real one, so that ReadFile, SetFilePointer, CreateFileMapping and CloseHandle are the system's. It is opened
// with all sharing: the game shares nothing for its files, and would be in the way of the save code's renames and of itself.
#if defined(_WIN32) && D2_BACKEND_POSIX

#include "Source/StormMac/Win32Posix/WindowsFiles.h"

#include <ctype.h>
#include <strings.h>

#include <algorithm>

#define WIN32POSIX_NO_KERNEL_REDIRECT 1
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"

using namespace Win32Posix;
using WindowsFiles::ToWide;

// ---- the handle table and the last error ----

namespace Win32Posix {

namespace {

struct HandleTable {
    std::mutex tLock;
    std::vector<std::shared_ptr<Object>> aSlots;
};
HandleTable& Table() {
    static HandleTable* s_p = new HandleTable;
    return *s_p;
}
// Odd, which no handle of the system is.
constexpr uintptr_t kFirst = 0x10001;

bool SlotOf(HANDLE h, size_t* pn) {
    const uintptr_t n = reinterpret_cast<uintptr_t>(h);
    *pn = (n - kFirst) / 4;
    return n >= kFirst && (n - kFirst) % 4 == 0;
}

}  // namespace

HANDLE Handle_Insert(std::shared_ptr<Object> pObject) {
    HandleTable& t = Table();
    const std::lock_guard<std::mutex> tGuard(t.tLock);
    const size_t n = static_cast<size_t>(std::find(t.aSlots.begin(), t.aSlots.end(), nullptr) - t.aSlots.begin());
    if (n == t.aSlots.size()) {
        t.aSlots.emplace_back();
    }
    t.aSlots[n] = std::move(pObject);
    return reinterpret_cast<HANDLE>(kFirst + n * 4);
}

std::shared_ptr<Object> Handle_Get(HANDLE hHandle) {
    HandleTable& t = Table();
    const std::lock_guard<std::mutex> tGuard(t.tLock);
    size_t n;
    return SlotOf(hHandle, &n) && n < t.aSlots.size() ? t.aSlots[n] : nullptr;
}

bool Handle_Remove(HANDLE hHandle) {
    std::shared_ptr<Object> pOld;  // let go of outside the lock
    HandleTable& t = Table();
    const std::lock_guard<std::mutex> tGuard(t.tLock);
    size_t n;
    if (!SlotOf(hHandle, &n) || n >= t.aSlots.size() || !t.aSlots[n]) {
        return false;
    }
    pOld.swap(t.aSlots[n]);
    return true;
}

DWORD Handle_Value(HANDLE hHandle) {
    return static_cast<DWORD>(reinterpret_cast<uintptr_t>(hHandle));
}

void SetError(DWORD dwError) {
    SetLastError(dwError);
}

DWORD ErrorFromErrno(int nErrno) {
    switch (nErrno) {
        case 0: return ERROR_SUCCESS;
        case ENOENT: return ERROR_FILE_NOT_FOUND;
        case ENOTDIR: return ERROR_PATH_NOT_FOUND;
        case EMFILE:
        case ENFILE: return ERROR_TOO_MANY_OPEN_FILES;
        case EACCES:
        case EPERM:
        case EROFS:
        case EISDIR: return ERROR_ACCESS_DENIED;
        case EBADF: return ERROR_INVALID_HANDLE;
        case ENOMEM: return ERROR_NOT_ENOUGH_MEMORY;
        case EEXIST: return ERROR_ALREADY_EXISTS;
        case ENOSPC:
        case EDQUOT: return ERROR_DISK_FULL;
        case EINVAL: return ERROR_INVALID_PARAMETER;
        case ENAMETOOLONG: return ERROR_FILENAME_EXCED_RANGE;
        case ENOTEMPTY: return ERROR_DIR_NOT_EMPTY;
        case EBUSY: return ERROR_SHARING_VIOLATION;
        case EIO: return ERROR_IO_DEVICE;
        default: return ERROR_GEN_FAILURE;
    }
}

}  // namespace Win32Posix

// ---- files ----

namespace {

struct FindObject : Object {
    FindObject() : Object(OBJECT_FIND) {}
    std::vector<WIN32_FIND_DATAA> aEntries;
    size_t nNext = 0;
};

const char* LeafOf(const std::string& sPath) {
    const size_t n = sPath.rfind('/');
    return sPath.c_str() + (n == std::string::npos ? 0 : n + 1);
}

DWORD AttributesOf(const struct stat& t, const char* szName) {
    DWORD n = S_ISDIR(t.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
    n |= t.st_mode & 0200 ? 0 : FILE_ATTRIBUTE_READONLY;
    return szName[0] == '.' && strcmp(szName, ".") != 0 && strcmp(szName, "..") != 0 ? n | FILE_ATTRIBUTE_HIDDEN : n;
}

FILETIME FileTimeOf(const timespec& t) {
    const uint64_t n = 116444736000000000ull + static_cast<uint64_t>(t.tv_sec * 10000000 + t.tv_nsec / 100);
    return FILETIME{static_cast<DWORD>(n), static_cast<DWORD>(n >> 32)};
}

// As KernelFiles.cpp matches: FindFirstFile's own takes the short names (8.3) as well, where "*.d2s" finds "x.d2s2".
bool WildMatch(const char* szPattern, const char* szName) {
    if (strcmp(szPattern, "*.*") == 0) {
        return true;
    }
    const char *pStar = nullptr, *pResume = nullptr;
    while (*szName) {
        if (*szPattern == '*') {
            pStar = szPattern++;
            pResume = szName;
        } else if (*szPattern && (*szPattern == '?' || tolower((unsigned char)*szPattern) == tolower((unsigned char)*szName))) {
            szPattern++;
            szName++;
        } else if (pStar) {
            szPattern = pStar + 1;
            szName = ++pResume;
        } else {
            return false;
        }
    }
    while (*szPattern == '*' || (*szPattern == '.' && !szPattern[1])) {
        szPattern++;
    }
    return !*szPattern;
}

bool IsRoot(const std::string& sPath) {
    return sPath.size() == 3 && sPath[1] == ':';
}

BOOL Failed(int nErrno) {
    SetLastError(ErrorFromErrno(nErrno));
    return FALSE;
}

}  // namespace

HANDLE Win32Posix_CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD, LPSECURITY_ATTRIBUTES, DWORD dwCreationDisposition,
                              DWORD dwFlagsAndAttributes, HANDLE) {
    if (!lpFileName || !*lpFileName) {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    const bool bWrite = (dwDesiredAccess & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA)) != 0;
    const std::string sPath =
        dwCreationDisposition == OPEN_EXISTING && !bWrite ? Path_ToPosixForRead(lpFileName) : Path_ToPosix(lpFileName);
    std::wstring sWide;
    if (!ToWide(sPath.c_str(), &sWide)) {
        return INVALID_HANDLE_VALUE;
    }
    // No access at all is a question for the file's attributes in Windows, and reading in the layer.
    const DWORD nAccess = dwDesiredAccess ? dwDesiredAccess : GENERIC_READ;
    // Overlapped reads end before ReadFile returns, as in the layer, and may be of any size and place.
    const DWORD nFlags = dwFlagsAndAttributes & ~static_cast<DWORD>(FILE_FLAG_OVERLAPPED | FILE_FLAG_NO_BUFFERING);
    HANDLE h = INVALID_HANDLE_VALUE;
    WindowsFiles::Patiently([&] {
        h = CreateFileW(sWide.c_str(), nAccess, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, dwCreationDisposition, nFlags, nullptr);
        return h != INVALID_HANDLE_VALUE;
    });
    return h;
}

BOOL Win32Posix_DeleteFileA(LPCSTR lpFileName) {
    return unlink(Path_ToPosix(lpFileName).c_str()) == 0 ? TRUE : Failed(errno);
}

BOOL Win32Posix_CreateDirectoryA(LPCSTR lpPathName, LPSECURITY_ATTRIBUTES) {
    return mkdir(Path_ToPosix(lpPathName).c_str(), 0755) == 0 ? TRUE : Failed(errno);
}

DWORD Win32Posix_GetFileAttributesA(LPCSTR lpFileName) {
    const std::string sPath = Path_ToPosixForRead(lpFileName);
    struct stat t;
    if (stat(sPath.c_str(), &t) != 0) {
        Failed(errno);
        return INVALID_FILE_ATTRIBUTES;
    }
    return AttributesOf(t, LeafOf(sPath));
}

HANDLE Win32Posix_FindFirstFileA(LPCSTR lpFileName, LPWIN32_FIND_DATAA lpFindFileData) {
    const std::string sPattern = lpFileName ? lpFileName : "";
    const size_t nSep = sPattern.find_last_of("\\/");
    const std::string sMask = nSep == std::string::npos ? sPattern : sPattern.substr(nSep + 1);
    if (sMask.empty()) {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    const std::string sDir = Path_ToPosix(nSep == std::string::npos ? "." : sPattern.substr(0, nSep + 1).c_str());
    DIR* pDir = opendir(sDir.c_str());
    if (!pDir) {
        SetLastError(errno == ENOENT ? static_cast<DWORD>(ERROR_PATH_NOT_FOUND) : ErrorFromErrno(errno));
        return INVALID_HANDLE_VALUE;
    }
    auto pFind = std::make_shared<FindObject>();
    while (const struct dirent* p = readdir(pDir)) {
        const bool bDots = strcmp(p->d_name, ".") == 0 || strcmp(p->d_name, "..") == 0;
        struct stat t;
        WIN32_FIND_DATAA tData = {};
        if (!WildMatch(sMask.c_str(), p->d_name) || (bDots && IsRoot(sDir)) || strlen(p->d_name) >= sizeof(tData.cFileName) ||
            stat((sDir + "/" + p->d_name).c_str(), &t) != 0) {
            continue;
        }
        tData.dwFileAttributes = AttributesOf(t, p->d_name);
        tData.ftCreationTime = FileTimeOf(t.st_ctim);
        tData.ftLastAccessTime = FileTimeOf(t.st_atim);
        tData.ftLastWriteTime = FileTimeOf(t.st_mtim);
        tData.nFileSizeHigh = static_cast<DWORD>(static_cast<uint64_t>(t.st_size) >> 32);
        tData.nFileSizeLow = static_cast<DWORD>(t.st_size);
        strcpy(tData.cFileName, p->d_name);
        pFind->aEntries.push_back(tData);
    }
    closedir(pDir);
    if (pFind->aEntries.empty()) {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    std::sort(pFind->aEntries.begin(), pFind->aEntries.end(),
              [](const WIN32_FIND_DATAA& a, const WIN32_FIND_DATAA& b) { return strcasecmp(a.cFileName, b.cFileName) < 0; });
    *lpFindFileData = pFind->aEntries[0];
    pFind->nNext = 1;
    return Handle_Insert(pFind);
}

BOOL Win32Posix_FindNextFileA(HANDLE hFindFile, LPWIN32_FIND_DATAA lpFindFileData) {
    const auto pFind = Handle_GetAs<FindObject>(hFindFile, OBJECT_FIND);
    if (!pFind || pFind->nNext >= pFind->aEntries.size()) {
        SetLastError(pFind ? ERROR_NO_MORE_FILES : ERROR_INVALID_HANDLE);
        return FALSE;
    }
    *lpFindFileData = pFind->aEntries[pFind->nNext++];
    return TRUE;
}

BOOL Win32Posix_FindClose(HANDLE hFindFile) {
    if (!Handle_GetAs<FindObject>(hFindFile, OBJECT_FIND) || !Handle_Remove(hFindFile)) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    return TRUE;
}

// ---- volumes ----

namespace {

bool StatVolume(LPCSTR lpRootPathName, struct statvfs* pt) {
    return statvfs((lpRootPathName ? Path_ToPosix(lpRootPathName) : InstallDir()).c_str(), pt) == 0 || Failed(errno);
}

// The one drive the game sees, as in the layer: it looks through all of them for a CD.
char OwnDrive() {
    const std::string& s = InstallDir();
    return s.size() > 1 && s[1] == ':' ? s[0] : 'C';
}

}  // namespace

// Capped just under 2 GB for the game's 32 bits (KernelFiles.cpp).
BOOL Win32Posix_GetDiskFreeSpaceA(LPCSTR lpRootPathName, LPDWORD lpSectorsPerCluster, LPDWORD lpBytesPerSector,
                                  LPDWORD lpNumberOfFreeClusters, LPDWORD lpTotalNumberOfClusters) {
    struct statvfs t;
    if (!StatVolume(lpRootPathName, &t)) {
        return FALSE;
    }
    constexpr uint64_t kMaxClusters = 0x7FFFFFFF / 4096;
    const auto Put = [](LPDWORD p, uint64_t n) {
        if (p) {
            *p = static_cast<DWORD>(n);
        }
    };
    Put(lpSectorsPerCluster, 8);
    Put(lpBytesPerSector, 512);
    Put(lpNumberOfFreeClusters, std::min(t.f_bavail * t.f_frsize / 4096, kMaxClusters));
    Put(lpTotalNumberOfClusters, std::min(t.f_blocks * t.f_frsize / 4096, kMaxClusters));
    return TRUE;
}

BOOL Win32Posix_GetDiskFreeSpaceExA(LPCSTR lpDirectoryName, PULARGE_INTEGER lpFreeBytesAvailableToCaller,
                                    PULARGE_INTEGER lpTotalNumberOfBytes, PULARGE_INTEGER lpTotalNumberOfFreeBytes) {
    struct statvfs t;
    if (!StatVolume(lpDirectoryName, &t)) {
        return FALSE;
    }
    const auto Put = [&](PULARGE_INTEGER p, uint64_t nBlocks) {
        if (p) {
            p->QuadPart = nBlocks * t.f_frsize;
        }
    };
    Put(lpFreeBytesAvailableToCaller, t.f_bavail);
    Put(lpTotalNumberOfBytes, t.f_blocks);
    Put(lpTotalNumberOfFreeBytes, t.f_bfree);
    return TRUE;
}

DWORD Win32Posix_GetLogicalDriveStringsA(DWORD nBufferLength, LPSTR lpBuffer) {
    const char aDrives[] = {OwnDrive(), ':', '\\', 0, 0};
    if (!lpBuffer || nBufferLength < sizeof(aDrives)) {
        return sizeof(aDrives);
    }
    memcpy(lpBuffer, aDrives, sizeof(aDrives));
    return sizeof(aDrives) - 1;
}

UINT Win32Posix_GetDriveTypeA(LPCSTR lpRootPathName) {
    const bool bOther = lpRootPathName && lpRootPathName[0] && lpRootPathName[1] == ':' && (lpRootPathName[0] | 0x20) != (OwnDrive() | 0x20);
    return bOther ? DRIVE_NO_ROOT_DIR : DRIVE_FIXED;
}

BOOL Win32Posix_GetVolumeInformationA(LPCSTR lpRootPathName, LPSTR lpVolumeNameBuffer, DWORD nVolumeNameSize,
                                      LPDWORD lpVolumeSerialNumber, LPDWORD lpMaximumComponentLength, LPDWORD lpFileSystemFlags,
                                      LPSTR lpFileSystemNameBuffer, DWORD nFileSystemNameSize) {
    std::wstring sPath;
    wchar_t aRoot[MAX_PATH + 1], aName[MAX_PATH + 1], aSystem[MAX_PATH + 1];
    if (!ToWide((lpRootPathName ? Path_ToPosix(lpRootPathName) : InstallDir()).c_str(), &sPath) ||
        !GetVolumePathNameW(sPath.c_str(), aRoot, MAX_PATH + 1) ||
        !GetVolumeInformationW(aRoot, aName, MAX_PATH + 1, lpVolumeSerialNumber, lpMaximumComponentLength, lpFileSystemFlags, aSystem, MAX_PATH + 1)) {
        return FALSE;
    }
    if (lpVolumeNameBuffer && nVolumeNameSize) {
        strlcpy(lpVolumeNameBuffer, WindowsFiles::Utf8(aName).c_str(), nVolumeNameSize);
    }
    if (lpFileSystemNameBuffer && nFileSystemNameSize) {
        strlcpy(lpFileSystemNameBuffer, WindowsFiles::Utf8(aSystem).c_str(), nFileSystemNameSize);
    }
    return TRUE;
}

// ---- modules ----

// The game looks for its files beside its program: that is Game.exe in the data folder, never the folder this one runs from.
DWORD Win32Posix_GetModuleFileNameA(HMODULE hModule, LPSTR lpFilename, DWORD nSize) {
    std::string sPath;
    if (!hModule || hModule == GetModuleHandleW(nullptr)) {
        sPath = Path_ToWindows(InstallDir() + "/Game.exe");
    } else {
        std::wstring s(PATH_MAX, L'\0');
        s.resize(GetModuleFileNameW(hModule, &s[0], PATH_MAX));
        if (s.empty()) {
            return 0;
        }
        sPath = WindowsFiles::Utf8(s);
    }
    const bool bFits = sPath.size() < nSize;
    if (nSize) {
        strlcpy(lpFilename, sPath.c_str(), nSize);
    }
    SetLastError(bFits ? ERROR_SUCCESS : ERROR_INSUFFICIENT_BUFFER);
    return bFits ? static_cast<DWORD>(sPath.size()) : nSize;
}

// None is loaded, as in the layer: the game asks for kernel32, dbghelp or glide3x to take the ways of the original's Windows code,
// and for the version check that a server has sent it (BnDownload.cpp), whose code must not run here.
HMODULE Win32Posix_LoadLibraryA(LPCSTR) {
    SetLastError(ERROR_MOD_NOT_FOUND);
    return nullptr;
}

// ---- critical sections ----

#if D2_HOST_CHECKS
static thread_local int t_nSectionsHeld;
extern "C" int Win32Posix_SectionsHeld() { return t_nSectionsHeld; }
#endif

void Win32Posix_EnterCriticalSection(LPCRITICAL_SECTION p) {
    // One in use has a debug record or -1 there, so that only one nobody initialised is all zero.
    if (!__atomic_load_n(&p->DebugInfo, __ATOMIC_ACQUIRE) && !p->LockCount) {
        static SRWLOCK s_tFirst = SRWLOCK_INIT;
        AcquireSRWLockExclusive(&s_tFirst);
        if (!p->DebugInfo && !p->LockCount) {
            CRITICAL_SECTION t;
            InitializeCriticalSection(&t);
            p->LockCount = t.LockCount;
            p->SpinCount = t.SpinCount;
            __atomic_store_n(&p->DebugInfo, reinterpret_cast<PRTL_CRITICAL_SECTION_DEBUG>(-1), __ATOMIC_RELEASE);
            DeleteCriticalSection(&t);
        }
        ReleaseSRWLockExclusive(&s_tFirst);
    }
    EnterCriticalSection(p);
#if D2_HOST_CHECKS
    t_nSectionsHeld++;
#endif
}

void Win32Posix_LeaveCriticalSection(LPCRITICAL_SECTION p) {
    LeaveCriticalSection(p);
#if D2_HOST_CHECKS
    t_nSectionsHeld--;
#endif
}

// Declared by the headers of mingw-w64 and in none of its libraries.
extern "C" unsigned short __cdecl _rotl16(unsigned short n, unsigned char nBy) {
    nBy &= 15;
    return static_cast<unsigned short>(n << nBy | n >> (16 - nBy));
}

#endif  // _WIN32 && D2_BACKEND_POSIX
