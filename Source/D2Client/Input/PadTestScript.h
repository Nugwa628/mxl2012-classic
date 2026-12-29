// SPDX-License-Identifier: AGPL-3.0-or-later

// The words of the test steps (PadTestCall.cpp) that need no game: the live step file and what a realm game allows. Ours, not reconstructed.
#pragma once

#include <stdio.h>
#include <string.h>

#include <string>
#include <utility>

namespace D2Client::Input::TestHooks {

// Steps from a file that grows while the game runs: one or more to a line, '#' starts a comment.
class StepFile {
public:
    explicit StepFile(std::string sPath) : m_sPath(std::move(sPath)) {}
    // The steps of the whole lines not yet given, joined by commas. False when there are none.
    bool ReadNew(std::string* psSteps) {
        psSteps->clear();
        FILE* pFile = m_sPath.empty() ? nullptr : fopen(m_sPath.c_str(), "rb");
        if (!pFile) {
            return false;
        }
        if (fseek(pFile, 0, SEEK_END) == 0) {
            const long nSize = ftell(pFile);
            if (nSize >= 0 && nSize < m_nOffset) {
                m_nOffset = 0;  // the file was cut short or written anew
            }
        }
        std::string sNew;
        if (fseek(pFile, m_nOffset, SEEK_SET) == 0) {
            char a[4096];
            for (size_t n; (n = fread(a, 1, sizeof(a), pFile)) > 0;) {
                sNew.append(a, n);
            }
        }
        fclose(pFile);
        size_t nStart = 0;
        for (size_t nEnd; (nEnd = sNew.find('\n', nStart)) != std::string::npos; nStart = nEnd + 1) {
            AddLine(sNew.substr(nStart, nEnd - nStart), psSteps);
        }
        m_nOffset += static_cast<long>(nStart);
        return !psSteps->empty();
    }

private:
    static void AddLine(std::string sLine, std::string* psSteps) {
        sLine.resize(sLine.find('#') == std::string::npos ? sLine.size() : sLine.find('#'));
        for (size_t nStart = 0; nStart <= sLine.size();) {
            const size_t nComma = sLine.find(',', nStart);
            const size_t nEnd = nComma == std::string::npos ? sLine.size() : nComma;
            const size_t nFirst = sLine.find_first_not_of(" \t\r", nStart);
            if (nFirst < nEnd) {
                const size_t nLast = sLine.find_last_not_of(" \t\r", nEnd - 1);
                *psSteps += (psSteps->empty() ? "" : ",") + sLine.substr(nFirst, nLast - nFirst + 1);
            }
            nStart = nEnd + 1;
        }
    }

    std::string m_sPath;
    long m_nOffset = 0;
};

// The steps that use nothing but the client: the others reach into the local game's server.
inline bool WorksOnRealm(const char* szVerb) {
    static const char* const kVerbs[] = {"walk",       "run",        "goto",        "replace",    "wall",       "swing",  "drop",
                                         "pickup",     "cancel",     "npc",         "object",     "press",      "wait",   "aim",
                                         "target",     "within",     "finditem",    "findnpc",    "kinds",      "hotkey", "cursor",
                                         "escmenu",    "page6click", "page6quick",  "page6counts", "page6panel", "realmstate"};
    for (const char* sz : kVerbs) {
        if (!strcmp(sz, szVerb)) {
            return true;
        }
    }
    return false;
}

enum PanelWord { kPanelOpen, kPanelGrid, kPanelBonuses, kPanelByCharm, kPanelSum, kPanelShut };

inline bool ParsePanelWord(const char* szWord, PanelWord* pe) {
    static const char* const kWords[] = {"open", "grid", "bonuses", "bycharm", "sum", "shut"};
    for (int i = 0; i < 6; i++) {
        if (!strcmp(kWords[i], szWord)) {
            *pe = static_cast<PanelWord>(i);
            return true;
        }
    }
    return false;
}

// What follows the verb of a step of nLength characters, without the spaces around it.
inline std::string RestOfStep(const char* szStep, int nLength) {
    const std::string s(szStep, static_cast<size_t>(nLength));
    const char* const szBlank = " \t\r\n";
    const size_t nVerb = s.find_first_not_of(szBlank);
    const size_t nSpace = nVerb == std::string::npos ? std::string::npos : s.find_first_of(szBlank, nVerb);
    const size_t nFirst = nSpace == std::string::npos ? std::string::npos : s.find_first_not_of(szBlank, nSpace);
    const size_t nLast = s.find_last_not_of(szBlank);
    if (nFirst == std::string::npos || nLast == std::string::npos || nLast < nFirst) {
        return std::string();
    }
    return s.substr(nFirst, nLast - nFirst + 1);
}

}  // namespace D2Client::Input::TestHooks
