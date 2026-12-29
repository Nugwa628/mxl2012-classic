// SPDX-License-Identifier: AGPL-3.0-or-later
// The Win32 calls that go to the layer on Windows too, although kernel32, advapi32 and shell32 have them. Read by Win32PosixCrt.h,
// after windows.h, in every unit of the game and of the layer.
//
// Why each is redirected
//   - Files: a relative name belongs to the player's data folder, an archive is looked for in the mod and in the game folder too
//     (Path_ToPosixForRead), and text is UTF-8 whatever the system's code page is.
//   - The registry, the settings files and the special folders are the layer's own files: an installed Diablo II keeps its keys,
//     its saves and its settings untouched.
//   - A critical section can be entered while it is still all zero, which the game does and Windows does not allow.
// A call that changes files or keys and has no counterpart in the layer does not compile (the last part).
#pragma once

#if defined(_WIN32) && D2_BACKEND_POSIX

// Before the redirects: later they would rename the declarations in them.
#include <direct.h>
#include <io.h>

// KernelWindows.cpp
HANDLE Win32Posix_CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSec,
                              DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplate);
BOOL Win32Posix_DeleteFileA(LPCSTR lpFileName);
BOOL Win32Posix_CreateDirectoryA(LPCSTR lpPathName, LPSECURITY_ATTRIBUTES lpSecurityAttributes);
DWORD Win32Posix_GetFileAttributesA(LPCSTR lpFileName);
HANDLE Win32Posix_FindFirstFileA(LPCSTR lpFileName, LPWIN32_FIND_DATAA lpFindFileData);
BOOL Win32Posix_FindNextFileA(HANDLE hFindFile, LPWIN32_FIND_DATAA lpFindFileData);
BOOL Win32Posix_FindClose(HANDLE hFindFile);
BOOL Win32Posix_GetDiskFreeSpaceA(LPCSTR lpRootPathName, LPDWORD lpSectorsPerCluster, LPDWORD lpBytesPerSector,
                                  LPDWORD lpNumberOfFreeClusters, LPDWORD lpTotalNumberOfClusters);
BOOL Win32Posix_GetDiskFreeSpaceExA(LPCSTR lpDirectoryName, PULARGE_INTEGER lpFreeBytesAvailableToCaller,
                                    PULARGE_INTEGER lpTotalNumberOfBytes, PULARGE_INTEGER lpTotalNumberOfFreeBytes);
DWORD Win32Posix_GetLogicalDriveStringsA(DWORD nBufferLength, LPSTR lpBuffer);
UINT Win32Posix_GetDriveTypeA(LPCSTR lpRootPathName);
BOOL Win32Posix_GetVolumeInformationA(LPCSTR lpRootPathName, LPSTR lpVolumeNameBuffer, DWORD nVolumeNameSize,
                                      LPDWORD lpVolumeSerialNumber, LPDWORD lpMaximumComponentLength, LPDWORD lpFileSystemFlags,
                                      LPSTR lpFileSystemNameBuffer, DWORD nFileSystemNameSize);
DWORD Win32Posix_GetModuleFileNameA(HMODULE hModule, LPSTR lpFilename, DWORD nSize);
HMODULE Win32Posix_LoadLibraryA(LPCSTR lpLibFileName);
void Win32Posix_EnterCriticalSection(LPCRITICAL_SECTION lpCriticalSection);
void Win32Posix_LeaveCriticalSection(LPCRITICAL_SECTION lpCriticalSection);
static inline void Win32Posix_EnterCriticalSection(uint32_t* p) { Win32Posix_EnterCriticalSection((LPCRITICAL_SECTION)p); }
static inline void Win32Posix_LeaveCriticalSection(uint32_t* p) { Win32Posix_LeaveCriticalSection((LPCRITICAL_SECTION)p); }
#if D2_HOST_CHECKS
// How many critical sections the calling thread is in (each entry counts).
extern "C" int Win32Posix_SectionsHeld();
#endif

// KernelPaths.cpp
DWORD Win32Posix_GetTempPathA(DWORD nBufferLength, LPSTR lpBuffer);
UINT Win32Posix_GetTempFileNameA(LPCSTR lpPathName, LPCSTR lpPrefixString, UINT uUnique, LPSTR lpTempFileName);
char* Win32Posix_fullpath(char* szAbsPath, const char* szRelPath, size_t nMaxLength);

