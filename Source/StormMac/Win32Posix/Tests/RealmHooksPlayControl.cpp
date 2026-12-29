// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Source/D2Net/Src/RealmLink.h"
#if defined(D2_REALM_HOOKS_CTL_DAEMON) && D2_REALM_HOOKS_CTL_DAEMON
#include "Source/D2Net/Src/Client.h"
#include "Source/D2Net/Src/RealmGame.h"
#endif
#include "Source/StormMac/Win32Posix/Tests/RealmHooksPlayControl.h"

#include "xplay/include/d2_xplay_client.h"
#if defined(D2_XPLAY_STUB_TEST) && D2_XPLAY_STUB_TEST
#include "xplay/stub/d2_xplay_stub.h"
#endif

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#if D2_REALM_HOOKS_COUNT_SENT
namespace {

std::atomic<uint32_t> g_anSent[XP_CHANNEL_COUNT][256];

}  // namespace

extern "C" int32_t XP_CALL __real_xp_send(int32_t channel, const uint8_t* frame, uint32_t size) noexcept;

// The linker puts this in place of xp_send (--wrap): it counts what the library took, by channel and message.
extern "C" int32_t XP_CALL __wrap_xp_send(int32_t channel, const uint8_t* frame, uint32_t size) noexcept {
    const int32_t rc = __real_xp_send(channel, frame, size);
    if (rc == XP_OK) {
        ++g_anSent[channel][frame[channel == XP_CHANNEL_BNET ? 1 : 0]];
    }
    return rc;
}
#endif

