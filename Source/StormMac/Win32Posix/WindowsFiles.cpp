// SPDX-License-Identifier: AGPL-3.0-or-later
// The POSIX file calls over Win32 (WindowsFiles.h).
//
// How a save stays whole
//   - Every handle is opened with all sharing, FILE_SHARE_DELETE too, so that no reader of ours is in the way of a rename.
//   - rename is MoveFileEx with replace and write-through: one step in the journal of NTFS and on the disk when it returns. Where
//     the target is open that fails, and only then the rename with POSIX semantics (Windows 10 1709, NTFS) is asked.
//   - FAT and exFAT have no journal: there a power loss in the rename can lose both names, as it can on Linux.
//   - A name that is deleted goes at once (POSIX semantics), so that a new file can take it while the old one is still open.
// The build looks for the next include to leave d2_platform.h out of this unit (_reads_host in cmake/desktop-windows.cmake).
#if 0
#include "Source/StormMac/Win32Posix/Win32PosixHost.h"
#endif
#if defined(_WIN32) && D2_BACKEND_POSIX

#include "Source/StormMac/Win32Posix/WindowsFiles.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>

#include <stdlib.h>

// The C library has it, the headers of mingw-w64 do not.
extern "C" _invalid_parameter_handler __cdecl _set_thread_local_invalid_parameter_handler(_invalid_parameter_handler);

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <vector>