// KernelProfile.cpp
DWORD Win32Posix_GetPrivateProfileStringA(LPCSTR lpAppName, LPCSTR lpKeyName, LPCSTR lpDefault, LPSTR lpReturnedString,
                                          DWORD nSize, LPCSTR lpFileName);
UINT Win32Posix_GetPrivateProfileIntA(LPCSTR lpAppName, LPCSTR lpKeyName, INT nDefault, LPCSTR lpFileName);
BOOL Win32Posix_WritePrivateProfileStringA(LPCSTR lpAppName, LPCSTR lpKeyName, LPCSTR lpString, LPCSTR lpFileName);

// KernelRegistry.cpp
LSTATUS Win32Posix_RegOpenKeyExA(HKEY hKey, LPCSTR lpSubKey, DWORD ulOptions, DWORD samDesired, HKEY* phkResult);
LSTATUS Win32Posix_RegCreateKeyExA(HKEY hKey, LPCSTR lpSubKey, DWORD Reserved, LPSTR lpClass, DWORD dwOptions, DWORD samDesired,
                                   LPSECURITY_ATTRIBUTES lpSecurityAttributes, HKEY* phkResult, LPDWORD lpdwDisposition);
LSTATUS Win32Posix_RegCloseKey(HKEY hKey);
LSTATUS Win32Posix_RegQueryValueExA(HKEY hKey, LPCSTR lpValueName, LPDWORD lpReserved, LPDWORD lpType, LPBYTE lpData,
                                    LPDWORD lpcbData);
LSTATUS Win32Posix_RegSetValueExA(HKEY hKey, LPCSTR lpValueName, DWORD Reserved, DWORD dwType, const BYTE* lpData, DWORD cbData);
LSTATUS Win32Posix_RegDeleteValueA(HKEY hKey, LPCSTR lpValueName);
LSTATUS Win32Posix_RegFlushKey(HKEY hKey);

// Shell.cpp
HINSTANCE Win32Posix_ShellExecuteA(HWND hwnd, LPCSTR lpOperation, LPCSTR lpFile, LPCSTR lpParameters, LPCSTR lpDirectory, INT nShowCmd);
HRESULT Win32Posix_SHGetFolderPathA(HWND hwnd, int nFolder, HANDLE hToken, DWORD dwFlags, LPSTR pszPath);

// KernelCrt.cpp
FILE* Win32Posix_fsopen(const char* szPath, const char* szMode, int nShare);
int Win32Posix_open(const char* szPath, int nFlags, int nMode = 0);
int Win32Posix_access(const char* szPath, int nMode);
int Win32Posix_mkdir(const char* szPath);
int Win32Posix_rmdir(const char* szPath);
int Win32Posix_unlink(const char* szPath);
int Win32Posix_chmod(const char* szPath, int nMode);
int Win32Posix_chdir(const char* szPath);
char* Win32Posix_getcwd(char* szBuffer, int nMaxLength);
intptr_t Win32Posix_findfirst(const char* szFileSpec, struct _finddata_t* pFindData);
int Win32Posix_findnext(intptr_t hFind, struct _finddata_t* pFindData);
int Win32Posix_findclose(intptr_t hFind);
#ifndef WINDOWSFILES_H  // the C library's struct stat, which is another than the one of WindowsFiles.h
int Win32Posix_statInto(const char* szPath, unsigned* pnMode, int64_t* pnSize, int64_t* pnTime);
static inline int Win32Posix_stat(const char* szPath, struct stat* pt) {
    unsigned nMode = 0;
    int64_t nSize = 0, nTime = 0;
    const int nResult = Win32Posix_statInto(szPath, &nMode, &nSize, &nTime);
    memset(pt, 0, sizeof(*pt));
    pt->st_mode = static_cast<unsigned short>(nMode);
    pt->st_size = static_cast<decltype(pt->st_size)>(nSize);
    pt->st_mtime = pt->st_atime = pt->st_ctime = static_cast<decltype(pt->st_mtime)>(nTime);
    return nResult;
}
#endif

#ifndef WIN32POSIX_NO_KERNEL_REDIRECT