namespace RealmHooksPlay {
namespace {

int ParseChannel(const std::string& s) {
    if (s == "bnet") return XP_CHANNEL_BNET;
    if (s == "realm") return XP_CHANNEL_REALM;
    if (s == "game") return XP_CHANNEL_GAME;
    return -1;
}

int HexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

bool DecodeHex(const std::string& sHex, std::vector<uint8_t>* pOut) {
    pOut->clear();
    if (sHex.empty() || (sHex.size() & 1u) != 0) {
        return false;
    }
    pOut->reserve(sHex.size() / 2);
    for (size_t i = 0; i < sHex.size(); i += 2) {
        const int nHi = HexNibble(sHex[i]);
        const int nLo = HexNibble(sHex[i + 1]);
        if (nHi < 0 || nLo < 0) {
            pOut->clear();
            return false;
        }
        pOut->push_back(static_cast<uint8_t>((nHi << 4) | nLo));
    }
    return true;
}

std::string Trim(const std::string& s) {
    size_t nStart = 0;
    while (nStart < s.size() && (s[nStart] == ' ' || s[nStart] == '\t' || s[nStart] == '\r' || s[nStart] == '\n')) {
        ++nStart;
    }
    size_t nEnd = s.size();
    while (nEnd > nStart && (s[nEnd - 1] == ' ' || s[nEnd - 1] == '\t' || s[nEnd - 1] == '\r' || s[nEnd - 1] == '\n')) {
        --nEnd;
    }
    return s.substr(nStart, nEnd - nStart);
}

#if D2_BACKEND_POSIX && defined(D2_REALM_HOOKS_CTL_DAEMON) && D2_REALM_HOOKS_CTL_DAEMON
std::atomic<bool> g_bStop{false};
std::thread g_tThread;

void RunControlLoop(std::string sPrefix) {
    const std::string sIn = sPrefix + ".in";
    const std::string sOut = sPrefix + ".out";
    long nOffset = 0;
    if (FILE* pReady = fopen(sOut.c_str(), "a")) {
        std::fprintf(pReady, "READY\n");
        std::fflush(pReady);
        std::fclose(pReady);
    }
    while (!g_bStop.load(std::memory_order_acquire)) {
        bool bDidWork = false;
        if (FILE* pIn = fopen(sIn.c_str(), "r")) {
            if (std::fseek(pIn, nOffset, SEEK_SET) == 0) {
                char szLine[4096];
                while (std::fgets(szLine, sizeof(szLine), pIn)) {
                    const size_t nLen = std::strlen(szLine);
                    if (nLen == 0 || szLine[nLen - 1] != '\n') {
                        break;
                    }
                    nOffset += static_cast<long>(nLen);
                    const std::string sCmd = Trim(szLine);
                    if (sCmd.empty() || sCmd[0] == '#') {
                        continue;
                    }
                    const std::string sReply = ExecuteCommand(sCmd);
                    if (FILE* pOut = fopen(sOut.c_str(), "a")) {
                        std::fprintf(pOut, "%s\n", sReply.c_str());
                        std::fflush(pOut);
                        std::fclose(pOut);
                    }
                    bDidWork = true;
                }
            }
            std::fclose(pIn);
        }
        if (!bDidWork) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
}

void StopControlThread() {
    g_bStop.store(true, std::memory_order_release);
    if (g_tThread.joinable()) {
        g_tThread.join();
    }
}

__attribute__((constructor)) void StartControlThreadIfConfigured() {
    const char* szPrefix = std::getenv("D2_REALM_HOOKS_CTL");
    if (!szPrefix || szPrefix[0] == '\0') {
        return;
    }
    g_bStop.store(false, std::memory_order_release);
    g_tThread = std::thread(RunControlLoop, std::string(szPrefix));
    std::atexit(StopControlThread);
}
#endif

}  // namespace

std::string ExecuteCommand(const std::string& sRaw) {
    const std::string sLine = Trim(sRaw);
    if (sLine.empty()) {
        return "ERR empty";
    }
    const size_t nSp = sLine.find(' ');
    const std::string sVerb = nSp == std::string::npos ? sLine : sLine.substr(0, nSp);
    const std::string sRest = nSp == std::string::npos ? std::string() : Trim(sLine.substr(nSp + 1));

    if (sVerb == "ping") {
        return "PONG";
    }
    if (sVerb == "active") {
        return std::string("ACTIVE ") + (D2Net::SRC::RealmLink::IsActive() ? "1" : "0");
    }
    if (sVerb == "pages") {
        return "PAGES " + std::to_string(xp_has_player_pages());
    }
    if (sVerb == "info") {
        const int nCh = ParseChannel(sRest);
        if (nCh < 0) {
            return "ERR bad_channel";
        }
        xp_channel_info tInfo{};
        tInfo.struct_size = sizeof(tInfo);
        const int32_t rc = xp_get_channel(nCh, &tInfo);
        if (rc != XP_OK) {
            return "ERR rc=" + std::to_string(rc);
        }
        return "INFO state=" + std::to_string(tInfo.state) +
               " reason=" + std::to_string(tInfo.reason) +
               " detail=" + std::to_string(tInfo.detail) +
               " opened=" + std::to_string(tInfo.opened) +
               " waiting=" + std::to_string(tInfo.waiting);
    }
    if (sVerb == "notify") {
        int32_t nEvent = 0;
        if (sRest == "bg") nEvent = XP_EVENT_BACKGROUND;
        else if (sRest == "fg") nEvent = XP_EVENT_FOREGROUND;
        else if (sRest == "net") nEvent = XP_EVENT_NETWORK_CHANGED;
        else return "ERR bad_event";
        return "OK rc=" + std::to_string(xp_notify(nEvent));
    }
    if (sVerb == "close_channel") {
        const int nCh = ParseChannel(sRest);
        if (nCh < 0) {
            return "ERR bad_channel";
        }
        return "OK rc=" + std::to_string(xp_close_channel(nCh));
    }
#if D2_REALM_HOOKS_COUNT_SENT
    if (sVerb == "sent") {
        const size_t nSp2 = sRest.find(' ');
        std::vector<uint8_t> aId;
        const int nCh = ParseChannel(sRest.substr(0, nSp2));
        if (nCh < 0) {
            return "ERR bad_channel";
        }
        if (nSp2 == std::string::npos || !DecodeHex(Trim(sRest.substr(nSp2 + 1)), &aId) || aId.size() != 1) {
            return "ERR bad_id";
        }
        return "SENT " + std::to_string(g_anSent[nCh][aId[0]].load());
    }
#endif
#if defined(D2_REALM_HOOKS_CTL_DAEMON) && D2_REALM_HOOKS_CTL_DAEMON && D2_HOST_CHECKS
    if (sVerb == "fill") {
        namespace RealmGame = D2Net::SRC::RealmGame;
        if (!RealmGame::IsOpen() || RealmGame::GetEnd().nReason != XP_REASON_NONE) {
            return "ERR no_game";
        }
        char aSpeak[200] = {0x15};
        for (int i = 0; i < 20000; ++i) {
            D2Net::SRC::Client::SendPacketAfterChecks(sizeof(aSpeak), 0, aSpeak);
            if (RealmGame::GetEnd().nReason != XP_REASON_NONE) {
                return "FILLED " + std::to_string(i);
            }
        }
        return "ERR not_full";
    }
#endif
    if (sVerb == "logs") {
        std::string sAll = "LOGS";
        char szBuf[512];
        uint32_t nGot = 0;
        int nCount = 0;
        while (nCount < 64 && xp_next_log(szBuf, sizeof(szBuf), &nGot) == XP_OK) {
            for (uint32_t i = 0; i < nGot; ++i) {
                if (szBuf[i] == '\n' || szBuf[i] == '\r') szBuf[i] = ' ';
            }
            sAll += " | ";
            sAll.append(szBuf, nGot);
            ++nCount;
        }
        return sAll;
    }
#if defined(D2_XPLAY_STUB_TEST) && D2_XPLAY_STUB_TEST
    if (sVerb == "script") {
        const int32_t rc = xp_stub_script(sRest.c_str());
        return (rc == XP_OK ? "OK rc=" : "ERR rc=") + std::to_string(rc);
    }
    if (sVerb == "script_reset") {
        const int32_t rc = xp_stub_script(nullptr);
        return (rc == XP_OK ? "OK rc=" : "ERR rc=") + std::to_string(rc);
    }
    if (sVerb == "recv") {
        const size_t nSp2 = sRest.find(' ');
        if (nSp2 == std::string::npos) {
            return "ERR syntax";
        }
        const int nCh = ParseChannel(sRest.substr(0, nSp2));
        if (nCh < 0) {
            return "ERR bad_channel";
        }
        std::vector<uint8_t> aBytes;
        if (!DecodeHex(Trim(sRest.substr(nSp2 + 1)), &aBytes)) {
            return "ERR bad_hex";
        }
        const int32_t rc = xp_stub_receive(nCh, aBytes.data(), static_cast<uint32_t>(aBytes.size()));
        return (rc == XP_OK ? "OK rc=" : "ERR rc=") + std::to_string(rc);
    }
#endif
    return "ERR unknown_cmd";
}

}  // namespace RealmHooksPlay
