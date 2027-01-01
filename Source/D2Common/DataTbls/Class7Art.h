// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Source/D2Hell/D2Hell.h"

using Class7ArtProbeFn = bool (*)(const char* szPath);

// Test seam: null probes the loaded archives.
inline Class7ArtProbeFn& Class7ArtProbe() {
    static Class7ArtProbeFn fnProbe = nullptr;
    return fnProbe;
}

inline int& Class7ArtState() {
    static int nState = -1;
    return nState;
}

// Forgets the cached answer, so the next call probes again.
inline void Class7ArtReset() {
    Class7ArtState() = -1;
}

inline bool Class7ArchiveHasFile(const char* szPath) {
    D2MPQFileStrc* pFile = nullptr;
    if (!D2Hell::CheckIfFileExists(nullptr, const_cast<char*>(szPath), &pFile, 1)) {
        return false;
    }
    D2Hell::D2FileCloseFile(nullptr, pFile);
    return true;
}

// One answer for the whole class, never per file; call only after the archives are loaded.
inline bool Class7ArtPresent() {
    int& nState = Class7ArtState();
    if (nState < 0) {
        const Class7ArtProbeFn fnHas = Class7ArtProbe() ? Class7ArtProbe() : &Class7ArchiveHasFile;
        nState = fnHas("DATA\\GLOBAL\\CHARS\\WK\\COF\\WKNUHTH.COF")
            && fnHas("DATA\\GLOBAL\\CHARS\\WK\\COF\\WKTNHTH.COF")
            && fnHas("DATA\\GLOBAL\\CHARS\\WK\\COF\\WKA1HTH.COF");
    }
    return nState != 0;
}