#undef _findfirst
#undef _findnext
#undef GetTempPathA
#undef GetTempFileNameA
#undef GetDriveTypeA
#undef ShellExecuteA
#define CreateFileA Win32Posix_CreateFileA
#define DeleteFileA Win32Posix_DeleteFileA
#define CreateDirectoryA Win32Posix_CreateDirectoryA
#define GetFileAttributesA Win32Posix_GetFileAttributesA
#define FindFirstFileA Win32Posix_FindFirstFileA
#define FindNextFileA Win32Posix_FindNextFileA
#define FindClose Win32Posix_FindClose
#define GetDiskFreeSpaceA Win32Posix_GetDiskFreeSpaceA
#define GetDiskFreeSpaceExA Win32Posix_GetDiskFreeSpaceExA
#define GetLogicalDriveStringsA Win32Posix_GetLogicalDriveStringsA
#define GetDriveTypeA Win32Posix_GetDriveTypeA
#define GetVolumeInformationA Win32Posix_GetVolumeInformationA
#define GetModuleFileNameA Win32Posix_GetModuleFileNameA
#define LoadLibraryA Win32Posix_LoadLibraryA
#define EnterCriticalSection Win32Posix_EnterCriticalSection
#define LeaveCriticalSection Win32Posix_LeaveCriticalSection
#define GetTempPathA Win32Posix_GetTempPathA
#define GetTempFileNameA Win32Posix_GetTempFileNameA
#define GetPrivateProfileStringA Win32Posix_GetPrivateProfileStringA
#define GetPrivateProfileIntA Win32Posix_GetPrivateProfileIntA
#define WritePrivateProfileStringA Win32Posix_WritePrivateProfileStringA
#define RegOpenKeyExA Win32Posix_RegOpenKeyExA
#define RegCreateKeyExA Win32Posix_RegCreateKeyExA
#define RegCloseKey Win32Posix_RegCloseKey
#define RegQueryValueExA Win32Posix_RegQueryValueExA
#define RegSetValueExA Win32Posix_RegSetValueExA
#define RegDeleteValueA Win32Posix_RegDeleteValueA
#define RegFlushKey Win32Posix_RegFlushKey
#define ShellExecuteA Win32Posix_ShellExecuteA
#define SHGetFolderPathA Win32Posix_SHGetFolderPathA
#define _fullpath Win32Posix_fullpath
#define _fsopen Win32Posix_fsopen
#define _open Win32Posix_open
#define _access Win32Posix_access
#define _mkdir Win32Posix_mkdir
#define _rmdir Win32Posix_rmdir
#define _unlink Win32Posix_unlink
#define _chmod Win32Posix_chmod
#define _chdir Win32Posix_chdir
#define _getcwd Win32Posix_getcwd
#define _findfirst Win32Posix_findfirst
#define _findnext Win32Posix_findnext
#define _findclose Win32Posix_findclose

// Not in the layer: they would reach the folders and keys of the player's own Diablo II.
#define MoveFileA Win32Posix_has_no_MoveFileA
#define MoveFileExA Win32Posix_has_no_MoveFileExA
#define CopyFileA Win32Posix_has_no_CopyFileA
#define ReplaceFileA Win32Posix_has_no_ReplaceFileA
#define RemoveDirectoryA Win32Posix_has_no_RemoveDirectoryA
#define SetFileAttributesA Win32Posix_has_no_SetFileAttributesA
#define SetCurrentDirectoryA Win32Posix_has_no_SetCurrentDirectoryA
#define LoadLibraryExA Win32Posix_has_no_LoadLibraryExA
#define RegOpenKeyA Win32Posix_has_no_RegOpenKeyA
#define RegCreateKeyA Win32Posix_has_no_RegCreateKeyA
#define RegDeleteKeyA Win32Posix_has_no_RegDeleteKeyA
#define RegEnumValueA Win32Posix_has_no_RegEnumValueA
#define SHGetSpecialFolderPathA Win32Posix_has_no_SHGetSpecialFolderPathA
#define ShellExecuteExA Win32Posix_has_no_ShellExecuteExA
#define CreateProcessA Win32Posix_has_no_CreateProcessA
#define WinExec Win32Posix_has_no_WinExec

#endif  // WIN32POSIX_NO_KERNEL_REDIRECT

#endif  // _WIN32 && D2_BACKEND_POSIX
