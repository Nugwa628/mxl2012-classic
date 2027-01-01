// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Source/D2Headers/d2_platform.h"
#undef rename
#undef remove

#include <algorithm>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "Source/D2CMP/D2CMP.globals.h"
#include "Source/D2CMP/Src/CelCmp.h"
#include "Source/D2CMP/Src/Codec.h"
#include "Source/D2CMP/Src/SpriteCache.h"
#include "Source/Fog/Fog.h"
#include "Source/Fog/Memory.h"
#include "Source/Fog/Src/ErrorManager.h"
#include "Source/Storm/Source/SComp.h"
#include "Source/Storm/Source/SFile.h"

namespace {

constexpr int32_t kMaxFrameDim = 256;
constexpr int32_t kMaxDirCells = 5625;
constexpr int32_t kMaxDirBoxPx = 120000;
constexpr uint32_t kBitWidthTable[16] = { 0, 1, 2, 4, 6, 8, 10, 12, 14, 16, 20, 24, 26, 28, 30, 32 };

struct BitReader {
    const uint8_t* pData;
    size_t nSize;
    size_t nBitPos = 0;

    bool HasBits(size_t nBits) const { return nBitPos + nBits <= nSize * 8; }

    uint32_t ReadUnsigned(uint32_t nBits) {
        uint32_t nOut = 0;
        for (uint32_t i = 0; i < nBits; ++i) {
            const size_t nByte = nBitPos >> 3;
            const uint32_t nBit = (uint32_t)(nBitPos & 7);
            if (nByte < nSize && ((pData[nByte] >> nBit) & 1u)) {
                nOut |= (1u << i);
            }
            ++nBitPos;
        }
        return nOut;
    }

