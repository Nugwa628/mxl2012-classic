// SPDX-License-Identifier: AGPL-3.0-or-later
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "Source/D2Client/Game/HostMessages.h"
#include "Source/D2Client/Game/SCmd.h"
#include "Source/D2Client/UI/Text.h"
#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2RoomStrc.h"
#include "Source/D2Common/D2UnitStrc.h"
#include "Source/D2Common/DataTbls/MonsterTbls.h"
#include "Source/D2Common/DataTbls/MonsterTbls.inline.h"
#include "Source/D2Common/DataTbls/ObjectTbls.h"
#include "Source/D2Common/Items/Items.h"
#include "Source/D2Common/Unit.h"
#include "Source/D2Common/Units/Units.h"
#include "Source/D2Net/Src/RealmLink.h"
#include "Source/Fog/Memory.h"

extern "C" void __real__ZN8D2Client2UI4Text24HandleEventMessagePacketEP19D2SCmdSystemMsgStrc(D2SCmdSystemMsgStrc* p);

namespace {

using Bytes = std::vector<uint8_t>;
namespace HostMessages = D2Client::GAME::HostMessages;

int g_nFailures = 0;
std::u16string g_sPrinted;
Bytes g_aEventSeen;
std::string g_sNewName;
int g_nLinked = 0;
int g_nUnlinked = 0;

void Check(bool bOk, const std::string& sWhat) {
    if (!bOk) {
        ++g_nFailures;
        fprintf(stderr, "FAIL: %s\n", sWhat.c_str());
    }
}

// A copy that ends where the message ends, so that a checker sees each byte read past it.
template <class T>
class Exact {
public:
    explicit Exact(const std::vector<T>& a) : m_p((T*)malloc(a.size() * sizeof(T))) { memcpy(m_p, a.data(), a.size() * sizeof(T)); }
    ~Exact() { free(m_p); }
    Exact(const Exact&) = delete;
    Exact& operator=(const Exact&) = delete;
    T* Get() { return m_p; }

private:
    T* m_p;
};

Bytes Event(uint8_t nType, size_t nName1, size_t nName2) {
    Bytes a(40);
    a[0] = 0x5A;
    a[1] = nType;
    a[2] = 1;
    memset(a.data() + 8, 'A', nName1);
    memset(a.data() + 24, 'B', nName2);
    return a;
}

// The place behind the name holds no zero either.
Bytes NewPlayer(size_t nLetters) {
    Bytes a(26);
    a[0] = 0x59;
    a[1] = 2;
    memset(a.data() + 6, 'A', nLetters);
    a[22] = a[24] = 0x88;
    a[23] = a[25] = 0x13;
    return a;
}

Bytes Body(uint8_t nAssign) { return {0x8E, nAssign, 7, 0, 0, 0, 9, 0, 0, 0}; }

void AsForeignHost() {
    D2Net::SRC::RealmLink::SetActive(true);
    D2Common::ITEMS::Items::sgptDataTable = &D2Common::DATATBLS::MonsterTbls::sgtDataTable;
}

void EventNamesInTheEngine() {
    AsForeignHost();
    D2Common::DATATBLS::ObjectTbls::nTxtObjectsSize = 1;
    D2Common::DATATBLS::ObjectTbls::sgpTxtObjects = (D2ObjectsTxt*)calloc(1, sizeof(D2ObjectsTxt));
    for (uint8_t nType = 0; nType < 18; nType++) {
        for (const auto& [n1, n2] : {std::pair{16, 16}, {16, 0}, {15, 16}, {0, 16}}) {
            for (uint8_t nKiller = 0; nKiller < 3; nKiller++) {
                Bytes a = Event(nType, n1, n2);
                a[7] = nKiller;
                Exact<uint8_t> t(a);
                __real__ZN8D2Client2UI4Text24HandleEventMessagePacketEP19D2SCmdSystemMsgStrc((D2SCmdSystemMsgStrc*)t.Get());
            }
        }
    }
    const std::u16string sName1(15, u'A'), sName2(15, u'B');
    Exact<uint8_t> tLeft(Event(8, 16, 16));
    __real__ZN8D2Client2UI4Text24HandleEventMessagePacketEP19D2SCmdSystemMsgStrc((D2SCmdSystemMsgStrc*)tLeft.Get());
    Check(g_sPrinted == sName1 + u"x", "a name without an end is cut to 15 letters");
    Exact<uint8_t> tJoined(Event(2, 16, 16));
    __real__ZN8D2Client2UI4Text24HandleEventMessagePacketEP19D2SCmdSystemMsgStrc((D2SCmdSystemMsgStrc*)tJoined.Get());
    Check(g_sPrinted == sName1 + u"|" + sName2, "so is the second name");
    Exact<uint8_t> tHonest(Event(2, 4, 15));
    __real__ZN8D2Client2UI4Text24HandleEventMessagePacketEP19D2SCmdSystemMsgStrc((D2SCmdSystemMsgStrc*)tHonest.Get());
    Check(g_sPrinted == u"AAAA|" + sName2, "honest names stay whole");
}

void EventNamesInTheHandler() {
    Exact<uint8_t> t(Event(8, 16, 16));
    D2Client::GAME::SCmd::SCmdEventMessage((char*)t.Get());
    Check(g_aEventSeen.size() == 40 && g_aEventSeen[23] == 0 && g_aEventSeen[39] == 0, "SCmd.cpp hands on names that end");
    Check(g_aEventSeen.size() == 40 && g_aEventSeen[22] == 'A' && g_aEventSeen[38] == 'B', "and takes nothing else from them");
}

void Judge(const Bytes& a, const char* szRule, const std::string& sWhat) {
    HostMessages::Reset();
    Exact<uint8_t> t(a);
    const bool bTaken = HostMessages::Accepts(t.Get());
    const char* szBy = HostMessages::StoppedBy();
    Check(bTaken == !szRule, sWhat + (szRule ? " has to be refused" : " has to pass"));
    Check(szRule ? szBy && !strcmp(szBy, szRule) : !szBy, sWhat + ", rule " + (szBy ? szBy : "none"));
}

void EventNamesInHostMessages() {
    AsForeignHost();
    Judge(Event(2, 0, 0), nullptr, "0x5A without names");
    Judge(Event(2, 15, 15), nullptr, "0x5A with the longest names");
    Judge(Event(2, 16, 15), "scmd.text", "0x5A with no end of the first name");
    Judge(Event(2, 15, 16), "scmd.text", "0x5A with no end of the second name");
    Judge(Event(12, 16, 16), "scmd.text", "0x5A of a type that prints nothing, with no end");
}

void PlayerNamesInTheEngine() {
    AsForeignHost();
    D2UnitStrc tUnit = {};
    tUnit.eUnitType = UNIT_PLAYER;
    D2Common::Units::AllocPlayerData(&tUnit);
    D2UnitDataPlayerStrc* pData = tUnit.pUnitData.pUnitDataPlayer;
    const D2UnitDataPlayerStrc tBefore = *pData;
    Bytes aName(NewPlayer(16));
    aName.push_back(0);
    Exact<uint8_t> t(aName);
    D2Common::Units::SetNameInPlayerData(&tUnit, (char*)t.Get() + 6);
    const bool bWhole = !memcmp((const char*)pData + sizeof(pData->szCharName), (const char*)&tBefore + sizeof(pData->szCharName), sizeof(tBefore) - sizeof(pData->szCharName));
    Check(bWhole, "a name without an end leaves the quest records alone");
    Check(strnlen(pData->szCharName, sizeof(pData->szCharName)) == 15, "and is cut to 15 letters");
    D2Common::Units::SetNameInPlayerData(&tUnit, (char*)"BBBBBBBBBBBBBBB");
    Check(!strcmp(pData->szCharName, "BBBBBBBBBBBBBBB"), "the longest honest name stays whole");
    D2Common::Units::FreePlayerData(nullptr, &tUnit);
}

void PlayerNamesInTheHandler() {
    Exact<uint8_t> t(NewPlayer(16));
    D2Client::GAME::SCmd::SCmdNewPlayerUnit((char*)t.Get());
    Check(g_sNewName == std::string(15, 'A'), "SCmd.cpp hands on a name that ends");
    Exact<uint8_t> tHonest(NewPlayer(15));
    D2Client::GAME::SCmd::SCmdNewPlayerUnit((char*)tHonest.Get());
    Check(g_sNewName == std::string(15, 'A'), "and the longest honest one whole");
}

void PlayerNamesInHostMessages() {
    AsForeignHost();
    D2Common::DATATBLS::MonsterTbls::sgtDataTable.nTxtCharStatsSize = 7;
    const auto Nowhere = [](size_t nLetters) {
        Bytes a = NewPlayer(nLetters);
        memset(a.data() + 22, 0, 4);
        return a;
    };
    Judge(Nowhere(0), nullptr, "0x59 without a name");
    Judge(Nowhere(15), nullptr, "0x59 with the longest name");
    Judge(Nowhere(16), "scmd.text", "0x59 with no end of the name");
}

std::vector<std::u16string> Lines(const std::u16string& s, int* pnCount, uint16_t* pnRate) {
    std::vector<uint16_t> a(s.begin(), s.end());
    a.push_back(0);
    Exact<uint16_t> t(a);
    std::vector<std::u16string> aLines;
    for (D2TextLineStrc* p = D2Client::UI::Text::ParseMultilineString(t.Get(), pnCount, pnRate); p; p = p->pNext) {
        aLines.emplace_back((const char16_t*)p->wszLine);
    }
    return aLines;
}

void TextLines() {
    const std::u16string s99(99, u'a'), s100(100, u'b');
    const struct {
        std::u16string sText;
        std::vector<std::u16string> aLines;
        uint16_t nRate;
    } aCases[] = {
        {u"", {}, 0},
        {u"7", {u""}, 7},
        {u"7\n", {u""}, 7},
        {u"7\nhello", {u"hello"}, 7},
        {u"7\nhello\n", {u"hello"}, 7},
        {u"7\none\n\ntwo", {u"one", u"", u"two"}, 7},
        {u"7\n" + s99, {s99}, 7},
        {u"7\n" + s100, {s100}, 7},
        {u"7\n" + s100 + s99, {s100, s99}, 7},
        {std::u16string(98, u'0') + u"12" + u"3", {u"3"}, 1},
        {u"\u00e9", {u""}, 8},
    };
    for (const auto& c : aCases) {
        int nCount = -1;
        uint16_t nRate = 0;
        const auto aLines = Lines(c.sText, &nCount, &nRate);
        const std::string sWhat = "a text of " + std::to_string(c.sText.size());
        Check(aLines == c.aLines, sWhat + ": its lines");
        Check(nCount == (int)c.aLines.size(), sWhat + ": their number");
        Check(nRate == c.nRate, sWhat + ": its pace is " + std::to_string(nRate));
    }
}

void MonsterFlags() {
    namespace MonsterTbls = D2Common::DATATBLS::MonsterTbls;
    auto& t = MonsterTbls::sgtDataTable;
    D2Common::ITEMS::Items::sgptDataTable = &t;
    auto* pMonster = (D2MonStatsTxt*)calloc(1, sizeof(D2MonStatsTxt));
    auto* pLooks = (D2MonStats2Txt*)calloc(1, sizeof(D2MonStats2Txt));
    t.pTxtMonStats = pMonster;
    t.nTxtMonStatsSize = 1;
    t.pTxtMonStatsEx = pLooks;
    t.nTxtMonStatsExSize = 1;
    const auto Flag = [](uint32_t nBit) { return MonsterTbls::MonStatsMonStats2GetFlagsByBitOffset(0, nBit); };
    for (uint32_t nBit = 0; nBit <= TXTMonStats2Field0x04DWORD_ns::unflatDead; nBit++) {
        memset(pLooks, 0, sizeof(*pLooks));
        pLooks->aFlagBytes[nBit >> 3] = (uint8_t)(1u << (nBit & 7));
        for (uint32_t nAsked = 0; nAsked <= TXTMonStats2Field0x04DWORD_ns::unflatDead; nAsked++) {
            Check((Flag(nAsked) != 0) == (nAsked == nBit), "flag " + std::to_string(nAsked) + " with only " + std::to_string(nBit) + " set");
        }
    }
    memset(pLooks, 0, sizeof(*pLooks));
    pLooks->corpseSel = 1;
    Check(Flag(TXTMonStats2Field0x04DWORD_ns::corpseSel) == 0x80, "corpseSel by its name");
    pLooks->revive = 1;
    Check(Flag(TXTMonStats2Field0x04DWORD_ns::revive) == 1, "revive by its name");
    memset(pLooks, 0xFF, sizeof(*pLooks));
    const uint32_t nEnd = (uint32_t)(sizeof(D2MonStats2Txt) - offsetof(D2MonStats2Txt, aFlagBytes)) * 8;
    Check(Flag(nEnd - 1) != 0, "the last bit of the row");
    for (uint32_t nBit : {nEnd, nEnd + 7, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFDFu}) {
        Check(Flag(nBit) == 0, "no flag " + std::to_string(nBit) + " outside the row");
    }
    Check(MonsterTbls::MonStatsMonStats2GetFlagsByBitOffset(1, 0) == 0, "no flag of a monster that is not there");
}

void BodiesInTheHandler() {
    for (int nAssign : {0, 1, 2, 0x80, 0xFF}) {
        g_nLinked = g_nUnlinked = 0;
        Exact<uint8_t> t(Body((uint8_t)nAssign));
        D2Client::GAME::SCmd::SCmdLinkDeadBody((D2SCmdLinkDeadBodyStrc*)t.Get());
        Check(g_nLinked == (nAssign != 0) && g_nUnlinked == (nAssign == 0), "0x8E with " + std::to_string(nAssign));
    }
}

void BodiesInHostMessages() {
    AsForeignHost();
    Judge(Body(0), nullptr, "0x8E that takes a body away");
    Judge(Body(1), nullptr, "0x8E that adds a body");
    for (int nAssign : {2, 0x80, 0xFF}) {
        Judge(Body((uint8_t)nAssign), "scmd.bodies", "0x8E with " + std::to_string(nAssign));
    }
}

void UnitsInRooms() {
    auto* pRoom = (D2RoomStrc*)calloc(1, sizeof(D2RoomStrc));
    auto* pFirst = (D2UnitStrc*)calloc(1, sizeof(D2UnitStrc));
    auto* pSecond = (D2UnitStrc*)calloc(1, sizeof(D2UnitStrc));
    auto* pAway = (D2UnitStrc*)calloc(1, sizeof(D2UnitStrc));
    const auto Inside = [pRoom](D2UnitStrc* p) { return D2Common::Unit::DrlgRoomIsUnitInRoom(pRoom, p); };
    Check(D2Common::Unit::DrlgRoomIsUnitInRoom(nullptr, pAway) == 0, "no room");
    Check(Inside(pAway) == 0, "an empty room");
    pRoom->pUnitList = pFirst;
    pFirst->pRoomNext = pSecond;
    Check(Inside(pFirst) == 1, "the first of a room");
    Check(Inside(pSecond) == 1, "the last of a room");
    Check(Inside(pAway) == 0, "a unit that is elsewhere");
}

struct Case {
    const char* szName;
    void (*pfn)();
};
const Case kCases[] = {
    {"F20 event names in Text.cpp", EventNamesInTheEngine},
    {"F20 event names in SCmd.cpp", EventNamesInTheHandler},
    {"F20 event names in HostMessages.cpp", EventNamesInHostMessages},
    {"F21 text lines", TextLines},
    {"F22a monster flags", MonsterFlags},
    {"F22b bodies in SCmd.cpp", BodiesInTheHandler},
    {"F22b bodies in HostMessages.cpp", BodiesInHostMessages},
    {"F22c units in rooms", UnitsInRooms},
    {"F24 player names in Units.cpp", PlayerNamesInTheEngine},
    {"F24 player names in SCmd.cpp", PlayerNamesInTheHandler},
    {"F24 player names in HostMessages.cpp", PlayerNamesInHostMessages},
};

// Each in a process of its own: a checker ends it at the first bad read, and any report counts, also one that goes on.
bool Passes(const Case& t) {
    FILE* pLog = tmpfile();
    if (!pLog) {
        perror("tmpfile");
        return false;
    }
    fflush(nullptr);
    const pid_t nChild = fork();
    if (nChild == 0) {
        dup2(fileno(pLog), STDERR_FILENO);
        signal(SIGALRM, [](int) { raise(SIGSEGV); });  // a case that hangs says where
        alarm(20);
        Fog::Memory::InitMemoryManagers(nullptr);
        t.pfn();
        fflush(nullptr);
        _exit(g_nFailures ? 1 : 0);
    }
    int nStatus = -1;
    const bool bWaited = nChild > 0 && waitpid(nChild, &nStatus, 0) == nChild;
    std::string sLog;
    char sz[4096];
    rewind(pLog);
    while (const size_t n = fread(sz, 1, sizeof(sz), pLog)) {
        sLog.append(sz, n);
    }
    fclose(pLog);
    const bool bReported = sLog.find("runtime error:") != std::string::npos || sLog.find("Sanitizer") != std::string::npos;
    const bool bOk = bWaited && WIFEXITED(nStatus) && WEXITSTATUS(nStatus) == 0 && !bReported;
    fprintf(stderr, "[%s] %s\n%s", bOk ? "PASS" : "FAIL", t.szName, bOk ? "" : sLog.c_str());
    return bOk;
}

}  // namespace

