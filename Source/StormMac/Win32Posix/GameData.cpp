// Win32Posix: finding the game data on the first run (Win32PosixShell.h, POSIX_LocateGameData).
// The game ships without its MPQs: they come from the player's own Diablo II install. The
// kernel looks in D2_MPQ_DIR, beside the .app, in the install directory and in the folder picked
// on an earlier run (Win32PosixKernelPriv.h, MpqDir); when none holds d2data.mpq, the player is
// asked for the folder once, and the choice is kept in Win32Posix.ini for the next launch. The
// folder found is the game's InstallPath (InstallPath_Record), as the install folder is on Windows.
// A mod (D2_MOD) starts only when it is installed whole, on top of the same originals.
#if D2_BACKEND_POSIX
#if defined(_WIN32)
#include "Source/StormMac/Win32Posix/WindowsFiles.h"
#endif

#include <SDL3/SDL.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "Source/StormMac/Win32Posix/DesktopDialogs.h"
#include "Source/StormMac/Win32Posix/ModLibrary.h"
#include "Source/StormMac/Win32Posix/Phone.h"
#include "Source/StormMac/Win32Posix/PhoneSetupInternal.h"
#include "Source/StormMac/Win32Posix/Win32PosixKernelPriv.h"

using namespace Win32Posix;

