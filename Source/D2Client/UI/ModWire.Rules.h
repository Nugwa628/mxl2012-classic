// SPDX-License-Identifier: AGPL-3.0-or-later
// Wire formats of the dev-menu, vendor-refresh, belt-refill and stash-send mods, little endian, as d2-mod's builtin_wire has them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace D2Client::UI::ModWire {

struct Frame {
    uint8_t aData[8] = {};
    int nLen = 0;
};

inline void Put16(uint8_t* p, uint16_t n) {
    p[0] = static_cast<uint8_t>(n);
    p[1] = static_cast<uint8_t>(n >> 8);
}

inline void Put32(uint8_t* p, uint32_t n) {
    Put16(p, static_cast<uint16_t>(n));
    Put16(p + 2, static_cast<uint16_t>(n >> 16));
}

inline uint16_t Get16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

inline uint32_t Get32(const uint8_t* p) { return Get16(p) | (static_cast<uint32_t>(Get16(p + 2)) << 16); }

// ---- dev menu ----

constexpr uint8_t kOpSpawn = 0x01;
constexpr uint8_t kOpTravel = 0x02;
constexpr uint8_t kOpSetLevel = 0x03;
constexpr uint8_t kOpUnlockWaypoints = 0x05;
constexpr uint8_t kOpCompleteQuests = 0x06;
constexpr uint8_t kOpTravelUber = 0x07;
constexpr uint8_t kOpReply = 0x80;
constexpr int kMaxDevPayload = 224;
constexpr int kMaxMessage = 200;

enum class SpawnKind : uint8_t { Item = 0, Kit = 1 };

inline Frame EncodeIndexed(uint8_t nOp, uint16_t nIndex) {
    Frame t;
    t.aData[0] = nOp;
    Put16(t.aData + 1, nIndex);
    t.nLen = 3;
    return t;
}

inline Frame EncodeSpawn(SpawnKind eKind, uint16_t nIndex) {
    Frame t;
    t.aData[0] = kOpSpawn;
    t.aData[1] = static_cast<uint8_t>(eKind);
    Put16(t.aData + 2, nIndex);
    t.nLen = 4;
    return t;
}

inline Frame EncodeTravel(uint16_t nLevel) { return EncodeIndexed(kOpTravel, nLevel); }
inline Frame EncodeTravelUber(uint16_t nIndex) { return EncodeIndexed(kOpTravelUber, nIndex); }

inline Frame EncodeSetLevel(uint8_t nTarget) {
    Frame t;
    t.aData[0] = kOpSetLevel;
    t.aData[1] = nTarget;
    t.nLen = 2;
    return t;
}

inline Frame EncodeOp(uint8_t nOp) {
    Frame t;
    t.aData[0] = nOp;
    t.nLen = 1;
    return t;
}

inline Frame EncodeUnlockWaypoints() { return EncodeOp(kOpUnlockWaypoints); }
inline Frame EncodeCompleteQuests() { return EncodeOp(kOpCompleteQuests); }

struct DevReply {
    uint8_t nOp = 0;
    uint8_t nStatus = 0;
    std::string sMessage;
};

inline bool DecodeDevReply(const uint8_t* p, int n, DevReply* pOut) {
    if (!p || n < 4 || n > kMaxDevPayload || p[0] != kOpReply || p[3] > kMaxMessage || 4 + p[3] != n) {
        return false;
    }
    pOut->nOp = p[1];
    pOut->nStatus = p[2];
    pOut->sMessage.assign(reinterpret_cast<const char*>(p + 4), p[3]);
    return true;
}

inline const char* DevStatusLabel(uint8_t nStatus) {
    static const char* const aLabels[] = {"Done",          "Unsupported",    "Refused",   "Not host", "Rate limited",
                                          "Malformed",     "Bad target",     "Server has no catalog", "Denied",   "Unknown request"};
    return nStatus < sizeof(aLabels) / sizeof(aLabels[0]) ? aLabels[nStatus] : "Failed";
}

inline std::string DevReplyText(const DevReply& t) {
    std::string s = DevStatusLabel(t.nStatus);
    if (!t.sMessage.empty()) {
        s += ": " + t.sMessage;
    }
    return s;
}

// ---- vendor refresh ----

constexpr uint8_t kOpRerollRequest = 0x01;
constexpr uint8_t kOpRerollReply = 0x02;
constexpr int kRerollHeader = 13;
constexpr uint8_t kRerollOk = 0;
constexpr uint8_t kRerollRateLimited = 5;
constexpr uint32_t kVendorRefreshCooldownMs = 2000;

inline Frame EncodeVendorRefreshRequest(uint32_t nNpcGuid) {
    Frame t;
    t.aData[0] = kOpRerollRequest;
    Put32(t.aData + 1, nNpcGuid);
    t.nLen = 5;
    return t;
}

struct RerollReply {
    uint8_t nStatus = 0;
    uint32_t nNpcGuid = 0;
    uint16_t nItemCount = 0;
    uint32_t nGeneration = 0;
    std::string sMessage;
};

