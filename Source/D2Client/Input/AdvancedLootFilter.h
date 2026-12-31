// Zero-dependency advanced.json loot filter engine matching D2R advanced.rs semantics.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace D2Client::Input {

inline constexpr size_t kAdvancedMaxBytes = 128 * 1024;
inline constexpr size_t kAdvancedMaxRules = 256;
inline constexpr size_t kAdvancedMaxStats = 32;
inline constexpr size_t kAdvancedMaxText = 512;

struct AdvancedLootFacts {
    std::string sName;
    std::string sCode;
    std::vector<std::string> aCategories;
    std::optional<std::string> sQuality;
    std::optional<std::string> sTier;
    std::optional<bool> bEthereal;
    std::optional<bool> bEquipment;
    std::optional<bool> bIdentified;
    std::optional<uint32_t> nSockets;
    std::optional<uint32_t> nGold;
    std::optional<uint32_t> nLevel;
    std::map<uint16_t, int64_t> aStats;
    std::function<std::optional<int64_t>(uint16_t)> fnLookupStat;
};

struct AdvancedLootOutcome {
    bool bMatched = false;
    std::optional<bool> bShow;
    std::optional<std::string> sName;
    std::optional<std::string> sAlert;
    std::optional<std::string> sSound;
    bool bGlow = false;
    std::optional<std::string> sColor;
};

// Returns UTF-8 inline D2 color prefix ("\xC3\xBFc<digit>") or nullptr if unknown.
const char* AdvancedColorCode(const char* szColor);
// Returns Classic D2WinFont palette index (0..11) or -1 if unknown.
int AdvancedColorIndex(const char* szColor);

// Converts UTF-8 (including 2-byte 0xC3 0xBF -> 0x00FF) to null-terminated uint16_t, clamped to nMaxChars - 1.
size_t Utf8ToD2Wide(const std::string& sUtf8, uint16_t* pwOut, size_t nMaxChars);
std::string D2WideToUtf8(const uint16_t* pwText);

struct AdvancedNumberRange {
    enum class Op : uint8_t { Eq, Ne, Lt, Lte, Gt, Gte };
    struct Term {
        Op eOp;
        int64_t nValue;
    };
    std::vector<Term> aTerms;

    bool Matches(int64_t nValue) const;
};

struct AdvancedConditions {
    std::optional<std::string> sCode;
    std::optional<std::string> sCategory;
    std::optional<std::string> sQuality;
    std::optional<std::string> sTier;
    std::optional<bool> bEthereal;
    std::optional<bool> bEquipment;
    std::optional<bool> bIdentified;
    std::optional<AdvancedNumberRange> tSockets;
    std::optional<AdvancedNumberRange> tGold;
    std::optional<AdvancedNumberRange> tLevel;
    std::map<uint16_t, AdvancedNumberRange> aStats;

    bool Matches(const AdvancedLootFacts& tFacts) const;
};

struct AdvancedRule {
    AdvancedConditions tWhen;
    std::optional<bool> bShow;
    std::optional<std::string> sName;
    std::optional<std::string> sAlert;
    std::optional<std::string> sSound;
    std::optional<bool> bGlow;
    std::optional<std::string> sColor;
};

class AdvancedLootScript {
public:
    static bool Parse(const char* pBytes, size_t nBytes, AdvancedLootScript* pOut, std::string* psError = nullptr);
    static bool Parse(const std::string& sJson, AdvancedLootScript* pOut, std::string* psError = nullptr);
    static bool ParseEmbeddedMedian(AdvancedLootScript* pOut, std::string* psError = nullptr);
    static bool LoadFromDataDir(const char* szDataDir, AdvancedLootScript* pOut, std::string* psSource = nullptr,
                                std::string* psError = nullptr);

    size_t RuleCount() const { return m_aRules.size(); }
    bool Empty() const { return m_aRules.empty(); }
    AdvancedLootOutcome Evaluate(const AdvancedLootFacts& tFacts) const;

private:
    std::vector<AdvancedRule> m_aRules;
};

}  // namespace D2Client::Input