namespace {

constexpr const char* kTitle = "Diablo II";

#if !defined(__ANDROID__)
struct FolderChoice {
    bool bDone = false;
    bool bFailed = false;
    std::string sFolder;
};

struct FolderAnswer {
    std::atomic<bool> bDone{false};
    bool bFailed = false;
    std::string sFolder;
};

void SDLCALL OnFolderChosen(void* pUser, const char* const* pszFiles, int nFilter) {
    (void)nFilter;
    const std::unique_ptr<std::shared_ptr<FolderAnswer>> ptHolder(static_cast<std::shared_ptr<FolderAnswer>*>(pUser));
    FolderAnswer& tChoice = **ptHolder;
    if (pszFiles == nullptr) {
        tChoice.bFailed = true;
    } else if (pszFiles[0] != nullptr) {
        tChoice.sFolder = pszFiles[0];
    }
    tChoice.bDone = true;
}

bool HasScriptedPicks() {
    return getenv("D2_PICK_FOLDERS") != nullptr;
}

bool HasDisplay() {
    const char* szDriver = SDL_GetCurrentVideoDriver();
    return szDriver && strcmp(szDriver, "dummy") != 0 && strcmp(szDriver, "offscreen") != 0;
}

void ShowMessage(SDL_MessageBoxFlags nFlags, const char* szMsg) {
    fprintf(stderr, "Win32Posix: %s\n", szMsg);
    if (!HasScriptedPicks() && HasDisplay()) {
        if (!SDL_ShowSimpleMessageBox(nFlags, kTitle, szMsg, nullptr)) {
            fprintf(stderr, "Win32Posix: SDL_ShowSimpleMessageBox failed (%s)\n", SDL_GetError());
        }
    }
}

enum class SameMod { No, Yes, NotSaid };

SameMod AskSameMod(const std::string& sOldId) {
    if (const char* szAns = getenv("D2_PICK_SAME_MOD")) {
        return strcmp(szAns, "same") == 0 ? SameMod::Yes : *szAns ? SameMod::No : SameMod::NotSaid;
    }
    if (HasScriptedPicks() || !HasDisplay()) {
        return SameMod::No;
    }
    const std::string sMsg = "This folder has another name than the mod you played last (" + sOldId +
                             ").\n\nIs it the same mod, only moved or updated? Then you go on with the same characters.\n\n"
                             "A different mod gets its own character list. Your characters from before are kept, and are there "
                             "again when you choose their mod folder.";
    // No button is the default: the wrong one hides the characters or gives them to another mod.
    const SDL_MessageBoxButtonData aButtons[] = {{0, 1, "Same mod"}, {0, 2, "Different mod"}};
    SDL_MessageBoxData tData = {};
    tData.flags = SDL_MESSAGEBOX_INFORMATION;
    tData.title = kTitle;
    tData.message = sMsg.c_str();
    tData.numbuttons = 2;
    tData.buttons = aButtons;
    int nPicked = 0;
    if (!SDL_ShowMessageBox(&tData, &nPicked)) {
        fprintf(stderr, "Win32Posix: SDL_ShowMessageBox failed (%s)\n", SDL_GetError());
        return SameMod::No;
    }
    return nPicked == 1 ? SameMod::Yes : nPicked == 2 ? SameMod::No : SameMod::NotSaid;
}

FolderChoice AskForFolder(const char* szPrompt) {
    FolderChoice tChoice;
    if (DesktopDialogs::g_tCalls.pfnPickFolder) {
        DesktopDialogs::g_tCalls.pfnPickFolder(szPrompt, &tChoice.sFolder);
        tChoice.bDone = true;
        return tChoice;
    }
    if (DesktopDialogs::PopScriptedPick("D2_PICK_FOLDERS", &tChoice.sFolder)) {
        tChoice.bDone = true;
        return tChoice;
    }
    if (!HasDisplay()) {
        tChoice.bDone = true;
        tChoice.bFailed = true;
        return tChoice;
    }
    // Heap-owned shared state outlives the wait if the user quits before SDL's callback runs; no accept label (zenity 3 rejects it).
    const auto ptChoice = std::make_shared<FolderAnswer>();
    SDL_PropertiesID hProps = SDL_CreateProperties();
    SDL_SetStringProperty(hProps, SDL_PROP_FILE_DIALOG_TITLE_STRING, szPrompt);
    std::string sStart = HomeDir();
    SDL_SetStringProperty(hProps, SDL_PROP_FILE_DIALOG_LOCATION_STRING, sStart.c_str());
    SDL_ShowFileDialogWithProperties(SDL_FILEDIALOG_OPENFOLDER, OnFolderChosen,
                                     new std::shared_ptr<FolderAnswer>(ptChoice), hProps);
    while (!ptChoice->bDone) {
        SDL_Event tEvent;
        if (SDL_WaitEventTimeout(&tEvent, 100) && tEvent.type == SDL_EVENT_QUIT) {
            break;
        }
    }
    SDL_DestroyProperties(hProps);
    if (ptChoice->bDone) {
        tChoice.bDone = true;
        tChoice.bFailed = ptChoice->bFailed;
        tChoice.sFolder = ptChoice->sFolder;
    }
    return tChoice;
}

bool EndsWithNoCase(const std::string& s, const char* szSuffix) {
    const size_t nLen = strlen(szSuffix);
    return s.size() >= nLen && strcasecmp(s.c_str() + s.size() - nLen, szSuffix) == 0;
}

bool CountsForModFile(const std::string& sName) {
    return strcasecmp(sName.c_str(), "D2SE_SETUP.ini") == 0 || EndsWithNoCase(sName, ".mpq") ||
           EndsWithNoCase(sName, ".dll") || EndsWithNoCase(sName, ".exe") || EndsWithNoCase(sName, ".zip");
}

std::string ReadSmallText(const std::string& sPath) {
    FILE* pFile = fopen(sPath.c_str(), "rb");
    if (!pFile) {
        return "";
    }
    std::string sOut;
    char aBuf[4096];
    constexpr size_t kLimit = 65536;
    while (sOut.size() < kLimit) {
        const size_t nRead = fread(aBuf, 1, std::min(sizeof(aBuf), kLimit - sOut.size()), pFile);
        if (nRead == 0) {
            break;
        }
        sOut.append(aBuf, nRead);
    }
    fclose(pFile);
    return sOut;
}

bool FileTailCrc(const std::string& sPath, int nTail, uint32_t* pnCrc) {
    FILE* pFile = fopen(sPath.c_str(), "rb");
    if (!pFile) {
        return false;
    }
    if (fseeko(pFile, 0, SEEK_END) != 0) {
        fclose(pFile);
        return false;
    }
    const off_t nSize = ftello(pFile);
    if (nSize < 0 || nTail < 0 || static_cast<int64_t>(nTail) > static_cast<int64_t>(nSize)) {
        fclose(pFile);
        return false;
    }
    if (fseeko(pFile, nSize - nTail, SEEK_SET) != 0) {
        fclose(pFile);
        return false;
    }
    std::vector<char> aBuf(static_cast<size_t>(nTail));
    const bool bOk = nTail == 0 || fread(aBuf.data(), 1, aBuf.size(), pFile) == aBuf.size();
    fclose(pFile);
    if (!bOk) {
        return false;
    }
    *pnCrc = PhoneSetup::Crc32(0, aBuf.data(), aBuf.size());
    return true;
}

bool HashFileSha256(const std::string& sPath, PhoneSetup::Sha256* paHash, std::string* psHex) {
    FILE* pFile = fopen(sPath.c_str(), "rb");
    if (!pFile) {
        return false;
    }
    PhoneSetup::Sha256Sum tSum;
    std::vector<char> aBuf(static_cast<size_t>(PhoneSetup::kMaxTail));
    for (;;) {
        const size_t nRead = fread(aBuf.data(), 1, aBuf.size(), pFile);
        if (nRead > 0) {
            tSum.Add(aBuf.data(), nRead);
        }
        if (nRead < aBuf.size()) {
            const bool bErr = ferror(pFile) != 0;
            fclose(pFile);
            if (bErr) {
                return false;
            }
            break;
        }
    }
    *paHash = tSum.End();
    static const char kHex[] = "0123456789abcdef";
    psHex->clear();
    psHex->reserve(64);
    for (uint8_t nByte : *paHash) {
        psHex->push_back(kHex[nByte >> 4]);
        psHex->push_back(kHex[nByte & 0x0F]);
    }
    return true;
}

std::string MakeSlugId(const std::string& sName) {
    std::string sBase;
    for (const char c : sName) {
        const char cLow = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
        if ((cLow >= 'a' && cLow <= 'z') || (cLow >= '0' && cLow <= '9')) {
            sBase += cLow;
        } else if (!sBase.empty() && sBase.back() != '-') {
            sBase += '-';
        }
    }
    if (sBase.size() > PhoneSetup::kMaxModId) {
        sBase.resize(PhoneSetup::kMaxModId);
    }
    while (!sBase.empty() && sBase.back() == '-') {
        sBase.pop_back();
    }
    return PhoneSetup::IsModId(sBase) ? sBase : std::string("mod");
}

struct ModPick {
    std::string sArchiveDir;
    std::string sModId;
    std::string sError;
};

std::string DescribeRefusal(const PhoneSetup::ModVerdict& tVerdict, bool bUnread) {
    using Do = PhoneSetup::ModVerdict::Do;
    using Why = PhoneSetup::ModVerdict::Why;
    if (tVerdict.eDo == Do::Windows) {
        return "That folder needs a Windows-only mod program (" + tVerdict.sWhat +
               ") that cannot run here. Choose your Median XL folder (the one with its Patch_D2.mpq).";
    }
    switch (tVerdict.eWhy) {
        case Why::OwnArchives:
            return "That mod uses extra custom .mpq archives that are not supported yet. Choose your Median XL folder.";
        case Why::OldCore:
            return "That mod is made for a version of Diablo II before 1.10. Choose your Median XL folder.";
        case Why::OnlyData:
            return "That folder has only a loose data folder and no Patch_D2.mpq. Choose your Median XL folder.";
        case Why::Zip:
            return "That folder has a .zip file. Unpack it first, then choose the unpacked mod folder.";
        case Why::None:
        case Why::NoMod:
            if (bUnread) {
                return "Some folders inside that location could not be read. Choose your Median XL folder directly.";
            }
            return "No mod files were found in that folder. Choose the folder with your mod's Patch_D2.mpq.";
    }
    return "No mod files were found in that folder. Choose the folder with your mod's Patch_D2.mpq.";
}

bool InspectModFolder(const std::string& sPickedDir, const std::string& sOriginalsDir, bool bNeedHash, ModPick* ptOut) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path tRoot(sPickedDir);
    if (!fs::is_directory(tRoot, ec)) {
        ptOut->sError = "That folder does not exist or could not be opened. Choose your Median XL folder.";
        return false;
    }
    std::string sRootName = tRoot.filename().string();
    if (sRootName.empty() && tRoot.has_parent_path()) {
        sRootName = tRoot.parent_path().filename().string();
    }
    if (sRootName.empty()) {
        sRootName = "mod";
    }