inline bool DecodeVendorRefreshReply(const uint8_t* p, int n, RerollReply* pOut) {
    if (!p || n < kRerollHeader || p[0] != kOpRerollReply || p[12] > kMaxMessage || kRerollHeader + p[12] != n) {
        return false;
    }
    pOut->nStatus = p[1];
    pOut->nNpcGuid = Get32(p + 2);
    pOut->nItemCount = Get16(p + 6);
    pOut->nGeneration = Get32(p + 8);
    pOut->sMessage.assign(reinterpret_cast<const char*>(p + kRerollHeader), p[12]);
    return true;
}

inline const char* RerollStatusLabel(uint8_t nStatus) {
    static const char* const aLabels[] = {"Refreshed", "Unsupported", "Unknown vendor", "Invalid request", "Denied", "Please wait"};
    return nStatus < sizeof(aLabels) / sizeof(aLabels[0]) ? aLabels[nStatus] : "Failed";
}

inline std::string RerollFailureText(const RerollReply& t) {
    std::string s = std::string("Vendor refresh: ") + RerollStatusLabel(t.nStatus);
    if (!t.sMessage.empty()) {
        s += " - " + t.sMessage;
    }
    return s;
}

// A click starts the cooldown; the elapsed time wraps like GetTickCount.
struct Cooldown {
    bool bArmed = false;
    uint32_t nStartMs = 0;

    void Arm(uint32_t nNowMs) {
        bArmed = true;
        nStartMs = nNowMs;
    }

    uint32_t RemainingMs(uint32_t nNowMs) const {
        const uint32_t nElapsed = nNowMs - nStartMs;
        return bArmed && nElapsed < kVendorRefreshCooldownMs ? kVendorRefreshCooldownMs - nElapsed : 0;
    }
};

// ---- belt refill ----

constexpr uint8_t kOpBeltSet = 0x01;
constexpr uint8_t kOpBeltQuery = 0x02;
constexpr uint8_t kOpBeltStatus = 0x81;
constexpr uint32_t kBeltResendMs = 1000;

inline Frame EncodeBeltSet(bool bOn) {
    Frame t;
    t.aData[0] = kOpBeltSet;
    t.aData[1] = bOn ? 1 : 0;
    t.nLen = 2;
    return t;
}

inline Frame EncodeBeltQuery() { return EncodeOp(kOpBeltQuery); }

inline bool DecodeBeltStatus(const uint8_t* p, int n, bool* pbOn) {
    if (!p || n != 2 || p[0] != kOpBeltStatus || p[1] > 1) {
        return false;
    }
    *pbOn = p[1] == 1;
    return true;
}

// Asks once per game, then repeats OP_SET at most once a second until the server's status matches the wish.
struct BeltSync {
    bool bQueried = false;
    bool bServerKnown = false;
    bool bServerOn = false;
    bool bSetSent = false;
    uint32_t nQueryMs = 0;
    uint32_t nSetMs = 0;

    void Reset() { *this = BeltSync{}; }

    void OnStatus(bool bOn) {
        bServerKnown = true;
        bServerOn = bOn;
    }

    bool Step(bool bWanted, uint32_t nNowMs, Frame* pOut) {
        if (!bQueried) {
            bQueried = true;
            nQueryMs = nNowMs;
            *pOut = EncodeBeltQuery();
            return true;
        }
        if (!bServerKnown && nNowMs - nQueryMs < kBeltResendMs) {
            return false;
        }
        const bool bDiffers = bServerKnown ? bWanted != bServerOn : bWanted;
        if (!bDiffers || (bSetSent && nNowMs - nSetMs < kBeltResendMs)) {
            return false;
        }
        bSetSent = true;
        nSetMs = nNowMs;
        *pOut = EncodeBeltSet(bWanted);
        return true;
    }
};

// ---- stash send ----

constexpr uint8_t kOpStashSendRequest = 0x01;
constexpr uint8_t kOpStashSendReply = 0x02;
constexpr int kStashSendReplyHeader = 8;
constexpr int kMaxStashSendPayload = 224;
constexpr uint8_t kStashSendSent = 0;
constexpr uint8_t kStashSendPages = 5;
constexpr uint8_t kStashSendMaterials = 255;

inline bool IsStashSendTab(uint8_t nTab) { return nTab < kStashSendPages || nTab == kStashSendMaterials; }

inline Frame EncodeStashSendRequest(uint32_t nItemGuid, uint8_t nTab) {
    Frame t;
    t.aData[0] = kOpStashSendRequest;
    Put32(t.aData + 1, nItemGuid);
    t.aData[5] = nTab;
    t.nLen = 6;
    return t;
}

struct StashSendReply {
    uint8_t nStatus = 0;
    uint32_t nItemGuid = 0;
    uint8_t nTab = 0;
    std::string sMessage;
};

inline bool DecodeStashSendReply(const uint8_t* p, int n, StashSendReply* pOut) {
    if (!p || n < kStashSendReplyHeader || n > kMaxStashSendPayload || p[0] != kOpStashSendReply || kStashSendReplyHeader + p[7] != n) {
        return false;
    }
    pOut->nStatus = p[1];
    pOut->nItemGuid = Get32(p + 2);
    pOut->nTab = p[6];
    pOut->sMessage.assign(reinterpret_cast<const char*>(p + kStashSendReplyHeader), p[7]);
    return true;
}

}  // namespace D2Client::UI::ModWire
