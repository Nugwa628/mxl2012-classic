// SPDX-License-Identifier: AGPL-3.0-or-later
// The POSIX file calls the saves, the stash and the mods are written with, over Win32: what mingw has under these names works on
// ANSI names, 16-bit file numbers and text mode, and has no links, folders' descriptors or locks. Windows only.
//
// It is the first include of a unit that uses it: the C library's own of the same names are read here under others, so that the
// ones below are the only ones the unit sees. In a unit without it nothing changes.
//
// Paths: UTF-8, "C:/Games/x" with a drive or "//server/share/x"; either separator is taken. They are not cut at 260 characters,
// and a name is only a name: "Con.d2s" is a file. A name with a ':' in it, a stream of another file, is refused.
// Errors: errno, and GetLastError with the Windows code behind it. A file that another program holds (a virus scanner) is tried
// again for kPatienceMs, then the error is EBUSY.
#pragma once

#if defined(_WIN32) && D2_BACKEND_POSIX
#define WINDOWSFILES_H

#if defined(_INC_STDIO) || defined(_INC_STAT) || defined(_INC_IO) || defined(_IO_H_) || defined(_DIRENT_H_)
#error "WindowsFiles.h: to be included first"
#endif

#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif

#define open WinCrt_open
#define close WinCrt_close
#define read WinCrt_read
#define write WinCrt_write
#define lseek WinCrt_lseek
#define access WinCrt_access
#define unlink WinCrt_unlink
#define mkdir WinCrt_mkdir
#define rmdir WinCrt_rmdir
#define ftruncate WinCrt_ftruncate
#define chmod WinCrt_chmod
#define stat WinCrt_stat
#define fstat WinCrt_fstat
#define rename WinCrt_rename
#define fopen WinCrt_fopen
#define freopen WinCrt_freopen
#define ino_t WinCrt_ino_t
#define dev_t WinCrt_dev_t
#define localtime_r WinCrt_localtime_r
#define gmtime_r WinCrt_gmtime_r
#include <sys/types.h>
#include <direct.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <limits.h>
#include <process.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#undef open
#undef close
#undef read
#undef write
#undef lseek
#undef access
#undef unlink
#undef mkdir
#undef rmdir
#undef ftruncate
#undef chmod
#undef stat
#undef fstat
#undef rename
#undef fopen
#undef freopen
#undef ino_t
#undef dev_t
#undef localtime_r
#undef gmtime_r
#define _DIRENT_H_  // mingw's own, on ANSI names

#include <stddef.h>
#include <stdint.h>
#include <string.h>

static_assert(sizeof(off_t) == 8, "WindowsFiles.h: a file can be larger than 2 GB");

#undef PATH_MAX
#define PATH_MAX 4096
#ifndef EDQUOT
#define EDQUOT 10069
#endif

#define O_CLOEXEC _O_NOINHERIT
#define O_NOFOLLOW 0x01000000
#define O_DIRECTORY 0x02000000
#define O_NONBLOCK 0x04000000
#define AT_FDCWD (-100)
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_REMOVEDIR 0x200
#define LOCK_SH 1
#define LOCK_EX 2
#define LOCK_NB 4
#define LOCK_UN 8
#define UTIME_NOW 0x3FFFFFFF
#define UTIME_OMIT 0x3FFFFFFE
#define FNM_CASEFOLD 0x10
#define FNM_NOMATCH 1
#undef S_IFLNK
#undef S_ISLNK
#define S_IFLNK 0xA000
#define S_ISLNK(m) (((m) & 0xF000) == S_IFLNK)

typedef uint64_t ino_t;
typedef uint64_t dev_t;

struct stat {
    dev_t st_dev;
    ino_t st_ino;
    unsigned st_mode;  // a symbolic link and a junction are S_IFLNK; read-only is one without S_IWUSR
    unsigned st_nlink;
    off_t st_size;
    struct timespec st_atim;
    struct timespec st_mtim;
    struct timespec st_ctim;
};
#define st_atime st_atim.tv_sec
#define st_mtime st_mtim.tv_sec
#define st_ctime st_ctim.tv_sec