    PhoneSetup::ModSource tSource;
    std::vector<std::string> aFullPaths;
    std::vector<std::string> aParentDirs;
    bool bUnread = false;
    constexpr int kMaxDepth = 4;
    constexpr size_t kMaxEntries = 4096;
    size_t nSeen = 0;

    struct WalkItem {
        fs::path tPath;
        std::string sRel;
        int nDepth;
    };
    std::vector<WalkItem> aStack = {{tRoot, sRootName, 0}};
    while (!aStack.empty() && nSeen < kMaxEntries) {
        WalkItem tCur = std::move(aStack.back());
        aStack.pop_back();
        fs::directory_iterator it(tCur.tPath, fs::directory_options::skip_permission_denied, ec);
        if (ec) {
            bUnread = true;
            ec.clear();
            continue;
        }
        std::vector<fs::directory_entry> aEntries;
        for (; it != fs::directory_iterator(); it.increment(ec)) {
            if (ec) {
                bUnread = true;
                ec.clear();
                break;
            }
            aEntries.push_back(*it);
            if (++nSeen >= kMaxEntries) {
                break;
            }
        }
        std::sort(aEntries.begin(), aEntries.end(),
                  [](const fs::directory_entry& a, const fs::directory_entry& b) {
                      return a.path().filename().string() < b.path().filename().string();
                  });
        for (const fs::directory_entry& tEntry : aEntries) {
            const std::string sName = tEntry.path().filename().string();
            const std::string sRel = tCur.sRel + "/" + sName;
            if (tEntry.is_symlink(ec)) {
                ec.clear();
                const fs::file_status tTarget = fs::status(tEntry.path(), ec);
                if (ec || !fs::is_regular_file(tTarget)) {
                    ec.clear();
                    continue;
                }
            } else if (tEntry.is_directory(ec)) {
                ec.clear();
                if (strcasecmp(sName.c_str(), "data") == 0) {
                    fs::directory_iterator tDataIt(tEntry.path(), fs::directory_options::skip_permission_denied, ec);
                    if (!ec && tDataIt != fs::directory_iterator()) {
                        tSource.aFiles.push_back({sRel + "/", 0, 0});
                        aFullPaths.push_back(tEntry.path().string());
                        aParentDirs.push_back(tCur.tPath.string());
                    }
                    ec.clear();
                } else if (tCur.nDepth < kMaxDepth) {
                    aStack.push_back({tEntry.path(), sRel, tCur.nDepth + 1});
                }
                continue;
            } else {
                ec.clear();
                if (!tEntry.is_regular_file(ec) || ec) {
                    ec.clear();
                    continue;
                }
            }
            if (!CountsForModFile(sName)) {
                continue;
            }
            const auto nBytes = fs::file_size(tEntry.path(), ec);
            if (ec) {
                ec.clear();
                bUnread = true;
                continue;
            }
            tSource.aFiles.push_back({sRel, static_cast<int64_t>(nBytes), 0});
            aFullPaths.push_back(tEntry.path().string());
            aParentDirs.push_back(tCur.tPath.string());
        }
    }

