// SPDX-License-Identifier: AGPL-3.0-or-later
// The Linux tests of the save, stash and mod code as Windows programs: what they use of a POSIX system beyond WindowsFiles.h.
// Included ahead of everything by the compiler (-include), in the test and in the units it tests. Not in the game.
//
//   fork      the "child" is this process: the memory of the program (its data, a heap of its own and the stack) is kept aside, and
//             put back when the child exits or kills itself. Its open files are closed then, as the system would do.
//             For one thread, one level deep.
//   the calls that a test counts, fails and is killed at (WINDOWS_TEST_CALLS): its own open, write, rename ... take the place of
//             the shim's in the units it tests, and reach the shim by syscall().
#pragma once

#define WINDOWSFILES_LABELS "Source/StormMac/Win32Posix/Tests/windows/TestCalls.h"
#include "Source/StormMac/Win32Posix/WindowsFiles.h"


#include <signal.h>
#include <stdarg.h>
#include <strings.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#undef environ
#undef SIGKILL
#define SIGKILL 9
#define SIGXFSZ 25
#undef SIG_IGN
#define SIG_IGN nullptr
#define STDERR_FILENO 2
#define RTLD_NEXT nullptr
#define RLIMIT_FSIZE 1
#define RLIMIT_NOFILE 7
#define RLIM_INFINITY (~0ul)
#define ESTALE 10070
#define WIFEXITED(n) (((n) & 0x7F) == 0)
#define WEXITSTATUS(n) (((n) >> 8) & 0xFF)
#define WIFSIGNALED(n) (((n) & 0x7F) != 0)
#define WTERMSIG(n) ((n) & 0x7F)

enum { SYS_write, SYS_read, SYS_openat, SYS_fstat, SYS_newfstatat, SYS_flock, SYS_clock_gettime, SYS_fsync, SYS_fdatasync, SYS_renameat2,
       SYS_unlinkat, SYS_mkdirat, SYS_kill, SYS_getpid };

typedef unsigned long rlim_t;
struct rlimit {
    rlim_t rlim_cur, rlim_max;
};
struct posix_spawn_file_actions_t {
    std::string sErrors;
};

namespace TestHost {
pid_t Fork();
pid_t WaitPid(pid_t nPid, int* pnStatus, int nFlags);
[[noreturn]] void Exit(int nCode);
long long Syscall(int n, const intptr_t* pn);
void* Symbol(void*, const char* szName);
ssize_t ReadLink(const char* szPath, char* szTo, size_t nSize);
char* MakeTemp(char* szTemplate);
char* RealPath(const char* szPath, char* szReal);
char* WorkFolder(char* szTo, size_t nSize);
int SetEnv(const char* szName, const char* szValue, int bOver);
int SymLink(const char* szTo, const char* szPath);
int Shell(const char* szCommand);
// A mode without reading or writing: open refuses that from then on, in the units with WINDOWS_TEST_CALLS.
int SetMode(const char* szPath, int nMode);
bool IsWine();
// The system's own rename of a folder with an open file in it, which Wine does and Windows does not.
bool FolderAway(const std::string& sFrom, const std::string& sTo);
bool IsClosed(const std::string& sPath);
// Whether symbolic links can be made: Windows with the developer mode or an administrator, never Wine 9. The checks of links are
// left out where not, and this says so once.
bool HasLinks();
int HardLink(const char* szFrom, const char* szTo);
int SetTimes(int nDir, const char* szPath, const struct timespec* atTimes, int nFlags);
int Limit(int nWhat, struct rlimit* pt);
int SetLimit(int nWhat, const struct rlimit* pt);
int Spawn(pid_t* pnPid, const char* szPath, const posix_spawn_file_actions_t* ptActions, char* const* aszArgs, char* const* aszEnv);
template <class... A>
long long Call(int n, A... a) {
    const intptr_t an[7] = {(intptr_t)a...};
    return Syscall(n, an);
}

}  // namespace TestHost

