// SPDX-License-Identifier: AGPL-3.0-or-later

// The join lane's overrides and test hooks: the trust override, Android's debug env file, the live step file and the state snapshot.
#include <stdio.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "Source/D2Client/Input/PadTestScript.h"
#include "Source/D2Client/Input/PadTestState.h"
#include "Source/D2Launch/Src/RealmBackend.h"
#include "Source/D2MCPClient/Src/RealmLogon.h"

// RealmBackend.cpp asks for it; the game's own is in KernelPaths.cpp.
namespace Win32Posix {
std::string AppSupportDir() { return "/tmp/d2_realm_join_unused"; }
}  // namespace Win32Posix

namespace RB = D2Launch::Src::RealmBackend;
namespace Test = D2Client::Input::TestHooks;

namespace {

int g_nFailed;
int g_nChecks;

void Check(bool bGood, const char* szWhat) {
    g_nChecks++;
    if (!bGood) {
        g_nFailed++;
        fprintf(stderr, "FAIL: %s\n", szWhat);
    }
}

std::string ReadWhole(const std::string& sPath) {
    std::ifstream tFile(sPath, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(tFile), std::istreambuf_iterator<char>());
}

void Append(const std::string& sPath, const char* szText) {
    std::ofstream tFile(sPath, std::ios::binary | std::ios::app);
    tFile << szText;
}

bool Has(const std::string& s, const std::string& sPart) { return s.find(sPart) != std::string::npos; }

void CheckTrust() {
    const std::string sBuild(64, '1');
    const std::string sLower = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const std::string sUpper = "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF";
    const std::vector<uint8_t> aBuild(32, 0x11);
    std::vector<uint8_t> aWant;
    for (int i = 0; i < 32; i++) {
        const uint8_t a[] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
        aWant.push_back(a[i % 8]);
    }
    const auto Dev = [&](const char* szEnv) {
        return RB::BuildXplayConfig("", sBuild, "0.4.1", nullptr, false, "/tmp", "", szEnv).aTrust;
    };
    Check(Dev(sLower.c_str()) == aWant, "trust override, lower case");
    Check(Dev(sUpper.c_str()) == aWant, "trust override, upper case");
    Check(Dev(nullptr) == aBuild, "no override keeps the build's trust");
    Check(Dev("") == aBuild, "empty override keeps the build's trust");
    Check(Dev(sLower.substr(1).c_str()) == aBuild, "63 characters are refused");
    Check(Dev((sLower + "0").c_str()) == aBuild, "65 characters are refused");
    Check(Dev((sLower.substr(0, 63) + "g").c_str()) == aBuild, "a non-hex character is refused whole");
    const auto tRelease = RB::BuildXplayConfig("realm.example.com:24112", sBuild, "0.4.1", nullptr, true, "/tmp", "", sLower.c_str());
    Check(tRelease.aTrust == aBuild, "a release build ignores the override");

    const std::string sSource = ReadWhole(D2_SOURCE_ROOT "/Source/D2Launch/Src/RealmBackend.cpp");
    const size_t nRead = sSource.find("getenv(\"D2_XPLAY_TRUST\")");
    const size_t nGuard = sSource.rfind("#if defined(D2_RELEASE_BUILD) && D2_RELEASE_BUILD", nRead);
    const size_t nElse = sSource.rfind("#else", nRead);
    const size_t nEnd = sSource.rfind("#endif", nRead);
    Check(nRead != std::string::npos && nGuard != std::string::npos && nElse > nGuard && nElse > nEnd,
          "D2_XPLAY_TRUST is read only in the non-release branch");
    Check(nRead != std::string::npos && sSource.find("getenv(\"D2_XPLAY_TRUST\")", nRead + 1) == std::string::npos, "and nowhere else");
}

void CheckDebugEnv() {
    const std::string s = ReadWhole(D2_SOURCE_ROOT "/android/app/src/main/java/com/d2pocket/app/AppSupport.java");
    Check(!s.empty(), "AppSupport.java is there");
    const size_t nLoader = s.find("private static void loadDebugEnv(Context context)");
    Check(nLoader != std::string::npos, "the debug env loader exists");
    const std::string sLoader = nLoader == std::string::npos ? "" : s.substr(nLoader, s.find("\n    }\n", nLoader) - nLoader);
    const size_t nGuard = sLoader.find("if (!BuildConfig.DEBUG) {\n            return;");
    Check(nGuard != std::string::npos && nGuard < sLoader.find("debug-env.txt"), "nothing is read before the BuildConfig.DEBUG guard");
    Check(Has(sLoader, "context.getNoBackupFilesDir(), \"debug-env.txt\""), "the file is app-private and never backed up");
    Check(Has(sLoader, "value.isEmpty() || value.indexOf('\\0') >= 0"), "an empty value or one with NUL is left out");
    const size_t nLoop = sLoader.find("for (String line");
    const size_t nSet = sLoader.find("Os.setenv(");
    const size_t nTry = sLoader.rfind("try {", nSet);
    Check(nLoop != std::string::npos && nSet != std::string::npos && nTry != std::string::npos && nTry > nLoop,
          "a line that can't be set doesn't stop the others");
    Check(Has(sLoader, "isFile()") && Has(sLoader, "16 * 1024"), "a regular file of at most 16 KiB");
    Check(Has(sLoader, "DEBUG_ENV_KEYS.contains(key)"), "only allowed keys are set");
    Check(!Has(sLoader, "+ value") && !Has(sLoader, "+ line"), "no value is logged");
    const size_t nKeys = s.find("DEBUG_ENV_KEYS = Arrays.asList(");
    const std::string sKeys = nKeys == std::string::npos ? "" : s.substr(nKeys, s.find(';', nKeys) - nKeys);
    const char* aszKeys[] = {"D2_XPLAY_HOST", "D2_XPLAY_TRUST", "D2_XPLAY_DATA_DIR", "D2_POSIX_SCRIPT", "D2_PAD_TEST", "D2_PHONE_MENU"};
    size_t nQuotes = 0;
    for (const char c : sKeys) {
        nQuotes += c == '"';
    }
    Check(nQuotes == 2 * 6, "the allowlist has six keys");
    for (const char* szKey : aszKeys) {
        Check(Has(sKeys, std::string("\"") + szKey + "\""), szKey);
    }
    const size_t nCall = s.find("loadDebugEnv(context);");
    Check(nCall != std::string::npos && nCall > s.find("static void exportStoragePaths(Context context)") &&
              nCall > s.find("setEnvIfPresent(\"D2_XPLAY_DATA_DIR\""),
          "it runs in exportStoragePaths, after the app's own folders");
}

void CheckRealmGuards() {
    const std::string s = ReadWhole(D2_SOURCE_ROOT "/Source/D2Client/Input/PadTestCall.cpp");
    const size_t nCall = s.find("TraceScene();\n            }");
    const size_t nIf = s.rfind("if (", nCall);
    Check(nCall != std::string::npos && Has(s.substr(nIf, nCall - nIf), "g_bTrace && !bRealm"), "no scene trace on a realm");
    const size_t nState = s.find("TestHooks::RealmState ReadState() {");
    const size_t nGuard = s.find("if (!pPlayer) {\n        return t;", nState);
    const size_t nUse = s.find("NameOfPlayer(pPlayer)", nState);
    Check(nState != std::string::npos && nGuard < nUse, "the state without a player is not read further");
}

void CheckStepFile(const std::string& sDir) {
    const std::string sPath = sDir + "/steps";
    Test::StepFile tFile(sPath);
    std::string sSteps = "old";
    Check(!tFile.ReadNew(&sSteps) && sSteps.empty(), "no file yet: no steps");
    Append(sPath, "# comment\nwait 3, walk 1 0\r\n\n  realmstate /x/y.json  # why\nwai");
    Check(tFile.ReadNew(&sSteps) && sSteps == "wait 3,walk 1 0,realmstate /x/y.json", "whole lines, commas, comments and blanks");
    Check(!tFile.ReadNew(&sSteps), "a line still being written waits");
    Append(sPath, "t 5\n,,\npage6panel shut\n");
    Check(tFile.ReadNew(&sSteps) && sSteps == "wait 5,page6panel shut", "appended lines come once, empty steps dropped");
    Check(!tFile.ReadNew(&sSteps), "nothing new");
    std::ofstream(sPath, std::ios::binary | std::ios::trunc) << "wait 7\n";
    Check(tFile.ReadNew(&sSteps) && sSteps == "wait 7", "a file cut short is read from its start");
}

void CheckVerbs() {
    for (const char* sz : {"wait", "walk", "pickup", "page6click", "page6quick", "page6panel", "realmstate"}) {
        Check(Test::WorksOnRealm(sz), sz);
    }
    for (const char* sz : {"give", "gold", "page6give", "page6has", "page6", "owns", "trace", "later", "spawn", ""}) {
        Check(!Test::WorksOnRealm(sz), "a step that needs a local game is refused on a realm");
    }
    Test::PanelWord e = {};
    Check(Test::ParsePanelWord("open", &e) && e == Test::kPanelOpen, "panel open");
    Check(Test::ParsePanelWord("bycharm", &e) && e == Test::kPanelByCharm, "panel bycharm");
    Check(Test::ParsePanelWord("shut", &e) && e == Test::kPanelShut, "panel shut");
    Check(!Test::ParsePanelWord("close", &e) && !Test::ParsePanelWord("", &e), "unknown panel words");
    const char* szSpaced = "realmstate  /a dir/s.json ";
    Check(Test::RestOfStep(szSpaced, static_cast<int>(strlen(szSpaced))) == "/a dir/s.json", "the path keeps inner spaces");
    Check(Test::RestOfStep("realmstate", 10).empty(), "no path");
    const auto Rest = [](const char* sz) { return Test::RestOfStep(sz, static_cast<int>(strlen(sz))); };
    Check(Rest("realmstate \r\n").empty(), "only a line end after the verb is no path");
    Check(Rest("realmstate\t/a/s.json\t\r\n") == "/a/s.json", "tabs separate and are trimmed");
    const std::string sLong = "realmstate /" + std::string(300, 'p');
    Check(Test::RestOfStep(sLong.c_str(), static_cast<int>(sLong.size())).size() == 301, "a long path is not cut");
}

void CheckState(const std::string& sDir) {
    Test::RealmState t;
    t.bInGame = true;
    t.bRealmActive = true;
    t.sPlayerName = "A\"b\\\n\xe9";
    t.nArea = 109, t.nX = 5, t.nY = 6;
    t.bPageReady = true, t.bPageShown = true, t.eTab = Test::kTabBonuses, t.bByCharm = true;
    const auto Item = [](int nId, int nX, int nY, int nW, int nH) {
        Test::StateItem i;
        i.nId = nId, i.sCode = "cm1", i.nX = nX, i.nY = nY, i.nW = nW, i.nH = nH, i.nQuality = 4, i.bCounting = true;
        return i;
    };
    t.aPageItems = {Item(1, 0, 0, 1, 1), Item(2, 9, 5, 1, 1), Item(3, 10, 0, 1, 1), Item(4, 0, 6, 1, 1), Item(5, 9, 0, 2, 1), Item(6, 0, 4, 1, 3)};
    t.aSum = {Test::Utf8(u"+1 to \u00e9 \U0001F600")};
    t.aBag = {Item(7, 1, 2, 1, 1)};
    t.aGround = {{8, "rvl", 10, 11, false}};
    t.aPlayers = {{9, "Other", 12, 13, 109}};
    const std::string s = Test::FormatRealmState(t);
    Check(Has(s, "\"in_game\":true,\"realm_active\":true,\"player_name\":\"A\\\"b\\\\\\u000a\\u00e9\",\"area\":109,\"x\":5,\"y\":6"), "player");
    Check(Has(s, "\"page6_ready\":true,\"page6_shown\":true,\"page6_tab\":\"bonuses\",\"page6_by_charm\":true"), "page flags");
    Check(Has(s, "\"page6_visible_items\":[{\"id\":1,\"code\":\"cm1\",\"x\":0,\"y\":0,\"w\":1,\"h\":1,\"quality\":4,\"counting\":true},{\"id\":2,"),
          "items in the 10x6");
    for (const char* sz : {"\"id\":3,", "\"id\":4,", "\"id\":5,", "\"id\":6,"}) {
        Check(!Has(s, sz), "an item outside the 10x6 is not listed");
    }
    Check(Has(s, "\"page6_bonuses_sum\":[\"+1 to \xc3\xa9 \xf0\x9f\x98\x80\"],\"page6_bonuses_by_charm\":[]"), "bonus lines as UTF-8");
    Check(Has(s, "\"bag_items\":[{\"id\":7,\"code\":\"cm1\",\"x\":1,\"y\":2,\"w\":1,\"h\":1,\"quality\":4}]"), "the bag");
    Check(Has(s, "\"cursor_item\":null"), "no cursor item");
    Check(Has(s, "\"ground_items\":[{\"id\":8,\"code\":\"rvl\",\"x\":10,\"y\":11,\"targetable\":false}]"), "ground");
    Check(Has(s, "\"other_players\":[{\"id\":9,\"name\":\"Other\",\"x\":12,\"y\":13,\"area\":109}]"), "other players");
    t.bCursor = true;
    t.tCursor = Item(10, 0, 0, 1, 1);
    Check(Has(Test::FormatRealmState(t), "\"cursor_item\":{\"id\":10,\"code\":\"cm1\",\"quality\":4}"), "cursor item");

    const std::string sOut = sDir + "/state.json";
    Check(Test::WriteAtomically(sOut, "one") && Test::WriteAtomically(sOut, "two") && ReadWhole(sOut) == "two", "written and replaced");
    Check(access((sOut + ".tmp").c_str(), F_OK) != 0, "no temporary file left");
    const std::string sVictim = sDir + "/victim";
    Append(sVictim, "keep");
    Check(symlink(sVictim.c_str(), (sOut + ".tmp").c_str()) == 0, "a link lies where a temporary file might");
    Check(Test::WriteAtomically(sOut, "three") && ReadWhole(sOut) == "three", "written beside the link");
    Check(ReadWhole(sVictim) == "keep", "the link is not followed");
    struct stat tStat = {};
    Check(lstat(sOut.c_str(), &tStat) == 0 && S_ISREG(tStat.st_mode) && (tStat.st_mode & 0777) == 0600, "a regular private file");
    unlink((sOut + ".tmp").c_str());
    unlink(sVictim.c_str());
    int nLeft = 0;
    if (DIR* pDir = opendir(sDir.c_str())) {
        while (const dirent* pEntry = readdir(pDir)) {
            nLeft += strstr(pEntry->d_name, "state.json.") != nullptr;
        }
        closedir(pDir);
    }
    Check(nLeft == 0, "no temporary file of any name left");
    Check(!Test::WriteAtomically(sDir + "/none/state.json", "x"), "a folder that is not there fails");
}

// The tries of a realm logon, on a clock of their own.
void CheckLogonTries() {
    namespace Realm = D2MCPClient::McpRealm;
    static uint32_t aTicket[0x60 / 4] = {0x58, 1, 0};
    struct Run {
        std::vector<uint32_t*> aAnswers;  // the last one stays
        int nGoesOnFor = 1000;            // pauses until Cancel or the end of BNET
        uint32_t nAskMs = 0;
        int nAsked = 0, nPauses = 0;
        uint32_t nNow = 0xfffffff0u;      // the clock turns over on the way
        uint32_t* pGot = nullptr;
        void Go() {
            pGot = Realm::RetryLogon(
                [&] {
                    nNow += nAskMs;
                    return aAnswers[std::min<size_t>(nAsked++, aAnswers.size() - 1)];
                },
                [&](uint32_t nMs) { return nNow += nMs, nPauses++ < nGoesOnFor; }, [&] { return nNow; });
        }
    };
    uint32_t aUnavailable[] = {8, 1, 0x80000001}, aFailed[] = {8, 1, 0x80000002}, aZero[] = {8, 1, 0}, aOther[] = {8, 1, 0x80000003};
    uint32_t aLonger[] = {12, 1, 0x80000001, 0}, aShorter[] = {4, 1, 0x80000001};
    const uint32_t nStart = 0xfffffff0u;
    {
        Run t{{aUnavailable, aUnavailable, aTicket}};
        t.Go();
        Check(t.pGot == aTicket && t.nAsked == 3 && t.nPauses == 2, "UNAVAILABLE twice, then the ticket");
        Check(t.nNow - nStart == 200, "100 ms between the tries");
    }
    for (uint32_t* p : {aTicket, aFailed, aZero, aOther, aLonger, aShorter, (uint32_t*)nullptr}) {
        Run t{{p, aTicket}};
        t.Go();
        Check(t.pGot == p && t.nAsked == 1 && !t.nPauses, "any other answer is final");
    }
    {
        Run t{{aUnavailable, aFailed, aTicket}};
        t.Go();
        Check(t.pGot == aFailed && t.nAsked == 2, "FAILED behind UNAVAILABLE is final");
    }
    {
        Run t{{aUnavailable, nullptr, aTicket}};
        t.Go();
        Check(!t.pGot && t.nAsked == 2, "no answer behind UNAVAILABLE is final");
    }
    for (int nPauses : {0, 1, 4}) {
        Run t{{aUnavailable}, nPauses};
        t.Go();
        Check(t.pGot == aUnavailable && t.nAsked == nPauses + 1, "nothing is asked after Cancel or without BNET");
    }
    {
        Run t{{aUnavailable}};
        t.Go();
        Check(t.pGot == aUnavailable && t.nAsked == 26 && t.nNow - nStart == 2500, "25 more tries in 2.5 seconds");
        Run tSlow{{aUnavailable}};
        tSlow.nAskMs = 400;
        tSlow.Go();
        Check(tSlow.nAsked == 6 && tSlow.nNow - nStart <= 400 + 2500 + 400, "slow answers count too");
    }
}

}  // namespace

int main() {
    char szDir[] = "/tmp/d2_realm_join_XXXXXX";
    if (!mkdtemp(szDir)) {
        fprintf(stderr, "no temporary folder\n");
        return 1;
    }
    const std::string sDir = szDir;
    CheckTrust();
    CheckDebugEnv();
    CheckRealmGuards();
    CheckStepFile(sDir);
    CheckVerbs();
    CheckState(sDir);
    CheckLogonTries();
    for (const char* sz : {"/steps", "/state.json"}) {
        unlink((sDir + sz).c_str());
    }
    rmdir(szDir);
    fprintf(stderr, "%d checks, %d failed\n", g_nChecks, g_nFailed);
    return g_nFailed ? 1 : 0;
}
