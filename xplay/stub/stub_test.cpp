// The scripted library does what d2_xplay_client.h and contracts/ABI.md say.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "xplay/stub/d2_xplay_stub.h"

namespace {

int g_nFailed = 0, g_nChecks = 0;
#define CHECK(x) Check((x), #x, __LINE__)
#define SAME(a, b) Same((int64_t)(a), (int64_t)(b), #a, __LINE__)

void Check(bool b, const char* sz, int nLine) {
    ++g_nChecks;
    if (!b) ++g_nFailed, printf("line %d: %s\n", nLine, sz);
}

void Same(int64_t a, int64_t b, const char* sz, int nLine) {
    ++g_nChecks;
    if (a != b) ++g_nFailed, printf("line %d: %s is %lld, not %lld\n", nLine, sz, (long long)a, (long long)b);
}

using Bytes = std::vector<uint8_t>;
using Clock = std::chrono::steady_clock;

std::string g_sFolder;
const uint8_t g_aPin[32] = {1};

int64_t Ms(Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count();
}

xp_config Config() {
    xp_config t = {};
    t.struct_size = sizeof(t);
    t.abi_version = XP_ABI_VERSION;
    t.host = "127.0.0.1:24000";
    t.trust = g_aPin;
    t.trust_size = sizeof(g_aPin);
    t.trust_kind = XP_TRUST_FINGERPRINT;
    t.data_dir = g_sFolder.c_str();
    t.client_version = "0.0.0";
    return t;
}

// A client with this script.
void Fresh(const char* szScript) {
    xp_close();
    SAME(xp_stub_script(szScript), XP_OK);
    xp_config t = Config();
    SAME(xp_open(&t), XP_OK);
}

xp_channel_info Info(int32_t n) {
    xp_channel_info t = {};
    t.struct_size = sizeof(t);
    SAME(xp_get_channel(n, &t), XP_OK);
    return t;
}

// The channel once it is no longer OPENING.
xp_channel_info Settle(int32_t n) {
    for (auto t0 = Clock::now(); Ms(t0) < 5000;) {
        xp_channel_info t = Info(n);
        if (t.state != XP_STATE_OPENING) return t;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(!"the channel is still OPENING");
    return Info(n);
}

xp_channel_info Ended(int32_t n) {
    for (auto t0 = Clock::now(); Ms(t0) < 5000;) {
        xp_channel_info t = Info(n);
        if (t.state == XP_STATE_ENDED) return t;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(!"the channel has not ended");
    return Info(n);
}

xp_credentials Login(const char* szAccount, const char* szPassword) {
    xp_credentials t = {};
    t.struct_size = sizeof(t);
    t.account = szAccount;
    t.password = szPassword;
    return t;
}

int32_t SignIn(const char* szAccount = "Tester", const char* szPassword = "made up") {
    xp_credentials t = Login(szAccount, szPassword);
    return xp_sign_in(&t);
}

int32_t Create(const char* szAccount = "Tester", const char* szPassword = "made up") {
    xp_credentials t = Login(szAccount, szPassword);
    return xp_create_account(&t);
}

Bytes Recv(int32_t n, int32_t nWant = XP_OK, uint32_t nWait = 1000) {
    Bytes a(XP_MAX_BNET_FRAME);
    uint32_t nSize = 77;
    SAME(xp_recv(n, a.data(), (uint32_t)a.size(), &nSize, nWait), nWant);
    CHECK((nWant == XP_OK) == (nSize > 0));
    a.resize(nSize);
    return a;
}

int32_t Send(int32_t n, const Bytes& a) {
    return xp_send(n, a.data(), (uint32_t)a.size());
}

Bytes Text(Bytes a, const char* sz) {
    a.insert(a.end(), sz, sz + strlen(sz) + 1);
    return a;
}

uint32_t U32(const Bytes& a, size_t i) {
    return i + 4 <= a.size() ? a[i] | a[i + 1] << 8 | a[i + 2] << 16 | (uint32_t)a[i + 3] << 24 : 0xdeadbeef;
}

uint32_t Realm(const Bytes& a, size_t nResultAt) {
    SAME(Send(XP_CHANNEL_REALM, a), XP_OK);
    Bytes r = Recv(XP_CHANNEL_REALM);
    CHECK(!r.empty() && r[0] == a[0]);
    return U32(r, nResultAt);
}

void ToRealm() {
    SAME(SignIn(), XP_OK);
    SAME(Settle(XP_CHANNEL_BNET).state, XP_STATE_OPEN);
    SAME(xp_open_channel(XP_CHANNEL_REALM), XP_OK);
    SAME(Settle(XP_CHANNEL_REALM).state, XP_STATE_OPEN);
}

void Join(const char* szHero = "Stubby") {
    SAME(Realm(Text({0x07}, szHero), 1), 0);
    SAME(Realm(Text(Text({0x04, 5, 0}, "stub"), ""), 15), 0);
}

void ToGame() {
    ToRealm();
    Join();
    SAME(xp_open_channel(XP_CHANNEL_GAME), XP_OK);
    SAME(Settle(XP_CHANNEL_GAME).state, XP_STATE_OPEN);
}

// ---- the tests ----

void Arguments() {
    xp_close();
    SAME(xp_abi_version(), XP_ABI_VERSION);
    SAME(strncmp(xp_build_info(), "stub", 4), 0);
    SAME(xp_stub_script("delay=1 nonsense"), XP_E_ARGUMENT);
    SAME(xp_stub_script("sign_in=NO_SUCH_REASON"), XP_E_ARGUMENT);
    SAME(xp_stub_script("create_account=NO_SUCH_REASON"), XP_E_ARGUMENT);
    SAME(xp_stub_script("create_account=EXISTS:x"), XP_E_ARGUMENT);
    SAME(xp_stub_script("drop_game=5"), XP_E_ARGUMENT);
    for (const char* sz : {"saved=none", "storage=0", "owner_file=0"}) SAME(xp_stub_script(sz), XP_E_ARGUMENT);
    for (int n : {30, 32, 40, 43, 44, 45, 46, 47, 48}) SAME(xp_stub_script(("sign_in=" + std::to_string(n)).c_str()), XP_E_ARGUMENT);
    SAME(xp_stub_script("delay=1"), XP_OK);
    SAME(SignIn(), XP_E_STATE);
    SAME(Create(), XP_E_STATE);
    SAME(xp_sign_out(), XP_E_STATE);
    SAME(xp_open_channel(XP_CHANNEL_REALM), XP_E_STATE);
    SAME(xp_open(nullptr), XP_E_ARGUMENT);
    auto Bad = [](auto fnChange, int32_t nWant = XP_E_ARGUMENT) {
        xp_config t = Config();
        fnChange(t);
        SAME(xp_open(&t), nWant);
    };
    Bad([](xp_config& t) { t.abi_version = XP_ABI_VERSION - 1; }, XP_E_ABI);
    Bad([](xp_config& t) { --t.struct_size; });
    Bad([](xp_config& t) { t.host = nullptr; });
    Bad([](xp_config& t) { t.host = ""; }, XP_E_NO_REALM);
    Bad([](xp_config& t) { t.host = "\xff"; });
    Bad([](xp_config& t) { t.trust = nullptr; });
    Bad([](xp_config& t) { t.trust_size = 31; });
    Bad([](xp_config& t) { t.trust_kind = 3; });
    Bad([](xp_config& t) { t.data_dir = ""; });
    Bad([](xp_config& t) { t.data_dir = "\xff"; });
    Bad([](xp_config& t) { t.client_version = "123456789012345678901234567890123"; });
    xp_config tConfig = Config();
    tConfig.data_dir = nullptr;
    SAME(xp_open(&tConfig), XP_OK);
    SAME(SignIn(), XP_OK);
    SAME(Settle(XP_CHANNEL_BNET).state, XP_STATE_OPEN);
    Fresh("delay=1");
    SAME(xp_open(&tConfig), XP_E_STATE);

    const std::string s15(15, 'a'), s16(16, 'a'), s31(31, 'a'), s32(32, 'a'), s64(64, 'p'), s65(65, 'p');
    for (auto fnEnter : {xp_sign_in, xp_create_account}) {
        SAME(fnEnter(nullptr), XP_E_ARGUMENT);
        auto BadLogin = [&](auto fnChange) {
            xp_credentials t = Login("Tester", "made up");
            fnChange(t);
            SAME(fnEnter(&t), XP_E_ARGUMENT);
        };
        BadLogin([](xp_credentials& t) { t.struct_size = 0; });
        BadLogin([](xp_credentials& t) { ++t.struct_size; });
        BadLogin([](xp_credentials& t) { t.reserved = 1; });
        BadLogin([](xp_credentials& t) { t.account = nullptr; });
        BadLogin([](xp_credentials& t) { t.account = ""; });
        BadLogin([](xp_credentials& t) { t.account = "a\xc0\xaf"; });
        BadLogin([&](xp_credentials& t) { t.account = s32.c_str(); });
        BadLogin([](xp_credentials& t) { t.password = nullptr; });
        BadLogin([](xp_credentials& t) { t.password = ""; });
        BadLogin([](xp_credentials& t) { t.password = "a\xff"; });
        BadLogin([&](xp_credentials& t) { t.password = s65.c_str(); });
    }
    SAME(Create(s16.c_str()), XP_E_ARGUMENT);
    SAME(Info(XP_CHANNEL_BNET).state, XP_STATE_CLOSED);
    SAME(Create(s15.c_str(), s64.c_str()), XP_OK);
    SAME(xp_sign_out(), XP_OK);
    SAME(SignIn(s31.c_str(), s64.c_str()), XP_OK);
    SAME(xp_sign_out(), XP_OK);

    xp_channel_info tInfo = {};
    SAME(xp_get_channel(0, &tInfo), XP_E_ARGUMENT);
    tInfo.struct_size = sizeof(tInfo);
    SAME(xp_get_channel(3, &tInfo), XP_E_ARGUMENT);
    SAME(xp_get_channel(0, nullptr), XP_E_ARGUMENT);
    SAME(xp_open_channel(XP_CHANNEL_BNET), XP_E_ARGUMENT);
    SAME(xp_open_channel(-1), XP_E_ARGUMENT);
    SAME(xp_close_channel(3), XP_E_ARGUMENT);
    SAME(xp_notify(0), XP_E_ARGUMENT);
    SAME(xp_notify(XP_EVENT_BACKGROUND), XP_OK);
    uint32_t nSize = 1;
    uint8_t a[8];
    SAME(xp_recv(0, nullptr, 8, &nSize, 0), XP_E_ARGUMENT);
    SAME(xp_recv(0, a, 8, nullptr, 0), XP_E_ARGUMENT);
    SAME(xp_recv(0, a, 8, &nSize, 0), XP_E_STATE);
    SAME(nSize, 0);
    SAME(xp_has_player_pages(), 0);
}

void Logins() {
    Fresh("delay=20");
    xp_login_info t = {};
    SAME(xp_signed_in(nullptr), XP_E_ARGUMENT);
    SAME(xp_signed_in(&t), XP_E_ARGUMENT);
    t.struct_size = sizeof(t);
    SAME(xp_signed_in(&t), XP_E_STATE);
    SAME(xp_sign_out(), XP_OK);

    const std::string sLongest(31, 'a');
    struct { int32_t (*fnEnter)(const char*, const char*); const char* szAccount; } aWays[] = {
        {SignIn, "Tester"}, {Create, "Newcomer"}, {SignIn, sLongest.c_str()}, {Create, "J\xc3\xb6rg"}};
    for (auto& tWay : aWays) {
        SAME(tWay.fnEnter(tWay.szAccount, "made up"), XP_OK);
        SAME(Info(XP_CHANNEL_BNET).state, XP_STATE_OPENING);
        SAME(xp_signed_in(&t), XP_E_STATE);
        SAME(SignIn(), XP_E_STATE);
        SAME(Create(), XP_E_STATE);
        SAME(Settle(XP_CHANNEL_BNET).state, XP_STATE_OPEN);
        SAME(SignIn(), XP_E_STATE);
        SAME(Create(), XP_E_STATE);
        SAME(xp_signed_in(&t), XP_OK);
        CHECK(t.struct_size == sizeof(t) && !t.reserved && !strcmp(t.account, tWay.szAccount));
        SAME(xp_open_channel(XP_CHANNEL_REALM), XP_OK);
        SAME(Settle(XP_CHANNEL_REALM).state, XP_STATE_OPEN);
        SAME(xp_sign_out(), XP_OK);
        for (int n = 0; n < XP_CHANNEL_COUNT; ++n) SAME(Info(n).state, XP_STATE_CLOSED);
        SAME(xp_signed_in(&t), XP_E_STATE);
    }

    // A failed or lost sign-in leaves nobody signed in, and the next one may start.
    SAME(SignIn("WRONGPASSWORD"), XP_OK);
    SAME(Settle(XP_CHANNEL_BNET).reason, XP_REASON_WRONG_PASSWORD);
    SAME(xp_signed_in(&t), XP_E_STATE);
    SAME(xp_stub_script("delay=1 drop_bnet=30:LOST"), XP_OK);
    SAME(SignIn(), XP_OK);
    SAME(Ended(XP_CHANNEL_BNET).reason, XP_REASON_LOST);
    SAME(xp_signed_in(&t), XP_E_STATE);
    SAME(Create(), XP_OK);

    // A new client starts signed out, and nothing was written.
    Fresh("delay=1");
    SAME(xp_signed_in(&t), XP_E_STATE);
    CHECK(std::filesystem::is_empty(g_sFolder));
}

// Each reason of the header, by script and by account name, for both ways in.
void Reasons() {
    struct { const char* sz; int32_t n; } aAll[] = {
#define R(name) {#name, XP_REASON_##name},
        R(INTERNAL) R(PROTOCOL) R(CLOSED) R(LOST) R(NO_NETWORK) R(NO_ADDRESS) R(NO_ANSWER) R(CERTIFICATE) R(CLASSIC_OFF)
        R(CLIENT_TOO_OLD) R(UNAVAILABLE) R(BAD_PROOF) R(EXISTS) R(INVALID_NAME) R(RATE_LIMITED)
        R(BANNED) R(ACCOUNT_CLOSED) R(IN_USE) R(NOT_ALLOWED) R(WRONG_PASSWORD) R(NO_ACCOUNT) R(NO_ENDPOINT) R(TICKET) R(WARLOCK) R(AREA)
        R(MODS) R(SEAT_PROOF) R(GAME_FULL) R(GAME_OVER) R(REVOKED) R(NEEDS_EXPANSION) R(NOT_TRANSLATABLE) R(TOO_SLOW) R(PAGE)
#undef R
    };
    struct { const char* szWord; int32_t (*fnEnter)(const char*, const char*); } aWays[] = {{"sign_in", SignIn}, {"create_account", Create}};
    for (auto& tWay : aWays) {
        for (auto& t : aAll) {
            Fresh(("delay=0 " + std::string(tWay.szWord) + "=" + t.sz + ":7").c_str());
            SAME(tWay.fnEnter("Tester", "made up"), XP_OK);
            xp_channel_info tInfo = Settle(XP_CHANNEL_BNET);
            CHECK(tInfo.state == XP_STATE_ENDED && tInfo.detail == 7);
            SAME(tInfo.reason, t.n);
            SAME(xp_stub_script("delay=0"), XP_OK);
            std::string sName = t.sz;
            sName.erase(std::remove(sName.begin(), sName.end(), '_'), sName.end());
            SAME(tWay.fnEnter(sName.c_str(), "made up"), XP_OK);
            SAME(Settle(XP_CHANNEL_BNET).reason, t.n);
        }
    }

    // Each word is for its own way in.
    Fresh("delay=0 sign_in=WRONG_PASSWORD");
    SAME(Create(), XP_OK);
    SAME(Settle(XP_CHANNEL_BNET).state, XP_STATE_OPEN);
    Fresh("delay=0 create_account=EXISTS");
    SAME(SignIn(), XP_OK);
    SAME(Settle(XP_CHANNEL_BNET).state, XP_STATE_OPEN);
    Fresh("delay=0 realm=UNAVAILABLE");
    SAME(SignIn(), XP_OK);
    SAME(Settle(XP_CHANNEL_BNET).state, XP_STATE_OPEN);
    SAME(xp_open_channel(XP_CHANNEL_REALM), XP_OK);
    SAME(Settle(XP_CHANNEL_REALM).reason, XP_REASON_UNAVAILABLE);
    SAME(xp_stub_script("delay=0 game=AREA:137"), XP_OK);
    SAME(xp_open_channel(XP_CHANNEL_REALM), XP_OK);
    SAME(Settle(XP_CHANNEL_REALM).state, XP_STATE_OPEN);
    Join();
    SAME(xp_open_channel(XP_CHANNEL_GAME), XP_OK);
    SAME(Settle(XP_CHANNEL_GAME).reason, XP_REASON_AREA);
    SAME(Info(XP_CHANNEL_GAME).detail, 137);
    SAME(Info(XP_CHANNEL_REALM).state, XP_STATE_OPEN);
    // A join is good once.
    SAME(xp_open_channel(XP_CHANNEL_GAME), XP_OK);
    SAME(Settle(XP_CHANNEL_GAME).reason, XP_REASON_NO_ENDPOINT);

    Fresh("limit=60 hang=bnet");
    auto t0 = Clock::now();
    SAME(SignIn(), XP_OK);
    SAME(Settle(XP_CHANNEL_BNET).reason, XP_REASON_NO_ANSWER);
    CHECK(Ms(t0) >= 60);
}

void Chat() {
    Fresh("delay=1");
    ToRealm();
    SAME(Info(XP_CHANNEL_BNET).opened, Info(XP_CHANNEL_BNET).opened);
    SAME(Send(XP_CHANNEL_BNET, {0xff, 0x40, 4, 0}), XP_OK);
    Bytes a = Recv(XP_CHANNEL_BNET);
    CHECK(a.size() > 4 && a[0] == 0xff && a[1] == 0x40 && (a[2] | a[3] << 8) == (int)a.size());
    SAME(Send(XP_CHANNEL_BNET, {0xff, 0x40, 5, 0}), XP_E_ARGUMENT);
    SAME(Send(XP_CHANNEL_BNET, {0xfe, 0x40, 4, 0}), XP_E_ARGUMENT);
    SAME(Send(XP_CHANNEL_BNET, {}), XP_E_ARGUMENT);
    for (uint8_t c : {0x02, 0x1a, 0x25, 0x29, 0x2a, 0x31, 0x3a, 0x3d, 0x50, 0x5b, 0xe6, 0xe7, 0xe8})
        SAME(Send(XP_CHANNEL_BNET, {0xff, c, 4, 0}), XP_E_REFUSED);
    SAME(Info(XP_CHANNEL_BNET).state, XP_STATE_OPEN);

    // A frame that doesn't fit stays.
    SAME(Send(XP_CHANNEL_BNET, {0xff, 0x40, 4, 0}), XP_OK);
    uint8_t aSmall[4];
    uint32_t nSize = 0;
    SAME(xp_recv(XP_CHANNEL_BNET, aSmall, 4, &nSize, 1000), XP_E_SPACE);
    SAME(nSize, a.size());
    CHECK(Recv(XP_CHANNEL_BNET) == a);
    Recv(XP_CHANNEL_BNET, XP_E_EMPTY, 0);

    // The end of the chat server ends the realm's channel.
    SAME(xp_close_channel(XP_CHANNEL_BNET), XP_OK);
    SAME(Info(XP_CHANNEL_REALM).state, XP_STATE_CLOSED);
    SAME(xp_open_channel(XP_CHANNEL_REALM), XP_E_STATE);
}

void Heroes() {
    Fresh("delay=1");
    ToRealm();
    SAME(Realm(Bytes(65, 0x01), 1), 0);
    SAME(Send(XP_CHANNEL_REALM, {0x19, 8, 0, 0, 0}), XP_OK);
    Bytes a = Recv(XP_CHANNEL_REALM);
    SAME(a[0], 0x19);
    SAME(U32(a, 3), 4);
    // Four heroes, one of them a Warlock; looks hold no zero byte before their end.
    size_t i = 9;
    int nWarlocks = 0;
    for (int n = 0; n < 4; ++n) {
        i += 4;
        while (i < a.size() && a[i]) ++i;
        size_t nLooks = ++i;
        while (i < a.size() && a[i]) ++i;
        SAME(i - nLooks, 33);
        if (nLooks + 13 < a.size() && a[nLooks + 13] == 8) ++nWarlocks;
        ++i;
    }
    SAME(i, a.size());
    SAME(nWarlocks, 1);
    SAME(Realm(Text({0x07}, "Hexer"), 1), 0x7a);
    SAME(Realm(Text({0x07}, "Nobody"), 1), 0x46);
    SAME(Realm(Text({0x02, 1, 0, 0, 0, 0x20, 0}, "Fresh-one"), 1), 0);
    SAME(Realm(Text({0x02, 1, 0, 0, 0, 0x20, 0}, "fresh-ONE"), 1), 0x14);
    SAME(Realm(Text({0x02, 7, 0, 0, 0, 0x20, 0}, "Lock"), 1), 0x15);
    SAME(Realm(Text({0x02, 1, 0, 0, 0, 0x20, 0}, "x1"), 1), 0x15);
    SAME(Realm(Text({0x0a, 9, 0}, "Fresh-one"), 3), 0);
    SAME(Realm(Text({0x0a, 9, 0}, "Fresh-one"), 3), 0x49);

    // Games.
    Bytes tCreate = Text(Text(Text({0x03, 2, 0, 0, 0, 0, 0, 1, 0xff, 8}, "mine"), "pw"), "");
    SAME(Realm(tCreate, 7), 0);
    SAME(Realm(tCreate, 7), 0x1f);
    SAME(Realm(Text(Text({0x04, 3, 0}, "mine"), "pw"), 15), 0x7a);  // no hero yet
    SAME(Realm(Text({0x07}, "stubby"), 1), 0);
    SAME(Realm(Text(Text({0x04, 3, 0}, "mine"), "no"), 15), 0x29);
    SAME(Realm(Text(Text({0x04, 3, 0}, "other"), ""), 15), 0x2a);
    SAME(Send(XP_CHANNEL_REALM, Text(Text({0x04, 3, 0}, "mine"), "pw")), XP_OK);
    a = Recv(XP_CHANNEL_REALM);
    CHECK(a.size() == 19 && a[7] == 198 && a[8] == 18 && a[9] == 0 && a[10] == 1 && !U32(a, 15));
    SAME(Send(XP_CHANNEL_REALM, Text({0x05, 1, 0, 0, 0, 0, 0}, "")), XP_OK);
    for (int n = 0; n < 3; ++n) CHECK(Recv(XP_CHANNEL_REALM).size() > 12);
    SAME(U32(Recv(XP_CHANNEL_REALM), 8), 0xfffffffe);
    SAME(xp_stub_script("delay=1 mcp04=0x2b"), XP_OK);
    SAME(Realm(Text(Text({0x04, 3, 0}, "mine"), "pw"), 15), 0x2b);
    SAME(Send(XP_CHANNEL_REALM, {0xe4}), XP_E_REFUSED);
    SAME(Send(XP_CHANNEL_REALM, Bytes(1025, 1)), XP_E_ARGUMENT);
}

void SetClass7(bool bOn) {
#ifdef _WIN32
    _putenv_s("D2_XPLAY_STUB_CLASS7", bOn ? "1" : "");
#else
    bOn ? setenv("D2_XPLAY_STUB_CLASS7", "1", 1) : unsetenv("D2_XPLAY_STUB_CLASS7");
#endif
}

void Warlock() {
    xp_login_info t = {};
    t.struct_size = sizeof(t);
    SetClass7(true);
    Fresh("delay=1");
    ToRealm();
    // The session keeps what it got at its sign-in.
    SetClass7(false);
    SAME(xp_signed_in(&t), XP_OK);
    SAME(t.reserved, XP_LOGIN_CLASS7);
    SAME(Realm(Text({0x02, 7, 0, 0, 0, 0x20, 0}, "Summoner"), 1), 0);
    SAME(Realm(Text({0x02, 8, 0, 0, 0, 0x20, 0}, "Nothing"), 1), 0x15);
    Join("Hexer");
    SAME(xp_open_channel(XP_CHANNEL_GAME), XP_OK);
    SAME(Settle(XP_CHANNEL_GAME).state, XP_STATE_OPEN);

    SAME(xp_sign_out(), XP_OK);
    ToRealm();
    SAME(xp_signed_in(&t), XP_OK);
    SAME(t.reserved, 0);
    SAME(Realm(Text({0x07}, "Hexer"), 1), 0x7a);
}

void Game() {
    Fresh("delay=1 seconds=1");
    ToGame();
    SAME(xp_has_player_pages(), 1);
    Bytes a = Recv(XP_CHANNEL_GAME);
    CHECK(a == (Bytes{0xaf, 0x00}));
    for (uint8_t c : {0x00, 0x2b, 0x67, 0x6c, 0x70, 0x71, 0xff}) SAME(Send(XP_CHANNEL_GAME, Bytes(46, c)), XP_E_REFUSED);
    SAME(Send(XP_CHANNEL_GAME, {0x01, 1, 1, 1}), XP_E_ARGUMENT);
    Bytes tMove = {0xec, XP_PAGES_CHANNEL, 0, 13, 0, 2, 0, 1, 0, 0, 0, 9, 0, 0, 0, 0, 0, 0};
    Bytes tOther = tMove, tHello = tMove, tShort = tMove;
    tOther[1] = 1;
    tHello[5] = 1;
    tShort[3] = 12;
    SAME(Send(XP_CHANNEL_GAME, tOther), XP_E_REFUSED);
    SAME(Send(XP_CHANNEL_GAME, tHello), XP_E_REFUSED);
    SAME(Send(XP_CHANNEL_GAME, tShort), XP_E_ARGUMENT);
    SAME(Send(XP_CHANNEL_GAME, tMove), XP_OK);
    // The world goes on alone; every frame before the end is handed out.
    SAME(Ended(XP_CHANNEL_GAME).reason, XP_REASON_GAME_OVER);
    SAME(Send(XP_CHANNEL_GAME, {0x6d, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}), XP_E_ENDED);
    SAME(xp_has_player_pages(), 0);
    for (uint32_t n = Info(XP_CHANNEL_GAME).waiting; n; --n) CHECK(Recv(XP_CHANNEL_GAME).size() <= XP_MAX_GAME_FRAME);
    Recv(XP_CHANNEL_GAME, XP_E_ENDED, 0);
    SAME(Info(XP_CHANNEL_REALM).state, XP_STATE_OPEN);

    Fresh("delay=1 pages=0");
    ToGame();
    SAME(xp_has_player_pages(), 0);
    Fresh("delay=1 pages=refused");
    ToGame();
    SAME(xp_has_player_pages(), 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(520));
    SAME(xp_has_player_pages(), 0);
    SAME(Info(XP_CHANNEL_GAME).state, XP_STATE_OPEN);

    // The game goes on without the chat server.
    Fresh("delay=1 drop_bnet=300:LOST");
    ToGame();
    SAME(Ended(XP_CHANNEL_BNET).reason, XP_REASON_LOST);
    SAME(Info(XP_CHANNEL_REALM).reason, XP_REASON_LOST);
    SAME(Info(XP_CHANNEL_GAME).state, XP_STATE_OPEN);
    SAME(xp_close_channel(XP_CHANNEL_GAME), XP_OK);
    Recv(XP_CHANNEL_GAME, XP_E_STATE, 0);
}

Bytes ModFrame(uint8_t nChannel, const Bytes& aPayload) {
    Bytes a = {0xec, nChannel, 0, (uint8_t)aPayload.size(), 0};
    a.insert(a.end(), aPayload.begin(), aPayload.end());
    return a;
}

// The next frame of one of the optional mods; the world's frames before it are passed over.
Bytes Reply(uint8_t nChannel) {
    for (int i = 0; i < 100; i++) {
        Bytes a = Recv(XP_CHANNEL_GAME);
        if (a.size() >= 5 && a[0] == 0xec && a[1] == nChannel) return Bytes(a.begin() + 5, a.end());
        if (a.empty()) break;
    }
    CHECK(!"no reply");
    return {};
}

void EnterWorld() {
    Bytes aJoin(37, 0);
    aJoin[0] = 0x68;
    SAME(Send(XP_CHANNEL_GAME, aJoin), XP_OK);
    SAME(Send(XP_CHANNEL_GAME, {0x6b}), XP_OK);
}

void Mods() {
    Fresh("delay=1");
    CHECK(!xp_has_dev_menu() && !xp_has_vendor_refresh() && !xp_has_belt_refill());
    ToGame();
    CHECK(!xp_has_dev_menu() && !xp_has_vendor_refresh() && !xp_has_belt_refill());
    for (uint8_t n : {8, 9, 10}) SAME(Send(XP_CHANNEL_GAME, ModFrame(n, n == 9 ? Bytes{1, 1, 0, 0, 0} : Bytes{n == 10 ? uint8_t(2) : uint8_t(5)})), XP_E_REFUSED);

    Fresh("delay=1 dev_menu=1");
    ToGame();
    CHECK(xp_has_dev_menu() && !xp_has_vendor_refresh() && !xp_has_belt_refill());
    SAME(Send(XP_CHANNEL_GAME, ModFrame(10, {2})), XP_E_REFUSED);

    Fresh("delay=1 dev_menu=1 vendor_refresh=1 belt_refill=1");
    ToGame();
    CHECK(xp_has_dev_menu() && xp_has_vendor_refresh() && xp_has_belt_refill());
    for (const Bytes& a : {Bytes{1, 0, 5, 0}, Bytes{2, 7, 0}, Bytes{3, 9}, Bytes{5}, Bytes{6}, Bytes{7, 1, 0}}) {
        SAME(Send(XP_CHANNEL_GAME, ModFrame(8, a)), XP_OK);
        Bytes tBad = a;
        tBad.push_back(0);
        SAME(Send(XP_CHANNEL_GAME, ModFrame(8, tBad)), XP_E_REFUSED);
    }
    for (const Bytes& a : {Bytes{}, Bytes{0}, Bytes{8}, Bytes{4, 0xff, 3, 0, 0, 0, 0}, Bytes{4, 0, 0, 0, 0, 0, 0}, Bytes{4, 0, 4, 0, 0, 0, 0}}) {
        SAME(Send(XP_CHANNEL_GAME, ModFrame(8, a)), XP_E_REFUSED);
    }
    for (const Bytes& a : {Bytes{1, 1, 0, 0}, Bytes{2, 1, 0, 0, 0}}) SAME(Send(XP_CHANNEL_GAME, ModFrame(9, a)), XP_E_REFUSED);
    for (const Bytes& a : {Bytes{1}, Bytes{1, 2}, Bytes{2, 0}, Bytes{3}}) SAME(Send(XP_CHANNEL_GAME, ModFrame(10, a)), XP_E_REFUSED);
    SAME(Send(XP_CHANNEL_GAME, ModFrame(7, {2})), XP_E_REFUSED);

    EnterWorld();
    SAME(Send(XP_CHANNEL_GAME, ModFrame(8, {3, 9})), XP_OK);
    // The requests sent before the world had no answer: the first one is this one.
    CHECK(Reply(8) == (Bytes{0x80, 3, 0, 2, 'o', 'k'}));
    SAME(Send(XP_CHANNEL_GAME, ModFrame(9, {1, 4, 3, 2, 1})), XP_OK);
    CHECK(Reply(9) == (Bytes{2, 0, 4, 3, 2, 1, 12, 0, 1, 0, 0, 0, 0}));
    SAME(Send(XP_CHANNEL_GAME, ModFrame(9, {1, 9, 0, 0, 0})), XP_OK);
    CHECK(Reply(9) == (Bytes{2, 0, 9, 0, 0, 0, 12, 0, 2, 0, 0, 0, 0}));
    for (const auto& [aAsk, nOn] : {std::pair<Bytes, uint8_t>{{2}, 0}, {{1, 1}, 1}, {{2}, 1}, {{1, 0}, 0}, {{2}, 0}}) {
        SAME(Send(XP_CHANNEL_GAME, ModFrame(10, aAsk)), XP_OK);
        CHECK(Reply(10) == (Bytes{0x81, nOn}));
    }

    // A script's change waits for the next game.
    SAME(xp_stub_script("delay=1"), XP_OK);
    CHECK(xp_has_dev_menu());
    SAME(xp_close_channel(XP_CHANNEL_GAME), XP_OK);
    CHECK(!xp_has_dev_menu() && !xp_has_vendor_refresh() && !xp_has_belt_refill());
}

void Tables() {
    constexpr uint32_t kSizes[] = {12, 2, 2, 16, 1, 1, 1, 40, 48, 36};
    const Bytes aRows(200, 1);
    auto Set = [&](uint32_t nKind, uint32_t nRows = 2) { return xp_set_tables(nKind, kSizes[nKind - 1], nRows, aRows.data()); };
    auto Open = [] {
        Join();
        SAME(xp_open_channel(XP_CHANNEL_GAME), XP_OK);
        return Settle(XP_CHANNEL_GAME);
    };
    xp_close();
    SAME(Set(1), XP_E_STATE);
    Fresh("delay=5 strict=1");
    ToRealm();
    for (uint32_t n = 1; n <= 10; ++n) {
        SAME(Open().reason, XP_REASON_INTERNAL);
        SAME(xp_set_tables(n, kSizes[n - 1], 2, nullptr), XP_E_ARGUMENT);
        SAME(xp_set_tables(n, kSizes[n - 1] + 1, 2, aRows.data()), XP_E_ARGUMENT);
        SAME(xp_set_tables(n, kSizes[n - 1] - 1, 2, aRows.data()), XP_E_ARGUMENT);
        SAME(Set(n, 0), XP_E_ARGUMENT);
        SAME(Set(n, XP_MAX_TABLE_ROWS + 1), XP_E_ARGUMENT);
        SAME(Open().reason, XP_REASON_INTERNAL);
        SAME(Set(n), XP_OK);
    }
    SAME(xp_set_tables(0, 1, 1, aRows.data()), XP_E_ARGUMENT);
    SAME(xp_set_tables(11, 1, 1, aRows.data()), XP_E_ARGUMENT);
    SAME(Set(3), XP_OK);
    SAME(Open().state, XP_STATE_OPEN);
    SAME(Set(3), XP_E_STATE);
    xp_close_channel(XP_CHANNEL_GAME);
    SAME(Set(3), XP_OK);

    // A new client starts without them.
    Fresh("delay=5 strict=1");
    ToRealm();
    SAME(Open().reason, XP_REASON_INTERNAL);
}

void NoRealm() {
    xp_close();
    SAME(xp_stub_script("strict=1"), XP_OK);
    xp_config t = Config();
    t.host = "";
    SAME(xp_open(&t), XP_E_NO_REALM);
    const uint8_t aZeros[32] = {};
    t = Config();
    t.trust = aZeros;
    SAME(xp_open(&t), XP_E_NO_REALM);
    SAME(xp_stub_script(""), XP_OK);
    SAME(xp_open(&t), XP_OK);
}

void Queues() {
    Fresh("delay=1 stall=1");
    SAME(SignIn(), XP_OK);
    SAME(Settle(XP_CHANNEL_BNET).state, XP_STATE_OPEN);
    Bytes a(8192, 0);
    a[0] = 0xff, a[1] = 0x0e, a[3] = 0x20;
    for (int i = 0; i < 32; ++i) SAME(Send(XP_CHANNEL_BNET, a), XP_OK);
    SAME(Send(XP_CHANNEL_BNET, a), XP_E_FULL);
    for (int i = 0; i < 512; ++i) SAME(xp_stub_receive(XP_CHANNEL_BNET, a.data(), 8192), XP_OK);
    SAME(Info(XP_CHANNEL_BNET).waiting, 512);
    SAME(xp_stub_receive(XP_CHANNEL_BNET, a.data(), 8192), XP_OK);
    SAME(Info(XP_CHANNEL_BNET).reason, XP_REASON_TOO_SLOW);
    SAME(Recv(XP_CHANNEL_BNET).size(), 8192);
}

void Faults() {
    Fresh("delay=1");
    ToGame();
    SAME(xp_stub_script("delay=1 fault=1"), XP_OK);
    uint32_t nSize;
    uint8_t a[512];
    SAME(xp_recv(XP_CHANNEL_GAME, a, sizeof(a), &nSize, 0), XP_E_INTERNAL);
    for (int n = 0; n < XP_CHANNEL_COUNT; ++n) SAME(Info(n).reason, XP_REASON_INTERNAL);
    Fresh("delay=1");
    ToGame();
}

void Threads() {
    Fresh("delay=1");
    ToRealm();
    // Waits in xp_recv on REALM, tells the result and how long.
    struct Waiter {
        std::atomic<int32_t> nResult{99};
        std::atomic<int64_t> nMs{0};
        std::thread t;
        Waiter() : t([this] {
            auto t0 = Clock::now();
            uint8_t a[XP_MAX_REALM_FRAME];
            uint32_t n;
            int32_t nGot = xp_recv(XP_CHANNEL_REALM, a, sizeof(a), &n, 60000);
            nMs = Ms(t0);
            nResult = nGot;
        }) { std::this_thread::sleep_for(std::chrono::milliseconds(50)); }
        void Want(int32_t n, int64_t nLeast, int64_t nMost) {
            t.join();
            SAME(nResult, n);
            CHECK(nMs >= nLeast && nMs <= nMost);
        }
    };
    {
        Waiter t;
        Recv(XP_CHANNEL_REALM, XP_E_BUSY, 0);
        t.Want(XP_E_EMPTY, 990, 1500);  // never longer than a second
    }
    { Waiter t; SAME(Send(XP_CHANNEL_REALM, {0x12}), XP_OK); t.Want(XP_OK, 0, 500); }
    { Waiter t; SAME(xp_close_channel(XP_CHANNEL_REALM), XP_OK); t.Want(XP_E_STATE, 0, 500); }
    SAME(xp_open_channel(XP_CHANNEL_REALM), XP_OK);
    SAME(Settle(XP_CHANNEL_REALM).state, XP_STATE_OPEN);
    { Waiter t; SAME(xp_sign_out(), XP_OK); t.Want(XP_E_STATE, 0, 500); }
    ToRealm();
    { Waiter t; auto t0 = Clock::now(); SAME(xp_close(), XP_OK); CHECK(Ms(t0) < 3000); t.Want(XP_E_STATE, 0, 500); }
    SAME(xp_close(), XP_OK);

    // Everything at once: nothing hangs, and results are only those of the header.
    std::atomic<bool> bStop{false};
    std::atomic<int> nOdd{0};
    std::vector<std::thread> aThreads;
    for (int i = 0; i < 6; ++i) {
        aThreads.emplace_back([&, i] {
            xp_config tConfig = Config();
            uint8_t a[XP_MAX_BNET_FRAME];
            char sz[256];
            uint32_t n;
            xp_channel_info tInfo = {};
            tInfo.struct_size = sizeof(tInfo);
            for (int k = i; !bStop; ++k) {
                int32_t r = 0;
                switch (k % 11) {
                case 0: r = xp_open(&tConfig); break;
                case 1: r = SignIn(); break;
                case 2: r = Create(); break;
                case 3: r = xp_open_channel(XP_CHANNEL_REALM); break;
                case 4: r = xp_recv(k % 3, a, sizeof(a), &n, k % 5); break;
                case 5: a[0] = 0x12; r = xp_send(XP_CHANNEL_REALM, a, 1); break;
                case 6: r = xp_get_channel(k % 3, &tInfo); break;
                case 7: r = xp_next_log(sz, sizeof(sz), &n); break;
                case 8: r = xp_open_channel(XP_CHANNEL_GAME); break;
                case 9: r = k % 5 ? xp_close_channel(k % 3) : 0; break;
                case 10: r = k % 7 ? 0 : k % 2 ? xp_close() : xp_sign_out(); break;
                }
                if (r > 0 || r < XP_E_ABI || r == XP_E_INTERNAL || r == XP_E_ARGUMENT) ++nOdd;
            }
        });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    bStop = true;
    for (auto& t : aThreads) t.join();
    SAME(nOdd, 0);
    SAME(xp_close(), XP_OK);
}

void Logs() {
    xp_close();
    char sz[256];
    uint32_t n;
    while (xp_next_log(sz, sizeof(sz), &n) == XP_OK) {}
    Fresh("delay=1");
    SAME(SignIn("Tester", "SECRET-1234"), XP_OK);
    Settle(XP_CHANNEL_BNET);
    SAME(xp_sign_out(), XP_OK);
    SAME(Create("Tester", "SECRET-1234"), XP_OK);
    Settle(XP_CHANNEL_BNET);
    xp_close();
    SAME(xp_next_log(sz, 4, &n), XP_E_SPACE);
    CHECK(n > 4);
    const uint32_t nFirst = n;
    SAME(xp_next_log(sz, nFirst, &n), XP_E_SPACE);
    SAME(xp_next_log(sz, nFirst + 1, &n), XP_OK);
    int nLines = 1;
    while (xp_next_log(sz, sizeof(sz), &n) == XP_OK) {
        ++nLines;
        CHECK(strlen(sz) == n && !strstr(sz, "SECRET"));
    }
    CHECK(nLines >= 3);
    SAME(xp_next_log(sz, sizeof(sz), &n), XP_E_EMPTY);
}

}  // namespace

int main(int argc, char** argv) {
    struct { const char* sz; void (*fn)(); } aTests[] = {
        {"arguments", Arguments}, {"logins", Logins}, {"reasons", Reasons}, {"chat", Chat}, {"heroes", Heroes},
        {"warlock", Warlock}, {"game", Game}, {"mods", Mods}, {"tables", Tables}, {"no realm", NoRealm}, {"queues", Queues}, {"faults", Faults}, {"threads", Threads}, {"logs", Logs},
    };
    std::filesystem::path tFolder = std::filesystem::temp_directory_path() /
        ("xplay-stub-test-" + std::to_string(Clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(tFolder);
    g_sFolder = tFolder.u8string();
    SetClass7(false);  // every other test runs locked
    for (auto& t : aTests) {
        if (argc > 1 && strcmp(argv[1], t.sz)) continue;
        const int nBefore = g_nFailed;
        t.fn();
        printf("%s %s\n", g_nFailed == nBefore ? "ok    " : "FAILED", t.sz);
    }
    xp_close();
    std::filesystem::remove_all(tFolder);
    printf("%d checks, %d failed\n", g_nChecks, g_nFailed);
    return g_nFailed || !g_nChecks;
}
