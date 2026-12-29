// SPDX-License-Identifier: AGPL-3.0-or-later
// A program that is ended while it saves: a second process saves again and again, and TerminateProcess ends it at another moment each
// time. What is on the disk then is one of its saves, whole, and never one before the last that was reported done. StashFileTest and
// RestoreTest end theirs at each step instead, but only in a stand-in for a process. Windows only.
//   WindowsSavesTest [rounds]        60 of each kind without a number
//   WindowsSavesTest plain [rounds]  writes in place instead: this must fail, or the kills come at no moment that matters
#if defined(_WIN32) && D2_BACKEND_POSIX

#include "Source/StormMac/Win32Posix/WindowsFiles.h"
#include "Source/StormMac/Win32Posix/Tests/windows/Child.h"

#include <algorithm>

#include "Source/StormMac/Win32Posix/PhoneSetupInternal.h"
#include "Source/StormMac/Win32Posix/StashFile.h"
#include "Source/StormMac/Win32Posix/Tests/TestSave.h"
#include "Source/StormMac/Win32Posix/Win32PosixCrt.h"

namespace {

using StashFile::Bytes;
using StashFile::Kind;

const char* const kStash = "SharedStash-Softcore.d2pstash";

// Seen by both processes.
struct Shared {
    volatile LONG nStarted, nDone;  // the number of the save under way, and of the last one that was reported done
};
Shared* Map(const std::string& sName) {
    const HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), Wide(sName).c_str());
    return static_cast<Shared*>(MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
}

// ---- save number n, and the number of what is there: -1 for anything that is not one of them, whole ----

std::string Plain(int n) {
    std::string s = std::to_string(n) + "\n";
    s.resize(20000 + static_cast<size_t>(n) * 7919 % 300000);
    for (size_t i = 12; i < s.size(); i++) {
        s[i] = static_cast<char>(i * 31 + static_cast<size_t>(n));
    }
    return s;
}
std::string Character(int n) { return TestSave::Make({"Bram", static_cast<uint32_t>(n) + 1}); }
std::string Stash(int n) {
    StashFile::Stash t;
    t.nTables = 1;
    t.nGold = static_cast<uint32_t>(n) + 1;
    for (uint8_t i = 0; i < 10; i++) {
        t.aPages[0].push_back({{'c', 'a', 'p', ' '}, 1, 1, i, 0, Bytes(1000 + static_cast<size_t>(n) % 7, static_cast<uint8_t>(n))});
    }
    Bytes a;
    CHECK(StashFile::Build(t, "", Kind::Softcore, &a));
    return std::string(a.begin(), a.end());
}
int NumberOf(const std::string& s, std::string (*pfnMake)(int), int nFirst, int nLast) {
    for (int n = nFirst; n <= nLast; n++) {
        if (pfnMake(n) == s) {
            return n;
        }
    }
    return -1;
}

// ---- the process that saves ----

bool SaveInPlace(const std::string& sPath, const std::string& s) {
    FILE* const p = (fopen)(sPath.c_str(), "wb");
    return p && fwrite(s.data(), 1, s.size(), p) == s.size() && fclose(p) == 0;
}

int RunChild(const std::vector<std::string>& as) {
    const std::string &sWhat = as[2], &sSave = as[4];
    Shared* const p = Map(as[3]);
    std::unique_ptr<StashFile::Lock> ptLock;
    StashFile::Fingerprint tBase;
    if (sWhat == "pair") {
        ptLock = std::make_unique<StashFile::Lock>(sSave, "");
        if (!ptLock->IsHeld() || StashFile::Read(*ptLock, Kind::Softcore, nullptr, &tBase) != StashFile::State::Whole) {
            return 1;
        }
    }
    for (int n = p->nDone + 1;; n++) {
        const std::string sCharacter = Character(n), sStash = Stash(n), sPlain = Plain(n);
        InterlockedExchange(&p->nStarted, n);
        bool bOk;
        if (sWhat == "pair") {
            const Bytes aStash(sStash.begin(), sStash.end());
            const StashFile::Written t = StashFile::WritePair(*ptLock, Kind::Softcore, "Bram", Bytes(sCharacter.begin(), sCharacter.end()), &aStash, tBase);
            tBase = t.tBase;
            bOk = t.bSafe;
        } else if (sWhat == "import") {
            bOk = PhoneSetup::ImportCharacter(sSave, sSave + " backup", "Bram", {{"d2s", sCharacter}}, true) == PhoneSetup::ImportResult::SavedAndKept;
        } else {
            bOk = sWhat == "plain" ? SaveInPlace(sSave + "/file", sPlain) : Win32Posix_ReplaceSave((sSave + "/file").c_str(), sPlain.data(), sPlain.size()) != 0;
        }
        if (!bOk) {
            return 3;
        }
        InterlockedExchange(&p->nDone, n);
        Child::Ready(as);
    }
}

