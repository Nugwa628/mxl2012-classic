// Redivivus' own code, not recovered from any Blizzard binary.
//
// The clock as a replay input (ReplayClock.h).
#include "Redivivus/Replay/ReplayClock.h"

#include <stdio.h>

#include <thread>

#if !defined(_WIN32)
#include <execinfo.h>
#include <stdlib.h>
#endif

#include "Source/D2Headers/D2Arch.h"

#if D2_BACKEND_POSIX
#include <cxxabi.h>
#include <dlfcn.h>
#if defined(__linux__)
#include <elf.h>
#include <link.h>
#include <algorithm>
#include <vector>
#endif
#include <string.h>

#include <mutex>
#include <unordered_map>

#include "Source/StormMac/Win32Posix/Win32PosixClock.h"
#define REPLAY_CLOCK_HOOK 1
#define REPLAY_CLOCK_WIN32 0
extern "C" uint32_t GetTickCount();
#elif defined(_WIN32) && defined(__GNUC__)
// The import table instead of the shim (ReplayClockWin32.h).
#include <string.h>

#include <mutex>
#include <unordered_map>

#include "Redivivus/Replay/ReplayClockWin32.h"
#include "Source/StormMac/Win32Posix/Win32PosixClock.h"
#define REPLAY_CLOCK_HOOK 1
#define REPLAY_CLOCK_WIN32 1
#else
#define REPLAY_CLOCK_HOOK 0
#define REPLAY_CLOCK_WIN32 0
#endif

#if defined(_WIN32)
#include <windows.h>
#endif

