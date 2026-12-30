// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/StormMac/Win32Posix/Tests/RealmHooksPlayControl.h"

#include "xplay/include/d2_xplay_client.h"
#if defined(D2_XPLAY_STUB_TEST) && D2_XPLAY_STUB_TEST
#include "xplay/stub/d2_xplay_stub.h"
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#undef rename
#undef remove
#include <filesystem>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

int gnChecks = 0;
int gnFailed = 0;

void Check(bool bOk, const char* szWhat, const std::string& sGot = "") {
    ++gnChecks;
    if (!bOk) {
        std::printf("FAILED: %s%s%s\n", szWhat, sGot.empty() ? "" : ": ", sGot.c_str());
        ++gnFailed;
    }
}

bool WaitChannelState(int32_t nCh, int32_t nWantState, int nTimeoutMs, xp_channel_info* pOut) {
    const auto tEnd = std::chrono::steady_clock::now() + std::chrono::milliseconds(nTimeoutMs);
    while (std::chrono::steady_clock::now() < tEnd) {
        xp_channel_info tInfo{};
        tInfo.struct_size = sizeof(tInfo);
        if (xp_get_channel(nCh, &tInfo) == XP_OK && tInfo.state == nWantState) {
            if (pOut) *pOut = tInfo;
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

bool OpenStubClient(const std::string& sDataDir) {
    uint8_t aTrust[32] = {};
    xp_config tCfg{};
    tCfg.struct_size = sizeof(tCfg);
    tCfg.abi_version = XP_ABI_VERSION;
    tCfg.host = "127.0.0.1:24123";
    tCfg.trust = aTrust;
    tCfg.trust_size = sizeof(aTrust);
    tCfg.trust_kind = XP_TRUST_FINGERPRINT;
    tCfg.data_dir = sDataDir.c_str();
    tCfg.client_version = "1.14d";
    return xp_open(&tCfg) == XP_OK;
}

bool SignInGood() {
    xp_credentials tCred{};
    tCred.struct_size = sizeof(tCred);
    tCred.reserved = 0;
    tCred.account = "Tester";
    tCred.password = "secret123";
    if (xp_sign_in(&tCred) != XP_OK) {
        return false;
    }
    return WaitChannelState(XP_CHANNEL_BNET, XP_STATE_OPEN, 2000, nullptr);
}

bool JoinStubGame() {
    if (xp_open_channel(XP_CHANNEL_REALM) != XP_OK) return false;
    if (!WaitChannelState(XP_CHANNEL_REALM, XP_STATE_OPEN, 2000, nullptr)) return false;
    const uint8_t aLogon[5] = {0x01, 0, 0, 0, 0};
    const uint8_t aSelect[] = {0x07, 'S', 't', 'u', 'b', 'b', 'y', 0};
    const uint8_t aJoin[] = {0x04, 1, 0, 's', 't', 'u', 'b', 0, 0};
    if (xp_send(XP_CHANNEL_REALM, aLogon, sizeof(aLogon)) != XP_OK) return false;
    if (xp_send(XP_CHANNEL_REALM, aSelect, sizeof(aSelect)) != XP_OK) return false;
    if (xp_send(XP_CHANNEL_REALM, aJoin, sizeof(aJoin)) != XP_OK) return false;
#if D2_REALM_HOOKS_COUNT_SENT
    Check(RealmHooksPlay::ExecuteCommand("sent realm 04") == "SENT 1", "the JOIN is counted");
#endif
    uint8_t aBuf[XP_MAX_REALM_FRAME];
    uint32_t nGot = 0;
    for (int i = 0; i < 3; ++i) {
        if (xp_recv(XP_CHANNEL_REALM, aBuf, sizeof(aBuf), &nGot, 500) != XP_OK) return false;
    }
    if (xp_open_channel(XP_CHANNEL_GAME) != XP_OK) return false;
    return WaitChannelState(XP_CHANNEL_GAME, XP_STATE_OPEN, 2000, nullptr);
}

void TestControlCommandsAndStubPhases(const std::string& sDataDir) {
    using RealmHooksPlay::ExecuteCommand;
    Check(ExecuteCommand("ping") == "PONG", "ping replies PONG");
    Check(ExecuteCommand("") == "ERR empty", "empty command rejected");
    Check(ExecuteCommand("bogus") == "ERR unknown_cmd", "unknown command rejected");
    Check(ExecuteCommand("info nope") == "ERR bad_channel", "invalid channel rejected");
    Check(ExecuteCommand("notify nope") == "ERR bad_event", "invalid notify event rejected");
    Check(ExecuteCommand("active") == "ACTIVE 0", "RealmLink initially inactive");
#if D2_REALM_HOOKS_COUNT_SENT
    Check(ExecuteCommand("sent nope 04") == "ERR bad_channel", "sent rejects a bad channel");
    Check(ExecuteCommand("sent realm") == "ERR bad_id", "sent wants a message");
    const uint8_t aEarly[] = {0x04, 1, 0, 0, 0};
    Check(xp_send(XP_CHANNEL_REALM, aEarly, sizeof(aEarly)) != XP_OK, "a closed channel takes nothing");
    Check(ExecuteCommand("sent realm 04") == "SENT 0", "a refused send is not counted");
#endif

#if D2_BACKEND_POSIX
    D2Net::SRC::RealmLink::SetActive(true);
    Check(ExecuteCommand("active") == "ACTIVE 1", "RealmLink reflects active");
    D2Net::SRC::RealmLink::SetActive(false);
    Check(ExecuteCommand("active") == "ACTIVE 0", "RealmLink clears to inactive");
#endif

#if defined(D2_XPLAY_STUB_TEST) && D2_XPLAY_STUB_TEST
    Check(ExecuteCommand("script badword=1").rfind("ERR rc=", 0) == 0, "invalid stub script rejected");
    Check(ExecuteCommand("script delay=5 seconds=5") == "OK rc=0", "valid stub script accepted");
    Check(OpenStubClient(sDataDir), "xp_open succeeds with stub");

    Check(ExecuteCommand("script delay=5 sign_in=WRONG_PASSWORD") == "OK rc=0", "configure sign_in=WRONG_PASSWORD");
    xp_credentials tCred{};
    tCred.struct_size = sizeof(tCred);
    tCred.reserved = 0;
    tCred.account = "Tester";
    tCred.password = "secret123";
    Check(xp_sign_in(&tCred) == XP_OK, "xp_sign_in starts");
    xp_channel_info tCh{};
    Check(WaitChannelState(XP_CHANNEL_BNET, XP_STATE_ENDED, 2000, &tCh), "BNET ends on WRONG_PASSWORD");
    Check(tCh.reason == XP_REASON_WRONG_PASSWORD, "BNET reason is WRONG_PASSWORD", std::to_string(tCh.reason));
    Check(ExecuteCommand("info bnet").find("reason=41") != std::string::npos, "info bnet reports reason 41");

    Check(ExecuteCommand("script delay=5 create_account=EXISTS") == "OK rc=0", "configure create_account=EXISTS");
    Check(xp_create_account(&tCred) == XP_OK, "xp_create_account starts");
    Check(WaitChannelState(XP_CHANNEL_BNET, XP_STATE_ENDED, 2000, &tCh), "BNET ends on EXISTS");
    Check(tCh.reason == XP_REASON_EXISTS, "BNET reason is EXISTS", std::to_string(tCh.reason));
    Check(ExecuteCommand("info bnet").find("reason=33") != std::string::npos, "info bnet reports reason 33");

    Check(ExecuteCommand("script delay=5 hang=bnet limit=80") == "OK rc=0", "configure hang=bnet");
    Check(xp_sign_in(&tCred) == XP_OK, "xp_sign_in starts for hang");
    Check(WaitChannelState(XP_CHANNEL_BNET, XP_STATE_ENDED, 2000, &tCh), "BNET ends after hang limit");
    Check(tCh.reason == XP_REASON_NO_ANSWER, "hang=bnet ends with NO_ANSWER", std::to_string(tCh.reason));

    Check(ExecuteCommand("script delay=5 seconds=5") == "OK rc=0", "reset stub script to good");
    Check(SignInGood(), "good sign-in succeeds after faults in same process");
    Check(JoinStubGame(), "join stub game succeeds");
    Check(ExecuteCommand("pages") == "PAGES 1", "stub game reports charm pages active");

    uint8_t aFrame[XP_MAX_GAME_FRAME];
    uint32_t nGot = 0;
    Check(xp_recv(XP_CHANNEL_GAME, aFrame, sizeof(aFrame), &nGot, 500) == XP_OK && nGot == 2 && aFrame[0] == 0xAF && aFrame[1] == 0x00,
          "first game frame is AF 00");

    Check(ExecuteCommand("recv game zz") == "ERR bad_hex", "invalid hex rejected by recv");
    Check(ExecuteCommand("recv game 0100") == "OK rc=0", "inject truncated 0x01 frame via recv");
    Check(xp_recv(XP_CHANNEL_GAME, aFrame, sizeof(aFrame), &nGot, 500) == XP_OK && nGot == 2 && aFrame[0] == 0x01 && aFrame[1] == 0x00,
          "injected broken frame delivered on XP_CHANNEL_GAME");

    Check(ExecuteCommand("recv game ec070002000000") == "OK rc=0", "inject bad 0xEC channel frame");
    Check(xp_recv(XP_CHANNEL_GAME, aFrame, sizeof(aFrame), &nGot, 500) == XP_OK && nGot == 7 && aFrame[0] == 0xEC && aFrame[1] == 0x07,
          "injected bad 0xEC delivered on XP_CHANNEL_GAME");

    Check(ExecuteCommand("notify bg") == "OK rc=0", "notify bg accepted");
    Check(ExecuteCommand("notify fg") == "OK rc=0", "notify fg accepted");
    Check(ExecuteCommand("logs").rfind("LOGS", 0) == 0, "logs command drains stub logs");
    Check(ExecuteCommand("close_channel game") == "OK rc=0", "close_channel game succeeds");
    Check(ExecuteCommand("script_reset") == "OK rc=0", "script_reset succeeds");
    Check(xp_close() == XP_OK, "xp_close succeeds");
#endif
}

}  // namespace

int main() {
    const std::string sDir = "/tmp/d2_realm_hooks_play_test_" + std::to_string(static_cast<unsigned long>(::getpid()));
    std::error_code ec;
    std::filesystem::create_directories(sDir, ec);
    TestControlCommandsAndStubPhases(sDir);
    std::filesystem::remove_all(sDir, ec);
    std::printf("RealmHooksPlayTest: %d checks, %d failed\n", gnChecks, gnFailed);
    return gnFailed == 0 ? 0 : 1;
}