// ---- the kills ----

void Run(const std::string& sWhat, int nRounds) {
    const std::string sRoot = TestFolder(("WindowsSavesTest-" + sWhat).c_str()), sSave = sRoot + "/Save";
    const std::string sMap = "Local\\d2-saves-" + sWhat + "-" + std::to_string(GetCurrentProcessId());
    Shared* const p = Map(sMap);
    CHECK(mkdir(sSave.c_str(), 0755) == 0);
    CHECK(Put(sSave + "/file", Plain(0)) && Put(sSave + "/Bram.d2s", Character(0)) && Put(sSave + "/" + kStash, Stash(0)));
    int nInside = 0, nNew = 0;
    LARGE_INTEGER nFrequency, nStart, nNow;
    QueryPerformanceFrequency(&nFrequency);
    for (int i = 0; i < nRounds; i++) {
        g_sFor = sWhat + ", round " + std::to_string(i);
        const Child t({sWhat, sMap, sSave});
        if (!t.IsReady()) {
            printf("FAIL the process that saves ended by itself with %d for %s\n", t.ExitCode(), g_sFor.c_str());
            g_nFailures++;
            break;
        }
        QueryPerformanceCounter(&nStart);
        do {
            QueryPerformanceCounter(&nNow);
        } while ((nNow.QuadPart - nStart.QuadPart) * 1000000 / nFrequency.QuadPart < i * 7919 % 25000);
        t.Kill();
        const int nDone = p->nDone, nStarted = p->nStarted;
        const std::vector<std::string> asLeft = Names(sSave);
        nInside += nStarted != nDone;

        int n;
        if (sWhat == "pair" || sWhat == "import") {
            CHECK(PhoneSetup::OpenSaves(sSave, "").IsWhole());  // the lock is free, and a save under way is finished
            n = NumberOf(Get(sSave + "/Bram.d2s"), Character, nDone, nStarted);
            CHECK(sWhat != "pair" || NumberOf(Get(sSave + "/" + kStash), Stash, nDone, nStarted) == n);
            CHECK(PhoneSetup::ListCharacters(sSave).size() == 1);
            RemoveAll(sSave + " backup");
        } else {
            n = NumberOf(Get(sSave + "/file"), Plain, nDone, nStarted);
        }
        CHECK(n >= 0);
        nNew += n > nDone;
        if (n < 0) {
            break;
        }
        InterlockedExchange(&p->nDone, n);
        InterlockedExchange(&p->nStarted, n);
    }
    g_sFor.clear();
    printf("%s: %ld saves, %d kills within one, %d of them after it was whole\n", sWhat.c_str(), p->nDone, nInside, nNew);
    CHECK(nInside > nRounds / 4);
    RemoveAll(sRoot);
    CHECK(access(sRoot.c_str(), F_OK) != 0);
}

}  // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::vector<std::string> as = Words();
    if (Child::Is(as)) {
        return RunChild(as);
    }
    const bool bPlain = !as.empty() && as[0] == "plain";
    if (bPlain) {
        as.erase(as.begin());
    }
    const int nRounds = as.empty() ? 60 : atoi(as[0].c_str());
    for (const char* szWhat : {"file", "pair", "import"}) {
        if (!bPlain) {
            Run(szWhat, nRounds);
        }
    }
    if (bPlain) {
        Run("plain", nRounds);
    }
    printf("%d checks, %d failures\n", g_nChecks, g_nFailures);
    return g_nFailures != 0;
}

#else
int main() { return 0; }
#endif
