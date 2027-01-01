// Zero-dependency advanced.json loot filter engine matching D2R advanced.rs semantics.
#include "Source/D2Client/Input/AdvancedLootFilter.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include <limits>

#include "Source/D2Client/Input/MedianAdvancedJson.h"

namespace D2Client::Input {

namespace {

bool AsciiEqIgnoreCase(const char* szA, const char* szB) {
    if (!szA || !szB) {
        return false;
    }
    while (*szA && *szB) {
        if (tolower(static_cast<unsigned char>(*szA)) != tolower(static_cast<unsigned char>(*szB))) {
            return false;
        }
        ++szA;
        ++szB;
    }
    return *szA == '\0' && *szB == '\0';
}

bool AsciiEqIgnoreCase(const std::string& sA, const std::string& sB) {
    if (sA.size() != sB.size()) {
        return false;
    }
    for (size_t i = 0; i < sA.size(); ++i) {
        if (tolower(static_cast<unsigned char>(sA[i])) != tolower(static_cast<unsigned char>(sB[i]))) {
            return false;
        }
    }
    return true;
}

bool IsAsciiSpace(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool IsBlankText(const std::string& s) {
    for (unsigned char c : s) {
        if (!IsAsciiSpace(c)) {
            return false;
        }
    }
    return true;
}

bool CheckText(const std::string& s, std::string* psError) {
    if (s.size() > kAdvancedMaxText || IsBlankText(s)) {
        if (psError) {
            *psError = "expected nonblank single-line text up to 512 bytes";
        }
        return false;
    }
    for (unsigned char c : s) {
        if (c < 0x20 || c == 0x7F) {
            if (psError) {
                *psError = "expected nonblank single-line text up to 512 bytes";
            }
            return false;
        }
    }
    return true;
}

bool ValidateSoundSpec(const std::string& sKey, std::string* psError) {
    if (!CheckText(sKey, psError)) {
        return false;
    }
    if (sKey[0] == '.' || sKey.find("..") != std::string::npos || sKey.find('/') != std::string::npos ||
        sKey.find('\\') != std::string::npos || sKey.find(':') != std::string::npos) {
        if (psError) {
            *psError = "invalid sound key";
        }
        return false;
    }
    size_t nDot = sKey.find('.');
    std::string sStem = nDot == std::string::npos ? sKey : sKey.substr(0, nDot);
    static constexpr const char* kReserved[] = {"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "LPT1", "LPT2", "LPT3"};
    for (const char* szRes : kReserved) {
        if (AsciiEqIgnoreCase(sStem.c_str(), szRes)) {
            if (psError) {
                *psError = "invalid sound key";
            }
            return false;
        }
    }
    return true;
}

struct ColorEntry {
    const char* szName;
    const char* szCode;
    int nIndex;
};

constexpr ColorEntry kColorTable[] = {
    {"white", "\xC3\xBF" "c0", 0},
    {"red", "\xC3\xBF" "c1", 1},
    {"green", "\xC3\xBF" "c2", 2},
    {"blue", "\xC3\xBF" "c3", 3},
    {"gold", "\xC3\xBF" "c4", 4},
    {"gray", "\xC3\xBF" "c5", 5},
    {"grey", "\xC3\xBF" "c5", 5},
    {"black", "\xC3\xBF" "c6", 6},
    {"tan", "\xC3\xBF" "c7", 7},
    {"orange", "\xC3\xBF" "c8", 8},
    {"yellow", "\xC3\xBF" "c9", 9},
    {"darkgreen", "\xC3\xBF" "c:", 10},
    {"dark green", "\xC3\xBF" "c:", 10},
    {"dark_green", "\xC3\xBF" "c:", 10},
    {"purple", "\xC3\xBF" "c;", 11},
};

bool HasLabelText(const std::string& sText) {
    size_t i = 0;
    const size_t n = sText.size();
    while (i < n) {
        while (i < n && IsAsciiSpace(static_cast<unsigned char>(sText[i]))) {
            ++i;
        }
        if (i >= n) {
            return false;
        }
        if (i + 3 <= n && static_cast<unsigned char>(sText[i]) == 0xC3 && static_cast<unsigned char>(sText[i + 1]) == 0xBF &&
            sText[i + 2] == 'c') {
            if (i + 3 >= n) {
                return false;
            }
            i += 4;
            continue;
        }
        if (i + 2 <= n && sText[i] == '|' && (sText[i + 1] == 'r' || sText[i + 1] == 'R')) {
            i += 2;
            continue;
        }
        if (i + 10 <= n && sText[i] == '|' && (sText[i + 1] == 'c' || sText[i + 1] == 'C')) {
            bool bHex = true;
            for (size_t k = 2; k < 10; ++k) {
                if (!isxdigit(static_cast<unsigned char>(sText[i + k]))) {
                    bHex = false;
                    break;
                }
            }
            if (bHex) {
                i += 10;
                continue;
            }
        }
        return true;
    }
    return false;
}

bool OnlyResets(const std::string& sText) {
    size_t i = 0;
    while (i < sText.size()) {
        if (i + 2 <= sText.size() && sText[i] == '|' && (sText[i + 1] == 'r' || sText[i + 1] == 'R')) {
            i += 2;
        } else {
            return false;
        }
    }
    return true;
}

// Detects templates equivalent to "%name" (optionally tinted before and reset after).
bool JsonOriginalLabel(const std::string& sTemplate, std::optional<std::string>* psTintOut) {
    if (sTemplate.empty() || sTemplate[0] != '%') {
        return false;
    }
    bool bSeenName = false;
    std::optional<std::string> sTint;
    size_t nPos = 1;
    while (true) {
        size_t nNext = sTemplate.find('%', nPos);
        std::string sSegment = nNext == std::string::npos ? sTemplate.substr(nPos) : sTemplate.substr(nPos, nNext - nPos);
        size_t nPipe = sSegment.find('|');
        std::string sToken = nPipe == std::string::npos ? sSegment : sSegment.substr(0, nPipe);
        std::string sTail = nPipe == std::string::npos ? std::string() : sSegment.substr(nPipe);
        std::string sKey = sToken.rfind("color:", 0) == 0 ? sToken.substr(6) : sToken;
        if (sToken == "name") {
            if (bSeenName) {
                return false;
            }
            bSeenName = true;
        } else if (!AsciiEqIgnoreCase(sToken.c_str(), "gold") && AdvancedColorCode(sKey.c_str()) != nullptr) {
            if (!bSeenName) {
                sTint = sKey;
            }
        } else {
            return false;
        }
        if (!sTail.empty()) {
            if (!bSeenName || !OnlyResets(sTail)) {
                return false;
            }
        }
        if (nNext == std::string::npos) {
            break;
        }
        nPos = nNext + 1;
    }
    if (!bSeenName) {
        return false;
    }
    if (psTintOut) {
        *psTintOut = sTint;
    }
    return true;
}

std::optional<int64_t> LookupStat(const AdvancedLootFacts& tFacts, uint16_t nId) {
    auto it = tFacts.aStats.find(nId);
    if (it != tFacts.aStats.end()) {
        return it->second;
    }
    if (tFacts.fnLookupStat) {
        return tFacts.fnLookupStat(nId);
    }
    return std::nullopt;
}

bool ParseUint16Strict(const std::string& s, uint16_t* pnOut) {
    if (s.empty()) {
        return false;
    }
    uint32_t nVal = 0;
    for (unsigned char c : s) {
        if (c < '0' || c > '9') {
            return false;
        }
        nVal = nVal * 10u + static_cast<uint32_t>(c - '0');
        if (nVal > 65535u) {
            return false;
        }
    }
    *pnOut = static_cast<uint16_t>(nVal);
    return true;
}

// When pItem is null, validates template syntax only; otherwise expands into psOut (nullopt if unavailable/oversize).
bool ExpandTemplate(const std::string& sTemplate, const AdvancedLootFacts* pItem, bool bColors, std::optional<std::string>* psOut,
                    std::string* psError) {
    if (psOut) {
        psOut->reset();
    }
    std::string sOut;
    size_t nPos = 0;
    const size_t nLen = sTemplate.size();
    while (nPos < nLen) {
        size_t nPct = sTemplate.find('%', nPos);
        if (nPct == std::string::npos) {
            sOut.append(sTemplate, nPos, nLen - nPos);
            break;
        }
        sOut.append(sTemplate, nPos, nPct - nPos);
        size_t nAfter = nPct + 1;
        if (nAfter < nLen && sTemplate[nAfter] == '%') {
            sOut.push_back('%');
            nPos = nAfter + 1;
            continue;
        }
        bool bStat = (nLen - nAfter >= 5 && sTemplate.compare(nAfter, 5, "stat:") == 0);
        bool bColorPref = (!bStat && nLen - nAfter >= 6 && sTemplate.compare(nAfter, 6, "color:") == 0);
        size_t nStart = bStat ? 5 : (bColorPref ? 6 : 0);
        size_t nTokLen = 0;
        while (nAfter + nStart + nTokLen < nLen) {
            unsigned char c = static_cast<unsigned char>(sTemplate[nAfter + nStart + nTokLen]);
            if (isalnum(c) || c == '_') {
                ++nTokLen;
            } else {
                break;
            }
        }
        std::string sKey = sTemplate.substr(nAfter, nStart + nTokLen);
        nPos = nAfter + nStart + nTokLen;

        bool bGoldAmount = AsciiEqIgnoreCase(sKey.c_str(), "gold");
        if (bColors && !bGoldAmount) {
            const char* szColorKey = bColorPref ? sKey.c_str() + 6 : sKey.c_str();
            if (const char* szPrefix = AdvancedColorCode(szColorKey)) {
                sOut.append(szPrefix);
                if (pItem && sOut.size() > kAdvancedMaxText) {
                    return true;
                }
                continue;
            }
        }

        std::optional<std::string> sVal;
        bool bIsNumber = false;
        std::optional<int64_t> nNum;
        if (sKey == "ethereal") {
            if (pItem && pItem->bEthereal.has_value()) {
                sVal = *pItem->bEthereal ? "true" : "false";
            }
        } else if (sKey == "equipment") {
            if (pItem && pItem->bEquipment.has_value()) {
                sVal = *pItem->bEquipment ? "true" : "false";
            }
        } else if (sKey == "identified") {
            if (pItem && pItem->bIdentified.has_value()) {
                sVal = *pItem->bIdentified ? "true" : "false";
            }
        } else if (sKey == "name") {
            if (pItem) {
                sVal = pItem->sName;
            }
        } else if (sKey == "code") {
            if (pItem) {
                sVal = pItem->sCode;
            }
        } else if (sKey == "quality") {
            if (pItem && pItem->sQuality.has_value()) {
                sVal = *pItem->sQuality;
            }
        } else if (sKey == "tier") {
            if (pItem && pItem->sTier.has_value()) {
                sVal = *pItem->sTier;
            }
        } else if (sKey == "sockets") {
            bIsNumber = true;
            if (pItem && pItem->nSockets.has_value()) {
                nNum = static_cast<int64_t>(*pItem->nSockets);
            }
        } else if (sKey == "level") {
            bIsNumber = true;
            if (pItem && pItem->nLevel.has_value()) {
                nNum = static_cast<int64_t>(*pItem->nLevel);
            }
        } else if (bGoldAmount) {
            bIsNumber = true;
            if (pItem && pItem->nGold.has_value()) {
                nNum = static_cast<int64_t>(*pItem->nGold);
            }
        } else if (bStat) {
            bIsNumber = true;
            uint16_t nStatId = 0;
            if (!ParseUint16Strict(sKey.substr(5), &nStatId)) {
                if (psError) {
                    *psError = "invalid stat placeholder %" + sKey;
                }
                return false;
            }
            if (pItem) {
                nNum = LookupStat(*pItem, nStatId);
            }
        } else {
            if (psError) {
                *psError = "unknown placeholder %" + sKey;
            }
            return false;
        }

        if (bIsNumber) {
            if (nNum.has_value()) {
                sOut.append(std::to_string(*nNum));
            } else if (pItem) {
                return true;
            }
        } else if (pItem) {
            if (!sVal.has_value() || IsBlankText(*sVal) || sVal->size() > kAdvancedMaxText) {
                return true;
            }
            sOut.append(*sVal);
        }
        if (pItem && sOut.size() > kAdvancedMaxText) {
            return true;
        }
    }
    if (!pItem) {
        return true;
    }
    if (CheckText(sOut, nullptr) && (!bColors || HasLabelText(sOut))) {
        if (psOut) {
            *psOut = std::move(sOut);
        }
    }
    return true;
}

void AppendUtf8CodePoint(std::string* psOut, uint32_t cp) {
    if (cp <= 0x7Fu) {
        psOut->push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        psOut->push_back(static_cast<char>(0xC0u | (cp >> 6)));
        psOut->push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        psOut->push_back(static_cast<char>(0xE0u | (cp >> 12)));
        psOut->push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        psOut->push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        psOut->push_back(static_cast<char>(0xF0u | (cp >> 18)));
        psOut->push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        psOut->push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        psOut->push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

class JsonParser {
public:
    JsonParser(const char* pData, size_t nSize, std::string* psError) : m_pData(pData), m_nSize(nSize), m_psError(psError) {}

    bool ParseDocument(std::vector<AdvancedRule>* paRules) {
        SkipWs();
        if (!Consume('{')) {
            return Fail("expected root object");
        }
        bool bSeenRules = false;
        SkipWs();
        if (Peek() == '}') {
            return Fail("missing required field \"rules\"");
        }
        while (true) {
            std::string sKey;
            if (!ParseString(&sKey)) {
                return false;
            }
            SkipWs();
            if (!Consume(':')) {
                return Fail("expected ':' after key");
            }
            SkipWs();
            if (sKey == "rules") {
                if (bSeenRules) {
                    return Fail("duplicate field \"rules\"");
                }
                bSeenRules = true;
                if (!ParseRulesArray(paRules)) {
                    return false;
                }
            } else {
                return Fail("unknown root field \"" + sKey + "\"");
            }
            SkipWs();
            if (Consume(',')) {
                SkipWs();
                continue;
            }
            if (Consume('}')) {
                break;
            }
            return Fail("expected ',' or '}' in root object");
        }
        SkipWs();
        if (m_nPos != m_nSize) {
            return Fail("trailing characters after JSON document");
        }
        if (!bSeenRules) {
            return Fail("missing required field \"rules\"");
        }
        return true;
    }

private:
    const char* m_pData;
    size_t m_nSize;
    size_t m_nPos = 0;
    std::string* m_psError;

    bool Fail(const std::string& sMsg) {
        if (m_psError && m_psError->empty()) {
            *m_psError = sMsg;
        }
        return false;
    }

    char Peek() const { return m_nPos < m_nSize ? m_pData[m_nPos] : '\0'; }

    bool Consume(char c) {
        if (m_nPos < m_nSize && m_pData[m_nPos] == c) {
            ++m_nPos;
            return true;
        }
        return false;
    }

    void SkipWs() {
        while (m_nPos < m_nSize && IsAsciiSpace(static_cast<unsigned char>(m_pData[m_nPos]))) {
            ++m_nPos;
        }
    }

    bool ParseHex4(uint32_t* pnOut) {
        if (m_nPos + 4 > m_nSize) {
            return Fail("truncated \\u escape");
        }
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = m_pData[m_nPos++];
            v <<= 4;
            if (c >= '0' && c <= '9') {
                v |= static_cast<uint32_t>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                v |= static_cast<uint32_t>(10 + c - 'a');
            } else if (c >= 'A' && c <= 'F') {
                v |= static_cast<uint32_t>(10 + c - 'A');
            } else {
                return Fail("invalid hex digit in \\u escape");
            }
        }
        *pnOut = v;
        return true;
    }

    bool ParseString(std::string* psOut) {
        if (!Consume('"')) {
            return Fail("expected string");
        }
        psOut->clear();
        while (m_nPos < m_nSize) {
            unsigned char c = static_cast<unsigned char>(m_pData[m_nPos++]);
            if (c == '"') {
                return true;
            }
            if (c < 0x20) {
                return Fail("unescaped control character in string");
            }
            if (c != '\\') {
                psOut->push_back(static_cast<char>(c));
                continue;
            }
            if (m_nPos >= m_nSize) {
                return Fail("unterminated escape sequence");
            }
            char e = m_pData[m_nPos++];
            switch (e) {
                case '"': psOut->push_back('"'); break;
                case '\\': psOut->push_back('\\'); break;
                case '/': psOut->push_back('/'); break;
                case 'b': psOut->push_back('\b'); break;
                case 'f': psOut->push_back('\f'); break;
                case 'n': psOut->push_back('\n'); break;
                case 'r': psOut->push_back('\r'); break;
                case 't': psOut->push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!ParseHex4(&cp)) {
                        return false;
                    }
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (m_nPos + 2 > m_nSize || m_pData[m_nPos] != '\\' || m_pData[m_nPos + 1] != 'u') {
                            return Fail("unpaired UTF-16 high surrogate");
                        }
                        m_nPos += 2;
                        uint32_t low = 0;
                        if (!ParseHex4(&low) || low < 0xDC00u || low > 0xDFFFu) {
                            return Fail("invalid UTF-16 low surrogate");
                        }
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        return Fail("unexpected UTF-16 low surrogate");
                    }
                    AppendUtf8CodePoint(psOut, cp);
                    break;
                }
                default:
                    return Fail("invalid string escape");
            }
        }
        return Fail("unterminated string");
    }

    bool ParseBool(bool* pbOut) {
        if (m_nPos + 4 <= m_nSize && memcmp(m_pData + m_nPos, "true", 4) == 0) {
            m_nPos += 4;
            *pbOut = true;
            return true;
        }
        if (m_nPos + 5 <= m_nSize && memcmp(m_pData + m_nPos, "false", 5) == 0) {
            m_nPos += 5;
            *pbOut = false;
            return true;
        }
        return Fail("expected boolean");
    }

    bool ParseInt64(int64_t* pnOut) {
        bool bNeg = false;
        if (Consume('-')) {
            bNeg = true;
        }
        if (m_nPos >= m_nSize || m_pData[m_nPos] < '0' || m_pData[m_nPos] > '9') {
            return Fail("expected integer");
        }
        if (m_pData[m_nPos] == '0' && m_nPos + 1 < m_nSize && m_pData[m_nPos + 1] >= '0' && m_pData[m_nPos + 1] <= '9') {
            return Fail("leading zero in integer");
        }
        uint64_t uVal = 0;
        const uint64_t uLimit = bNeg ? static_cast<uint64_t>((std::numeric_limits<int64_t>::max)()) + 1ull
                                     : static_cast<uint64_t>((std::numeric_limits<int64_t>::max)());
        while (m_nPos < m_nSize && m_pData[m_nPos] >= '0' && m_pData[m_nPos] <= '9') {
            uint64_t d = static_cast<uint64_t>(m_pData[m_nPos++] - '0');
            if (uVal > (uLimit - d) / 10ull) {
                return Fail("integer out of range");
            }
            uVal = uVal * 10ull + d;
        }
        if (m_nPos < m_nSize && (m_pData[m_nPos] == '.' || m_pData[m_nPos] == 'e' || m_pData[m_nPos] == 'E')) {
            return Fail("expected integer, not float");
        }
        *pnOut = bNeg ? (uVal == uLimit ? (std::numeric_limits<int64_t>::min)() : -static_cast<int64_t>(uVal))
                      : static_cast<int64_t>(uVal);
        return true;
    }

    bool ParseNumberRange(AdvancedNumberRange* pOut) {
        pOut->aTerms.clear();
        if (Peek() == '{') {
            ++m_nPos;
            SkipWs();
            if (Consume('}')) {
                return Fail("empty numeric comparison");
            }
            while (true) {
                std::string sOp;
                if (!ParseString(&sOp)) {
                    return false;
                }
                AdvancedNumberRange::Op eOp;
                if (sOp == "eq") {
                    eOp = AdvancedNumberRange::Op::Eq;
                } else if (sOp == "ne") {
                    eOp = AdvancedNumberRange::Op::Ne;
                } else if (sOp == "lt") {
                    eOp = AdvancedNumberRange::Op::Lt;
                } else if (sOp == "lte") {
                    eOp = AdvancedNumberRange::Op::Lte;
                } else if (sOp == "gt") {
                    eOp = AdvancedNumberRange::Op::Gt;
                } else if (sOp == "gte") {
                    eOp = AdvancedNumberRange::Op::Gte;
                } else {
                    return Fail("unknown comparison operator \"" + sOp + "\"");
                }
                SkipWs();
                if (!Consume(':')) {
                    return Fail("expected ':' after comparison operator");
                }
                SkipWs();
                int64_t nVal = 0;
                if (!ParseInt64(&nVal)) {
                    return false;
                }
                pOut->aTerms.push_back({eOp, nVal});
                SkipWs();
                if (Consume(',')) {
                    SkipWs();
                    continue;
                }
                if (Consume('}')) {
                    return true;
                }
                return Fail("expected ',' or '}' in numeric comparison");
            }
        }
        int64_t nExact = 0;
        if (!ParseInt64(&nExact)) {
            return false;
        }
        pOut->aTerms.push_back({AdvancedNumberRange::Op::Eq, nExact});
        return true;
    }

    bool ParseStatsMap(std::map<uint16_t, AdvancedNumberRange>* paStats) {
        paStats->clear();
        if (!Consume('{')) {
            return Fail("expected object for \"stats\"");
        }
        SkipWs();
        if (Consume('}')) {
            return true;
        }
        while (true) {
            std::string sKey;
            if (!ParseString(&sKey)) {
                return false;
            }
            uint16_t nStatId = 0;
            if (!ParseUint16Strict(sKey, &nStatId)) {
                return Fail("invalid stat id \"" + sKey + "\"");
            }
            SkipWs();
            if (!Consume(':')) {
                return Fail("expected ':' after stat id");
            }
            SkipWs();
            AdvancedNumberRange tRange;
            if (!ParseNumberRange(&tRange)) {
                return false;
            }
            (*paStats)[nStatId] = std::move(tRange);
            if (paStats->size() > kAdvancedMaxStats) {
                return Fail("at most 32 stats per rule");
            }
            SkipWs();
            if (Consume(',')) {
                SkipWs();
                continue;
            }
            if (Consume('}')) {
                return true;
            }
            return Fail("expected ',' or '}' in \"stats\"");
        }
    }

    bool ParseConditions(AdvancedConditions* pOut) {
        if (!Consume('{')) {
            return Fail("expected object for \"when\"");
        }
        SkipWs();
        if (Consume('}')) {
            return true;
        }
        while (true) {
            std::string sKey;
            if (!ParseString(&sKey)) {
                return false;
            }
            SkipWs();
            if (!Consume(':')) {
                return Fail("expected ':' in \"when\"");
            }
            SkipWs();
            if (sKey == "code") {
                std::string s;
                if (!ParseString(&s)) return false;
                pOut->sCode = std::move(s);
            } else if (sKey == "category") {
                std::string s;
                if (!ParseString(&s)) return false;
                pOut->sCategory = std::move(s);
            } else if (sKey == "quality") {
                std::string s;
                if (!ParseString(&s)) return false;
                pOut->sQuality = std::move(s);
            } else if (sKey == "tier") {
                std::string s;
                if (!ParseString(&s)) return false;
                pOut->sTier = std::move(s);
            } else if (sKey == "ethereal") {
                bool b = false;
                if (!ParseBool(&b)) return false;
                pOut->bEthereal = b;
            } else if (sKey == "equipment") {
                bool b = false;
                if (!ParseBool(&b)) return false;
                pOut->bEquipment = b;
            } else if (sKey == "identified") {
                bool b = false;
                if (!ParseBool(&b)) return false;
                pOut->bIdentified = b;
            } else if (sKey == "sockets") {
                AdvancedNumberRange r;
                if (!ParseNumberRange(&r)) return false;
                pOut->tSockets = std::move(r);
            } else if (sKey == "gold") {
                AdvancedNumberRange r;
                if (!ParseNumberRange(&r)) return false;
                pOut->tGold = std::move(r);
            } else if (sKey == "level") {
                AdvancedNumberRange r;
                if (!ParseNumberRange(&r)) return false;
                pOut->tLevel = std::move(r);
            } else if (sKey == "stats") {
                if (!ParseStatsMap(&pOut->aStats)) return false;
            } else {
                return Fail("unknown condition field \"" + sKey + "\"");
            }
            SkipWs();
            if (Consume(',')) {
                SkipWs();
                continue;
            }
            if (Consume('}')) {
                return true;
            }
            return Fail("expected ',' or '}' in \"when\"");
        }
    }

    bool ParseRule(AdvancedRule* pOut) {
        if (!Consume('{')) {
            return Fail("expected rule object");
        }
        bool bSeenWhen = false;
        SkipWs();
        if (Peek() == '}') {
            return Fail("empty rule object");
        }
        while (true) {
            std::string sKey;
            if (!ParseString(&sKey)) {
                return false;
            }
            SkipWs();
            if (!Consume(':')) {
                return Fail("expected ':' in rule object");
            }
            SkipWs();
            if (sKey == "when") {
                bSeenWhen = true;
                if (!ParseConditions(&pOut->tWhen)) return false;
            } else if (sKey == "show") {
                bool b = false;
                if (!ParseBool(&b)) return false;
                pOut->bShow = b;
            } else if (sKey == "name") {
                std::string s;
                if (!ParseString(&s)) return false;
                pOut->sName = std::move(s);
            } else if (sKey == "alert") {
                std::string s;
                if (!ParseString(&s)) return false;
                pOut->sAlert = std::move(s);
            } else if (sKey == "sound") {
                std::string s;
                if (!ParseString(&s)) return false;
                pOut->sSound = std::move(s);
            } else if (sKey == "glow") {
                bool b = false;
                if (!ParseBool(&b)) return false;
                pOut->bGlow = b;
            } else if (sKey == "color") {
                std::string s;
                if (!ParseString(&s)) return false;
                pOut->sColor = std::move(s);
            } else {
                return Fail("unknown rule field \"" + sKey + "\"");
            }
            SkipWs();
            if (Consume(',')) {
                SkipWs();
                continue;
            }
            if (Consume('}')) {
                break;
            }
            return Fail("expected ',' or '}' in rule object");
        }
        if (!bSeenWhen) {
            return Fail("missing required field \"when\"");
        }
        return true;
    }

    bool ParseRulesArray(std::vector<AdvancedRule>* paRules) {
        paRules->clear();
        if (!Consume('[')) {
            return Fail("expected array for \"rules\"");
        }
        SkipWs();
        if (Consume(']')) {
            return true;
        }
        while (true) {
            if (paRules->size() >= kAdvancedMaxRules) {
                return Fail("at most 256 rules");
            }
            AdvancedRule tRule;
            if (!ParseRule(&tRule)) {
                return false;
            }
            paRules->push_back(std::move(tRule));
            SkipWs();
            if (Consume(',')) {
                SkipWs();
                continue;
            }
            if (Consume(']')) {
                return true;
            }
            return Fail("expected ',' or ']' in \"rules\"");
        }
    }
};

bool ValidateRule(const AdvancedRule& tRule, std::string* psError) {
    if (tRule.tWhen.aStats.size() > kAdvancedMaxStats) {
        if (psError) *psError = "at most 32 stats per rule";
        return false;
    }
    const std::optional<std::string>* apTexts[] = {
        &tRule.tWhen.sCode, &tRule.tWhen.sCategory, &tRule.tWhen.sQuality, &tRule.tWhen.sTier};
    for (const auto* pText : apTexts) {
        if (pText->has_value() && !CheckText(**pText, psError)) {
            return false;
        }
    }
    if (!tRule.bShow.has_value() && !tRule.sName.has_value() && !tRule.sAlert.has_value() && !tRule.sSound.has_value() &&
        !tRule.bGlow.has_value() && !tRule.sColor.has_value()) {
        if (psError) *psError = "expected show, name, alert, sound, glow or color";
        return false;
    }
    if (tRule.sSound.has_value() && !ValidateSoundSpec(*tRule.sSound, psError)) {
        return false;
    }
    if (tRule.sColor.has_value() && AdvancedColorCode(tRule.sColor->c_str()) == nullptr) {
        if (psError) *psError = "unknown ground label color";
        return false;
    }
    if (tRule.sName.has_value()) {
        if (!CheckText(*tRule.sName, psError) || !ExpandTemplate(*tRule.sName, nullptr, true, nullptr, psError)) {
            return false;
        }
    }
    if (tRule.sAlert.has_value()) {
        if (!CheckText(*tRule.sAlert, psError) || !ExpandTemplate(*tRule.sAlert, nullptr, false, nullptr, psError)) {
            return false;
        }
    }
    return true;
}

bool ReadFileCapped(const std::string& sPath, std::string* psBytes, bool* pbExists) {
    *pbExists = false;
    FILE* pFile = fopen(sPath.c_str(), "rb");
    if (!pFile) {
        return false;
    }
    *pbExists = true;
    psBytes->clear();
    char aBuf[4096];
    size_t nRead = 0;
    while ((nRead = fread(aBuf, 1, sizeof(aBuf), pFile)) > 0) {
        if (psBytes->size() + nRead > kAdvancedMaxBytes + 1) {
            fclose(pFile);
            return false;
        }
        psBytes->append(aBuf, nRead);
    }
    fclose(pFile);
    return true;
}

}  // namespace

const char* AdvancedColorCode(const char* szColor) {
    if (!szColor) {
        return nullptr;
    }
    for (const ColorEntry& tEntry : kColorTable) {
        if (AsciiEqIgnoreCase(szColor, tEntry.szName)) {
            return tEntry.szCode;
        }
    }
    return nullptr;
}

int AdvancedColorIndex(const char* szColor) {
    if (!szColor) {
        return -1;
    }
    for (const ColorEntry& tEntry : kColorTable) {
        if (AsciiEqIgnoreCase(szColor, tEntry.szName)) {
            return tEntry.nIndex;
        }
    }
    return -1;
}

size_t Utf8ToD2Wide(const std::string& sUtf8, uint16_t* pwOut, size_t nMaxChars) {
    if (!pwOut || nMaxChars == 0) {
        return 0;
    }
    size_t nOut = 0;
    size_t i = 0;
    const size_t n = sUtf8.size();
    while (i < n && nOut + 1 < nMaxChars) {
        unsigned char b0 = static_cast<unsigned char>(sUtf8[i]);
        uint32_t cp = '?';
        if (b0 < 0x80u) {
            cp = b0;
            i += 1;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < n) {
            unsigned char b1 = static_cast<unsigned char>(sUtf8[i + 1]);
            if ((b1 & 0xC0u) == 0x80u) {
                cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
                i += 2;
            } else {
                i += 1;
            }
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < n) {
            unsigned char b1 = static_cast<unsigned char>(sUtf8[i + 1]);
            unsigned char b2 = static_cast<unsigned char>(sUtf8[i + 2]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
                cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
                i += 3;
            } else {
                i += 1;
            }
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < n) {
            i += 4;
            cp = '?';
        } else {
            i += 1;
        }
        pwOut[nOut++] = cp <= 0xFFFFu ? static_cast<uint16_t>(cp) : static_cast<uint16_t>('?');
    }
    pwOut[nOut] = 0;
    return nOut;
}

std::string D2WideToUtf8(const uint16_t* pwText) {
    std::string sOut;
    if (!pwText) {
        return sOut;
    }
    for (; *pwText; ++pwText) {
        AppendUtf8CodePoint(&sOut, *pwText);
    }
    return sOut;
}

bool AdvancedNumberRange::Matches(int64_t nValue) const {
    for (const Term& tTerm : aTerms) {
        switch (tTerm.eOp) {
            case Op::Eq: if (!(nValue == tTerm.nValue)) return false; break;
            case Op::Ne: if (!(nValue != tTerm.nValue)) return false; break;
            case Op::Lt: if (!(nValue < tTerm.nValue)) return false; break;
            case Op::Lte: if (!(nValue <= tTerm.nValue)) return false; break;
            case Op::Gt: if (!(nValue > tTerm.nValue)) return false; break;
            case Op::Gte: if (!(nValue >= tTerm.nValue)) return false; break;
        }
    }
    return true;
}

bool AdvancedConditions::Matches(const AdvancedLootFacts& tFacts) const {
    if (sCode.has_value() && !AsciiEqIgnoreCase(*sCode, tFacts.sCode)) {
        return false;
    }
    if (sQuality.has_value() && (!tFacts.sQuality.has_value() || !AsciiEqIgnoreCase(*sQuality, *tFacts.sQuality))) {
        return false;
    }
    if (sTier.has_value() && (!tFacts.sTier.has_value() || !AsciiEqIgnoreCase(*sTier, *tFacts.sTier))) {
        return false;
    }
    if (sCategory.has_value()) {
        bool bFound = false;
        for (const std::string& sCat : tFacts.aCategories) {
            if (AsciiEqIgnoreCase(*sCategory, sCat)) {
                bFound = true;
                break;
            }
        }
        if (!bFound) {
            return false;
        }
    }
    if (bEthereal.has_value() && (!tFacts.bEthereal.has_value() || *tFacts.bEthereal != *bEthereal)) {
        return false;
    }
    if (bEquipment.has_value() && (!tFacts.bEquipment.has_value() || *tFacts.bEquipment != *bEquipment)) {
        return false;
    }
    if (bIdentified.has_value() && (!tFacts.bIdentified.has_value() || *tFacts.bIdentified != *bIdentified)) {
        return false;
    }
    if (tSockets.has_value() && (!tFacts.nSockets.has_value() || !tSockets->Matches(static_cast<int64_t>(*tFacts.nSockets)))) {
        return false;
    }
    if (tLevel.has_value() && (!tFacts.nLevel.has_value() || !tLevel->Matches(static_cast<int64_t>(*tFacts.nLevel)))) {
        return false;
    }
    if (tGold.has_value() && (!tFacts.nGold.has_value() || !tGold->Matches(static_cast<int64_t>(*tFacts.nGold)))) {
        return false;
    }
    for (const auto& [nStatId, tRange] : aStats) {
        std::optional<int64_t> nVal = LookupStat(tFacts, nStatId);
        if (!nVal.has_value() || !tRange.Matches(*nVal)) {
            return false;
        }
    }
    return true;
}

bool AdvancedLootScript::Parse(const char* pBytes, size_t nBytes, AdvancedLootScript* pOut, std::string* psError) {
    if (psError) {
        psError->clear();
    }
    if (!pOut) {
        return false;
    }
    if (!pBytes && nBytes > 0) {
        if (psError) *psError = "null input buffer";
        return false;
    }
    if (nBytes > kAdvancedMaxBytes) {
        if (psError) *psError = "script exceeds 131072 bytes";
        return false;
    }
    std::vector<AdvancedRule> aRules;
    JsonParser tParser(pBytes ? pBytes : "", nBytes, psError);
    if (!tParser.ParseDocument(&aRules)) {
        return false;
    }
    for (size_t i = 0; i < aRules.size(); ++i) {
        std::string sRuleErr;
        if (!ValidateRule(aRules[i], &sRuleErr)) {
            if (psError) {
                *psError = "rule " + std::to_string(i + 1) + ": " + sRuleErr;
            }
            return false;
        }
    }
    pOut->m_aRules = std::move(aRules);
    return true;
}

bool AdvancedLootScript::Parse(const std::string& sJson, AdvancedLootScript* pOut, std::string* psError) {
    return Parse(sJson.data(), sJson.size(), pOut, psError);
}

bool AdvancedLootScript::ParseEmbeddedMedian(AdvancedLootScript* pOut, std::string* psError) {
    const std::string sJson = GetEmbeddedMedianAdvancedJson();
    return Parse(sJson, pOut, psError);
}

bool AdvancedLootScript::LoadFromDataDir(const char* szDataDir, AdvancedLootScript* pOut, std::string* psSource, std::string* psError) {
    if (psError) {
        psError->clear();
    }
    if (psSource) {
        psSource->clear();
    }
    if (!pOut) {
        return false;
    }
    if (szDataDir && *szDataDir) {
        const std::string sBase(szDataDir);
        const std::string asCandidates[] = {
            sBase + "/loot-filters/advanced.json",
            sBase + "/loot-filters/median_advanced.json",
        };
        for (const std::string& sPath : asCandidates) {
            std::string sBytes;
            bool bExists = false;
            if (!ReadFileCapped(sPath, &sBytes, &bExists)) {
                if (bExists) {
                    if (psError) {
                        *psError = sPath + ": file exceeds 128 KiB";
                    }
                    break;
                }
                continue;
            }
            std::string sParseErr;
            if (Parse(sBytes, pOut, &sParseErr)) {
                if (psSource) {
                    *psSource = sPath;
                }
                return true;
            }
            if (psError) {
                *psError = sPath + ": " + sParseErr;
            }
            break;
        }
    }
    if (psSource) {
        *psSource = "embedded:median_advanced.json";
    }
    std::string sEmbedErr;
    bool bOk = ParseEmbeddedMedian(pOut, &sEmbedErr);
    if (!bOk && psError && psError->empty()) {
        *psError = sEmbedErr;
    }
    return bOk;
}

AdvancedLootOutcome AdvancedLootScript::Evaluate(const AdvancedLootFacts& tFacts) const {
    for (const AdvancedRule& tRule : m_aRules) {
        if (!tRule.tWhen.Matches(tFacts)) {
            continue;
        }
        AdvancedLootOutcome tOut;
        tOut.bMatched = true;
        tOut.bShow = tRule.bShow;
        tOut.sSound = tRule.sSound;
        tOut.bGlow = tRule.bGlow.value_or(false);
        tOut.sColor = tRule.sColor;
        if (tRule.sName.has_value()) {
            std::optional<std::string> sExpanded;
            if (ExpandTemplate(*tRule.sName, &tFacts, true, &sExpanded, nullptr) && sExpanded.has_value()) {
                std::optional<std::string> sOrigTint;
                if (JsonOriginalLabel(*tRule.sName, &sOrigTint)) {
                    if (sOrigTint.has_value()) {
                        tOut.sColor = *sOrigTint;
                    }
                } else {
                    const char* szPrefix = tOut.sColor.has_value() ? AdvancedColorCode(tOut.sColor->c_str()) : nullptr;
                    const size_t nPrefixLen = szPrefix ? strlen(szPrefix) : 0;
                    if (sExpanded->size() + nPrefixLen <= kAdvancedMaxText) {
                        tOut.sName = std::move(sExpanded);
                    }
                }
            }
        }
        if (tRule.sAlert.has_value()) {
            std::optional<std::string> sExpanded;
            if (ExpandTemplate(*tRule.sAlert, &tFacts, false, &sExpanded, nullptr) && sExpanded.has_value()) {
                tOut.sAlert = std::move(sExpanded);
            }
        }
        return tOut;
    }
    return {};
}

}  // namespace D2Client::Input
