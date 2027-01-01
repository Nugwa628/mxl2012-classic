// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Common/DataTbls/WarlockTbls.h"

#if D2_HOST_CHECKS

#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "Source/D2Common/D2Common.globals.h"
#include "Source/D2Common/D2SkillsTxt.h"
#include "Source/D2Common/DataTbls/DataTbls.h"
#include "Source/D2Common/DataTbls/MissileTbls.h"
#include "Source/D2Hell/D2Hell.h"
#include "Source/Fog/Fog.h"

namespace D2Common::DATATBLS::WarlockTbls {
namespace {

namespace Excel = Fog::Src::Excel;
using MonsterTbls::sgtDataTable;

struct Sidecar {
    const char* szName;
    uint8_t* pRows = nullptr;
    int32_t nRows = 0;
    bool bFound = false;
    const char* szError = nullptr;  // why a found file can't be used
};

Sidecar s_tSkills = { "skillsx" };
Sidecar s_tMissiles = { "missilesx" };
Sidecar s_tOverlays = { "overlayx" };
bool s_bPresent = false;
int32_t s_anHexAuraStates[3] = { -1, -1, -1 };
int32_t s_anHexTargetStates[3] = { -1, -1, -1 };
int32_t s_nChannelingState = -1;

// Native states 185..231 are appended at classic 255..301, placing native 216 (skill_channeling) at 286.
constexpr int32_t kClassicSkillChannelingState = V005_STATES + (216 - 185);

void ResetResolvedStates() {
    for (int i = 0; i < 3; ++i) {
        s_anHexAuraStates[i] = -1;
        s_anHexTargetStates[i] = -1;
    }
    s_nChannelingState = -1;
}

void ResolveRuntimeStates() {
    ResetResolvedStates();
    if (!s_bPresent) {
        return;
    }
    if (sgtDataTable.pTxtSkills && s_tSkills.pRows) {
        const SkillX* pSkillsX = (const SkillX*)s_tSkills.pRows;
        const int32_t nCount = sgtDataTable.nTxtSkillsCount < s_tSkills.nRows ? sgtDataTable.nTxtSkillsCount : s_tSkills.nRows;
        for (int32_t i = 0; i < nCount; ++i) {
            int nHexIdx = -1;
            switch (pSkillsX[i].VfxWeaponState) {
                case 1: nHexIdx = 0; break;
                case 2: nHexIdx = 1; break;
                case 4: nHexIdx = 2; break;
                default: break;
            }
            if (nHexIdx < 0) {
                continue;
            }
            const D2SkillsTxt& rSkill = sgtDataTable.pTxtSkills[i];
            if (s_anHexAuraStates[nHexIdx] < 0 && rSkill.aurastate > 0 && rSkill.aurastate < sgtDataTable.nTxtStatesSize) {
                s_anHexAuraStates[nHexIdx] = rSkill.aurastate;
            }
            if (s_anHexTargetStates[nHexIdx] < 0 && rSkill.auratargetstate > 0 && rSkill.auratargetstate < sgtDataTable.nTxtStatesSize) {
                s_anHexTargetStates[nHexIdx] = rSkill.auratargetstate;
            }
        }
    }
    if (sgtDataTable.pTxtStatesLink) {
        static const char* const kHexNames[3] = { "hexbane", "hexsiphon", "hexpurge" };
        static const char* const kHexDebuffNames[3] = { "hexbanedebuff", "hexsiphondebuff", "hexpurgedebuff" };
        for (int i = 0; i < 3; ++i) {
            if (s_anHexAuraStates[i] < 0) {
                s_anHexAuraStates[i] = Excel::GetLinkNodeIndex(sgtDataTable.pTxtStatesLink, const_cast<char*>(kHexNames[i]), 0);
            }
            if (s_anHexTargetStates[i] < 0) {
                s_anHexTargetStates[i] = Excel::GetLinkNodeIndex(sgtDataTable.pTxtStatesLink, const_cast<char*>(kHexDebuffNames[i]), 0);
            }
        }
        s_nChannelingState = Excel::GetLinkNodeIndex(sgtDataTable.pTxtStatesLink, const_cast<char*>("skill_channeling"), 0);
    }
    if (s_nChannelingState < 0 && sgtDataTable.nTxtStatesSize == WARLOCK_STATES) {
        s_nChannelingState = kClassicSkillChannelingState;
    }
}

#if defined(__GNUC__) || defined(__clang__)
[[noreturn]] __attribute__((format(printf, 1, 2)))
#else
[[noreturn]]
#endif
void Halt(const char* szFormat, ...) {
    char szMessage[256];
    va_list tArgs;
    va_start(tArgs, szFormat);
    vsnprintf(szMessage, sizeof(szMessage), szFormat, tArgs);
    va_end(tArgs);
    fprintf(stderr, "%s\n", szMessage);
    fflush(stderr);
    char szLog[] = "%s";
    Fog::Src::LogManager::LogFileWriteStringToFile(szLog, szMessage);
    Fog::Src::ErrorManager::UnrecoverableInternalErrorHalt(szMessage, Fog::Src::ErrorManager::GetInstructionPointer(), __LINE__);
    exit(-1);
}

void* Alloc(size_t nSize) {
    return Fog::Memory::AllocServerMemory(nullptr, nSize, (char*)__FILE__, __LINE__, 0);
}

void Release(void* pMemory) {
    Fog::Memory::FreeServerMemory(nullptr, pMemory, (char*)__FILE__, __LINE__, 0);
}

// The linkers of the sidecar columns. The parser hands a null text to a column the file doesn't have.
void RequireFormula(const char* szTable, const char* szText, const void* pRecord, int nOffset, int nRow, int nColumn) {
    int32_t nCode;
    memcpy(&nCode, (const char*)pRecord + nOffset, sizeof(nCode));
    if (szText && *szText && nCode < 0) {
        Halt("Warlock data invalid: %s row %d column %d: bad formula '%s'", szTable, nRow, nColumn, szText);
    }
}

void __fastcall SkillFormula(char* szText, void* pRecord, int nOffset, int nSize, int nRow, int nColumn) {
    DataTbls::CompileSkillCode(szText, (char*)pRecord, nOffset, nSize, nRow, nColumn);
    RequireFormula(s_tSkills.szName, szText, pRecord, nOffset, nRow, nColumn);
}

void __fastcall MissileFormula(char* szText, void* pRecord, int nOffset, int nSize, int nRow, int nColumn) {
    MissileTbls::MissileCalcLinker(szText, pRecord, nOffset, nSize, nRow, nColumn);
    RequireFormula(s_tMissiles.szName, szText, pRecord, nOffset, nRow, nColumn);
}

void __fastcall StatName(char* szText, void* pRecord, int nOffset, int, int nRow, int nColumn) {
    int32_t nStat = -1;
    if (szText && *szText) {
        nStat = Excel::GetLinkNodeIndex(sgtDataTable.pTxtItemStatCostLink, szText, 1);
        if (nStat < 0) {
            Halt("Warlock data invalid: %s row %d column %d: unknown stat '%s'", s_tSkills.szName, nRow, nColumn, szText);
        }
    }
    const int16_t nValue = (int16_t)nStat;
    memcpy((char*)pRecord + nOffset, &nValue, sizeof(nValue));
}

// A row number the emitter resolved: an empty cell is none (-1), which a plain numeric column would read as row 0.
void __fastcall RowNumber(char* szText, void* pRecord, int nOffset, int, int nRow, int nColumn) {
    long nNumber = -1;
    if (szText && *szText) {
        char* szEnd = nullptr;
        nNumber = strtol(szText, &szEnd, 10);
        if (*szEnd || nNumber < -1 || nNumber > INT16_MAX) {
            Halt("Warlock data invalid: row %d column %d: bad row number '%s'", nRow, nColumn, szText);
        }
    }
    const int16_t nValue = (int16_t)nNumber;
    memcpy((char*)pRecord + nOffset, &nValue, sizeof(nValue));
}

void __fastcall TilesCount(char* szText, void* pRecord, int nOffset, int, int nRow, int nColumn) {
    uint8_t nCount = 0;
    if (szText && *szText) {
        char* szEnd = nullptr;
        const long nFirst = strtol(szText, &szEnd, 10);
        long nTotal = -1;
        if (szEnd != szText && (*szEnd == 'x' || *szEnd == 'X')) {
            char* szEnd2 = nullptr;
            const long nSecond = strtol(szEnd + 1, &szEnd2, 10);
            if (szEnd2 != szEnd + 1 && !*szEnd2 && nFirst > 0 && nSecond > 0 && nFirst <= 16 && nSecond <= 16) {
                nTotal = nFirst * nSecond;
            }
        } else if (szEnd != szText && !*szEnd && nFirst >= 0) {
            nTotal = nFirst;
        }
        if (nTotal < 0 || nTotal > 16) {
            Halt("Warlock data invalid: missilesx row %d column %d: bad tiles '%s'", nRow, nColumn, szText);
        }
        nCount = nTotal <= 1 ? 0 : (uint8_t)nTotal;
    }
    memcpy((char*)pRecord + nOffset, &nCount, sizeof(nCount));
}

class Columns {
public:
    void Add(std::string szName, eD2BinFieldInputType eType, size_t nOffset, void* pLinker = nullptr, uint32_t nSize = 0) {
        m_aNames.push_back(std::move(szName));
        D2BinFieldInputStrc tField = { nullptr, eType, nSize, (int)nOffset, pLinker };
        m_aFields.push_back(tField);
    }

