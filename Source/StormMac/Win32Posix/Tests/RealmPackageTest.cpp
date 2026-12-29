// SPDX-License-Identifier: AGPL-3.0-or-later
// Package identity tests: PhoneSetup::kBackupApp, kAppName, kPage, and backup label isolation
// from D2Pocket (com.d2pocket.app).
#include "Source/StormMac/Win32Posix/PhoneSetup.h"
#include "Source/StormMac/Win32Posix/PhoneSetupInternal.h"
#include "Source/StormMac/Win32Posix/Tests/TestSave.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

int g_nChecks = 0;
int g_nFailures = 0;

void Check(bool bOk, int nLine, const std::string& sWhat) {
    ++g_nChecks;
    if (!bOk) {
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, nLine, sWhat.c_str());
        ++g_nFailures;
    }
}

#define CHECK(cond) Check((cond), __LINE__, #cond)

bool Has(const std::string& sHaystack, const std::string& sNeedle) {
    return sHaystack.find(sNeedle) != std::string::npos;
}

void TestIdentityConstants() {
    const std::string sAppId = PhoneSetup::kBackupApp;
    CHECK(sAppId == "com.d2pocket.mxl2012pocket");
    CHECK(sAppId != "com.d2pocket.app");
#ifdef D2_APP_ID
    CHECK(sAppId == D2_APP_ID);
#endif
#ifdef D2_APP_NAME
    CHECK(std::string(D2_APP_NAME) == "mxl2012-pocket");
#endif
#ifdef D2_APP_VERSION
    CHECK(std::string(D2_APP_VERSION).size() > 0 && std::string(D2_APP_VERSION) != "1.14d");
#endif
}

void TestSendFromPcPage() {
    const std::string sPage = PhoneSetup::kPage;
    CHECK(Has(sPage, "const kThisApp = \"com.d2pocket.mxl2012pocket\";"));
    CHECK(!Has(sPage, "com.d2pocket.app"));
    CHECK(Has(sPage, "<title>mxl2012-pocket</title>"));
    CHECK(Has(sPage, "document.title = \"mxl2012-pocket\";"));
    CHECK(!Has(sPage, "D2Pocket"));
}

void TestBackupLabelIsolation() {
    const fs::path tDir = fs::temp_directory_path() / ("realm_package_test_" + std::to_string(getpid()));
    std::error_code tEc;
    fs::remove_all(tDir, tEc);
    fs::create_directories(tDir, tEc);

    const std::string sHero = TestSave::Make({"Hero", 10});
    {
        std::ofstream tOut(tDir / "Hero.d2s", std::ios::binary);
        tOut.write(sHero.data(), static_cast<std::streamsize>(sHero.size()));
    }

    const PhoneSetup::BackupLabel tOwn = {PhoneSetup::kBackupApp, "Diablo II", "", ""};
    std::string sOwnZip;
    CHECK(PhoneSetup::MakeBackup(tDir.string(), 1 << 20, &sOwnZip, &tOwn));
    CHECK(Has(sOwnZip, "App=com.d2pocket.mxl2012pocket\n"));
    CHECK(!Has(sOwnZip, "App=com.d2pocket.app\n"));

    PhoneSetup::RequestedGame tGame;
    tGame.tLabel = tOwn;
    tGame.bHasLimits = true;
    PhoneSetup::Backup tParsed;
    CHECK(PhoneSetup::CheckBackup(sOwnZip, tGame, &tParsed) == PhoneSetup::BackupFault::None);

    // A backup from D2Pocket (com.d2pocket.app) must not be accepted as this app's own restore backup.
    const PhoneSetup::BackupLabel tOld = {"com.d2pocket.app", "Diablo II", "", ""};
    std::string sOldZip;
    CHECK(PhoneSetup::MakeBackup(tDir.string(), 1 << 20, &sOldZip, &tOld));
    CHECK(PhoneSetup::CheckBackup(sOldZip, tGame, &tParsed) == PhoneSetup::BackupFault::Broken);

    fs::remove_all(tDir, tEc);
}

}  // namespace

int main() {
    TestIdentityConstants();
    TestSendFromPcPage();
    TestBackupLabelIsolation();
    printf("RealmPackageTest: %d checks, %d failures\n", g_nChecks, g_nFailures);
    return g_nFailures == 0 ? 0 : 1;
}