extern "C" {
void __wrap_D2CRASH_ReportHalt(int nLine, void*) {
    fprintf(stderr, "FAIL: the engine halts at line %d\n", nLine);
    _exit(3);
}
uint16_t* __wrap__ZN6D2Lang8StrTable8strtable15GetLocaleStringEt(uint16_t nId) {
    static uint16_t s_wszPlain[] = {'x', 0};
    static uint16_t s_wszTwo[] = {'%', 's', '|', '%', 's', 0};
    return nId == 0xe3b ? s_wszTwo : s_wszPlain;
}
int32_t __wrap__ZN5D2Win3Src9D2WinFont9DrawText0EPt(uint16_t*) { return 8; }
int32_t __wrap__ZN5D2Win3Src9D2WinFont20SetAndReturnLastFontEi(int32_t) { return 0; }
int32_t __wrap__ZN5D2Win3Src9D2WinFont20GetStringPixelWidthNEPti(uint16_t*, int32_t) { return 8; }
D2TextLineStrc* __wrap__ZN5D2Win3Src9D2WinFont14WordWrapStringEPtPii(uint16_t* wsz, int* pnLines, int32_t) {
    g_sPrinted = (const char16_t*)wsz;
    auto* p = (D2TextLineStrc*)Fog::Memory::AllocClientMemory(sizeof(D2TextLineStrc), (char*)__FILE__, __LINE__, 0);
    p->wszLine = (uint16_t*)Fog::Memory::AllocClientMemory((g_sPrinted.size() + 1) * sizeof(uint16_t), (char*)__FILE__, __LINE__, 0);
    memcpy(p->wszLine, wsz, (g_sPrinted.size() + 1) * sizeof(uint16_t));
    p->pNext = nullptr;
    *pnLines = 1;
    return p;
}
void __wrap__ZN8D2Client2UI4Text24HandleEventMessagePacketEP19D2SCmdSystemMsgStrc(D2SCmdSystemMsgStrc* p) {
    g_aEventSeen.assign((const uint8_t*)p, (const uint8_t*)p + 40);
}
D2UnitStrc* __wrap__ZN8D2Client4UNIT5CUnit12CreatePlayerEiiiiPc(int32_t, int32_t, int32_t, int32_t, char* szName) {
    g_sNewName.assign(szName, strnlen(szName, 20));
    return nullptr;
}
void __wrap__ZN8D2Client4GAME6Roster16AllocRosterOtherEii(int32_t nOwner, int32_t nBody) { g_nLinked += nOwner == 7 && nBody == 9; }
void __wrap__ZN8D2Client4GAME6Roster19FreeAllRosterPlayerEii(int32_t nOwner, int32_t nBody) { g_nUnlinked += nOwner == 7 && nBody == 9; }
}

int main() {
    int nFailed = 0;
    for (const Case& t : kCases) {
        nFailed += !Passes(t);
    }
    fprintf(stderr, "d2_realm_e2e_play_secfixes_test: %zu cases, %d failed\n", std::size(kCases), nFailed);
    return nFailed ? 1 : 0;
}