    D2BinFieldInputStrc* Finish() {
        Add("end", FIELDTYPE_END, 0);
        for (size_t i = 0; i < m_aFields.size(); i++) {
            m_aFields[i].szName = m_aNames[i].data();
        }
        return m_aFields.data();
    }

private:
    std::vector<std::string> m_aNames;
    std::vector<D2BinFieldInputStrc> m_aFields;
};

void SkillColumns(Columns& tColumns) {
    for (int i = 0; i < 12; i++) {
        tColumns.Add("Param" + std::to_string(9 + i), FIELDTYPE_INT, offsetof(SkillX, Param) + i * sizeof(int32_t));
    }
    for (int i = 0; i < 6; i++) {
        tColumns.Add("calc" + std::to_string(5 + i), FIELDTYPE_LINKER_INT, offsetof(SkillX, Calc) + i * sizeof(int32_t), (void*)SkillFormula);
    }
    for (int i = 0; i < 9; i++) {
        tColumns.Add("passivestat" + std::to_string(6 + i), FIELDTYPE_LINKER_INT, offsetof(SkillX, PassiveStat) + i * sizeof(int16_t), (void*)StatName);
        tColumns.Add("passivecalc" + std::to_string(6 + i), FIELDTYPE_LINKER_INT, offsetof(SkillX, PassiveCalc) + i * sizeof(int32_t), (void*)SkillFormula);
    }
    // A bit column's size is its bit number.
    tColumns.Add("requiresweapon", FIELDTYPE_BIT, offsetof(SkillX, Flags), nullptr, 0);
    tColumns.Add("requirespettype", FIELDTYPE_BIT, offsetof(SkillX, Flags), nullptr, 1);
    static_assert(SKILLX_REQUIRES_WEAPON == 1 << 0 && SKILLX_REQUIRES_PETTYPE == 1 << 1);
    tColumns.Add("passivereqweaponcount", FIELDTYPE_BYTE, offsetof(SkillX, WeaponCount));
    tColumns.Add("vfxweaponstate", FIELDTYPE_BYTE, offsetof(SkillX, VfxWeaponState));
    tColumns.Add("localdelay", FIELDTYPE_LINKER_INT, offsetof(SkillX, LocalDelay), (void*)SkillFormula);
}

void MissileColumns(Columns& tColumns) {
    tColumns.Add("Range", FIELDTYPE_LINKER_INT, offsetof(MissileX, RangeCalc), (void*)MissileFormula);
    tColumns.Add("Radius", FIELDTYPE_LINKER_INT, offsetof(MissileX, RadiusCalc), (void*)MissileFormula);
    tColumns.Add("under", FIELDTYPE_LINKER_INT, offsetof(MissileX, Under), (void*)RowNumber);
    tColumns.Add("beam", FIELDTYPE_LINKER_INT, offsetof(MissileX, Beam), (void*)RowNumber);
    tColumns.Add("beamstep", FIELDTYPE_SHORT, offsetof(MissileX, BeamStep));
    tColumns.Add("diedsound", FIELDTYPE_LINKER_INT, offsetof(MissileX, DiedSound), (void*)RowNumber);
    tColumns.Add("burn", FIELDTYPE_LINKER_INT, offsetof(MissileX, Burn), (void*)RowNumber);
    tColumns.Add("floor", FIELDTYPE_BYTE, offsetof(MissileX, Floor));
    tColumns.Add("variants", FIELDTYPE_BYTE, offsetof(MissileX, Variants));
    tColumns.Add("tiles", FIELDTYPE_LINKER_INT, offsetof(MissileX, Tiles), (void*)TilesCount);
}

void OverlayColumns(Columns& tColumns) {
    tColumns.Add("pair", FIELDTYPE_LINKER_INT, offsetof(OverlayX, Pair), (void*)RowNumber);
    tColumns.Add("variants", FIELDTYPE_BYTE, offsetof(OverlayX, Variants));
}

bool Exists(const char* szName, const char* szExtension) {
    char szPath[260];
    snprintf(szPath, sizeof(szPath), "DATA\\GLOBAL\\EXCEL\\%s%s", szName, szExtension);
    D2MPQFileStrc* pFile = nullptr;
    if (!D2Hell::CheckIfFileExists(nullptr, szPath, &pFile, 1)) {
        return false;
    }
    D2Hell::D2FileCloseFile(nullptr, pFile);
    return true;
}

void* LoadFile(D2PoolManagerStrc* pMemory, const char* szName, const char* szExtension, uint32_t* pnSize) {
    std::string szTable = szName;
    std::string szSuffix = szExtension;
    return DataTbls::ArchiveLoadDataTables(pMemory, szTable.data(), szSuffix.data(), pnSize, (char*)__FILE__, __LINE__);
}

// The -txt path: compiles the .txt with the engine's compiler, formulas into the base code buffers, and writes the .bin.
void Compile(D2PoolManagerStrc* pMemory, const Sidecar& tTable, Columns& tColumns, uint32_t nRowSize) {
    uint32_t nSize = 0;
    char* pText = (char*)LoadFile(pMemory, tTable.szName, ".txt", &nSize);
    D2BinFieldExcelStrc* pExcel = pText ? Excel::CreateBinFieldExcelAndFillData(pText, nSize) : nullptr;
    if (!pExcel) {
        Halt("Warlock data incomplete: %s.txt has no rows", tTable.szName);
    }
    const uint32_t nRows = Excel::GetLinesCountFromBinFieldExcel(pExcel);
    std::vector<uint8_t> aFile(sizeof(FileHeader) + (size_t)nRows * nRowSize, 0);
    const FileHeader tHeader = { FILE_MAGIC, FILE_VERSION, nRowSize, nRows };
    memcpy(aFile.data(), &tHeader, sizeof(tHeader));
    Excel::ParseDataAndPutIntoStructure(pExcel, tColumns.Finish(), (char*)aFile.data() + sizeof(tHeader), nRows, (int)nRowSize);
    Excel::FreeBinFieldExcel(pExcel);

    char szPath[260];
    snprintf(szPath, sizeof(szPath), "DATA\\GLOBAL\\EXCEL\\%s.bin", tTable.szName);
    FILE* pFile = fopen(szPath, "wb");
    const bool bWritten = pFile && fwrite(aFile.data(), aFile.size(), 1, pFile) == 1;
    if (!pFile || fclose(pFile) || !bWritten) {
        Halt("Warlock data: can't write %s.bin", tTable.szName);
    }
}

void Drop(Sidecar& tTable) {
    if (tTable.pRows) {
        Release(tTable.pRows);
    }
    tTable = Sidecar{ tTable.szName };
}

const char* CheckFile(const uint8_t* pFile, uint32_t nSize, uint32_t nRowSize, int32_t nBaseRows) {
    FileHeader tHeader;
    if (nSize < sizeof(tHeader)) {
        return "is cut";
    }
    memcpy(&tHeader, pFile, sizeof(tHeader));
    if (tHeader.nMagic != FILE_MAGIC) {
        return "has a bad magic";
    }
    if (tHeader.nVersion != FILE_VERSION) {
        return "has a wrong version";
    }
    if (tHeader.nRowSize != nRowSize) {
        return "has a wrong row size";
    }
    if (nBaseRows <= 0 || tHeader.nRowCount != (uint32_t)nBaseRows) {
        return "has a wrong row count";
    }
    if (nSize != sizeof(tHeader) + (uint64_t)nRowSize * tHeader.nRowCount) {
        return "has a wrong length";
    }
    return nullptr;
}

// A file that can't be used is only noted: Validate() words the halt by the edition of the base tables.
void Load(D2PoolManagerStrc* pMemory, Sidecar& tTable, Columns& tColumns, uint32_t nRowSize, int32_t nBaseRows) {
    s_bPresent = false;
    Drop(tTable);
    if (!Exists(tTable.szName, sgtDataTable.bUseTxt ? ".txt" : ".bin")) {
        return;
    }
    tTable.bFound = true;
    if (sgtDataTable.bUseTxt) {
        Compile(pMemory, tTable, tColumns, nRowSize);
    }

    uint32_t nSize = 0;
    uint8_t* pFile = (uint8_t*)LoadFile(pMemory, tTable.szName, ".bin", &nSize);
    if (!pFile) {
        tTable.szError = "can't be read";
        return;
    }
    tTable.szError = CheckFile(pFile, nSize, nRowSize, nBaseRows);
    if (!tTable.szError) {
        tTable.nRows = nBaseRows;
        tTable.pRows = (uint8_t*)Alloc(nSize - sizeof(FileHeader));
        memcpy(tTable.pRows, pFile + sizeof(FileHeader), nSize - sizeof(FileHeader));
    }
    Release(pFile);
}

// Whether the formula at nOffset is read to its end without leaving the code buffer (Fog::Skills' opcodes).
bool FormulaEnds(const uint8_t* pCode, int32_t nSize, int32_t nOffset) {
    if (nOffset == -1) {
        return true;
    }
    if (!pCode || nOffset < 0) {
        return false;
    }
    for (int64_t i = nOffset; i < nSize;) {
        const uint8_t nOp = pCode[i++];
        switch (nOp) {
            case AST_None:
                return true;
            case AST_CallbackTable:
            case AST_Callback_Param_UInt8:
            case AST_Raw_Int8:
                i += 1;
                break;
            case AST_Callback_Param_UInt16:
            case AST_Raw_Int16:
                i += 2;
                break;
            case AST_Callback_Param_UInt32:
            case AST_Raw_Int32:
                i += 4;
                break;
            default:
                if (nOp < AST_LessThan || nOp > AST_Ternary) {
                    return false;
                }
                break;
        }
    }
    return false;
}

void CheckSkillCode(int32_t nOffset, int nRow) {
    if (!FormulaEnds((const uint8_t*)sgtDataTable.pSkillsCode, sgtDataTable.nSkillsCodeSize, nOffset)) {
        Halt("Warlock data invalid: skillsx row %d: formula offset %d is not in skillscode", nRow, nOffset);
    }
}

void CheckMissileCode(int32_t nOffset, int nRow) {
    if (!FormulaEnds((const uint8_t*)sgtDataTable.pMissCode, sgtDataTable.nMissCodeSize, nOffset)) {
        Halt("Warlock data invalid: missilesx row %d: formula offset %d is not in misscode", nRow, nOffset);
    }
}

void CheckRow(const char* szTable, const char* szColumn, int nRow, int32_t nValue, int32_t nCount) {
    if (nValue < -1 || nValue >= nCount) {
        Halt("Warlock data invalid: %s row %d: %s %d does not exist", szTable, nRow, szColumn, nValue);
    }
}

void CheckContents() {
    const SkillX* pSkills = (const SkillX*)s_tSkills.pRows;
    for (int i = 0; i < s_tSkills.nRows; i++) {
        const SkillX& tRow = pSkills[i];
        for (int32_t nOffset : tRow.Calc) {
            CheckSkillCode(nOffset, i);
        }
        for (int32_t nOffset : tRow.PassiveCalc) {
            CheckSkillCode(nOffset, i);
        }
        CheckSkillCode(tRow.LocalDelay, i);
        for (int16_t nStat : tRow.PassiveStat) {
            CheckRow("skillsx", "stat", i, nStat, sgtDataTable.nTxtItemStatCostSize);
        }
    }

    const MissileX* pMissiles = (const MissileX*)s_tMissiles.pRows;
    for (int i = 0; i < s_tMissiles.nRows; i++) {
        const MissileX& tRow = pMissiles[i];
        CheckMissileCode(tRow.RangeCalc, i);
        CheckMissileCode(tRow.RadiusCalc, i);
        CheckRow("missilesx", "under missile", i, tRow.Under, sgtDataTable.nTxtMissilesSize);
        CheckRow("missilesx", "beam missile", i, tRow.Beam, sgtDataTable.nTxtMissilesSize);
        CheckRow("missilesx", "burn missile", i, tRow.Burn, sgtDataTable.nTxtMissilesSize);
        if (tRow.Tiles > 16) {
            Halt("Warlock data invalid: missilesx row %d: tiles %u exceeds 16", i, (unsigned)tRow.Tiles);
        }
    }

    const OverlayX* pOverlays = (const OverlayX*)s_tOverlays.pRows;
    for (int i = 0; i < s_tOverlays.nRows; i++) {
        CheckRow("overlayx", "pair overlay", i, pOverlays[i].Pair, sgtDataTable.nTxtOverlaySize);
    }
}

template <typename T>
const T* Row(const Sidecar& tTable, int nRow) {
    return s_bPresent && nRow >= 0 && nRow < tTable.nRows ? (const T*)tTable.pRows + nRow : nullptr;
}

}  // namespace

void LoadSkills(D2PoolManagerStrc* pMemory) {
    Columns tColumns;
    SkillColumns(tColumns);
    Load(pMemory, s_tSkills, tColumns, sizeof(SkillX), sgtDataTable.nTxtSkillsCount);
}

void LoadMissiles(D2PoolManagerStrc* pMemory) {
    Columns tColumns;
    MissileColumns(tColumns);
    Load(pMemory, s_tMissiles, tColumns, sizeof(MissileX), sgtDataTable.nTxtMissilesSize);
}

void LoadOverlays(D2PoolManagerStrc* pMemory) {
    Columns tColumns;
    OverlayColumns(tColumns);
    Load(pMemory, s_tOverlays, tColumns, sizeof(OverlayX), sgtDataTable.nTxtOverlaySize);
}

void Validate() {
    s_bPresent = false;
    ResetResolvedStates();
    const struct {
        const char* szTable;
        int32_t nRows;
        int32_t nWarlock;
    } aBase[] = {
        { "states", sgtDataTable.nTxtStatesSize, WARLOCK_STATES },
        { "itemstatcost", sgtDataTable.nTxtItemStatCostSize, WARLOCK_STATS },
        { "skills", sgtDataTable.nTxtSkillsCount, WARLOCK_SKILLS },
        { "monstats", sgtDataTable.nTxtMonStatsSize, WARLOCK_MONSTATS },
        { "pettype", sgtDataTable.nTxtPetTypeSize, WARLOCK_PETTYPES },
    };
    int nMatches = 0;
    const char* szOther = nullptr;
    for (const auto& tBase : aBase) {
        if (tBase.nRows == tBase.nWarlock) {
            nMatches++;
        } else if (!szOther) {
            szOther = tBase.szTable;
        }
    }

    const Sidecar* const aSidecars[] = { &s_tSkills, &s_tMissiles, &s_tOverlays };
    const char* szExtension = sgtDataTable.bUseTxt ? ".txt" : ".bin";
    if (!szOther) {
        for (const Sidecar* pTable : aSidecars) {
            if (!pTable->bFound) {
                Halt("Warlock data incomplete: %s%s is missing", pTable->szName, szExtension);
            }
            if (pTable->szError) {
                Halt("Warlock data incomplete: %s.bin %s", pTable->szName, pTable->szError);
            }
        }
        CheckContents();
        s_bPresent = true;
        ResolveRuntimeStates();
        fprintf(stderr, "WarlockTbls: states=%d stats=%d present=1\n", sgtDataTable.nTxtStatesSize, sgtDataTable.nTxtItemStatCostSize);
        return;
    }
    // Some Warlock counts but not all. Tables with none of them (1.14d, v005, another mod) are left as they were.
    if (nMatches) {
        Halt("mixed Median tables: %s", szOther);
    }
    for (const Sidecar* pTable : aSidecars) {
        if (pTable->bFound) {
            Halt("Warlock data without its base tables: %s%s", pTable->szName, szExtension);
        }
    }
    fprintf(stderr, "WarlockTbls: states=%d stats=%d present=0\n", sgtDataTable.nTxtStatesSize, sgtDataTable.nTxtItemStatCostSize);
}

void Free() {
    s_bPresent = false;
    ResetResolvedStates();
    Drop(s_tSkills);
    Drop(s_tMissiles);
    Drop(s_tOverlays);
}

bool Present() {
    return s_bPresent;
}

const SkillX* Skill(int nSkill) {
    return Row<SkillX>(s_tSkills, nSkill);
}

const MissileX* Missile(int nMissile) {
    return Row<MissileX>(s_tMissiles, nMissile);
}

const OverlayX* Overlay(int nOverlay) {
    return Row<OverlayX>(s_tOverlays, nOverlay);
}

int32_t HexAuraState(int nHexIndex) {
    return s_bPresent && nHexIndex >= 0 && nHexIndex < 3 ? s_anHexAuraStates[nHexIndex] : -1;
}

int32_t HexTargetState(int nHexIndex) {
    return s_bPresent && nHexIndex >= 0 && nHexIndex < 3 ? s_anHexTargetStates[nHexIndex] : -1;
}

int32_t SkillChannelingState() {
    return s_bPresent ? s_nChannelingState : -1;
}

}  // namespace D2Common::DATATBLS::WarlockTbls

#endif  // D2_HOST_CHECKS