namespace {

using WindowsFiles::Patiently;
using WindowsFiles::ToWide;

constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
constexpr uint64_t kEpoch = 116444736000000000ull;  // 1970 in 100 ns since 1601
constexpr DWORD kLockAtHigh = 0x40000000;  // far behind the end, so that a lock keeps nobody from reading the file
constexpr LONG kStatusDeletePending = static_cast<LONG>(0xC0000056);

// FileDispositionInformationEx and FileRenameInformationEx, for NtSetInformationFile.
constexpr int kDispositionEx = 64, kRenameEx = 65;
constexpr DWORD kDeleteIt = 1, kDeletePosix = 2, kDeleteReadOnly = 0x10;
constexpr DWORD kRenameReplace = 1, kRenamePosix = 2;

int Fail(DWORD nError) {
    SetLastError(nError);
    errno = WindowsFiles::ErrnoOf(nError);
    return -1;
}
int FailLast() { return Fail(GetLastError()); }
int FailAs(int nErrno, DWORD nError) {
    SetLastError(nError);
    errno = nErrno;
    return -1;
}

class Handle {
public:
    explicit Handle(HANDLE h = INVALID_HANDLE_VALUE) : m_h(h) {}
    ~Handle() { Reset(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE Get() const { return m_h; }
    bool Ok() const { return m_h != INVALID_HANDLE_VALUE; }
    HANDLE Take() {
        HANDLE h = m_h;
        m_h = INVALID_HANDLE_VALUE;
        return h;
    }
    void Reset(HANDLE h = INVALID_HANDLE_VALUE) {
        if (Ok()) {
            const DWORD nError = GetLastError();
            CloseHandle(m_h);
            SetLastError(nError);
        }
        m_h = h;
    }

private:
    HANDLE m_h;
};

// What SetFileInformationByHandle does with FileDispositionInfoEx and FileRenameInfoEx, which it does not know in Wine 9.
bool SetInformation(HANDLE h, int nClass, void* p, size_t nSize) {
    struct IoStatus {
        void* pStatus;
        ULONG_PTR nInformation;
    };
    using SetFile = LONG(NTAPI*)(HANDLE, IoStatus*, void*, ULONG, int);
    using SetErrors = void(NTAPI*)(LONG);
    static const HMODULE s_h = GetModuleHandleW(L"ntdll.dll");
    static const SetFile s_pfnSet = reinterpret_cast<SetFile>(reinterpret_cast<void*>(GetProcAddress(s_h, "NtSetInformationFile")));
    static const SetErrors s_pfnErrors =
        reinterpret_cast<SetErrors>(reinterpret_cast<void*>(GetProcAddress(s_h, "RtlSetLastWin32ErrorAndNtStatusFromNtStatus")));
    if (!s_pfnSet || !s_pfnErrors) {
        SetLastError(ERROR_NOT_SUPPORTED);
        return false;
    }
    IoStatus t = {};
    const LONG n = s_pfnSet(h, &t, p, static_cast<ULONG>(nSize), nClass);
    if (n < 0) {
        s_pfnErrors(n);
    }
    return n >= 0;
}

// ---- descriptors ----

struct Descriptors {
    std::mutex tLock;
    std::map<int, std::wstring> aPaths;  // of the open ones, as they were opened
    std::set<int> aLocked;
};
Descriptors& Open() {
    static Descriptors* s_p = new Descriptors;
    return *s_p;
}

void NoInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {}

// A number that is no open descriptor is an error here, and the end of the program in the C library.
class QuietCrt {
public:
    QuietCrt() : m_pfn(_set_thread_local_invalid_parameter_handler(NoInvalidParameter)) {}
    ~QuietCrt() { _set_thread_local_invalid_parameter_handler(m_pfn); }

private:
    _invalid_parameter_handler m_pfn;
};

HANDLE HandleOf(int nFd) {
    HANDLE h = INVALID_HANDLE_VALUE;
    if (nFd >= 0) {
        const QuietCrt tQuiet;
        h = reinterpret_cast<HANDLE>(_get_osfhandle(nFd));
    }
    if (h == INVALID_HANDLE_VALUE || h == reinterpret_cast<HANDLE>(-2)) {
        FailAs(EBADF, ERROR_INVALID_HANDLE);
        return INVALID_HANDLE_VALUE;
    }
    return h;
}

// ---- what a handle is ----

struct Kind {
    bool bFolder = false;
    bool bLink = false;     // a symbolic link or a junction
    bool bReparse = false;  // also a file that a cloud drive keeps, which is a file as any other
    DWORD nAttributes = 0;
};

bool Look(HANDLE h, Kind* pt) {
    FILE_ATTRIBUTE_TAG_INFO tTag = {};
    if (!GetFileInformationByHandleEx(h, FileAttributeTagInfo, &tTag, sizeof(tTag))) {
        BY_HANDLE_FILE_INFORMATION tInfo;  // a file system without tags has no links
        if (!GetFileInformationByHandle(h, &tInfo)) {
            return false;
        }
        tTag.FileAttributes = tInfo.dwFileAttributes & ~static_cast<DWORD>(FILE_ATTRIBUTE_REPARSE_POINT);
    }
    pt->nAttributes = tTag.FileAttributes;
    pt->bFolder = (tTag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    pt->bReparse = (tTag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    pt->bLink = pt->bReparse && IsReparseTagNameSurrogate(tTag.ReparseTag);
    return true;
}

// What a path is itself, not what it leads to.
bool LookAt(const std::wstring& sPath, Kind* pt) {
    const Handle t(CreateFileW(sPath.c_str(), FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    return t.Ok() && Look(t.Get(), pt);
}

// The path a handle has now; one opened before its folder got another name has the new one.
bool PathOf(HANDLE h, std::wstring* ps) {
    std::wstring s(512, L'\0');
    for (;;) {
        const DWORD n = GetFinalPathNameByHandleW(h, &s[0], static_cast<DWORD>(s.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (n == 0) {
            return false;
        }
        const bool bFits = n < s.size();
        s.resize(n);
        if (bFits) {
            *ps = s;
            return true;
        }
    }
}

// Some drivers of RAM disks and mounted folders can't say the path of a handle; then it is the one it was opened by.
bool PathOf(int nFd, std::wstring* ps) {
    const HANDLE h = HandleOf(nFd);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    if (PathOf(h, ps)) {
        return true;
    }
    Descriptors& t = Open();
    const std::lock_guard<std::mutex> tGuard(t.tLock);
    const auto it = t.aPaths.find(nFd);
    if (it == t.aPaths.end()) {
        FailLast();
        return false;
    }
    *ps = it->second;
    return true;
}

bool IsAbsolute(const char* sz) {
    return sz[0] == '/' || sz[0] == '\\' || (((sz[0] | 0x20) >= 'a' && (sz[0] | 0x20) <= 'z') && sz[1] == ':');
}

// No folder above an open one can get another name in Windows, so this is as sure as the system's own openat.
bool PathAt(int nDir, const char* szPath, std::wstring* ps) {
    if (!szPath || !*szPath) {
        FailAs(szPath ? ENOENT : EFAULT, ERROR_PATH_NOT_FOUND);
        return false;
    }
    if (nDir == AT_FDCWD || IsAbsolute(szPath)) {
        return ToWide(szPath, ps);
    }
    std::wstring sDir;
    return PathOf(nDir, &sDir) && ToWide((WindowsFiles::FromWide(sDir) + "/" + szPath).c_str(), ps);
}

// "The path was not found" is one error for two of POSIX: a folder above is missing, or is a file.
int FailPath(const std::wstring& sPath, DWORD nError) {
    if (nError != ERROR_PATH_NOT_FOUND) {
        return Fail(nError);
    }
    std::wstring s = sPath;
    for (size_t n = s.rfind(L'\\'); n != std::wstring::npos && n > 6; n = s.rfind(L'\\')) {
        s.resize(n);
        const DWORD nAttributes = GetFileAttributesW(s.c_str());
        if (nAttributes != INVALID_FILE_ATTRIBUTES) {
            return FailAs(nAttributes & FILE_ATTRIBUTE_DIRECTORY ? ENOENT : ENOTDIR, nError);
        }
    }
    return FailAs(ENOENT, nError);
}

timespec TimeOf(uint64_t n) {
    timespec t;
    const int64_t nSince = static_cast<int64_t>(n - kEpoch);
    t.tv_sec = nSince >= 0 ? nSince / 10000000 : -((-nSince + 9999999) / 10000000);
    t.tv_nsec = static_cast<long>((nSince - t.tv_sec * 10000000) * 100);
    return t;
}
uint64_t Join(DWORD nHigh, DWORD nLow) { return static_cast<uint64_t>(nHigh) << 32 | nLow; }

int StatOf(HANDLE h, bool bLinkItself, struct stat* pt) {
    *pt = {};
    const DWORD nType = GetFileType(h) & ~static_cast<DWORD>(FILE_TYPE_REMOTE);
    if (nType != FILE_TYPE_DISK) {
        pt->st_mode = (nType == FILE_TYPE_PIPE ? 0x1000u : 0x2000u) | 0600u;
        return 0;
    }
    BY_HANDLE_FILE_INFORMATION t;
    Kind tKind;
    if (!GetFileInformationByHandle(h, &t) || !Look(h, &tKind)) {
        return FailLast();
    }
    pt->st_dev = t.dwVolumeSerialNumber;
    pt->st_ino = Join(t.nFileIndexHigh, t.nFileIndexLow);
    pt->st_nlink = t.nNumberOfLinks;
    const bool bLink = bLinkItself && tKind.bLink;
    pt->st_mode = bLink ? S_IFLNK | 0777u : tKind.bFolder ? 0x4000u | 0755u : 0x8000u | (tKind.nAttributes & FILE_ATTRIBUTE_READONLY ? 0444u : 0644u);
    pt->st_size = tKind.bFolder || bLink ? 0 : static_cast<off_t>(Join(t.nFileSizeHigh, t.nFileSizeLow));
    pt->st_atim = TimeOf(Join(t.ftLastAccessTime.dwHighDateTime, t.ftLastAccessTime.dwLowDateTime));
    pt->st_mtim = TimeOf(Join(t.ftLastWriteTime.dwHighDateTime, t.ftLastWriteTime.dwLowDateTime));
    FILE_BASIC_INFO tBasic;
    const bool bChange = GetFileInformationByHandleEx(h, FileBasicInfo, &tBasic, sizeof(tBasic)) && tBasic.ChangeTime.QuadPart > 0;
    pt->st_ctim = bChange ? TimeOf(static_cast<uint64_t>(tBasic.ChangeTime.QuadPart)) : pt->st_mtim;
    return 0;
}

int StatPath(const std::wstring& sPath, bool bLinkItself, struct stat* pt) {
    Handle t;
    const DWORD nFlags = FILE_FLAG_BACKUP_SEMANTICS | (bLinkItself ? FILE_FLAG_OPEN_REPARSE_POINT : 0);
    t.Reset(CreateFileW(sPath.c_str(), FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING, nFlags, nullptr));
    if (!t.Ok()) {
        const DWORD nError = GetLastError();
        // One that is just being deleted is no longer there.
        return nError == ERROR_ACCESS_DENIED && WindowsFiles::IsPassing(nError) ? FailAs(ENOENT, ERROR_FILE_NOT_FOUND) : FailPath(sPath, nError);
    }
    return StatOf(t.Get(), bLinkItself, pt);
}

int OpenWide(const std::wstring& sPath, int nFlags, int nMode) {
    const int nWay = nFlags & 3;
    const bool bWrites = nWay != O_RDONLY;
    DWORD nAccess = bWrites ? FILE_READ_ATTRIBUTES : GENERIC_READ;
    if (bWrites) {
        nAccess |= nFlags & O_APPEND ? FILE_APPEND_DATA | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE | READ_CONTROL : GENERIC_WRITE;
    }
    if (nWay == O_RDWR) {
        nAccess |= GENERIC_READ;
    }
    const bool bMakes = (nFlags & O_CREAT) != 0;
    const DWORD nHow = !bMakes ? OPEN_EXISTING : nFlags & O_EXCL ? CREATE_NEW : OPEN_ALWAYS;
    const DWORD nAttributes = bMakes && nMode && !(nMode & 0200) ? FILE_ATTRIBUTE_READONLY : FILE_ATTRIBUTE_NORMAL;
    DWORD nMore = FILE_FLAG_BACKUP_SEMANTICS | (nFlags & O_NOFOLLOW ? FILE_FLAG_OPEN_REPARSE_POINT : 0);
    Handle t;
    Kind tKind;
    for (;;) {
        const auto Try = [&] {
            t.Reset(CreateFileW(sPath.c_str(), nAccess, kShareAll, nullptr, nHow, nAttributes | nMore, nullptr));
            return t.Ok();
        };
        if (!Patiently(Try)) {
            const DWORD nError = GetLastError();
            if (bWrites && nError == ERROR_ACCESS_DENIED && LookAt(sPath, &tKind) && tKind.bFolder && !tKind.bLink) {
                return FailAs(EISDIR, nError);
            }
            if (bWrites && nError == ERROR_ACCESS_DENIED && (nFlags & O_NOFOLLOW) && LookAt(sPath, &tKind) && tKind.bLink) {
                return FailAs(ELOOP, nError);
            }
            SetLastError(nError);
            return FailPath(sPath, nError);
        }
        if (GetFileType(t.Get()) != FILE_TYPE_DISK) {
            return FailAs(ENXIO, ERROR_BAD_DEVICE);
        }
        if (!Look(t.Get(), &tKind)) {
            return FailLast();
        }
        if (!(nMore & FILE_FLAG_OPEN_REPARSE_POINT) || !tKind.bReparse) {
            break;
        }
        if (tKind.bLink) {
            return FailAs(nFlags & O_DIRECTORY ? ENOTDIR : ELOOP, ERROR_CANT_RESOLVE_FILENAME);
        }
        nMore &= ~static_cast<DWORD>(FILE_FLAG_OPEN_REPARSE_POINT);  // a cloud drive's: opened this way it would not be fetched
    }
    if (tKind.bFolder ? bWrites || bMakes : (nFlags & O_DIRECTORY) != 0) {
        return FailAs(tKind.bFolder ? EISDIR : ENOTDIR, tKind.bFolder ? ERROR_ACCESS_DENIED : ERROR_DIRECTORY);
    }
    if (nFlags & O_TRUNC && bWrites) {
        FILE_END_OF_FILE_INFO tEnd = {};
        if (!Patiently([&] { return SetFileInformationByHandle(t.Get(), FileEndOfFileInfo, &tEnd, sizeof(tEnd)) != 0; })) {
            return FailLast();
        }
    }
    int nFd;
    {
        const QuietCrt tQuiet;
        nFd = _open_osfhandle(reinterpret_cast<intptr_t>(t.Get()), _O_BINARY | _O_NOINHERIT | (nFlags & O_APPEND ? _O_APPEND : 0));
    }
    if (nFd < 0) {
        return FailAs(EMFILE, ERROR_TOO_MANY_OPEN_FILES);
    }
    (void)t.Take();
    Descriptors& tOpen = Open();
    const std::lock_guard<std::mutex> tGuard(tOpen.tLock);
    tOpen.aPaths[nFd] = sPath;
    return nFd;
}

// ---- names ----

bool SetReadOnly(const std::wstring& sPath, bool bReadOnly) {
    const DWORD n = GetFileAttributesW(sPath.c_str());
    const DWORD nNew = bReadOnly ? n | FILE_ATTRIBUTE_READONLY : n & ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY);
    return n != INVALID_FILE_ATTRIBUTES && n != nNew && SetFileAttributesW(sPath.c_str(), nNew ? nNew : FILE_ATTRIBUTE_NORMAL);
}

bool IsNotKnown(DWORD nError) {
    return nError == ERROR_INVALID_PARAMETER || nError == ERROR_NOT_SUPPORTED || nError == ERROR_INVALID_FUNCTION || nError == ERROR_CALL_NOT_IMPLEMENTED ||
           nError == ERROR_INVALID_LEVEL || nError == ERROR_BAD_COMMAND;
}

bool DeleteOnce(const std::wstring& sPath) {
    const Handle t(CreateFileW(sPath.c_str(), DELETE | FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!t.Ok()) {
        return false;
    }
    DWORD nHow = kDeleteIt | kDeletePosix | kDeleteReadOnly;
    if (SetInformation(t.Get(), kDispositionEx, &nHow, sizeof(nHow))) {
        return true;
    }
    if (!IsNotKnown(GetLastError())) {
        return false;
    }
    const bool bWasReadOnly = SetReadOnly(sPath, false);
    FILE_DISPOSITION_INFO tOld = {};
    tOld.DeleteFile = TRUE;
    if (SetFileInformationByHandle(t.Get(), FileDispositionInfo, &tOld, sizeof(tOld))) {
        return true;
    }
    const DWORD nError = GetLastError();
    if (bWasReadOnly) {
        SetReadOnly(sPath, true);
    }
    SetLastError(nError);
    return false;
}

int Delete(const std::wstring& sPath, bool bFolder) {
    Kind t;
    if (!LookAt(sPath, &t)) {
        const DWORD nError = GetLastError();
        return nError == ERROR_ACCESS_DENIED && WindowsFiles::IsPassing(nError) ? FailAs(ENOENT, ERROR_FILE_NOT_FOUND) : FailPath(sPath, nError);
    }
    if (bFolder != (t.bFolder && !t.bLink)) {
        return FailAs(bFolder ? ENOTDIR : EISDIR, bFolder ? ERROR_DIRECTORY : ERROR_ACCESS_DENIED);
    }
    return Patiently([&] { return DeleteOnce(sPath); }) ? 0 : FailLast();
}

bool RenamePosix(const std::wstring& sFrom, const std::wstring& sTo) {
    const Handle t(CreateFileW(sFrom.c_str(), DELETE | FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_WRITE_THROUGH, nullptr));
    if (!t.Ok()) {
        return false;
    }
    const std::wstring sNtTo = L"\\??\\" + sTo.substr(4);
    const size_t nName = sNtTo.size() * sizeof(wchar_t);
    std::vector<uint64_t> aRoom((sizeof(FILE_RENAME_INFO) + nName + sizeof(wchar_t)) / sizeof(uint64_t) + 1);
    FILE_RENAME_INFO* p = reinterpret_cast<FILE_RENAME_INFO*>(aRoom.data());
    const DWORD nHow = kRenameReplace | kRenamePosix;
    memcpy(p, &nHow, sizeof(nHow));  // Flags lies over ReplaceIfExists
    p->FileNameLength = static_cast<DWORD>(nName);
    memcpy(p->FileName, sNtTo.c_str(), nName + sizeof(wchar_t));
    return SetInformation(t.Get(), kRenameEx, p, sizeof(FILE_RENAME_INFO) + nName);
}

bool IsHeld(const std::wstring& sPath) {
    const Handle t(CreateFileW(sPath.c_str(), DELETE, kShareAll, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    return !t.Ok() && WindowsFiles::IsPassing(GetLastError());
}

#if WINDOWS_FILES_AS_NTFS
// For the tests under Wine, which lets a folder with open files in it have another name. NTFS does not.
bool HasOpenBelow(const std::wstring& sFolder) {
    Descriptors& t = Open();
    const std::lock_guard<std::mutex> tGuard(t.tLock);
    return std::any_of(t.aPaths.begin(), t.aPaths.end(), [&](const auto& tOne) {
        return tOne.second.size() > sFolder.size() && _wcsnicmp(tOne.second.c_str(), sFolder.c_str(), sFolder.size()) == 0 &&
               tOne.second[sFolder.size()] == L'\\';
    });
}
#endif

bool RenameOnce(const std::wstring& sFrom, const std::wstring& sTo, bool bFolder) {
#if WINDOWS_FILES_AS_NTFS
    if (bFolder && HasOpenBelow(sFrom)) {
        SetLastError(ERROR_SHARING_VIOLATION);
        return false;
    }
#endif
    // Whoever held the file at the refusal may have let go before IsHeld looks, and a mapped file refuses while IsHeld may open it:
    // only refusals over 60 ms that nobody explains count.
    DWORD nError = ERROR_SUCCESS;
    for (int i = 0; i < 4; ++i) {
        if (i > 0) {
            Sleep(10 * i);
        }
        if (MoveFileExW(sFrom.c_str(), sTo.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return true;
        }
        nError = GetLastError();
        if (nError != ERROR_ACCESS_DENIED && nError != ERROR_SHARING_VIOLATION) {
            return false;
        }
        if (!bFolder && RenamePosix(sFrom, sTo)) {
            return true;
        }
        // Of a folder nobody can tell whether a file in it is held.
        if (bFolder || IsHeld(sFrom) || IsHeld(sTo)) {
            nError = ERROR_SHARING_VIOLATION;
            break;
        }
    }
    SetLastError(nError);
    return false;
}

int RenameWide(const std::wstring& sFrom, const std::wstring& sTo) {
    Kind tFrom, tTo;
    if (!LookAt(sFrom, &tFrom)) {
        return FailPath(sFrom, GetLastError());
    }
    const bool bFolder = tFrom.bFolder && !tFrom.bLink;
    const bool bOver = LookAt(sTo, &tTo) &&
                       CompareStringOrdinal(sFrom.c_str(), -1, sTo.c_str(), -1, TRUE) != CSTR_EQUAL;  // the file system's own upper case
    bool bWasReadOnly = false;
    if (bOver) {
        const bool bOverFolder = tTo.bFolder && !tTo.bLink;
        if (bFolder != bOverFolder) {
            return FailAs(bFolder ? ENOTDIR : EISDIR, bFolder ? ERROR_DIRECTORY : ERROR_ACCESS_DENIED);
        }
        if (bFolder && Delete(sTo, true) != 0) {  // an empty one gives way
            return -1;
        }
        bWasReadOnly = !bFolder && (tTo.nAttributes & FILE_ATTRIBUTE_READONLY) && SetReadOnly(sTo, false);
    }
    if (Patiently([&] { return RenameOnce(sFrom, sTo, bFolder); })) {
        return 0;
    }
    const DWORD nError = GetLastError();
    if (bWasReadOnly) {
        SetReadOnly(sTo, true);
    }
    return FailPath(sTo, nError);
}

int MakeFolder(const std::wstring& sPath) {
    if (Patiently([&] { return CreateDirectoryW(sPath.c_str(), nullptr) != 0; })) {
        return 0;
    }
    const DWORD nError = GetLastError();
    // A drive's own folder answers "access denied".
    return GetFileAttributesW(sPath.c_str()) != INVALID_FILE_ATTRIBUTES ? FailAs(EEXIST, ERROR_ALREADY_EXISTS) : FailPath(sPath, nError);
}

// Where the file is read or written, without moving the place it stands at.
ssize_t At(int nFd, void* p, size_t nSize, off_t nAt, bool bWrite) {
    const HANDLE h = HandleOf(nFd);
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    LARGE_INTEGER nZero = {}, nStood = {};
    if (nAt < 0 || !SetFilePointerEx(h, nZero, &nStood, FILE_CURRENT)) {
        return FailAs(nAt < 0 ? EINVAL : ESPIPE, ERROR_SEEK);
    }
    OVERLAPPED t = {};
    t.Offset = static_cast<DWORD>(nAt);
    t.OffsetHigh = static_cast<DWORD>(static_cast<uint64_t>(nAt) >> 32);
    const DWORD nAsk = static_cast<DWORD>(std::min<size_t>(nSize, 0x7FFFF000));
    DWORD nDone = 0;
    const bool bOk = Patiently([&] { return (bWrite ? WriteFile(h, p, nAsk, &nDone, &t) : ReadFile(h, p, nAsk, &nDone, &t)) != 0; });
    const DWORD nError = GetLastError();
    SetFilePointerEx(h, nStood, nullptr, FILE_BEGIN);
    if (!bOk && !(!bWrite && nError == ERROR_HANDLE_EOF)) {
        return Fail(nError);
    }
    return static_cast<ssize_t>(nDone);
}

int SetModeOf(HANDLE h, int nMode) {
    FILE_BASIC_INFO t = {};
    FILE_BASIC_INFO tNew = {};  // a time of 0 stays as it is
    if (!GetFileInformationByHandleEx(h, FileBasicInfo, &t, sizeof(t))) {
        return FailLast();
    }
    const DWORD nPlain = t.FileAttributes & ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_NORMAL);
    tNew.FileAttributes = nMode & 0200 ? nPlain : nPlain | FILE_ATTRIBUTE_READONLY;
    tNew.FileAttributes = tNew.FileAttributes ? tNew.FileAttributes : FILE_ATTRIBUTE_NORMAL;
    const bool bSame = !(t.FileAttributes & FILE_ATTRIBUTE_READONLY) == ((nMode & 0200) != 0) || (t.FileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    return bSame || SetFileInformationByHandle(h, FileBasicInfo, &tNew, sizeof(tNew)) ? 0 : FailLast();
}

}  // namespace

// ---- WindowsFiles ----

namespace WindowsFiles {

int ErrnoOf(unsigned long nError) {
    switch (nError) {
    case ERROR_SUCCESS: return 0;
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_DRIVE:
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME: return ENOENT;
    case ERROR_TOO_MANY_OPEN_FILES: return EMFILE;
    case ERROR_ACCESS_DENIED:
    case ERROR_PRIVILEGE_NOT_HELD:
    case ERROR_VIRUS_INFECTED:
    case ERROR_VIRUS_DELETED: return EACCES;
    case ERROR_INVALID_HANDLE: return EBADF;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY:
    case ERROR_NO_SYSTEM_RESOURCES:
    case ERROR_NOT_ENOUGH_QUOTA: return ENOMEM;
    case ERROR_WRITE_PROTECT: return EROFS;
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_USER_MAPPED_FILE:
    case ERROR_DELETE_PENDING:
    case ERROR_BUSY: return EBUSY;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS: return EEXIST;
    case ERROR_NOT_SAME_DEVICE: return EXDEV;
    case ERROR_DIRECTORY: return ENOTDIR;
    case ERROR_DIR_NOT_EMPTY: return ENOTEMPTY;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL: return ENOSPC;
    case ERROR_DISK_QUOTA_EXCEEDED: return ENOSPC;  // strerror has no text for EDQUOT here
    case ERROR_FILE_TOO_LARGE: return EFBIG;
    case ERROR_FILENAME_EXCED_RANGE:
    case ERROR_BUFFER_OVERFLOW: return ENAMETOOLONG;
    case ERROR_CANT_RESOLVE_FILENAME: return ELOOP;
    case ERROR_INVALID_NAME:
    case ERROR_BAD_PATHNAME:
    case ERROR_INVALID_PARAMETER:
    case ERROR_NEGATIVE_SEEK: return EINVAL;
    case ERROR_INVALID_FUNCTION:
    case ERROR_NOT_SUPPORTED:
    case ERROR_CALL_NOT_IMPLEMENTED: return ENOTSUP;
    case ERROR_BROKEN_PIPE:
    case ERROR_NO_DATA: return EPIPE;
    default: return EIO;
    }
}

bool IsPassing(unsigned long nError) {
    switch (nError) {
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_USER_MAPPED_FILE:
    case ERROR_DELETE_PENDING: return true;
    case ERROR_ACCESS_DENIED: break;
    default: return false;
    }
    // A name whose file is deleted but still open somewhere answers "access denied" as well.
    using LastStatus = LONG(NTAPI*)();
    static const LastStatus s_pfn = reinterpret_cast<LastStatus>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetLastNtStatus")));
    return s_pfn && s_pfn() == kStatusDeletePending;
}

bool Patiently(bool (*pfn)(void*), void* pContext) {
    const ULONGLONG nStart = GetTickCount64();
    for (DWORD nWait = 1;; nWait = std::min<DWORD>(nWait * 2, 100)) {
        if (pfn(pContext)) {
            return true;
        }
        const DWORD nError = GetLastError();
        if (!IsPassing(nError) || GetTickCount64() - nStart >= kPatienceMs) {
            SetLastError(nError == ERROR_ACCESS_DENIED && IsPassing(nError) ? static_cast<DWORD>(ERROR_DELETE_PENDING) : nError);
            return false;
        }
        Sleep(nWait);
    }
}

std::string Utf8(const std::wstring& s) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string sOut(static_cast<size_t>(std::max(n, 0)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &sOut[0], n, nullptr, nullptr);
    return sOut;
}

size_t RootLength(const std::string& s) {
    if (s.size() >= 2 && s[1] == ':' && (s[0] | 0x20) >= 'a' && (s[0] | 0x20) <= 'z') {
        return 2;
    }
    if (s.compare(0, 2, "//") != 0) {
        return 0;
    }
    const size_t nServer = s.find('/', 2);
    return nServer == std::string::npos ? s.size() : std::min(s.find('/', nServer + 1), s.size());
}

std::string FromWide(const std::wstring& s) {
    std::string sOut = Utf8(s.compare(0, 8, L"\\\\?\\UNC\\") == 0 ? L"\\\\" + s.substr(8) : s.compare(0, 4, L"\\\\?\\") == 0 ? s.substr(4) : s);
    std::replace(sOut.begin(), sOut.end(), '\\', '/');
    return sOut;
}

bool ToWide(const char* szPath, std::wstring* ps) {
    if (!szPath || !*szPath) {
        FailAs(szPath ? ENOENT : EFAULT, ERROR_PATH_NOT_FOUND);
        return false;
    }
    const int nBytes = static_cast<int>(strlen(szPath));
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, szPath, nBytes, nullptr, 0);
    if (n <= 0) {
        FailAs(EILSEQ, ERROR_NO_UNICODE_TRANSLATION);
        return false;
    }
    std::wstring s(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, szPath, nBytes, &s[0], n);
    std::replace(s.begin(), s.end(), L'/', L'\\');
    if (s.compare(0, 4, L"\\\\?\\") == 0) {
        s = s.compare(4, 4, L"UNC\\") == 0 ? L"\\\\" + s.substr(8) : s.substr(4);
    }
    const auto IsDrive = [](const std::wstring& t) { return t.size() >= 2 && t[1] == L':' && ((t[0] | 0x20) >= L'a' && (t[0] | 0x20) <= L'z'); };
    std::wstring sRoot;
    size_t nKeep = 0;  // of the parts, what ".." can't leave: the share's two
    if (IsDrive(s)) {
        sRoot = std::wstring(1, static_cast<wchar_t>(s[0] & ~0x20)) + L":";
        s.erase(0, 2);
    } else if (s.compare(0, 2, L"\\\\") == 0) {
        nKeep = 2;
    } else {
        std::wstring sHere(GetCurrentDirectoryW(0, nullptr), L'\0');
        sHere.resize(GetCurrentDirectoryW(static_cast<DWORD>(sHere.size()), &sHere[0]));
        if (!IsDrive(sHere)) {
            FailAs(ENOENT, ERROR_PATH_NOT_FOUND);
            return false;
        }
        sRoot = sHere.substr(0, 2);
        s = s[0] == L'\\' ? s : sHere.substr(2) + L"\\" + s;
    }
    std::vector<std::wstring> aParts;
    for (size_t nAt = 0; nAt <= s.size();) {
        const size_t nEnd = std::min(s.find(L'\\', nAt), s.size());
        const std::wstring sPart = s.substr(nAt, nEnd - nAt);
        nAt = nEnd + 1;
        if (sPart == L"..") {
            if (aParts.size() > nKeep) {
                aParts.pop_back();
            }
        } else if (!sPart.empty() && sPart != L".") {
            if (sPart.find(L':') != std::wstring::npos) {
                FailAs(EINVAL, ERROR_INVALID_NAME);
                return false;
            }
            aParts.push_back(sPart);
        }
    }
    std::wstring sOut = nKeep ? L"\\\\?\\UNC" : L"\\\\?\\" + sRoot;
    for (const std::wstring& sPart : aParts) {
        sOut += L"\\" + sPart;
    }
    *ps = aParts.empty() ? sOut + L"\\" : sOut;
    return true;
}

}  // namespace WindowsFiles

// ---- open files ----

int openat(int nDir, const char* szPath, int nFlags, int nMode) {
    std::wstring s;
    return PathAt(nDir, szPath, &s) ? OpenWide(s, nFlags, nMode) : -1;
}
int open(const char* szPath, int nFlags, int nMode) { return openat(AT_FDCWD, szPath, nFlags, nMode); }

int close(int nFd) {
    const HANDLE h = HandleOf(nFd);
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    Descriptors& t = Open();
    const std::lock_guard<std::mutex> tGuard(t.tLock);
    if (t.aLocked.erase(nFd)) {  // the system would let go of it too, but some time later
        OVERLAPPED tAt = {};
        tAt.OffsetHigh = kLockAtHigh;
        UnlockFileEx(h, 0, 1, 0, &tAt);
    }
    t.aPaths.erase(nFd);
    const QuietCrt tQuiet;
    return _close(nFd);
}

ssize_t read(int nFd, void* pTo, size_t nSize) {
    const HANDLE h = HandleOf(nFd);
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    DWORD nDone = 0;
    if (Patiently([&] { return ReadFile(h, pTo, static_cast<DWORD>(std::min<size_t>(nSize, 0x7FFFF000)), &nDone, nullptr) != 0; })) {
        return static_cast<ssize_t>(nDone);
    }
    const DWORD nError = GetLastError();
    if (nError == ERROR_HANDLE_EOF || nError == ERROR_BROKEN_PIPE) {
        return 0;
    }
    Kind t;
    return Look(h, &t) && t.bFolder ? FailAs(EISDIR, nError) : Fail(nError);
}

ssize_t write(int nFd, const void* pFrom, size_t nSize) {
    const HANDLE h = HandleOf(nFd);
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    DWORD nDone = 0;
    const DWORD nAsk = static_cast<DWORD>(std::min<size_t>(nSize, 0x7FFFF000));
    return Patiently([&] { return WriteFile(h, pFrom, nAsk, &nDone, nullptr) != 0; }) ? static_cast<ssize_t>(nDone) : FailLast();
}

ssize_t pread(int nFd, void* pTo, size_t nSize, off_t nAt) { return At(nFd, pTo, nSize, nAt, false); }
ssize_t pwrite(int nFd, const void* pFrom, size_t nSize, off_t nAt) { return At(nFd, const_cast<void*>(pFrom), nSize, nAt, true); }

off_t lseek(int nFd, off_t nAt, int nWhence) {
    const HANDLE h = HandleOf(nFd);
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    if (GetFileType(h) != FILE_TYPE_DISK) {
        return FailAs(ESPIPE, ERROR_SEEK_ON_DEVICE);
    }
    LARGE_INTEGER nTo, nNew;
    nTo.QuadPart = nAt;
    return SetFilePointerEx(h, nTo, &nNew, static_cast<DWORD>(nWhence)) ? nNew.QuadPart : FailLast();
}

int ftruncate(int nFd, off_t nSize) {
    const HANDLE h = HandleOf(nFd);
    FILE_END_OF_FILE_INFO t;
    t.EndOfFile.QuadPart = nSize;
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    return Patiently([&] { return SetFileInformationByHandle(h, FileEndOfFileInfo, &t, sizeof(t)) != 0; }) ? 0 : FailLast();
}

int fsync(int nFd) {
    const HANDLE h = HandleOf(nFd);
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    if (FlushFileBuffers(h)) {
        return 0;
    }
    DWORD nError = GetLastError();
    Kind tKind;
    if (!Look(h, &tKind)) {
        return Fail(nError);
    }
    if (nError == ERROR_ACCESS_DENIED) {  // only a handle that may write can
        std::wstring s;
        if (!PathOf(nFd, &s)) {
            return -1;
        }
        Handle t;
        const auto Try = [&] {
            t.Reset(CreateFileW(s.c_str(), GENERIC_WRITE, kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
            return t.Ok();
        };
        if (Patiently(Try) && FlushFileBuffers(t.Get())) {
            return 0;
        }
        nError = GetLastError();
    }
    const bool bCannot = tKind.bFolder && (nError == ERROR_ACCESS_DENIED || IsNotKnown(nError) || nError == ERROR_INVALID_HANDLE);
    return bCannot ? FailAs(EINVAL, nError) : Fail(nError);
}
int fdatasync(int nFd) { return fsync(nFd); }

int flock(int nFd, int nWhat) {
    const HANDLE h = HandleOf(nFd);
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    Descriptors& t = Open();
    OVERLAPPED tAt = {};
    tAt.OffsetHigh = kLockAtHigh;
    if (nWhat & LOCK_UN) {
        const std::lock_guard<std::mutex> tGuard(t.tLock);
        return !t.aLocked.erase(nFd) || UnlockFileEx(h, 0, 1, 0, &tAt) ? 0 : FailLast();
    }
    {
        const std::lock_guard<std::mutex> tGuard(t.tLock);
        if (t.aLocked.count(nFd)) {
            return 0;
        }
    }
    const DWORD nHow = (nWhat & LOCK_EX ? LOCKFILE_EXCLUSIVE_LOCK : 0) | (nWhat & LOCK_NB ? LOCKFILE_FAIL_IMMEDIATELY : 0);
    if (!LockFileEx(h, nHow, 0, 1, 0, &tAt)) {
        const DWORD nError = GetLastError();
        return nError == ERROR_LOCK_VIOLATION || nError == ERROR_IO_PENDING ? FailAs(EWOULDBLOCK, nError) : Fail(nError);
    }
    const std::lock_guard<std::mutex> tGuard(t.tLock);
    t.aLocked.insert(nFd);
    return 0;
}

// ---- what is there ----

int stat(const char* szPath, struct stat* pt) { return fstatat(AT_FDCWD, szPath, pt, 0); }
int lstat(const char* szPath, struct stat* pt) { return fstatat(AT_FDCWD, szPath, pt, AT_SYMLINK_NOFOLLOW); }
int fstatat(int nDir, const char* szPath, struct stat* pt, int nFlags) {
    std::wstring s;
    return PathAt(nDir, szPath, &s) ? StatPath(s, (nFlags & AT_SYMLINK_NOFOLLOW) != 0, pt) : -1;
}
int fstat(int nFd, struct stat* pt) {
    const HANDLE h = HandleOf(nFd);
    return h == INVALID_HANDLE_VALUE ? -1 : StatOf(h, false, pt);
}

int statvfs(const char* szPath, struct statvfs* pt) {
    std::wstring s;
    Kind t;
    ULARGE_INTEGER nMine, nAll, nFree;
    if (!ToWide(szPath, &s)) {
        return -1;
    }
    if (LookAt(s, &t) && !t.bFolder) {
        s.resize(s.rfind(L'\\') + 1);
    }
    if (!GetDiskFreeSpaceExW(s.c_str(), &nMine, &nAll, &nFree)) {
        return FailPath(s, GetLastError());
    }
    pt->f_bsize = pt->f_frsize = 4096;
    pt->f_blocks = nAll.QuadPart / 4096;
    pt->f_bfree = nFree.QuadPart / 4096;
    pt->f_bavail = nMine.QuadPart / 4096;
    return 0;
}

int access(const char* szPath, int nMode) {
    struct stat t;
    if (stat(szPath, &t) != 0) {
        return -1;
    }
    return nMode & W_OK && !S_ISDIR(t.st_mode) && !(t.st_mode & 0200) ? FailAs(EACCES, ERROR_ACCESS_DENIED) : 0;
}

int chmod(const char* szPath, int nMode) {
    std::wstring s;
    if (!ToWide(szPath, &s)) {
        return -1;
    }
    const Handle t(CreateFileW(s.c_str(), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    return t.Ok() ? SetModeOf(t.Get(), nMode) : FailPath(s, GetLastError());
}
int fchmod(int nFd, int nMode) {
    const HANDLE h = HandleOf(nFd);
    return h == INVALID_HANDLE_VALUE ? -1 : SetModeOf(h, nMode);
}

int futimens(int nFd, const struct timespec aTimes[2]) {
    const HANDLE h = HandleOf(nFd);
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    FILETIME atTimes[2];
    const FILETIME* apTimes[2];
    for (int i = 0; i < 2; i++) {
        const long nNanos = aTimes ? aTimes[i].tv_nsec : UTIME_NOW;
        if (nNanos == UTIME_NOW) {
            GetSystemTimeAsFileTime(&atTimes[i]);
        } else if (nNanos != UTIME_OMIT) {
            const uint64_t n = kEpoch + static_cast<uint64_t>(aTimes[i].tv_sec * 10000000 + nNanos / 100);
            atTimes[i].dwLowDateTime = static_cast<DWORD>(n);
            atTimes[i].dwHighDateTime = static_cast<DWORD>(n >> 32);
        }
        apTimes[i] = nNanos == UTIME_OMIT ? nullptr : &atTimes[i];
    }
    return SetFileTime(h, nullptr, apTimes[0], apTimes[1]) ? 0 : FailLast();
}

char* realpath(const char* szPath, char* szReal) {
    std::wstring s, sFinal;
    if (!ToWide(szPath, &s)) {
        return nullptr;
    }
    const Handle t(CreateFileW(s.c_str(), FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!t.Ok()) {
        FailPath(s, GetLastError());
        return nullptr;
    }
    const std::string sOut = WindowsFiles::FromWide(PathOf(t.Get(), &sFinal) ? sFinal : s);
    if (sOut.size() >= PATH_MAX) {
        FailAs(ENAMETOOLONG, ERROR_FILENAME_EXCED_RANGE);
        return nullptr;
    }
    char* p = szReal ? szReal : static_cast<char*>(malloc(PATH_MAX));
    if (p) {
        memcpy(p, sOut.c_str(), sOut.size() + 1);
    }
    return p;
}

// ---- names ----

int mkdirat(int nDir, const char* szPath, int nMode) {
    (void)nMode;  // a folder has the rights of the one above it
    std::wstring s;
    return PathAt(nDir, szPath, &s) ? MakeFolder(s) : -1;
}
int mkdir(const char* szPath, int nMode) { return mkdirat(AT_FDCWD, szPath, nMode); }

int unlinkat(int nDir, const char* szPath, int nFlags) {
    std::wstring s;
    return PathAt(nDir, szPath, &s) ? Delete(s, (nFlags & AT_REMOVEDIR) != 0) : -1;
}
int unlink(const char* szPath) { return unlinkat(AT_FDCWD, szPath, 0); }
int rmdir(const char* szPath) { return unlinkat(AT_FDCWD, szPath, AT_REMOVEDIR); }

int renameat(int nFrom, const char* szFrom, int nTo, const char* szTo) {
    std::wstring sFrom, sTo;
    return PathAt(nFrom, szFrom, &sFrom) && PathAt(nTo, szTo, &sTo) ? RenameWide(sFrom, sTo) : -1;
}
int rename(const char* szFrom, const char* szTo) { return renameat(AT_FDCWD, szFrom, AT_FDCWD, szTo); }

// ---- folders ----

struct WindowsFilesDir {
    int nFd = -1;
    bool bStarted = false;
    bool bMore = false;
    size_t nAt = 0;
    alignas(8) uint8_t aRoom[32768];
    dirent tEntry;
};

DIR* fdopendir(int nFd) {
    struct stat t;
    if (fstat(nFd, &t) != 0) {
        return nullptr;
    }
    if (!S_ISDIR(t.st_mode)) {
        FailAs(ENOTDIR, ERROR_DIRECTORY);
        return nullptr;
    }
    DIR* p = new WindowsFilesDir;
    p->nFd = nFd;
    return p;
}

DIR* opendir(const char* szPath) {
    const int nFd = open(szPath, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR* p = nFd >= 0 ? fdopendir(nFd) : nullptr;
    if (!p && nFd >= 0) {
        const int nError = errno;
        close(nFd);
        errno = nError;
    }
    return p;
}

struct dirent* readdir(DIR* p) {
    for (;;) {
        if (!p->bMore) {
            const HANDLE h = HandleOf(p->nFd);
            const auto eClass = p->bStarted ? FileFullDirectoryInfo : FileFullDirectoryRestartInfo;
            if (h == INVALID_HANDLE_VALUE) {
                return nullptr;
            }
            if (!GetFileInformationByHandleEx(h, eClass, p->aRoom, sizeof(p->aRoom))) {
                const DWORD nError = GetLastError();
                if (nError != ERROR_NO_MORE_FILES && nError != ERROR_FILE_NOT_FOUND) {
                    Fail(nError);
                }
                return nullptr;
            }
            p->bStarted = p->bMore = true;
            p->nAt = 0;
        }
        const FILE_FULL_DIR_INFO* pInfo = reinterpret_cast<const FILE_FULL_DIR_INFO*>(p->aRoom + p->nAt);
        const std::string s = WindowsFiles::Utf8(std::wstring(pInfo->FileName, pInfo->FileNameLength / sizeof(wchar_t)));
        p->bMore = pInfo->NextEntryOffset != 0;
        p->nAt += pInfo->NextEntryOffset;
        if (s.size() < sizeof(p->tEntry.d_name)) {
            memcpy(p->tEntry.d_name, s.c_str(), s.size() + 1);
            return &p->tEntry;
        }
    }
}

int closedir(DIR* p) {
    const int nResult = close(p->nFd);
    delete p;
    return nResult;
}
int dirfd(DIR* p) { return p->nFd; }

// ---- streams, time and text ----

namespace {

bool ReadMode(const char* szMode, int* pnFlags, char aMode[4]) {
    const char ch = szMode ? szMode[0] : 0;
    if (ch != 'r' && ch != 'w' && ch != 'a') {
        errno = EINVAL;
        return false;
    }
    const bool bPlus = strchr(szMode, '+') != nullptr;
    *pnFlags = (bPlus ? O_RDWR : ch == 'r' ? O_RDONLY : O_WRONLY) | (ch == 'r' ? 0 : O_CREAT | (ch == 'w' ? O_TRUNC : O_APPEND)) |
               (strchr(szMode, 'x') ? O_EXCL : 0) | O_CLOEXEC;
    size_t n = 0;
    aMode[n++] = ch;
    aMode[n++] = 'b';
    if (bPlus) {
        aMode[n++] = '+';
    }
    aMode[n] = 0;
    return true;
}

}  // namespace

FILE* fopen(const char* szPath, const char* szMode) {
    int nFlags;
    char aMode[4];
    if (!ReadMode(szMode, &nFlags, aMode)) {
        return nullptr;
    }
    const int nFd = open(szPath, nFlags, 0644);
    if (nFd < 0) {
        return nullptr;
    }
    struct stat t;
    if (fstat(nFd, &t) == 0 && S_ISDIR(t.st_mode)) {
        close(nFd);
        FailAs(EISDIR, ERROR_ACCESS_DENIED);
        return nullptr;
    }
    {
        // fclose closes the descriptor without the close of this file.
        Descriptors& tOpen = Open();
        const std::lock_guard<std::mutex> tGuard(tOpen.tLock);
        tOpen.aPaths.erase(nFd);
    }
    FILE* p = _fdopen(nFd, aMode);
    if (!p) {
        const int nError = errno;
        close(nFd);
        errno = nError;
    }
    return p;
}

FILE* freopen(const char* szPath, const char* szMode, FILE* pStream) {
    int nFlags;
    char aMode[4];
    std::wstring s;
    if (!ReadMode(szMode, &nFlags, aMode) || !ToWide(szPath, &s)) {
        return nullptr;
    }
    return _wfreopen(s.c_str(), std::wstring(aMode, aMode + strlen(aMode)).c_str(), pStream);
}

struct tm* localtime_r(const time_t* pn, struct tm* pt) { return localtime_s(pt, pn) == 0 ? pt : nullptr; }
struct tm* gmtime_r(const time_t* pn, struct tm* pt) { return gmtime_s(pt, pn) == 0 ? pt : nullptr; }

int fnmatch(const char* szPattern, const char* szName, int nFlags) {
    const auto Fold = [&](char c) { return nFlags & FNM_CASEFOLD && c >= 'A' && c <= 'Z' ? static_cast<char>(c | 0x20) : c; };
    const char *szStar = nullptr, *szBack = nullptr;
    while (*szName) {
        if (*szPattern == '*') {
            szStar = szPattern++;
            szBack = szName;
        } else if (*szPattern && (*szPattern == '?' || Fold(*szPattern) == Fold(*szName))) {
            szPattern++;
            szName++;
        } else if (szStar) {
            szPattern = szStar + 1;
            szName = ++szBack;
        } else {
            return FNM_NOMATCH;
        }
    }
    while (*szPattern == '*') {
        szPattern++;
    }
    return *szPattern ? FNM_NOMATCH : 0;
}

size_t strlcpy(char* szTo, const char* szFrom, size_t nSize) {
    const size_t n = strlen(szFrom);
    if (nSize) {
        const size_t nTake = std::min(n, nSize - 1);
        memcpy(szTo, szFrom, nTake);
        szTo[nTake] = 0;
    }
    return n;
}

#endif  // _WIN32 && D2_BACKEND_POSIX