    const PhoneSetup::OriginalsHere aHere = PhoneSetup::LookAtOriginals(sOriginalsDir);
    std::vector<int> aSame;
    PhoneSetup::ModVerdict tVerdict;
    for (int nRound = 0; nRound < 64; ++nRound) {
        tVerdict = PhoneSetup::JudgeMod(tSource, aSame, aHere);
        if (tVerdict.eDo == PhoneSetup::ModVerdict::Do::ReadIni) {
            tSource.nIni = tVerdict.nIni;
            tSource.sIni = (tVerdict.nIni >= 0 && static_cast<size_t>(tVerdict.nIni) < aFullPaths.size())
                               ? ReadSmallText(aFullPaths[static_cast<size_t>(tVerdict.nIni)])
                               : "";
            continue;
        }
        if (tVerdict.eDo == PhoneSetup::ModVerdict::Do::Compare) {
            for (const auto& tTail : tVerdict.aCompare) {
                uint32_t nCrc = 0;
                if (tTail.nEntry >= 0 && static_cast<size_t>(tTail.nEntry) < aFullPaths.size() &&
                    FileTailCrc(aFullPaths[static_cast<size_t>(tTail.nEntry)], tTail.nTail, &nCrc) &&
                    nCrc == tTail.nCrc) {
                    aSame.push_back(tTail.nEntry);
                } else {
                    tSource.aDifferent.push_back(tTail.nEntry);
                }
            }
            continue;
        }
        break;
    }