extern char** TestHost_environ;
// A test that works in "/tmp" and compares paths gets them without "C:", as it made them, unless it is built with WINDOWS_TEST_DRIVES.
extern const bool TestHost_bDrives;
#if WINDOWS_TEST_MAIN
#ifndef WINDOWS_TEST_DRIVES
#define WINDOWS_TEST_DRIVES 0
#endif
const bool TestHost_bDrives = WINDOWS_TEST_DRIVES;
#endif
#define environ TestHost_environ
#undef _stat
#undef _stat64
#define _stat(...) Win32Posix_stat(__VA_ARGS__)
#define _stat64(...) Win32Posix_stat(__VA_ARGS__)
#define fork() TestHost::Fork()
#define waitpid(...) TestHost::WaitPid(__VA_ARGS__)
#define _exit(n) TestHost::Exit(n)
#define syscall(...) TestHost::Call(__VA_ARGS__)
#define dlsym(...) TestHost::Symbol(__VA_ARGS__)
#define readlink(...) TestHost::ReadLink(__VA_ARGS__)
#define mkdtemp(sz) TestHost::MakeTemp(sz)
#define realpath(...) TestHost::RealPath(__VA_ARGS__)
#define getcwd(...) TestHost::WorkFolder(__VA_ARGS__)
#define setenv(...) TestHost::SetEnv(__VA_ARGS__)
#define symlink(...) TestHost::SymLink(__VA_ARGS__)
#define system(sz) TestHost::Shell(sz)
#define link(...) TestHost::HardLink(__VA_ARGS__)
#define utimensat(...) TestHost::SetTimes(__VA_ARGS__)
#define getrlimit(...) TestHost::Limit(__VA_ARGS__)
#define setrlimit(...) TestHost::SetLimit(__VA_ARGS__)
#define geteuid() 1000
#define chmod(...) TestHost::SetMode(__VA_ARGS__)
#define posix_spawn(pnPid, szPath, ptActions, ptAttributes, aszArgs, aszEnv) TestHost::Spawn(pnPid, szPath, ptActions, aszArgs, aszEnv)
#define posix_spawn_file_actions_init(pt) (void)(pt)
#define posix_spawn_file_actions_destroy(pt) (void)(pt)
#define posix_spawn_file_actions_addopen(pt, nFd, szPath, nFlags, nMode) (void)((pt)->sErrors = (szPath))

static inline int strcasecmp(const wchar_t* sz, const char* szOther) { return strcasecmp(WindowsFiles::Utf8(sz).c_str(), szOther); }  // of a path's c_str()

#if WINDOWS_TEST_CALLS && WINDOWS_TEST_MAIN  // the test defines them itself, under these names
#define open(...) Test_open(__VA_ARGS__)
#define read(...) Test_read(__VA_ARGS__)
#define write(...) Test_write(__VA_ARGS__)
#define fsync(...) Test_fsync(__VA_ARGS__)
#define clock_gettime(...) Test_clock_gettime(__VA_ARGS__)
#define opendir(...) Test_opendir(__VA_ARGS__)
#define readdir(...) Test_readdir(__VA_ARGS__)
#define lstat(...) Test_lstat(__VA_ARGS__)
#define fstat(...) Test_fstat(__VA_ARGS__)
#define rename(...) Test_rename(__VA_ARGS__)
#define unlink(...) Test_unlink(__VA_ARGS__)
#if WINDOWS_TEST_CALLS == 1  // StashFileTest
#define flock(...) Test_flock(__VA_ARGS__)
#else  // RestoreTest
#define openat(...) Test_openat(__VA_ARGS__)
#define fdopendir(...) Test_fdopendir(__VA_ARGS__)
#define stat(...) Test_stat(__VA_ARGS__)
#define fstatat(...) Test_fstatat(__VA_ARGS__)
#define renameat(...) Test_renameat(__VA_ARGS__)
#define unlinkat(...) Test_unlinkat(__VA_ARGS__)
#define mkdir(...) Test_mkdir(__VA_ARGS__)
#define rmdir(...) Test_rmdir(__VA_ARGS__)
#endif
#endif  // WINDOWS_TEST_CALLS