    int32_t ReadSigned(uint32_t nBits) {
        if (nBits == 0) {
            return 0;
        }
        const uint32_t nRaw = ReadUnsigned(nBits);
        if (nBits < 32 && (nRaw & (1u << (nBits - 1)))) {
            return (int32_t)(nRaw | (~0u << nBits));
        }
        return (int32_t)nRaw;
    }
};

struct DccMetrics {
    uint32_t nDirs = 0;
    uint32_t nFrames = 0;
    int32_t nMaxW = 0;
    int32_t nMaxH = 0;
    int32_t nMaxCells = 0;
    int32_t nMaxBoxPx = 0;
    std::string sError;
};

bool InspectDccLimits(const std::vector<uint8_t>& aBytes, D2CelFileCacheEntryStrc* pEntry, DccMetrics* pOut) {
    if (aBytes.size() < 15) {
        pOut->sError = "file truncated (<15 bytes)";
        return false;
    }
    if (aBytes[0] != 0x74) {
        pOut->sError = "bad DCC signature";
        return false;
    }
    const uint8_t nVersion = aBytes[1];
    const uint32_t nDirs = aBytes[2];
    uint32_t nFrames = 0;
    memcpy(&nFrames, aBytes.data() + 3, sizeof(nFrames));
    pOut->nDirs = nDirs;
    pOut->nFrames = nFrames;
    if (nDirs == 0 || nDirs > 32) {
        pOut->sError = "invalid direction count";
        return false;
    }
    if (nFrames == 0 || nFrames > 256) {
        pOut->sError = "invalid frame count";
        return false;
    }
    const size_t nHeaderEnd = 15 + (size_t)nDirs * 4;
    if (aBytes.size() < nHeaderEnd) {
        pOut->sError = "truncated direction offset table";
        return false;
    }
    memset(pEntry, 0, sizeof(*pEntry));
    pEntry->dwVersion = nVersion;
    pEntry->nDirections = (int32_t)nDirs;
    pEntry->nFramesPerDirection = (int32_t)nFrames;
    for (uint32_t d = 0; d < nDirs; ++d) {
        uint32_t nOff = 0;
        memcpy(&nOff, aBytes.data() + 15 + d * 4, sizeof(nOff));
        if (nOff >= aBytes.size()) {
            pOut->sError = "direction offset out of range";
            return false;
        }
        pEntry->adwDirectionOffsets[d] = nOff;
    }

    for (uint32_t d = 0; d < nDirs; ++d) {
        const uint32_t nOff = pEntry->adwDirectionOffsets[d];
        const size_t nDirEnd = (d + 1 < nDirs && pEntry->adwDirectionOffsets[d + 1] > nOff)
            ? pEntry->adwDirectionOffsets[d + 1]
            : aBytes.size();
        BitReader r{ aBytes.data() + nOff, nDirEnd - nOff, 0 };
        if (!r.HasBits(62)) {
            pOut->sError = "truncated direction header";
            return false;
        }
        (void)r.ReadUnsigned(32);  // outsize_coded
        (void)r.ReadUnsigned(2);   // compression flags
        const uint32_t nFieldWidths = r.ReadUnsigned(28);
        const uint32_t nFlipBits = kBitWidthTable[nFieldWidths & 0xf];
        const uint32_t nWidthBits = kBitWidthTable[(nFieldWidths >> 4) & 0xf];
        const uint32_t nHeightBits = kBitWidthTable[(nFieldWidths >> 8) & 0xf];
        const uint32_t nXBits = kBitWidthTable[(nFieldWidths >> 12) & 0xf];
        const uint32_t nYBits = kBitWidthTable[(nFieldWidths >> 16) & 0xf];
        const uint32_t nOptBits = kBitWidthTable[(nFieldWidths >> 20) & 0xf];
        const uint32_t nCodedBits = kBitWidthTable[(nFieldWidths >> 24) & 0xf];

        int64_t nMinX = INT64_MAX, nMinY = INT64_MAX;
        int64_t nMaxX = INT64_MIN, nMaxY = INT64_MIN;
        for (uint32_t f = 0; f < nFrames; ++f) {
            const size_t nNeed = (size_t)nFlipBits + nWidthBits + nHeightBits + nXBits + nYBits + nOptBits + nCodedBits + 1;
            if (!r.HasBits(nNeed)) {
                pOut->sError = "truncated frame header";
                return false;
            }
            (void)r.ReadUnsigned(nFlipBits);
            const uint32_t nRawW = r.ReadUnsigned(nWidthBits);
            const uint32_t nRawH = r.ReadUnsigned(nHeightBits);
            const int64_t nX = (int64_t)r.ReadSigned(nXBits);
            const int64_t nY = (int64_t)r.ReadSigned(nYBits);
            (void)r.ReadUnsigned(nOptBits);
            (void)r.ReadUnsigned(nCodedBits);
            const uint32_t nBottomUp = r.ReadUnsigned(1);
            if (nRawW == 0 || nRawH == 0 || nRawW > (uint32_t)kMaxFrameDim || nRawH > (uint32_t)kMaxFrameDim) {
                pOut->nMaxW = (nRawW > (uint32_t)INT32_MAX) ? INT32_MAX : std::max(pOut->nMaxW, (int32_t)nRawW);
                pOut->nMaxH = (nRawH > (uint32_t)INT32_MAX) ? INT32_MAX : std::max(pOut->nMaxH, (int32_t)nRawH);
                pOut->sError = (nRawW == 0 || nRawH == 0) ? "empty 0x0 frame" : "frame exceeds 256x256";
                return false;
            }
            const int64_t nW = (int64_t)nRawW;
            const int64_t nH = (int64_t)nRawH;
            pOut->nMaxW = std::max(pOut->nMaxW, (int32_t)nW);
            pOut->nMaxH = std::max(pOut->nMaxH, (int32_t)nH);
            const int64_t nBoxY0 = nBottomUp ? nY : (nY - nH + 1);
            const int64_t nBoxY1 = nBoxY0 + nH - 1;
            nMinX = std::min(nMinX, nX);
            nMaxX = std::max(nMaxX, nX + nW - 1);
            nMinY = std::min(nMinY, nBoxY0);
            nMaxY = std::max(nMaxY, nBoxY1);
        }
        const int64_t nBoxW = (nMaxX >= nMinX) ? (nMaxX - nMinX + 1) : 0;
        const int64_t nBoxH = (nMaxY >= nMinY) ? (nMaxY - nMinY + 1) : 0;
        if (nBoxW > kMaxDirBoxPx || nBoxH > kMaxDirBoxPx) {
            pOut->nMaxBoxPx = INT32_MAX;
            pOut->sError = "direction box exceeds 120000 px";
            return false;
        }
        const int64_t nCells = ((nBoxW + 3) / 4) * ((nBoxH + 3) / 4);
        const int64_t nBoxPx = nBoxW * nBoxH;
        pOut->nMaxCells = (nCells > INT32_MAX) ? INT32_MAX : std::max(pOut->nMaxCells, (int32_t)nCells);
        pOut->nMaxBoxPx = (nBoxPx > INT32_MAX) ? INT32_MAX : std::max(pOut->nMaxBoxPx, (int32_t)nBoxPx);
    }

    if (pOut->nMaxW > kMaxFrameDim || pOut->nMaxH > kMaxFrameDim) {
        pOut->sError = "frame exceeds 256x256";
        return false;
    }
    if (pOut->nMaxCells > kMaxDirCells) {
        pOut->sError = "direction cells exceed 5625";
        return false;
    }
    if (pOut->nMaxBoxPx > kMaxDirBoxPx) {
        pOut->sError = "direction box exceeds 120000 px";
        return false;
    }
    return true;
}

bool DecodeThroughD2CMP(const std::vector<uint8_t>& aBytes, const D2CelFileCacheEntryStrc& tEntry, const char* szPath) {
    const pid_t nPid = fork();
    if (nPid < 0) {
        return false;
    }
    if (nPid == 0) {
        signal(SIGALRM, SIG_DFL);
        alarm(3);
#if D2_HOST_CHECKS
        Fog::Src::ErrorManager::gpfnHostHalt = [](int32_t nLine) {
            fprintf(stderr, "[d2_dcc_verify] D2CMP halt 0x%x\n", nLine);
            _exit(3);
        };
#endif
        // Run real D2CMP DecompressAllFrames + EncodeRLE in an isolated child so any 0x660/0x58c halt is caught cleanly.
        InitializeCriticalSection(&D2CMP::SRC::CelCmp::gCelDecompressCritSect);
        const uint32_t nStartOff = tEntry.adwDirectionOffsets[0];
        const size_t nPayload = aBytes.size() - nStartOff;
        std::vector<uint8_t> aAligned(nPayload + 16, 0);
        memcpy(aAligned.data(), aBytes.data() + nStartOff, nPayload);
        D2CelFileCacheEntryStrc tLocal = tEntry;
        D2CelDecodeStateStrc tState = {};
        size_t nOutSize = 0;
        void* pDecoded = D2CMP::SRC::Codec::DecompressAllFrames(
            reinterpret_cast<uint32_t*>(aAligned.data()),
            nullptr,
            (int32_t)nPayload,
            reinterpret_cast<uint8_t*>(&tLocal),
            &tState,
            0,
            tLocal.nDirections,
            &nOutSize,
            const_cast<char*>(szPath));
        if (!pDecoded || nOutSize == 0) {
            _exit(2);
        }
        Fog::Memory::FreeServerMemory(nullptr, pDecoded, (char*)__FILE__, __LINE__, 0);
        _exit(0);
    }
    int nStatus = 0;
    if (waitpid(nPid, &nStatus, 0) < 0) {
        return false;
    }
    return WIFEXITED(nStatus) && WEXITSTATUS(nStatus) == 0;
}

bool ReadInputBytes(const char* szArg, std::vector<uint8_t>* pOut, std::string* pErr) {
    const char* szBang = strchr(szArg, '!');
    if (szBang) {
        static bool s_bStormInit = false;
        if (!s_bStormInit) {
            using namespace Storm::Source;
            SFile::StaticInitGMpqArchiveList();
            SFile::StaticInitGSFileAsyncReqQueue();
            SFile::StaticInitSFileCriticalSection();
            SFile::StaticInitGSFileOpenFileList();
            SFile::StaticInitGSFileAudioStreamList();
            SFile::StaticInitGSFileStreamRecordList();
            SFile::StaticInitLzwCriticalSection();
            SComp::StaticInitSCompCriticalSection();
            s_bStormInit = true;
        }
        std::string sMpq(szArg, (size_t)(szBang - szArg));
        std::string sMember(szBang + 1);
        D2ArchiveStrc* hMpq = nullptr;
        if (!Storm::Source::SFile::SFileOpenArchive(sMpq.data(), 1000, 0, &hMpq) || !hMpq) {
            *pErr = "cannot open MPQ archive";
            return false;
        }
        void* pRawFile = nullptr;
        if ((!Storm::Source::SFile::SFileOpenFileEx(hMpq, sMember.data(), 0, &pRawFile) || !pRawFile) &&
            (!Storm::Source::SFile::SFileOpenFileEx(nullptr, sMember.data(), 0, &pRawFile) || !pRawFile)) {
            Storm::Source::SFile::SFileCloseArchive(hMpq);
            *pErr = "member not found in MPQ";
            return false;
        }
        auto* hFile = reinterpret_cast<D2MPQFileStrc*>(pRawFile);
        DWORD nHigh = 0;
        const DWORD nSize = Storm::Source::SFile::SFileGetFileSize(hFile, &nHigh);
        pOut->resize(nSize);
        uint32_t nRead = 0;
        const int bOk = nSize == 0 || Storm::Source::SFile::SFileReadFile(hFile, pOut->data(), nSize, &nRead, nullptr);
        Storm::Source::SFile::SFileCloseFile(hFile);
        Storm::Source::SFile::SFileCloseArchive(hMpq);
        if (!bOk || nRead != nSize) {
            *pErr = "MPQ read error";
            return false;
        }
        return true;
    }
    std::ifstream f(szArg, std::ios::binary | std::ios::ate);
    if (!f) {
        *pErr = "cannot open file";
        return false;
    }
    const std::streamsize nLen = f.tellg();
    f.seekg(0, std::ios::beg);
    pOut->resize((size_t)std::max<std::streamsize>(0, nLen));
    if (nLen > 0 && !f.read(reinterpret_cast<char*>(pOut->data()), nLen)) {
        *pErr = "read error";
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <file1.dcc | archive.mpq!member> [...]\n", argv[0]);
        return 2;
    }
    int nFailed = 0;
    for (int i = 1; i < argc; ++i) {
        const char* szPath = argv[i];
        std::vector<uint8_t> aBytes;
        std::string sReadErr;
        if (!ReadInputBytes(szPath, &aBytes, &sReadErr)) {
            printf("%s: FAIL (%s)\n", szPath, sReadErr.c_str());
            ++nFailed;
            continue;
        }
        D2CelFileCacheEntryStrc tEntry = {};
        DccMetrics tMetrics = {};
        if (!InspectDccLimits(aBytes, &tEntry, &tMetrics)) {
            printf("%s: dirs=%u frames=%u max=%dx%d cells=%d box_px=%d FAIL (%s)\n",
                   szPath, tMetrics.nDirs, tMetrics.nFrames, tMetrics.nMaxW, tMetrics.nMaxH,
                   tMetrics.nMaxCells, tMetrics.nMaxBoxPx, tMetrics.sError.c_str());
            ++nFailed;
            continue;
        }
        if (!DecodeThroughD2CMP(aBytes, tEntry, szPath)) {
            printf("%s: dirs=%u frames=%u max=%dx%d cells=%d box_px=%d FAIL (D2CMP decode/EncodeRLE error)\n",
                   szPath, tMetrics.nDirs, tMetrics.nFrames, tMetrics.nMaxW, tMetrics.nMaxH,
                   tMetrics.nMaxCells, tMetrics.nMaxBoxPx);
            ++nFailed;
            continue;
        }
        printf("%s: dirs=%u frames=%u max=%dx%d cells=%d box_px=%d PASS\n",
               szPath, tMetrics.nDirs, tMetrics.nFrames, tMetrics.nMaxW, tMetrics.nMaxH,
               tMetrics.nMaxCells, tMetrics.nMaxBoxPx);
    }
    return nFailed == 0 ? 0 : 1;
}