    if (tVerdict.eDo != PhoneSetup::ModVerdict::Do::Take) {
        ptOut->sError = DescribeRefusal(tVerdict, bUnread);
        return false;
    }

    int nModArchives = 0;
    int nFirstEntry = -1;
    std::string sPatchSha;
    for (const auto& tFile : tVerdict.aTake) {
        if (tFile.nEntry < 0 || static_cast<size_t>(tFile.nEntry) >= aFullPaths.size()) {
            continue;
        }
        const std::string& sFull = aFullPaths[static_cast<size_t>(tFile.nEntry)];
        int64_t nSize = 0;
        if (PhoneSetup::CheckArchive(sFull, &nSize) != PhoneSetup::FileState::Whole) {
            ptOut->sError = "The archive " + fs::path(sFull).filename().string() +
                            " in that folder is damaged or incomplete. Choose another folder or download the mod again.";
            return false;
        }
        if (tFile.nFile == PhoneSetup::kPatchFile) {
            if (bNeedHash || nSize == PhoneSetup::g_tOriginalPatch.nSize) {
                PhoneSetup::Sha256 aHash;
                std::string sHex;
                if (!HashFileSha256(sFull, &aHash, &sHex)) {
                    ptOut->sError = "Could not read " + fs::path(sFull).filename().string() +
                                    ". Choose your Median XL folder again.";
                    return false;
                }
                if (nSize == PhoneSetup::g_tOriginalPatch.nSize && aHash == PhoneSetup::g_tOriginalPatch.aHash) {
                    continue;
                }
                sPatchSha = sHex;
            }
            ++nModArchives;
            if (nFirstEntry < 0) {
                nFirstEntry = tFile.nEntry;
            }
        } else if (!PhoneSetup::kFiles[tFile.nFile].bOptional) {
            ++nModArchives;
            if (nFirstEntry < 0) {
                nFirstEntry = tFile.nEntry;
            }
        }
    }
    if (nModArchives == 0 || nFirstEntry < 0) {
        ptOut->sError = "That folder only has the original Diablo II 1.14d files, not a mod. Choose your Median XL folder.";
        return false;
    }

    PhoneSetup::IncomingMod tInc;
    tInc.tNotes = tVerdict.tNotes;
    tInc.sPatchSha = sPatchSha;
    ptOut->sArchiveDir = aParentDirs[static_cast<size_t>(nFirstEntry)];
    ptOut->sModId = MakeSlugId(PhoneSetup::SuggestModName(tInc));
    return true;
}
#endif