namespace Replay {
namespace Clock {

namespace {

enum class Mode { Off, Recording, Serving };

Mode geMode = Mode::Off;
std::thread::id gtThread;
Sink gfnSink;
std::deque<std::pair<uint32_t, uint64_t>> * gpQueue = nullptr;
uint32_t * gpnMismatches = nullptr;
std::string * gpsFirst = nullptr;
uint32_t gnServed = 0;

bool gbHostRead = false;           // TickCount() is reading

// By Win32PosixClockId (1, 2, 3, 5, 6, 7).
const char * ClockName(uint32_t n) {
    static const char * const a[] = {nullptr, "GetTickCount", "timeGetTime", "QueryPerformanceCounter", nullptr, "GetSystemTime", "GetLocalTime",
                                     "_time32"};
    return n < sizeof(a) / sizeof(a[0]) && a[n] ? a[n] : "clock";
}

void DescribeFirst(uint32_t nClock) {
    if (!gpsFirst || !gpsFirst->empty()) {
        return;
    }
    char sz[256];
    if (gpQueue->empty()) {
        snprintf(sz, sizeof(sz), "clock read %u (%s, clock %u) asked for more clock reads than the recording holds here", gnServed + 1, ClockName(nClock), nClock);
    } else {
        snprintf(sz, sizeof(sz), "clock read %u (%s, clock %u) where the recording holds %s (clock %u)", gnServed + 1, ClockName(nClock), nClock,
            ClockName(gpQueue->front().first), gpQueue->front().first);
    }
    *gpsFirst = sz;
#if !defined(_WIN32)
    void * a[12];
    const int n = backtrace(a, 12);
    char ** pp = backtrace_symbols(a, n);
    if (pp) {
        *gpsFirst += "; asked from:";
        for (int i = 2; i < n; i++) {
            *gpsFirst += "\n    ";
            *gpsFirst += pp[i];
        }
        free(pp);
    }
#endif
}

#if REPLAY_CLOCK_HOOK
// What kind of code a return address lies in, by the name of its function (ReplayClock.h).
enum class Site : uint8_t { Other, Server, HighRes };

bool StartsWith(const std::string & s, const char * szPrefix) {
    return s.compare(0, strlen(szPrefix), szPrefix) == 0;
}

#if defined(__linux__)
struct ElfFuncSym {
    uintptr_t nStart;
    uintptr_t nEnd;
    std::string sName;
};

// ELF .symtab lookup for static functions omitted from .dynsym (dladdr only sees .dynsym).
const char * ElfSymtabNameAt(const void * p) {
    static const std::vector<ElfFuncSym> aSyms = []() {
        std::vector<ElfFuncSym> aOut;
        uintptr_t nBias = 0;
        dl_iterate_phdr(
            [](struct dl_phdr_info * pInfo, size_t, void * pData) -> int {
                if (!pInfo->dlpi_name || pInfo->dlpi_name[0] == '\0') {
                    *(uintptr_t *)pData = (uintptr_t)pInfo->dlpi_addr;
                    return 1;
                }
                return 0;
            },
            &nBias);
        FILE * pFile = fopen("/proc/self/exe", "rb");
        if (!pFile) {
            return aOut;
        }
        Elf64_Ehdr tEhdr;
        if (fread(&tEhdr, sizeof(tEhdr), 1, pFile) == 1 && memcmp(tEhdr.e_ident, ELFMAG, SELFMAG) == 0 &&
            tEhdr.e_ident[EI_CLASS] == ELFCLASS64 && tEhdr.e_shoff && tEhdr.e_shnum && tEhdr.e_shentsize == sizeof(Elf64_Shdr)) {
            std::vector<Elf64_Shdr> aShdrs(tEhdr.e_shnum);
            if (fseek(pFile, (long)tEhdr.e_shoff, SEEK_SET) == 0 && fread(aShdrs.data(), sizeof(Elf64_Shdr), tEhdr.e_shnum, pFile) == tEhdr.e_shnum) {
                for (const Elf64_Shdr & tSh : aShdrs) {
                    if (tSh.sh_type != SHT_SYMTAB || tSh.sh_entsize != sizeof(Elf64_Sym) || tSh.sh_link >= aShdrs.size()) {
                        continue;
                    }
                    const Elf64_Shdr & tStrSh = aShdrs[tSh.sh_link];
                    std::vector<Elf64_Sym> aRaw(tSh.sh_size / sizeof(Elf64_Sym));
                    std::vector<char> aStr(tStrSh.sh_size);
                    if (aRaw.empty() || aStr.empty()) {
                        continue;
                    }
                    if (fseek(pFile, (long)tSh.sh_offset, SEEK_SET) == 0 && fread(aRaw.data(), sizeof(Elf64_Sym), aRaw.size(), pFile) == aRaw.size() &&
                        fseek(pFile, (long)tStrSh.sh_offset, SEEK_SET) == 0 && fread(aStr.data(), 1, aStr.size(), pFile) == aStr.size()) {
                        aStr.back() = '\0';
                        for (const Elf64_Sym & tSym : aRaw) {
                            if (ELF64_ST_TYPE(tSym.st_info) == STT_FUNC && tSym.st_size > 0 && tSym.st_name < aStr.size() && aStr[tSym.st_name]) {
                                aOut.push_back({nBias + (uintptr_t)tSym.st_value, nBias + (uintptr_t)tSym.st_value + (uintptr_t)tSym.st_size, &aStr[tSym.st_name]});
                            }
                        }
                    }
                    break;
                }
            }
        }
        fclose(pFile);
        std::sort(aOut.begin(), aOut.end(), [](const ElfFuncSym & a, const ElfFuncSym & b) { return a.nStart < b.nStart; });
        return aOut;
    }();
    const uintptr_t nAddr = (uintptr_t)p;
    auto it = std::upper_bound(aSyms.begin(), aSyms.end(), nAddr, [](uintptr_t n, const ElfFuncSym & s) { return n < s.nStart; });
    if (it == aSyms.begin()) {
        return nullptr;
    }
    --it;
    return nAddr < it->nEnd ? it->sName.c_str() : nullptr;
}
#endif

// The demangled name of the function p lies in ("" when none).
std::string FunctionAt(const void * p) {
#if REPLAY_CLOCK_WIN32
    return Win32::FunctionAt(p);
#else
    const char * szRaw = nullptr;
    Dl_info tInfo;
    if (p && dladdr(p, &tInfo) && tInfo.dli_sname) {
        szRaw = tInfo.dli_sname;
    }
#if defined(__linux__)
    if (!szRaw && p) {
        szRaw = ElfSymtabNameAt(p);
    }
#endif
    if (!szRaw) {
        return std::string();
    }
    int nStatus = 0;
    char * sz = abi::__cxa_demangle(szRaw, nullptr, nullptr, &nStatus);
    const std::string s = sz ? sz : szRaw;
    free(sz);
    return s;
#endif
}

Site Classify(const void * p) {
    static std::mutex tLock;
    static std::unordered_map<const void *, Site> tSites;
    std::lock_guard<std::mutex> g(tLock);
    const auto it = tSites.find(p);
    if (it != tSites.end()) {
        return it->second;
    }
    Site e = Site::Other;
    const std::string s = FunctionAt(p);
    if (!s.empty()) {
        if (StartsWith(s, "D2Game::GAME::Server::SrvProcessAllGames(") || StartsWith(s, "D2Game::GAME::Server::QServerDispatchAndCleanup(")) {
            e = Site::Other;
        } else if (StartsWith(s, "D2Game::") || StartsWith(s, "D2Common::")) {
            e = Site::Server;
        } else if (StartsWith(s, "Fog::Src::LogManager::GetHighResolutionTime(")) {
            e = Site::HighRes;
        }
    }
    tSites.emplace(p, e);
    return e;
}

// The return address one frame above pCaller on this thread's stack.
const void * FrameAbove(const void * pCaller) {
#if REPLAY_CLOCK_WIN32
    return Win32::FrameAbove(pCaller);
#else
    void * a[24];
    const int n = backtrace(a, 24);
    for (int i = 0; i + 1 < n; i++) {
        if (a[i] == pCaller) {
            return a[i + 1];
        }
    }
    return nullptr;
#endif
}

uint64_t Hook(uint32_t nClock, uint64_t nValue, const void * pCaller) {
    if (geMode == Mode::Off || std::this_thread::get_id() != gtThread) {
        return nValue;
    }
    if (!gbHostRead) {
        const Site e = Classify(pCaller);
        if (e == Site::Other || (e == Site::HighRes && Classify(FrameAbove(pCaller)) != Site::Server)) {
            return nValue;
        }
    }
    if (geMode == Mode::Recording) {
        gfnSink(nClock, nValue);
        return nValue;
    }
    if (gpQueue->empty() || gpQueue->front().first != nClock) {
        DescribeFirst(nClock);
        (*gpnMismatches)++;
        return nValue;
    }
    gnServed++;
    const uint64_t v = gpQueue->front().second;
    gpQueue->pop_front();
    return v;
}
#endif

// Points the clocks at Hook.
void Attach() {
#if REPLAY_CLOCK_WIN32
    Win32::Install(Hook);
#elif REPLAY_CLOCK_HOOK
    gpfnWin32PosixClockHook = Hook;
#endif
}

}  // namespace

bool Available() {
#if REPLAY_CLOCK_WIN32
    return Win32::HasSymbols();
#else
    return REPLAY_CLOCK_HOOK != 0;
#endif
}

void StartRecording(Sink fnSink) {
    gfnSink = std::move(fnSink);
    gtThread = std::this_thread::get_id();
    geMode = Mode::Recording;
    Attach();
}

void StartServing(std::deque<std::pair<uint32_t, uint64_t>> * pQueue, uint32_t * pnMismatches, std::string * psFirst) {
    gpQueue = pQueue;
    gpnMismatches = pnMismatches;
    gpsFirst = psFirst;
    gnServed = 0;
    gtThread = std::this_thread::get_id();
    geMode = Mode::Serving;
    Attach();
}

uint32_t TickCount() {
    gbHostRead = true;
    const uint32_t n = (uint32_t)GetTickCount();
    gbHostRead = false;
    return n;
}

bool Captures(const void * pCaller, const void * pNext) {
#if REPLAY_CLOCK_HOOK
    const Site e = Classify(pCaller);
    return e == Site::Server || (e == Site::HighRes && Classify(pNext) == Site::Server);
#else
    (void)pCaller;
    (void)pNext;
    return false;
#endif
}

void Stop() {
#if REPLAY_CLOCK_WIN32
    Win32::Uninstall();
#elif REPLAY_CLOCK_HOOK
    gpfnWin32PosixClockHook = nullptr;
#endif
    geMode = Mode::Off;
    gfnSink = nullptr;
    gpQueue = nullptr;
    gpnMismatches = nullptr;
    gpsFirst = nullptr;
}

}  // namespace Clock
}  // namespace Replay
