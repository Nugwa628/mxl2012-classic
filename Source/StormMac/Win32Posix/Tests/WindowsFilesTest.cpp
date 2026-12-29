// SPDX-License-Identifier: AGPL-3.0-or-later
// WindowsFiles.h and KernelWindows.h: the POSIX file calls and the redirected Win32 calls on a real file system, with a second process
// where another program holds a file or a lock. Windows only; symbolic links need the developer mode or an administrator, and what
// could not be checked is named at the end.
#if defined(_WIN32) && D2_BACKEND_POSIX

#include "Source/StormMac/Win32Posix/WindowsFiles.h"
#include "Source/StormMac/Win32Posix/Tests/windows/Child.h"

#include <winioctl.h>

#include <algorithm>
#include <atomic>
#include <set>
#include <thread>

#include "Source/StormMac/Win32Posix/Win32PosixCrt.h"

#undef rename
#undef stat
#undef fopen
#undef freopen

namespace {

std::string g_sDir;
std::vector<std::string> g_asNotChecked;

std::string At(const std::string& s) { return g_sDir + "/" + s; }
bool Is(const std::string& sPath) {
    struct stat t;
    return lstat(sPath.c_str(), &t) == 0;
}
// Wine 9 replaces no open file, leaves a name as it was spelled, and knows an open folder by its old name only.
bool IsWine() {
    static const bool s_b = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    return s_b;
}
uint64_t Now() { return GetTickCount64(); }

// ---- the other process ----

int RunChild(const std::vector<std::string>& as) {
    const std::string& sWhat = as[2];
    if (sWhat == "hold") {  // path, what it shares, milliseconds
        std::wstring s;
        WindowsFiles::ToWide(as[3].c_str(), &s);
        const HANDLE h = CreateFileW(s.c_str(), GENERIC_READ, static_cast<DWORD>(atoi(as[4].c_str())), nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            return 1;
        }
        Child::Ready(as);
        Sleep(static_cast<DWORD>(atoi(as[5].c_str())));
        return 0;
    }
    const int nFd = open(as[3].c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
    const int nResult = flock(nFd, LOCK_EX | LOCK_NB);
    if (sWhat == "try") {
        return nResult == 0 ? 10 : errno == EWOULDBLOCK ? 11 : 12;
    }
    if (nResult == 0) {
        Child::Ready(as);
        Sleep(60000);
    }
    return 1;
}
int TryLock(const std::string& sPath) { return Child({"try", sPath}).ExitCode(); }

// ---- the calls ----

void TestOpen() {
    const std::string s = At("open");
    CHECK(open(s.c_str(), O_RDONLY) == -1 && errno == ENOENT);
    CHECK(open((s + "/x/y").c_str(), O_RDONLY) == -1 && errno == ENOENT);
    CHECK(open("", O_RDONLY) == -1 && errno == ENOENT);
    // No line ends are changed, and Ctrl-Z is a byte.
    const std::string sBytes("a\r\nb\nc\x1A" "d\0e\r", 11);
    CHECK(Put(s, sBytes) && Get(s) == sBytes);
    CHECK(open(s.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644) == -1 && errno == EEXIST);
    CHECK(open((s + "/x").c_str(), O_RDONLY) == -1 && errno == ENOTDIR);
    CHECK(mkdir((s + "/x").c_str(), 0755) == -1 && errno == ENOTDIR);
    CHECK(open(s.c_str(), O_RDONLY | O_DIRECTORY) == -1 && errno == ENOTDIR);
    CHECK(open(g_sDir.c_str(), O_WRONLY) == -1 && errno == EISDIR);
    int nFd = open(s.c_str(), O_WRONLY | O_APPEND);
    CHECK(lseek(nFd, 0, SEEK_SET) == 0 && write(nFd, "!", 1) == 1 && close(nFd) == 0 && Get(s) == sBytes + "!");
    nFd = open(s.c_str(), O_RDWR);
    char a[4] = {};
    CHECK(pread(nFd, a, 3, 3) == 3 && memcmp(a, "b\nc", 3) == 0 && lseek(nFd, 0, SEEK_CUR) == 0);
    CHECK(pwrite(nFd, "Z", 1, 0) == 1 && lseek(nFd, 0, SEEK_CUR) == 0 && ftruncate(nFd, 3) == 0);
    CHECK(read(nFd, a, 4) == 3 && read(nFd, a, 4) == 0 && close(nFd) == 0 && Get(s) == "Z\r\n");
    CHECK(close(nFd) == -1 && errno == EBADF && read(nFd, a, 1) == -1 && errno == EBADF && fsync(777) == -1 && errno == EBADF);
    // Sizes beyond 32 bits.
    nFd = open(s.c_str(), O_RDWR);
    struct stat t;
    if (ftruncate(nFd, 5000000000) == 0) {
        CHECK(fstat(nFd, &t) == 0 && t.st_size == 5000000000 && lseek(nFd, 0, SEEK_END) == 5000000000);
    } else {
        g_asNotChecked.push_back("sizes beyond 4 GB: no room");
    }
    CHECK(ftruncate(nFd, 0) == 0 && close(nFd) == 0);

    FILE* p = fopen(s.c_str(), "w");
    CHECK(p && fputs("x\ny\n", p) >= 0 && fclose(p) == 0 && Get(s) == "x\ny\n");
    p = fopen(s.c_str(), "a+t");
    CHECK(p && fputs("z\n", p) >= 0 && fclose(p) == 0 && Get(s) == "x\ny\nz\n");
    CHECK(!fopen(g_sDir.c_str(), "r") && !fopen(At("none").c_str(), "r") && errno == ENOENT);
}

void TestNames() {
    const std::string sDir = At("J\xC3\xBCrgen \xE6\x97\xA5\xE6\x9C\xAC");
    CHECK(mkdir(sDir.c_str(), 0755) == 0 && mkdir(sDir.c_str(), 0755) == -1 && errno == EEXIST);
    std::set<std::string> aNames = {"Con.d2s", "nul", "aux.key", "with space ", "with dot.", "J\xC3\xBCrgen.d2s", "\xE6\x97\xA5\xE6\x9C\xAC.d2s", "\xF0\x9F\x98\x80.d2s"};
    for (const std::string& s : aNames) {
        g_sFor = s;
        CHECK(Put(sDir + "/" + s, s) && Get(sDir + "/" + s) == s);
    }
    g_sFor.clear();
    for (int i = 0; i < 400; i++) {  // more than readdir gets at once
        const std::string s = "file with a longer name than most, number " + std::to_string(i) + ".d2s";
        CHECK(Put(sDir + "/" + s, ""));
        aNames.insert(s);
    }
    std::vector<std::string> as = Names(sDir);
    CHECK(as.size() == aNames.size() && std::set<std::string>(as.begin(), as.end()) == aNames);
    CHECK(rmdir(sDir.c_str()) == -1 && errno == ENOTEMPTY);
    char szReal[PATH_MAX];
    std::string sBack = sDir;
    std::replace(sBack.begin(), sBack.end(), '/', '\\');
    CHECK(realpath((sBack + "\\.\\..\\J\xC3\xBCrgen \xE6\x97\xA5\xE6\x9C\xAC\\CON.D2S").c_str(), szReal) && std::string(szReal).find("/Con.d2s") != std::string::npos);
    // A stream of another file, and text that is no UTF-8.
    CHECK(!Put(sDir + "/x:y", "") && errno == EINVAL);
    CHECK(!Put(sDir + "/\xFC", "") && errno == EILSEQ);

    // Far more than 260 characters.
    std::string sLong = g_sDir;
    for (int i = 0; i < 8; i++) {
        sLong += "/" + std::string(60, static_cast<char>('a' + i));
        CHECK(mkdir(sLong.c_str(), 0755) == 0);
    }
    CHECK(sLong.size() > 480 && Put(sLong + "/new", "deep") && rename((sLong + "/new").c_str(), (sLong + "/file").c_str()) == 0);
    CHECK(Get(sLong + "/file") == "deep" && Names(sLong) == std::vector<std::string>{"file"} && realpath((sLong + "/file").c_str(), szReal));
}

void TestStat() {
    const std::string s = At("stat");
    struct stat t, tOther;
    CHECK(Put(s, "12345") && stat(s.c_str(), &t) == 0 && S_ISREG(t.st_mode) && t.st_size == 5 && t.st_nlink == 1);
    CHECK(stat(At("STAT").c_str(), &tOther) == 0 && tOther.st_ino == t.st_ino && tOther.st_dev == t.st_dev);
    CHECK(Put(At("stat2"), "") && stat(At("stat2").c_str(), &tOther) == 0 && tOther.st_ino != t.st_ino);
    CHECK(stat(g_sDir.c_str(), &t) == 0 && S_ISDIR(t.st_mode) && stat(At("none").c_str(), &t) == -1 && errno == ENOENT);
    CHECK(llabs(static_cast<long long>(time(nullptr)) - tOther.st_mtime) < 10);
    int nFd = open(s.c_str(), O_RDWR);
    const struct timespec aTimes[2] = {{0, UTIME_OMIT}, {1000000000, 500}};
    CHECK(futimens(nFd, aTimes) == 0 && fstat(nFd, &t) == 0 && t.st_mtime == 1000000000 && t.st_mtim.tv_nsec == 500 && close(nFd) == 0);
    struct statvfs tDisk;
    CHECK(statvfs(s.c_str(), &tDisk) == 0 && tDisk.f_blocks * tDisk.f_frsize > 1u << 20);

    // Read-only: no write, but another file can take its place, and it can be deleted.
    CHECK(chmod(s.c_str(), 0444) == 0 && access(s.c_str(), W_OK) == -1 && errno == EACCES && access(s.c_str(), R_OK) == 0);
    CHECK(open(s.c_str(), O_WRONLY) == -1 && errno == EACCES);
    CHECK(Put(At("stat3"), "new") && rename(At("stat3").c_str(), s.c_str()) == 0 && Get(s) == "new" && access(s.c_str(), W_OK) == 0);
    CHECK(chmod(s.c_str(), 0444) == 0 && unlink(s.c_str()) == 0 && !Is(s));
}

void TestRename() {
    const std::string sOld = At("old"), sNew = At("new");
    CHECK(Put(sOld, "old") && Put(sNew, "new"));
    CHECK(rename(At("none").c_str(), sOld.c_str()) == -1 && errno == ENOENT && Get(sOld) == "old");
    CHECK(rename(sNew.c_str(), At("none/x").c_str()) == -1 && errno == ENOENT && Get(sNew) == "new");
    // Over a file that this program has open: that one goes on with the old contents, and no name is in the way.
    if (IsWine()) {
        g_asNotChecked.push_back("a rename over an open file: Wine refuses it");
        const int nFd = open(sOld.c_str(), O_RDONLY);
        CHECK(rename(sNew.c_str(), sOld.c_str()) == -1 && Get(sOld) == "old" && Get(sNew) == "new" && close(nFd) == 0);
        CHECK(rename(sNew.c_str(), sOld.c_str()) == 0 && Get(sOld) == "new" && !Is(sNew));
    } else {
        const int nFd = open(sOld.c_str(), O_RDONLY);
        CHECK(rename(sNew.c_str(), sOld.c_str()) == 0 && Get(sOld) == "new" && !Is(sNew));
        CHECK(ReadAll(nFd) == "old" && close(nFd) == 0);
    }
    // Deleted while it is open: the name is free at once.
    const int nGone = open(sOld.c_str(), O_RDONLY);
    CHECK(unlink(sOld.c_str()) == 0 && !Is(sOld) && open(sOld.c_str(), O_RDONLY) == -1 && errno == ENOENT);
    CHECK(Put(sOld, "again") && Get(sOld) == "again" && ReadAll(nGone) == "new" && close(nGone) == 0);
    // Only the spelling.
    CHECK(rename(sOld.c_str(), At("OLD").c_str()) == 0 && Get(sOld) == "again");
    std::vector<std::string> as = Names(g_sDir);
    CHECK(std::count(as.begin(), as.end(), "OLD") + std::count(as.begin(), as.end(), "old") == 1);
    if (IsWine()) {
        g_asNotChecked.push_back("a name's new spelling: Wine keeps the old one");
    } else {
        CHECK(std::count(as.begin(), as.end(), "OLD") == 1);
    }
    // Also outside ASCII: it is the file itself that is in the way, not another one to be replaced.
    CHECK(Put(At("H\xc3\xa9ros"), "accent") && rename(At("H\xc3\xa9ros").c_str(), At("H\xc3\x89ROS").c_str()) == 0);
    CHECK(Get(At("h\xc3\xa9ros")) == "accent" && unlink(At("H\xc3\x89ROS").c_str()) == 0);

    CHECK(mkdir(At("H\xc3\xa9ros").c_str(), 0755) == 0 && rename(At("H\xc3\xa9ros").c_str(), At("H\xc3\x89ROS").c_str()) == 0);
    CHECK(rmdir(At("h\xc3\xa9ros").c_str()) == 0);

    const std::string sA = At("folder a"), sB = At("folder b");
    CHECK(mkdir(sA.c_str(), 0755) == 0 && mkdir(sB.c_str(), 0755) == 0 && Put(sA + "/x", "x") && Put(sB + "/y", "y"));
    CHECK(rename(sA.c_str(), sB.c_str()) == -1 && errno == ENOTEMPTY && Get(sB + "/y") == "y" && Get(sA + "/x") == "x");
    CHECK(rename(sA.c_str(), At("OLD").c_str()) == -1 && errno == ENOTDIR && rename(At("OLD").c_str(), sA.c_str()) == -1 && errno == EISDIR);
    CHECK(unlink((sB + "/y").c_str()) == 0 && rename(sA.c_str(), sB.c_str()) == 0 && Get(sB + "/x") == "x" && !Is(sA));
    CHECK(unlink(sB.c_str()) == -1 && errno == EISDIR && rmdir(At("OLD").c_str()) == -1 && errno == ENOTDIR);

    // By a folder's descriptor, also after the folder got another name.
    int nDir = open(sB.c_str(), O_RDONLY | O_DIRECTORY);
    CHECK(rename(sB.c_str(), sA.c_str()) == 0);
    if (IsWine()) {
        g_asNotChecked.push_back("an open folder that gets another name: Wine tells the old one");
        CHECK(close(nDir) == 0);
        nDir = open(sA.c_str(), O_RDONLY | O_DIRECTORY);
    }
    CHECK(renameat(nDir, "x", nDir, "z") == 0 && Get(sA + "/z") == "x");
    struct stat t;
    CHECK(fstatat(nDir, "z", &t, 0) == 0 && unlinkat(nDir, "z", 0) == 0 && mkdirat(nDir, "d", 0755) == 0 && unlinkat(nDir, "d", AT_REMOVEDIR) == 0);
    CHECK(fsync(nDir) == 0 || errno == EINVAL);
    CHECK(close(nDir) == 0 && Names(sA).empty());
    const int nRead = open(At("OLD").c_str(), O_RDONLY);
    CHECK(fsync(nRead) == 0 && close(nRead) == 0);
}

// Another program has the file, as a virus scanner does.
void TestHeld() {
    const std::string s = At("held"), sNew = At("held new");
    const auto Call = [&](const std::string& sWhat) {
        if (sWhat == "open") {
            const int nFd = open(s.c_str(), O_RDWR);
            return nFd >= 0 && close(nFd) == 0;
        }
        if (sWhat == "rename") {
            return rename(sNew.c_str(), s.c_str()) == 0;
        }
        if (sWhat == "unlink") {
            return unlink(s.c_str()) == 0;
        }
        return Win32Posix_ReplaceSave(s.c_str(), "new", 3) != 0;
    };
    for (const std::string sWhat : {"open", "rename", "unlink", "save"}) {
        const char* const szShares = sWhat == "open" ? "0" : "3";  // nothing; reading and writing, not renaming
        for (const bool bLong : {false, true}) {
            g_sFor = sWhat + (bLong ? ", for good" : ", for a moment");
            CHECK(Put(s, "old") && Put(sNew, "new"));
            const Child t({"hold", s, szShares, bLong ? "60000" : "400"});
            CHECK(t.IsReady());
            const uint64_t nStart = Now();
            const bool bOk = Call(sWhat);
            const int nError = errno;
            const uint64_t nTook = Now() - nStart;
            CHECK(bOk != bLong && (!bLong || nError == EBUSY));
            CHECK(bLong ? nTook >= WindowsFiles::kPatienceMs && nTook < 10000 : nTook > 100);
            t.Kill();
            if (bLong) {  // nothing is lost, and nothing is left
                CHECK(Get(s) == "old" && Get(sNew) == "new" && !Is(s + ".d2pnew"));
            } else {
                CHECK(sWhat == "open" ? Get(s) == "old" : sWhat == "unlink" ? !Is(s) : Get(s) == "new");
            }
        }
    }
    // One that takes the file again and again for a moment: it lets go at any point of a save, also between a refusal and the look at why.
    g_sFor = "taken again and again";
    std::atomic<bool> bStop(false);
    std::atomic<int> nHolds(0);
    CHECK(Put(s, "old"));
    std::thread tScanner([&] {
        while (!bStop) {
            const HANDLE h = CreateFileW(Wide(s).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                ++nHolds;
                CloseHandle(h);
            }
        }
    });
    int nLost = 0;
    for (int i = 0; i < 400; ++i) {
        nLost += Win32Posix_ReplaceSave(s.c_str(), "new", 3) == 0;
    }
    bStop = true;
    tScanner.join();
    CHECK(nLost == 0 && nHolds > 0);
    printf("taken %d times, %d of 400 saves lost\n", nHolds.load(), nLost);
    if (IsWine()) {
        g_sFor.clear();
        return;
    }
    // One that shares all is in nobody's way.
    g_sFor = "all shared";
    CHECK(Put(s, "old"));
    const Child t({"hold", s, "7", "60000"});
    CHECK(t.IsReady());
    const uint64_t nStart = Now();
    CHECK(Win32Posix_ReplaceSave(s.c_str(), "new", 3) && Get(s) == "new" && Now() - nStart < WindowsFiles::kPatienceMs);
    g_sFor.clear();
}

void TestLock() {
    const std::string s = At("lock");
    const int nFd = open(s.c_str(), O_RDWR | O_CREAT, 0644), nOther = open(s.c_str(), O_RDWR);
    CHECK(TryLock(s) == 10);
    CHECK(flock(nFd, LOCK_EX | LOCK_NB) == 0 && flock(nFd, LOCK_EX | LOCK_NB) == 0);
    CHECK(flock(nOther, LOCK_EX | LOCK_NB) == -1 && errno == EWOULDBLOCK && TryLock(s) == 11);
    CHECK(write(nOther, "x", 1) == 1 && Get(s) == "x");  // it keeps nobody from the file itself
    CHECK(flock(nFd, LOCK_UN) == 0 && TryLock(s) == 10);
    CHECK(flock(nFd, LOCK_EX | LOCK_NB) == 0 && close(nFd) == 0 && flock(nOther, LOCK_EX | LOCK_NB) == 0 && close(nOther) == 0);
    // A program that is ended lets go of it.
    for (int i = 0; i < 5; i++) {
        const Child t({"lock", s});
        CHECK(t.IsReady() && TryLock(s) == 11);
        t.Kill();
        CHECK(WindowsFiles::Patiently([&] {
            SetLastError(ERROR_LOCK_VIOLATION);
            return TryLock(s) == 10;
        }));
    }
}

// ---- links ----

bool MakeJunction(const std::string& sPath, const std::string& sTo) {
    std::wstring s, sTarget;
    if (mkdir(sPath.c_str(), 0755) != 0 || !WindowsFiles::ToWide(sPath.c_str(), &s) || !WindowsFiles::ToWide(sTo.c_str(), &sTarget)) {
        return false;
    }
    sTarget = L"\\??\\" + sTarget.substr(4);
    const auto nBytes = static_cast<USHORT>(sTarget.size() * sizeof(wchar_t));
    struct {
        DWORD nTag;
        USHORT nData, nReserved, nName, nNameSize, nPrint, nPrintSize;
        wchar_t aPath[1024];
    } t = {};
    t.nTag = IO_REPARSE_TAG_MOUNT_POINT;
    t.nData = static_cast<USHORT>(nBytes + 12);
    t.nNameSize = nBytes;
    t.nPrint = static_cast<USHORT>(nBytes + 2);
    memcpy(t.aPath, sTarget.c_str(), nBytes);
    const HANDLE h = CreateFileW(s.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    DWORD n = 0;
    const bool bOk = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, &t, t.nData + 8u, nullptr, 0, &n, nullptr) != 0;
    CloseHandle(h);
    return bOk || (rmdir(sPath.c_str()), false);
}
bool MakeLink(const std::string& sPath, const std::string& sTo, bool bFolder) {
    std::wstring s, sTarget;
    WindowsFiles::ToWide(sPath.c_str(), &s);
    WindowsFiles::ToWide(sTo.c_str(), &sTarget);
    CreateSymbolicLinkW(s.c_str(), sTarget.c_str(), (bFolder ? 1u : 0u) | 2u);
    const DWORD n = GetFileAttributesW(s.c_str());
    return n != INVALID_FILE_ATTRIBUTES && (n & FILE_ATTRIBUTE_REPARSE_POINT);
}

void TestLinks() {
    const std::string sAway = At("away"), sLink = At("link");
    CHECK(mkdir(sAway.c_str(), 0755) == 0 && Put(sAway + "/keep", "keep"));
    for (const char* szWhat : {"a junction", "a symbolic link to a folder", "a symbolic link to a file"}) {
        const bool bFile = strstr(szWhat, "file") != nullptr;
        g_sFor = szWhat;
        if (!(strstr(szWhat, "junction") ? MakeJunction(sLink, sAway) : MakeLink(sLink, bFile ? sAway + "/keep" : sAway, !bFile))) {
            g_asNotChecked.push_back(std::string(szWhat) + ": none can be made here");
            continue;
        }
        struct stat t;
        CHECK(lstat(sLink.c_str(), &t) == 0 && S_ISLNK(t.st_mode) && stat(sLink.c_str(), &t) == 0 && !S_ISLNK(t.st_mode));
        CHECK(open(sLink.c_str(), O_RDONLY | O_NOFOLLOW) == -1 && errno == ELOOP);
        CHECK(open(sLink.c_str(), O_RDONLY | O_NOFOLLOW | O_DIRECTORY) == -1 && errno == ENOTDIR);
        CHECK(open(sLink.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644) == -1 && errno == ELOOP && Get(sAway + "/keep") == "keep");
        CHECK(Get(bFile ? sLink : sLink + "/keep") == "keep");
        CHECK(rename(sLink.c_str(), At("link 2").c_str()) == 0 && !Is(sLink) && unlink(At("link 2").c_str()) == 0 && !Is(At("link 2")));
        CHECK(Get(sAway + "/keep") == "keep");
    }
    g_sFor.clear();
}

// ---- the calls of the game ----

void TestRedirects() {
    const std::string sHere = Win32Posix::SharedDir();
    CHECK(sHere == At("data") && Win32Posix::InstallDir() == sHere);
    CHECK(Win32Posix::Path_ToPosix("save\\Bram.d2s") == sHere + "/save/Bram.d2s" && Win32Posix::Path_ToPosix("d:\\a/b\\..\\c") == "d:/a/c");
    CHECK(Win32Posix::Path_ToWindows("C:/a/b") == "C:\\a\\b" && Win32Posix::Path_ToPosix("\\\\server\\share\\x") == "//server/share/x");

    // A bare name is one in the data folder, wherever the program was started.
    HANDLE h = CreateFileA("bare.txt", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n = 0;
    CHECK(h != INVALID_HANDLE_VALUE && WriteFile(h, "x\n", 2, &n, nullptr) && Get(sHere + "/bare.txt") == "x\n");
    CHECK(rename((sHere + "/bare.txt").c_str(), (sHere + "/bare2.txt").c_str()) == 0 && CloseHandle(h));  // nothing shared was asked for
    CHECK(GetFileAttributesA("bare2.txt") == FILE_ATTRIBUTE_ARCHIVE && GetFileAttributesA("none") == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND);
    CHECK(CreateDirectoryA("folder", nullptr) && !CreateDirectoryA("folder", nullptr) && GetLastError() == ERROR_ALREADY_EXISTS);
    WIN32_FIND_DATAA t;
    h = FindFirstFileA("*.TXT", &t);
    CHECK(h != INVALID_HANDLE_VALUE && strcmp(t.cFileName, "bare2.txt") == 0 && t.nFileSizeLow == 2 && !FindNextFileA(h, &t) &&
          GetLastError() == ERROR_NO_MORE_FILES && FindClose(h) && !FindClose(h));
    CHECK(DeleteFileA("bare2.txt") && !DeleteFileA("bare2.txt") && GetLastError() == ERROR_FILE_NOT_FOUND);
    char sz[MAX_PATH] = "";
    CHECK(GetModuleFileNameA(nullptr, sz, MAX_PATH) && Win32Posix::Path_ToPosix(sz) == sHere + "/Game.exe");
    CHECK(!LoadLibraryA("kernel32.dll") && GetLastError() == ERROR_MOD_NOT_FOUND);

    // No key in the registry of Windows, and no file in the folders of an installed Diablo II.
    const char* const szKey = "Software\\Blizzard Entertainment\\Diablo II Layer Test";
    HKEY hKey = nullptr;
    const BYTE aValue[] = "value";
    CHECK(RegCreateKeyExA(HKEY_CURRENT_USER, szKey, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &hKey, nullptr) == ERROR_SUCCESS &&
          RegSetValueExA(hKey, "Name", 0, REG_SZ, aValue, sizeof(aValue)) == ERROR_SUCCESS && RegCloseKey(hKey) == ERROR_SUCCESS);
    CHECK(Get(sHere + "/Registry.ini").find("Diablo II Layer Test") != std::string::npos);
    CHECK(RegOpenKeyExW(HKEY_CURRENT_USER, Wide(szKey).c_str(), 0, KEY_READ, &hKey) == ERROR_FILE_NOT_FOUND);
    CHECK(WritePrivateProfileStringA("A", "B", "C", "own.ini") && Get(sHere + "/own.ini").find("B=C") != std::string::npos);
    CHECK(GetPrivateProfileStringA("A", "B", "", sz, MAX_PATH, "own.ini") == 1 && strcmp(sz, "C") == 0);
    for (const int nFolder : {CSIDL_PERSONAL, CSIDL_APPDATA, CSIDL_LOCAL_APPDATA, CSIDL_PROFILE}) {
        g_sFor = "folder " + std::to_string(nFolder);
        const HRESULT nResult = SHGetFolderPathA(nullptr, nFolder, nullptr, 0, sz);
        CHECK((nResult == S_OK) == (nFolder != CSIDL_PROFILE));
        CHECK(nResult != S_OK || Win32Posix::Path_ToPosix(sz).compare(0, sHere.size(), sHere) == 0);
    }
    g_sFor.clear();
}

CRITICAL_SECTION g_tNever;  // nobody calls InitializeCriticalSection, as the game does

void TestSections() {
    int n = 0;
    std::vector<std::thread> a;
    for (int i = 0; i < 8; i++) {
        a.emplace_back([&] {
            for (int j = 0; j < 20000; j++) {
                EnterCriticalSection(&g_tNever);
                EnterCriticalSection(&g_tNever);
                n++;
                LeaveCriticalSection(&g_tNever);
                LeaveCriticalSection(&g_tNever);
            }
        });
    }
    for (std::thread& t : a) {
        t.join();
    }
    CHECK(n == 160000);
#if D2_HOST_CHECKS
    CHECK(Win32Posix_SectionsHeld() == 0);
    EnterCriticalSection(&g_tNever);
    EnterCriticalSection(&g_tNever);
    CHECK(Win32Posix_SectionsHeld() == 2);
    LeaveCriticalSection(&g_tNever);
    LeaveCriticalSection(&g_tNever);
#endif
    CHECK(_rotl16(0x8001, 1) == 3 && _rotl16(0x1234, 16) == 0x1234 && _rotl16(0x1234, 4) == 0x2341);
}

}  // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const std::vector<std::string> as = Words();
    if (Child::Is(as)) {
        return RunChild(as);
    }
    g_sDir = TestFolder("WindowsFilesTest");
    _putenv_s("D2_INSTALL_DIR", At("data").c_str());
    TestOpen();
    TestNames();
    TestStat();
    TestRename();
    TestHeld();
    TestLock();
    TestLinks();
    TestRedirects();
    TestSections();
    RemoveAll(g_sDir);
    CHECK(!Is(g_sDir));
    for (const std::string& s : g_asNotChecked) {
        printf("not checked: %s\n", s.c_str());
    }
    printf("%d checks, %d failures\n", g_nChecks, g_nFailures);
    return g_nFailures != 0;
}

#else
int main() { return 0; }
#endif