bool LocateOriginals() {
    if (HasGameData(MpqDir())) {
        return true;
    }
#ifdef __ANDROID__
    const std::string& sMpqDir = MpqDir();
    fprintf(stderr, "Win32Posix: no d2data.mpq in %s\n", sMpqDir.c_str());
    std::string sMsg =
        "Diablo II needs these files from version 1.14d with Lord of Destruction: d2data.mpq, d2char.mpq, "
        "d2sfx.mpq, d2speech.mpq, d2music.mpq, d2exp.mpq, d2xmusic.mpq, d2xtalk.mpq and Patch_D2.mpq. "
        "The videos, d2video.mpq and d2xvideo.mpq, are optional.\n\nCopy them to:\n" +
        sMpqDir + "\n\nThen relaunch the app.";
    if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, kTitle, sMsg.c_str(), nullptr)) {
        fprintf(stderr, "Win32Posix: SDL_ShowSimpleMessageBox failed (%s)\n", SDL_GetError());
    }
    return false;
#else
    fprintf(stderr, "Win32Posix: no d2data.mpq in %s; asking for the game folder\n", MpqDir().c_str());
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        fprintf(stderr, "Win32Posix: no folder picker (%s)\n", SDL_GetError());
        return false;
    }
    const char* szNotFound = nullptr;
    for (;;) {
        if (szNotFound) {
            ShowMessage(SDL_MESSAGEBOX_WARNING, szNotFound);
        }
        FolderChoice tChoice = AskForFolder("Choose your Diablo II folder (the one with d2data.mpq)");
        if (tChoice.bFailed) {
            fprintf(stderr, "Win32Posix: the folder picker failed (%s)\n", SDL_GetError());
        }
        if (tChoice.sFolder.empty()) {
            ShowMessage(SDL_MESSAGEBOX_INFORMATION,
                        "Diablo II needs the game files from your own Diablo II install "
                        "(the folder with d2data.mpq, d2exp.mpq and the other .mpq files).\n\n"
#if defined(__APPLE__)
                        "Place that folder next to Diablo II.app, put the .mpq files in "
                        "~/Library/Application Support/" D2_APP_NAME ", or choose the folder the "
                        "next time the game starts."
#elif defined(_WIN32)
                        "Place that folder next to the program, put the .mpq files in "
                        "%LOCALAPPDATA%\\" D2_APP_NAME ", or choose the folder the "
                        "next time the game starts."
#else
                        "Place that folder next to the diablo2 program, put the .mpq files in "
                        "~/.local/share/" D2_APP_NAME ", or choose the folder the "
                        "next time the game starts."
#endif
            );
            return false;
        }
        if (!HasGameData(tChoice.sFolder)) {
            szNotFound = "That folder has no d2data.mpq. Choose the folder your Diablo II is installed in.";
            continue;
        }
        if (!MpqDir_Store(tChoice.sFolder)) {
            fprintf(stderr, "Win32Posix: could not keep the game folder in Win32Posix.ini\n");
        }
        fprintf(stderr, "Win32Posix: game data in %s\n", MpqDir().c_str());
        return true;
    }
#endif
}

#if !defined(__ANDROID__)
// [ModIds] keeps which characters (the mod id) a folder was played with. A path can hold what a key can't.
std::string FolderKey(const std::string& sDir) {
    uint64_t nHash = 0xCBF29CE484222325u;
    for (const char c : sDir) {
        nHash = (nHash ^ static_cast<unsigned char>(c)) * 0x100000001B3u;
    }
    char sz[24];
    snprintf(sz, sizeof(sz), "%016llx", static_cast<unsigned long long>(nHash));
    return sz;
}

// As the file system spells it: a drive letter, a slash or a link does not make it another folder.
std::string RealDir(const std::string& sDir) {
    char szReal[PATH_MAX];
    return realpath(sDir.c_str(), szReal) ? szReal : sDir;
}

bool StoreSetting(const char* szSection, const std::string& sKey, const std::string& sValue) {
    return WritePrivateProfileStringA(szSection, sKey.c_str(), sValue.empty() ? nullptr : sValue.c_str(), POSIX_SettingsFile()) != 0;
}

std::string Setting(const char* szSection, const std::string& sKey) {
    char sz[PATH_MAX] = "";
    GetPrivateProfileStringA(szSection, sKey.c_str(), "", sz, sizeof(sz), POSIX_SettingsFile());
    return sz;
}

