// SPDX-License-Identifier: AGPL-3.0-or-later
// Part of TestHost.h, read by WindowsFiles.h between its declarations and the C++ headers: these take some of the names into std,
// and a call then keeps the label the name had by that time.
#if WINDOWS_TEST_CALLS && !WINDOWS_TEST_MAIN
// The units under test reach the test's functions by the linker's name, however they write the call.
#define WINDOWS_TEST_CALL(nResult, Name, tArgs) nResult Name tArgs __asm__("Test_" #Name)
WINDOWS_TEST_CALL(int, open, (const char*, int, int));
WINDOWS_TEST_CALL(ssize_t, read, (int, void*, size_t));
WINDOWS_TEST_CALL(ssize_t, write, (int, const void*, size_t));
WINDOWS_TEST_CALL(int, fsync, (int));
extern "C" int Test_clock_gettime(clockid_t, struct timespec*);
#define clock_gettime(...) Test_clock_gettime(__VA_ARGS__)  // an inline function of the headers: a label does nothing
WINDOWS_TEST_CALL(DIR*, opendir, (const char*));
WINDOWS_TEST_CALL(struct dirent*, readdir, (DIR*));
WINDOWS_TEST_CALL(int, lstat, (const char*, struct stat*));
WINDOWS_TEST_CALL(int, fstat, (int, struct stat*));
WINDOWS_TEST_CALL(int, rename, (const char*, const char*));
WINDOWS_TEST_CALL(int, unlink, (const char*));
#if WINDOWS_TEST_CALLS == 1  // StashFileTest
WINDOWS_TEST_CALL(int, flock, (int, int));
#else  // RestoreTest
WINDOWS_TEST_CALL(int, openat, (int, const char*, int, int));
WINDOWS_TEST_CALL(DIR*, fdopendir, (int));
WINDOWS_TEST_CALL(int, stat, (const char*, struct stat*));
WINDOWS_TEST_CALL(int, fstatat, (int, const char*, struct stat*, int));
WINDOWS_TEST_CALL(int, renameat, (int, const char*, int, const char*));
WINDOWS_TEST_CALL(int, unlinkat, (int, const char*, int));
WINDOWS_TEST_CALL(int, mkdir, (const char*, mode_t));
WINDOWS_TEST_CALL(int, rmdir, (const char*));
#endif
#endif
