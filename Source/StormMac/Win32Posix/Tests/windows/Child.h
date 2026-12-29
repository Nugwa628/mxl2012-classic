// SPDX-License-Identifier: AGPL-3.0-or-later
// For WindowsFilesTest and WindowsSavesTest: this program once more as another process, and a folder of the test's own.
#pragma once

#include "Source/StormMac/Win32Posix/WindowsFiles.h"

#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"
#include <shellapi.h>

#include <stdlib.h>

#include <functional>
#include <string>
#include <vector>

static int g_nChecks, g_nFailures;
static std::string g_sFor;
#define CHECK(b)                                                                                                         \
    do {                                                                                                                 \
        g_nChecks++;                                                                                                     \
        if (!(b)) {                                                                                                      \
            g_nFailures++;                                                                                               \
            printf("FAIL line %d: %s%s%s (errno %d, error %lu)\n", __LINE__, #b, g_sFor.empty() ? "" : " for ", g_sFor.c_str(), errno, GetLastError()); \
        }                                                                                                                \
    } while (0)

// The words after the program's name, in UTF-8.
static inline std::vector<std::string> Words() {
    int n = 0;
    wchar_t** p = CommandLineToArgvW(GetCommandLineW(), &n);
    std::vector<std::string> as;
    for (int i = 1; i < n; i++) {
        as.push_back(WindowsFiles::Utf8(p[i]));
    }
    LocalFree(p);
    return as;
}

static inline std::wstring Wide(const std::string& s) {
    std::wstring sOut(s.size(), L'\0');
    sOut.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &sOut[0], static_cast<int>(sOut.size()))));
    return sOut;
}

// The child says Ready() when it is where the test wants it.
class Child {
public:
    explicit Child(const std::vector<std::string>& asWords) {
        static int s_n;
        const std::wstring sEvent = L"Local\\d2-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(s_n++);
        m_hReady = CreateEventW(nullptr, TRUE, FALSE, sEvent.c_str());
        std::wstring sSelf(32768, L'\0');
        sSelf.resize(GetModuleFileNameW(nullptr, &sSelf[0], static_cast<DWORD>(sSelf.size())));
        std::wstring sLine = L"\"" + sSelf + L"\" child " + sEvent;
        for (const std::string& s : asWords) {
            sLine += L" \"" + Wide(s) + L"\"";
        }
        STARTUPINFOW tStart = {};
        tStart.cb = sizeof(tStart);
        m_bOk = CreateProcessW(sSelf.c_str(), &sLine[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &tStart, &m_t) != 0;
    }
    ~Child() {
        Kill();
        CloseHandle(m_t.hThread);
        CloseHandle(m_t.hProcess);
        CloseHandle(m_hReady);
    }
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    // False when it ended first.
    bool IsReady() const {
        const HANDLE ah[2] = {m_hReady, m_t.hProcess};
        return m_bOk && WaitForMultipleObjects(2, ah, FALSE, 30000) == WAIT_OBJECT_0;
    }
    void Kill() const {
        TerminateProcess(m_t.hProcess, 99);
        WaitForSingleObject(m_t.hProcess, 30000);
    }
    int ExitCode() const {
        DWORD n = 98;
        WaitForSingleObject(m_t.hProcess, 30000);
        GetExitCodeProcess(m_t.hProcess, &n);
        return static_cast<int>(n);
    }

    static bool Is(const std::vector<std::string>& asWords) { return asWords.size() > 2 && asWords[0] == "child"; }
    static void Ready(const std::vector<std::string>& asWords) { SetEvent(OpenEventW(EVENT_MODIFY_STATE, FALSE, Wide(asWords[1]).c_str())); }

private:
    PROCESS_INFORMATION m_t = {};
    HANDLE m_hReady = nullptr;
    bool m_bOk = false;
};

static inline bool Put(const std::string& sPath, const std::string& s) {
    const int nFd = open(sPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    const bool bOk = nFd >= 0 && write(nFd, s.data(), s.size()) == static_cast<ssize_t>(s.size());
    return nFd >= 0 && close(nFd) == 0 && bOk;
}
static inline std::string ReadAll(int nFd) {
    std::string s;
    char a[65536];
    for (ssize_t n; (n = read(nFd, a, sizeof(a))) > 0;) {
        s.append(a, static_cast<size_t>(n));
    }
    return s;
}
static inline std::string Get(const std::string& sPath) {
    const int nFd = open(sPath.c_str(), O_RDONLY | O_CLOEXEC);
    const std::string s = nFd < 0 ? "<none>" : ReadAll(nFd);
    if (nFd >= 0) {
        close(nFd);
    }
    return s;
}
static inline std::vector<std::string> Names(const std::string& sDir) {
    std::vector<std::string> as;
    DIR* p = opendir(sDir.c_str());
    while (const struct dirent* pt = p ? readdir(p) : nullptr) {
        if (strcmp(pt->d_name, ".") != 0 && strcmp(pt->d_name, "..") != 0) {
            as.push_back(pt->d_name);
        }
    }
    if (p) {
        closedir(p);
    }
    return as;
}
static inline void RemoveAll(const std::string& sPath) {
    struct stat t;
    if (lstat(sPath.c_str(), &t) != 0) {
        return;
    }
    if (!S_ISDIR(t.st_mode)) {
        unlink(sPath.c_str());
        return;
    }
    for (const std::string& s : Names(sPath)) {
        RemoveAll(sPath + "/" + s);
    }
    rmdir(sPath.c_str());
}
static inline std::string TestFolder(const char* szName) {
    wchar_t a[MAX_PATH + 2];
    std::string s = WindowsFiles::FromWide(std::wstring(a, GetTempPathW(MAX_PATH + 2, a)));
    s += std::string(szName) + "." + std::to_string(GetCurrentProcessId());
    CHECK(mkdir(s.c_str(), 0755) == 0);
    return s;
}