struct ModChoice {
    bool bSaid = true;  // false: the player closed the question, and nothing was stored
    bool bStored = false;
    std::string sDir;
    std::string sId;
    std::string sOldId;
};

// Stores a folder that InspectModFolder took. Its characters: those it was played with, else those of the mod before if the player
// says it is the same one. bNow: for this run too, not only for the next.
ModChoice StoreMod(const ModPick& tPick, bool bNow) {
    ModChoice t;
    t.sDir = RealDir(tPick.sArchiveDir);
    const char* szModEnv = getenv("D2_MOD");
    const bool bIdGiven = szModEnv != nullptr && PhoneSetup::IsModId(szModEnv);
    t.sId = bIdGiven ? szModEnv : tPick.sModId;
    const std::string sOldDir = RealDir(Setting("Paths", "ModDir")), sStoredId = Setting("Paths", "ModId");
    t.sOldId = PhoneSetup::IsModId(sStoredId) ? sStoredId : std::string();
    if (!bIdGiven) {
        const std::string sPlayed = Setting("ModIds", FolderKey(t.sDir));
        if (!t.sOldId.empty() && t.sDir == sOldDir) {
            t.sId = t.sOldId;
        } else if (PhoneSetup::IsModId(sPlayed)) {
            t.sId = sPlayed;
        } else if (!t.sOldId.empty() && t.sId != t.sOldId) {
            const SameMod eSame = AskSameMod(t.sOldId);
            if (eSame == SameMod::NotSaid) {
                t.bSaid = false;
                return t;
            }
            t.sId = eSame == SameMod::Yes ? t.sOldId : t.sId;
        }
    }
    // What the old folder was played with is kept before the folder goes, and the new folder comes last: a program that ends in
    // between asks again, and no folder stands beside another's id.
    t.bStored = t.sOldId.empty() || sOldDir.empty() || StoreSetting("ModIds", FolderKey(sOldDir), t.sOldId);
    t.bStored = StoreSetting("Paths", "ModDir", "") && t.bStored;
    t.bStored = StoreSetting("ModIds", FolderKey(t.sDir), t.sId) && t.bStored;
    t.bStored = (bNow ? ModId_Store(t.sId) : StoreSetting("Paths", "ModId", t.sId)) && t.bStored;
    t.bStored = (bNow ? ModDir_Store(t.sDir) : StoreSetting("Paths", "ModDir", t.sDir)) && t.bStored;
    return t;
}

bool LocateMod() {
    const char* szModEnv = getenv("D2_MOD");
    const char* szModDirEnv = getenv("D2_MOD_DIR");
    const bool bHasModDirEnv = szModDirEnv && *szModDirEnv;
    char szIniModDir[PATH_MAX] = "";
    const bool bHasStoredModDir =
        GetPrivateProfileStringA("Paths", "ModDir", "", szIniModDir, sizeof(szIniModDir), POSIX_SettingsFile()) &&
        *szIniModDir;

    if (!bHasModDirEnv && szModEnv != nullptr && *szModEnv == '\0') {
        return true;
    }
    if (!bHasModDirEnv && !bHasStoredModDir && szModEnv != nullptr && !ModId().empty()) {
        if (!PhoneSetup::IsInstalled({MpqDir(), SharedDir()}, ModId())) {
            fprintf(stderr, "Win32Posix: the mod %s is not whole in %s\n", ModId().c_str(), ModMpqDir().c_str());
            ShowMessage(SDL_MESSAGEBOX_WARNING, "This mod's files are missing or damaged. Add the mod again.");
            return false;
        }
        return true;
    }

    std::string sWarning;
    if (bHasModDirEnv || bHasStoredModDir) {
        ModPick tPick;
        if (InspectModFolder(ModMpqDir(), MpqDir(), ModId().empty(), &tPick)) {
            if (ModId().empty()) {
                ModId_Store(tPick.sModId, !bHasModDirEnv);
            }
            return true;
        }
        sWarning = "Your remembered Median XL folder is missing or invalid. " + tPick.sError;
    }

    fprintf(stderr, "Win32Posix: asking for the mod folder\n");
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        fprintf(stderr, "Win32Posix: no folder picker (%s)\n", SDL_GetError());
        return false;
    }
    for (;;) {
        if (!sWarning.empty()) {
            ShowMessage(SDL_MESSAGEBOX_WARNING, sWarning.c_str());
        }
        FolderChoice tChoice = AskForFolder(DesktopDialogs::kModFolderQuestion);
        if (tChoice.bFailed) {
            fprintf(stderr, "Win32Posix: the folder picker failed (%s)\n", SDL_GetError());
        }
        if (tChoice.sFolder.empty()) {
            ShowMessage(SDL_MESSAGEBOX_INFORMATION,
                        "A Median XL folder is needed to play. Choose the folder with your mod's Patch_D2.mpq the "
                        "next time the game starts.");
            return false;
        }
        ModPick tPick;
        if (!InspectModFolder(tChoice.sFolder, MpqDir(), true, &tPick)) {
            sWarning = tPick.sError;
            continue;
        }
        const ModChoice tStored = StoreMod(tPick, true);
        if (!tStored.bSaid) {
            sWarning.clear();
            continue;
        }
        if (!tStored.bStored) {
            fprintf(stderr, "Win32Posix: could not keep the mod folder in Win32Posix.ini\n");
        }
        fprintf(stderr, "Win32Posix: mod data in %s (id %s)\n", ModMpqDir().c_str(), ModId().c_str());
        return true;
    }
}
#endif

}  // namespace