struct statvfs {
    unsigned long f_bsize;
    unsigned long f_frsize;
    uint64_t f_blocks;
    uint64_t f_bfree;
    uint64_t f_bavail;
};

struct dirent {
    char d_name[1024];
};
struct WindowsFilesDir;
typedef WindowsFilesDir DIR;

int open(const char* szPath, int nFlags, int nMode = 0);
int openat(int nDir, const char* szPath, int nFlags, int nMode = 0);
int close(int nFd);
ssize_t read(int nFd, void* pTo, size_t nSize);
ssize_t write(int nFd, const void* pFrom, size_t nSize);
ssize_t pread(int nFd, void* pTo, size_t nSize, off_t nAt);
ssize_t pwrite(int nFd, const void* pFrom, size_t nSize, off_t nAt);
off_t lseek(int nFd, off_t nAt, int nWhence);
int ftruncate(int nFd, off_t nSize);
// Of a folder too. EINVAL where a folder can't be synced; a rename is on the disk when it returns, also there.
int fsync(int nFd);
int fdatasync(int nFd);
int flock(int nFd, int nWhat);

int stat(const char* szPath, struct stat* pt);
int lstat(const char* szPath, struct stat* pt);
int fstat(int nFd, struct stat* pt);
int fstatat(int nDir, const char* szPath, struct stat* pt, int nFlags);
int statvfs(const char* szPath, struct statvfs* pt);
int access(const char* szPath, int nMode);
int chmod(const char* szPath, int nMode);
int fchmod(int nFd, int nMode);
int futimens(int nFd, const struct timespec aTimes[2]);
char* realpath(const char* szPath, char* szReal);

int mkdir(const char* szPath, int nMode);
int mkdirat(int nDir, const char* szPath, int nMode);
int rmdir(const char* szPath);
int unlink(const char* szPath);
int unlinkat(int nDir, const char* szPath, int nFlags);
// In one step, over a file that is there, also while somebody has that open. Never a copy: EXDEV.
int rename(const char* szFrom, const char* szTo);
int renameat(int nFrom, const char* szFrom, int nTo, const char* szTo);

DIR* opendir(const char* szPath);
DIR* fdopendir(int nFd);
struct dirent* readdir(DIR* p);
int closedir(DIR* p);
int dirfd(DIR* p);

// Always binary: no CR LF, and no end of file at a Ctrl-Z.
FILE* fopen(const char* szPath, const char* szMode);
FILE* freopen(const char* szPath, const char* szMode, FILE* pStream);

struct tm* localtime_r(const time_t* pn, struct tm* pt);
struct tm* gmtime_r(const time_t* pn, struct tm* pt);
// '*' and '?' only.
int fnmatch(const char* szPattern, const char* szName, int nFlags);
size_t strlcpy(char* szTo, const char* szFrom, size_t nSize);

#ifdef WINDOWSFILES_LABELS  // Tests/windows/TestHost.h
#include WINDOWSFILES_LABELS
#endif

#include <string>

namespace WindowsFiles {

constexpr unsigned kPatienceMs = 1500;

// "\\?\C:\Games\x" of a path as above. False with errno.
bool ToWide(const char* szPath, std::wstring* ps);
// Of a path as above with '/': its "C:" or "//server/share"; 0 when it has neither.
size_t RootLength(const std::string& s);
// The path as above of a Windows one, with or without "\\?\".
std::string FromWide(const std::wstring& s);
std::string Utf8(const std::wstring& s);
int ErrnoOf(unsigned long nError);
// Whether the last error is one that goes away: the file is held, or is just being deleted.
bool IsPassing(unsigned long nError);
// Calls pfn(pContext) until it is true, its error is no passing one or the patience is over; the last error stays.
bool Patiently(bool (*pfn)(void*), void* pContext);
template <class F>
bool Patiently(F f) {
    return Patiently([](void* p) { return (*static_cast<F*>(p))(); }, &f);
}

}  // namespace WindowsFiles

#endif  // _WIN32 && D2_BACKEND_POSIX