#if !defined(__ANDROID__)
namespace DesktopDialogs {

const char kModFolderQuestion[] = "Choose your Median XL folder";

bool PopScriptedPick(const char* szEnv, std::string* psPath) {
    const char* szPicks = getenv(szEnv);
    if (szPicks == nullptr) {
        return false;
    }
    static std::map<std::string, std::string> s_aLeft;
    std::string& sLeft = s_aLeft.emplace(szEnv, szPicks).first->second;
    const size_t nBar = sLeft.find('|');
    *psPath = sLeft.substr(0, nBar);
    sLeft.erase(0, nBar == std::string::npos ? nBar : nBar + 1);
    return true;
}

bool KeepModForNextStart(const std::string& sFolder, std::string* psSay) {
    ModPick tPick;
    if (!InspectModFolder(sFolder, MpqDir(), true, &tPick)) {
        *psSay = tPick.sError;
        return false;
    }
    psSay->clear();
    const ModChoice t = StoreMod(tPick, false);
    if (!t.bSaid) {
        return false;
    }
    if (!t.bStored) {
        *psSay = "The choice could not be kept: the settings file could not be written.";
        return false;
    }
    *psSay = "This mod folder is used from the next start of the game:\n" + sFolder;
    if (!t.sOldId.empty() && t.sId != t.sOldId) {
        *psSay += "\n\nIt has its own character list. Your characters from before are kept, and are there again when you choose "
                  "their mod folder.";
    }
    return true;
}

}  // namespace DesktopDialogs
#endif

int POSIX_LocateGameData(void) {
    if (!LocateOriginals()) {
        return 0;
    }
#ifdef __ANDROID__
    if (!ModId().empty() && !PhoneSetup::IsInstalled({MpqDir(), SharedDir()}, ModId())) {
        fprintf(stderr, "Win32Posix: the mod %s is not whole in %s\n", ModId().c_str(), ModMpqDir().c_str());
        if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, kTitle,
                                      "This mod's files are missing or damaged. Add the mod again.", nullptr)) {
            fprintf(stderr, "Win32Posix: SDL_ShowSimpleMessageBox failed (%s)\n", SDL_GetError());
        }
        return 0;
    }
#else
    if (!LocateMod()) {
        return 0;
    }
#endif
    if (!InstallPath_Record()) {
        fprintf(stderr, "Win32Posix: could not keep InstallPath in the registry\n");
    }
    Phone::NoteStarting();
    return 1;
}

#endif  // D2_BACKEND_POSIX
